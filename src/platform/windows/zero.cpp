/**
 * @file src/platform/windows/zero.cpp
 * @brief ZeroApollo additions for Windows: network discovery, Windows setup, controller self-test.
 */
// standard includes
#include <algorithm>
#include <condition_variable>
#include <filesystem>
#include <format>
#include <fstream>
#include <limits>
#include <mutex>
#include <optional>
#include <thread>

// platform includes
// clang-format off
#include <WinSock2.h>
#include <Windows.h>
#include <WS2tcpip.h>
#include <iphlpapi.h>
#include <Xinput.h>
// clang-format on

// lib includes
#include <ViGEm/Client.h>

// local includes
#include "misc.h"
#include "src/logging.h"
#include "src/utility.h"
#include "zero.h"

using namespace std::literals;

namespace platf::zero {
  namespace {
    std::string sockaddr_to_ip(const SOCKET_ADDRESS &address) {
      return address.lpSockaddr ? from_sockaddr(address.lpSockaddr) : ""s;
    }

    bool looks_virtual(const IP_ADAPTER_ADDRESSES &adapter, const std::wstring &description) {
      if (adapter.IfType == IF_TYPE_TUNNEL || adapter.IfType == IF_TYPE_PPP || adapter.IfType == IF_TYPE_PROP_VIRTUAL) {
        return true;
      }
      // "Microsoft Wi-Fi Direct Virtual Adapter" is the PC's own mobile hotspot, so it is not in this list.
      for (const auto marker : {L"Hyper-V", L"VMware", L"VirtualBox", L"WSL", L"TAP-", L"Wintun", L"WireGuard", L"Tailscale", L"ZeroTier", L"VPN", L"Loopback", L"Npcap"}) {
        if (description.find(marker) != std::wstring::npos) {
          return true;
        }
      }
      return false;
    }

    int rank(const network_t &network) {
      int value = network.is_virtual ? 100 : 0;
      if (network.gateway.empty()) {
        value += 10;
      }
      if (network.ip.starts_with("169.254.")) {
        value += 20;
      }
      if (network.type != "wifi") {
        value += 1;
      }
      return value;
    }

    class network_monitor_t: public deinit_t {
    public:
      explicit network_monitor_t(std::function<void()> callback):
          callback {std::move(callback)},
          thread {[this]() {
            run();
          }} {
        if (auto status = NotifyUnicastIpAddressChange(AF_INET, on_change, this, FALSE, &notification); status != NO_ERROR) {
          BOOST_LOG(warning) << "Couldn't watch for network changes: "sv << status;
        }
      }

      ~network_monitor_t() override {
        if (notification) {
          // Waits for running callbacks, so it must not be called with the lock held
          CancelMibChangeNotify2(notification);
        }
        {
          std::lock_guard lock {mutex};
          stopping = true;
        }
        cv.notify_all();
        thread.join();
      }

    private:
      static VOID NETIOAPI_API_ on_change(PVOID context, PMIB_UNICASTIPADDRESS_ROW, MIB_NOTIFICATION_TYPE) {
        auto self = static_cast<network_monitor_t *>(context);
        {
          std::lock_guard lock {self->mutex};
          self->last_change = std::chrono::steady_clock::now();
        }
        self->cv.notify_all();
      }

      void run() {
        std::unique_lock lock {mutex};
        while (true) {
          cv.wait(lock, [this]() {
            return stopping || last_change;
          });

          // Joining a network fires several events, wait until it has settled
          while (!stopping && std::chrono::steady_clock::now() < *last_change + 2s) {
            cv.wait_until(lock, *last_change + 2s);
          }
          if (stopping) {
            return;
          }

          last_change.reset();
          lock.unlock();
          callback();
          lock.lock();
        }
      }

      std::function<void()> callback;
      std::mutex mutex;
      std::condition_variable cv;
      std::optional<std::chrono::steady_clock::time_point> last_change;
      bool stopping {false};
      HANDLE notification {nullptr};
      std::thread thread;  // Must be last, it uses the members above
    };

    class keep_awake_t: public deinit_t {
    public:
      keep_awake_t():
          thread {[this]() {
            run();
          }} {
      }

      ~keep_awake_t() override {
        {
          std::lock_guard lock {mutex};
          stopping = true;
        }
        cv.notify_all();
        thread.join();
      }

