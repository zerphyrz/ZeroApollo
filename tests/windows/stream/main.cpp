/**
 * @file tests/windows/stream/main.cpp
 * @brief Streams like Artemis does, while also playing a game without Steam on the same PC.
 *
 * Shows a moving picture, connects a PlayStation controller with motion sensors as the tablet's controller,
 * presses its buttons over the network and reads them back through XInput, like most PC games.
 * Prints a line of JSON.
 */
#include <WinSock2.h>
#include <Windows.h>
#include <Xinput.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

extern "C" {
#include <Limelight.h>
}

using namespace std::literals;
using steady = std::chrono::steady_clock;

namespace {
  // Loaded like games do. Linking would need the XInput 1.3 of the old DirectX runtime.
  const auto xinput = LoadLibraryW(L"xinput1_4.dll");
  const auto get_state = reinterpret_cast<decltype(&XInputGetState)>(reinterpret_cast<void *>(GetProcAddress(xinput, "XInputGetState")));
  const auto set_state = reinterpret_cast<decltype(&XInputSetState)>(reinterpret_cast<void *>(GetProcAddress(xinput, "XInputSetState")));

  std::mutex frames_mutex;
  std::vector<steady::time_point> frames;
  std::atomic<int> last_frame {0};
  std::atomic<int> missing_frames {0};
  std::atomic<bool> rumbled {false};
  std::atomic<bool> running {true};
  std::atomic<bool> terminated {false};
  std::atomic<bool> stopping {false};

  int on_frame(PDECODE_UNIT unit) {
    if (last_frame && unit->frameNumber > last_frame + 1) {
      missing_frames += unit->frameNumber - last_frame - 1;
    }
    last_frame = unit->frameNumber;
    std::lock_guard lock {frames_mutex};
    frames.push_back(steady::now());
    return DR_OK;
  }

  void on_rumble(unsigned short, unsigned short low, unsigned short high) {
    if (low || high) {
      rumbled = true;
    }
  }

  void on_terminated(int error) {
    if (!stopping) {
      fprintf(stderr, "\nThe host ended the stream: %d\n", error);
      terminated = true;
    }
  }

  void on_log(const char *format, ...) {
    va_list args;
    va_start(args, format);
    vfprintf(stderr, format, args);
    va_end(args);
  }

  // Redraws as often as the display does, so that every frame is different
  void show_moving_picture() {
    auto window = CreateWindowExW(WS_EX_TOPMOST | WS_EX_NOACTIVATE, L"STATIC", L"Moving picture", WS_POPUP | WS_VISIBLE, 0, 0, 640, 360, nullptr, nullptr, nullptr, nullptr);
    for (int step = 0; running; ++step) {
      MSG message;
      while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
        DispatchMessageW(&message);
      }
      auto dc = GetDC(window);
      for (int x = 0; x < 640; x += 40) {
        RECT bar {x, 0, x + 40, 360};
        auto brush = CreateSolidBrush(RGB((x + step * 4) % 256, (step * 7) % 256, (x * 3) % 256));
        FillRect(dc, &bar, brush);
        DeleteObject(brush);
      }
      ReleaseDC(window, dc);
      std::this_thread::sleep_for(8ms);
    }
    DestroyWindow(window);
  }

  // The slot whose controller shows these buttons, or -1
  int find_pad(WORD buttons) {
    for (DWORD slot = 0; slot < XUSER_MAX_COUNT; ++slot) {
      XINPUT_STATE state {};
      if (get_state(slot, &state) == ERROR_SUCCESS && state.Gamepad.wButtons == buttons) {
        return static_cast<int>(slot);
      }
    }
    return -1;
  }

  double milliseconds(steady::duration duration) {
    return std::chrono::duration<double, std::milli>(duration).count();
  }

  double percentile(std::vector<double> values, double part) {
    if (values.empty()) {
      return -1;
    }
    std::ranges::sort(values);
    return values[static_cast<size_t>(part * static_cast<double>(values.size() - 1))];
  }
}  // namespace