    private:
      void run() {
        // The execution state belongs to this thread and is dropped by Windows when it ends
        std::unique_lock lock {mutex};
        bool active = false;
        do {
          SYSTEM_POWER_STATUS power {};
          // ACLineStatus is 255 (unknown) on some desktops, which are never on battery
          bool wanted = GetSystemPowerStatus(&power) && power.ACLineStatus != 0;
          if (wanted != active) {
            SetThreadExecutionState(wanted ? ES_CONTINUOUS | ES_SYSTEM_REQUIRED : ES_CONTINUOUS);
            active = wanted;
            BOOST_LOG(info) << (active ? "Keeping the PC awake while on AC power"sv : "On battery, the PC may sleep"sv);
          }
        } while (!cv.wait_for(lock, 15s, [this]() {
          return stopping;
        }));
      }

      std::mutex mutex;
      std::condition_variable cv;
      bool stopping {false};
      std::thread thread;  // Must be last, it uses the members above
    };
  }  // namespace

  std::vector<network_t> networks() {
    std::vector<network_t> result;
    std::vector<std::uint8_t> buffer(16 * 1024);
    auto size = static_cast<ULONG>(buffer.size());
    ULONG status;

    while ((status = GetAdaptersAddresses(
              AF_INET,
              GAA_FLAG_INCLUDE_GATEWAYS | GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER,
              nullptr,
              reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buffer.data()),
              &size
            )) == ERROR_BUFFER_OVERFLOW) {
      buffer.resize(size);
    }
    if (status != NO_ERROR) {
      if (status != ERROR_NO_DATA) {
        BOOST_LOG(warning) << "GetAdaptersAddresses() failed: "sv << status;
      }
      return result;
    }

    for (auto adapter = reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buffer.data()); adapter; adapter = adapter->Next) {
      if (adapter->OperStatus != IfOperStatusUp || adapter->IfType == IF_TYPE_SOFTWARE_LOOPBACK) {
        continue;
      }

      const std::wstring description {adapter->Description ? adapter->Description : L""};
      for (auto address = adapter->FirstUnicastAddress; address; address = address->Next) {
        network_t network {};
        network.name = to_utf8(adapter->FriendlyName ? adapter->FriendlyName : L"");
        network.adapter = to_utf8(description);
        network.ip = sockaddr_to_ip(address->Address);
        network.gateway = adapter->FirstGatewayAddress ? sockaddr_to_ip(adapter->FirstGatewayAddress->Address) : ""s;
        if (auto speed = std::min(adapter->TransmitLinkSpeed, adapter->ReceiveLinkSpeed); speed != std::numeric_limits<ULONG64>::max()) {
          network.mbps = static_cast<int>(speed / 1'000'000);
        }
        network.is_virtual = looks_virtual(*adapter, description);
        if (adapter->IfType == IF_TYPE_IEEE80211) {
          network.type = "wifi";
        } else if (description.find(L"NDIS") != std::wstring::npos || description.find(L"Apple Mobile Device") != std::wstring::npos) {
          network.type = "usb";  // USB tethering
        } else if (adapter->IfType == IF_TYPE_ETHERNET_CSMACD) {
          network.type = "ethernet";
        } else {
          network.type = "other";
        }
        if (!network.ip.empty()) {
          result.push_back(std::move(network));
        }
      }
    }

    std::ranges::stable_sort(result, {}, rank);
    return result;
  }

  std::unique_ptr<deinit_t> on_network_change(std::function<void()> callback) {
    return std::make_unique<network_monitor_t>(std::move(callback));
  }

  std::unique_ptr<deinit_t> keep_awake() {
    return std::make_unique<keep_awake_t>();
  }

  gamepad_test_t test_gamepad() {
    // Two tests at once would mix up their controllers
    static std::mutex mutex;
    std::lock_guard lock {mutex};

    auto client = vigem_alloc();
    if (!client) {
      return {false, false, "Out of memory"};
    }
    auto free_client = util::fail_guard([client]() {
      vigem_free(client);
    });

    if (auto status = vigem_connect(client); !VIGEM_SUCCESS(status)) {
      return {false, false, std::format("The controller driver is not running (0x{:08X}).", static_cast<unsigned>(status))};
    }
    auto disconnect = util::fail_guard([client]() {
      vigem_disconnect(client);
    });

    auto pad = vigem_target_x360_alloc();
    auto free_pad = util::fail_guard([pad]() {
      vigem_target_free(pad);
    });
    if (auto status = vigem_target_add(client, pad); !VIGEM_SUCCESS(status)) {
      return {false, false, std::format("The controller driver refused a new controller (0x{:08X}).", static_cast<unsigned>(status))};
    }
    auto remove_pad = util::fail_guard([client, pad]() {
      vigem_target_remove(client, pad);
    });

    auto xinput = LoadLibraryExW(L"xinput1_4.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    auto get_state = xinput ? reinterpret_cast<DWORD(WINAPI *)(DWORD, XINPUT_STATE *)>(reinterpret_cast<void *>(GetProcAddress(xinput, "XInputGetState"))) : nullptr;
    auto free_xinput = util::fail_guard([xinput]() {
      if (xinput) {
        FreeLibrary(xinput);
      }
    });
    if (!get_state) {
      return {true, false, "The driver works, but Windows has no XInput to check it with."};
    }

    // Back + both sticks is harmless for whatever has focus and unlikely to be held on a real controller
    constexpr USHORT buttons = XUSB_GAMEPAD_BACK | XUSB_GAMEPAD_LEFT_THUMB | XUSB_GAMEPAD_RIGHT_THUMB;
    const auto deadline = std::chrono::steady_clock::now() + 8s;
    bool pressed = false;
    while (std::chrono::steady_clock::now() < deadline) {
      XUSB_REPORT report;
      XUSB_REPORT_INIT(&report);
      report.wButtons = pressed ? 0 : buttons;
      pressed = !pressed;
      vigem_target_x360_update(client, pad, report);
      std::this_thread::sleep_for(60ms);

      for (DWORD slot = 0; pressed && slot < XUSER_MAX_COUNT; ++slot) {
        XINPUT_STATE state {};
        if (get_state(slot, &state) == ERROR_SUCCESS && state.Gamepad.wButtons == buttons) {
          return {true, true, std::format("Games see the controller as Xbox controller {}.", slot + 1)};
        }
      }
    }

    return {true, false, "The driver works, but Windows did not report the button press. Restart the PC and try again."};
  }

  bool run_setup(const std::string &action, std::string &output) {
    if (action != "Status" && action != "Repair") {
      return false;
    }

    // Two repairs at once would trip over each other
    static std::mutex mutex;
    std::lock_guard lock {mutex};

    const auto script = appdata().parent_path() / L"scripts" / L"zeroapollo-setup.ps1";
    WCHAR system_dir[MAX_PATH];
    GetSystemDirectoryW(system_dir, ARRAYSIZE(system_dir));
    const auto powershell = std::format(L"{}\\WindowsPowerShell\\v1.0\\powershell.exe", system_dir);
    auto command = std::format(
      L"\"{}\" -NoProfile -NonInteractive -ExecutionPolicy Bypass -File \"{}\" -Action {}",
      powershell,
      script.wstring(),
      from_utf8(action)
    );

    SECURITY_ATTRIBUTES inheritable {sizeof(inheritable), nullptr, TRUE};
    HANDLE read_pipe;
    HANDLE write_pipe;
    if (!CreatePipe(&read_pipe, &write_pipe, &inheritable, 0)) {
      return false;
    }
    auto close_read = util::fail_guard([read_pipe]() {
      CloseHandle(read_pipe);
    });
    SetHandleInformation(read_pipe, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOW startup_info {};
    startup_info.cb = sizeof(startup_info);
    startup_info.dwFlags = STARTF_USESTDHANDLES;
    startup_info.hStdOutput = write_pipe;
    PROCESS_INFORMATION process_info {};
    auto started = CreateProcessW(powershell.c_str(), command.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &startup_info, &process_info);
    CloseHandle(write_pipe);
    if (!started) {
      BOOST_LOG(error) << "Couldn't run the Windows setup script: "sv << GetLastError();
      return false;
    }
    CloseHandle(process_info.hThread);
    auto close_process = util::fail_guard([&]() {
      CloseHandle(process_info.hProcess);
    });

    char buffer[4096];
    DWORD bytes_read;
    while (ReadFile(read_pipe, buffer, sizeof(buffer), &bytes_read, nullptr) && bytes_read > 0) {
      output.append(buffer, bytes_read);
    }

    DWORD exit_code = 1;
    WaitForSingleObject(process_info.hProcess, INFINITE);
    GetExitCodeProcess(process_info.hProcess, &exit_code);
    if (exit_code != 0) {
      BOOST_LOG(error) << "Windows setup script ("sv << action << ") failed with "sv << exit_code << ": "sv << output;
    }
    return exit_code == 0;
  }

  void export_ui_certificate(const std::string &cert_file) {
    // The credentials folder is closed to normal users. The certificate itself is public.
    std::error_code ec;
    std::filesystem::copy_file(cert_file, appdata() / L"ui-cert.pem", std::filesystem::copy_options::overwrite_existing, ec);
    if (ec) {
      BOOST_LOG(warning) << "Couldn't publish the UI certificate: "sv << ec.message();
    }
  }
}  // namespace platf::zero