int main(int argc, char **argv) {
  if (argc != 8) {
    fprintf(stderr, "Usage: tablet-stream <address> <app version> <gfe version> <session url> <codec support> <key> <key id>\n");
    return 2;
  }
  if (!get_state || !set_state) {
    fprintf(stderr, "No XInput on this PC\n");
    return 3;
  }
  timeBeginPeriod(1);
  // A tablet is a separate machine, so don't let the encoder on this one slow it down
  SetPriorityClass(GetCurrentProcess(), HIGH_PRIORITY_CLASS);

  SERVER_INFORMATION server;
  LiInitializeServerInformation(&server);
  server.address = argv[1];
  server.serverInfoAppVersion = argv[2];
  server.serverInfoGfeVersion = argv[3];
  server.rtspSessionUrl = argv[4];
  server.serverCodecModeSupport = atoi(argv[5]);

  STREAM_CONFIGURATION config;
  LiInitializeStreamConfiguration(&config);
  config.width = 640;  // There is no GPU here, the processor encodes the video
  config.height = 360;
  config.fps = 60;
  config.bitrate = 10000;
  config.packetSize = 1392;
  config.streamingRemotely = STREAM_CFG_LOCAL;
  config.audioConfiguration = AUDIO_CONFIGURATION_STEREO;
  config.supportedVideoFormats = VIDEO_FORMAT_H264;
  config.encryptionFlags = ENCFLG_NONE;
  for (int i = 0; i < 16; ++i) {
    config.remoteInputAesKey[i] = static_cast<char>(strtol(std::string(argv[6] + i * 2, 2).c_str(), nullptr, 16));
  }
  const auto key_id = htonl(static_cast<u_long>(atoi(argv[7])));
  memcpy(config.remoteInputAesIv, &key_id, sizeof(key_id));

  CONNECTION_LISTENER_CALLBACKS connection;
  LiInitializeConnectionCallbacks(&connection);
  connection.logMessage = on_log;
  connection.rumble = on_rumble;
  connection.connectionTerminated = on_terminated;
  DECODER_RENDERER_CALLBACKS video;
  LiInitializeVideoCallbacks(&video);
  video.submitDecodeUnit = on_frame;
  video.capabilities = CAPABILITY_DIRECT_SUBMIT;
  AUDIO_RENDERER_CALLBACKS audio;
  LiInitializeAudioCallbacks(&audio);

  std::thread picture {show_moving_picture};
  const int connected = LiStartConnection(&server, &config, &connection, &video, &audio, nullptr, 0, nullptr, 0);

  int slot = -1;
  int missed_presses = 0;
  int hidden_presses = 0;
  std::vector<double> delays;
  std::vector<double> gaps;
  double seconds = 0;
  size_t frame_count = 0;

  if (connected == 0) {
    // What a DualSense or DualShock 4 on the tablet looks like. Apollo turned these into a controller many games ignore.
    constexpr int buttons = A_FLAG | B_FLAG | X_FLAG | Y_FLAG | UP_FLAG | DOWN_FLAG | LEFT_FLAG | RIGHT_FLAG | LB_FLAG | RB_FLAG | PLAY_FLAG | BACK_FLAG | LS_CLK_FLAG | RS_CLK_FLAG | SPECIAL_FLAG;
    LiSendControllerArrivalEvent(0, 1, LI_CTYPE_PS, buttons, LI_CCAP_ANALOG_TRIGGERS | LI_CCAP_RUMBLE | LI_CCAP_TOUCHPAD | LI_CCAP_ACCEL | LI_CCAP_GYRO);

    const auto find_deadline = steady::now() + 15s;
    while (slot < 0 && steady::now() < find_deadline) {
      LiSendMultiControllerEvent(0, 1, X_FLAG | LB_FLAG, 0, 0, 0, 0, 0, 0);
      std::this_thread::sleep_for(50ms);
      slot = find_pad(XINPUT_GAMEPAD_X | XINPUT_GAMEPAD_LEFT_SHOULDER);
    }

    if (slot >= 0) {
      {
        std::lock_guard lock {frames_mutex};
        frames.clear();
      }
      missing_frames = 0;

      // About ten seconds of play. The stick position tells the presses apart, so late ones don't count as lost.
      constexpr int presses = 150;
      const auto position = [](int press) {
        return static_cast<short>(1000 + press * 200);
      };
      std::vector<steady::time_point> sent(presses);
      std::vector<steady::time_point> seen(presses);
      std::vector<DWORD> packets(presses);
      std::atomic<bool> playing {true};
      std::vector<std::string> history;  // Every change a game sees, to explain missed presses
      const auto start = steady::now();
      std::thread game {[&]() {
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
        std::string last;
        while (playing) {
          XINPUT_STATE state {};
          const auto result = get_state(slot, &state);
          char line[96];
          snprintf(line, sizeof(line), "result %lu packet %lu buttons %04x stick %d", result, state.dwPacketNumber, state.Gamepad.wButtons, state.Gamepad.sThumbLX);
          if (last != line) {
            last = line;
            snprintf(line, sizeof(line), "%.0f ms: ", milliseconds(steady::now() - start));
            history.push_back(line + last);
          }
          if (result == ERROR_SUCCESS) {
            const auto now = steady::now();
            const int press = (state.Gamepad.sThumbLX - 1000) / 200;
            if (press >= 0 && press < presses && state.Gamepad.sThumbLX == position(press) && seen[press] == steady::time_point {} && state.Gamepad.wButtons == (press % 2 ? 0 : XINPUT_GAMEPAD_A)) {
              seen[press] = now;
              packets[press] = state.dwPacketNumber;
            }
          }
          std::this_thread::sleep_for(500us);
        }
      }};
      for (int press = 0; press < presses; ++press) {
        sent[press] = steady::now();
        LiSendMultiControllerEvent(0, 1, press % 2 ? 0 : A_FLAG, 0, 0, position(press), 0, 0, 0);
        std::this_thread::sleep_until(sent[press] + 67ms);
      }
      std::this_thread::sleep_for(2s);
      playing = false;
      game.join();
      // Windows hides the controller from programs in the background while some of its own windows are in front, but
      // keeps counting the controller's reports. Presses are only lost if there are fewer reports than presses.
      int previous = -1;
      for (int press = 0; press < presses; ++press) {
        if (seen[press] == steady::time_point {}) {
          continue;
        }
        delays.push_back(milliseconds(seen[press] - sent[press]));
        const int skipped = press - previous - 1;
        const int reports = previous < 0 ? 0 : static_cast<int>(packets[press] - packets[previous]) - 1;
        missed_presses += std::max(0, skipped - reports);
        hidden_presses += std::min(skipped, std::max(0, reports));
        previous = press;
      }
      missed_presses += presses - 1 - previous;

      if (missed_presses || hidden_presses) {
        wchar_t title[128] {};
        wchar_t name[128] {};
        GetWindowTextW(GetForegroundWindow(), title, 128);
        GetClassNameW(GetForegroundWindow(), name, 128);
        fprintf(stderr, "\nIn front: %ls (%ls)\n", title, name);
        for (const auto &line : history) {
          fprintf(stderr, "%s\n", line.c_str());
        }
      }

      XINPUT_VIBRATION vibration {40000, 40000};
      set_state(slot, &vibration);
      for (int i = 0; i < 40 && !rumbled; ++i) {
        std::this_thread::sleep_for(50ms);
      }
      vibration = {};
      set_state(slot, &vibration);
    }

    std::lock_guard lock {frames_mutex};
    frame_count = frames.size();
    for (size_t i = 1; i < frame_count; ++i) {
      gaps.push_back(milliseconds(frames[i] - frames[i - 1]));
    }
    if (frame_count > 1) {
      seconds = milliseconds(frames.back() - frames.front()) / 1000;
    }
  }

  stopping = true;
  running = false;
  picture.join();
  printf(
    "{\"connected\":%s,\"slot\":%d,\"presses\":%zu,\"missed_presses\":%d,\"hidden_presses\":%d,\"delay_median_ms\":%.1f,\"delay_p95_ms\":%.1f,\"delay_max_ms\":%.1f,\"rumble\":%s,"
    "\"frames\":%zu,\"fps\":%.1f,\"missing_frames\":%d,\"gap_median_ms\":%.1f,\"gap_p99_ms\":%.1f,\"gap_max_ms\":%.1f,\"terminated\":%s}\n",
    connected == 0 ? "true" : "false", slot, delays.size(), missed_presses, hidden_presses, percentile(delays, 0.5), percentile(delays, 0.95), percentile(delays, 1),
    rumbled ? "true" : "false", frame_count, seconds > 0 ? static_cast<double>(frame_count - 1) / seconds : 0.0,
    missing_frames.load(), percentile(gaps, 0.5), percentile(gaps, 0.99), percentile(gaps, 1), terminated ? "true" : "false"
  );
  fflush(stdout);
  if (connected == 0) {
    LiStopConnection();
  }
  return 0;
}
