/**
 * @file tools/zeroapollo.cpp
 * @brief The ZeroApollo desktop window: starts the service if needed and shows the web UI.
 *
 * Usage: ZeroApollo.exe [path], e.g. ZeroApollo.exe /pin
 *
 * It uses the WebView2 runtime that is part of Windows, and falls back to the default browser without it.
 */
#define WIN32_LEAN_AND_MEAN
#define _WIN32_WINNT 0x0A00
// platform includes
// clang-format off
#include <WinSock2.h>
#include <Windows.h>
#include <WS2tcpip.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <shlobj.h>
// clang-format on

// standard includes
#include <algorithm>
#include <atomic>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <string>
#include <thread>

// lib includes
#include <WebView2.h>

namespace fs = std::filesystem;

namespace {
  constexpr auto WINDOW_CLASS = L"ZeroApolloWindow";
  constexpr auto SERVICE = L"ZeroApolloService";
  constexpr COLORREF BACKGROUND = RGB(0x0b, 0x0c, 0x0e);
  constexpr UINT WM_HOST_READY = WM_APP + 1;  // wParam: whether the host is reachable
  constexpr ULONG_PTR NAVIGATE = 0x5a41;  // WM_COPYDATA from a second instance

  HWND window;
  ICoreWebView2Controller *controller;
  ICoreWebView2 *webview;
  bool host_ready;
  std::wstring status_text = L"Starting ZeroApollo\u2026";
  std::wstring origin;
  std::wstring start_path = L"/";
  std::string trusted_certificate;

  template<class T>
  struct iid_of;
#define ZERO_IID(type) \
  template<> \
  struct iid_of<type> { \
    static const IID &get() { \
      return IID_##type; \
    } \
  };
  ZERO_IID(ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler)
  ZERO_IID(ICoreWebView2CreateCoreWebView2ControllerCompletedHandler)
  ZERO_IID(ICoreWebView2ServerCertificateErrorDetectedEventHandler)
  ZERO_IID(ICoreWebView2NewWindowRequestedEventHandler)
  ZERO_IID(ICoreWebView2NavigationStartingEventHandler)
#undef ZERO_IID

  /**
   * @brief Minimal COM object which forwards Invoke() to a lambda.
   */
  template<class Interface, class F, class A, class B>
  class callback_t final: public Interface {
  public:
    explicit callback_t(F f):
        f {std::move(f)} {
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **object) override {
      if (riid == IID_IUnknown || riid == iid_of<Interface>::get()) {
        *object = this;
        AddRef();
        return S_OK;
      }
      *object = nullptr;
      return E_NOINTERFACE;
    }

    ULONG STDMETHODCALLTYPE AddRef() override {
      return ++references;
    }

    ULONG STDMETHODCALLTYPE Release() override {
      auto left = --references;
      if (left == 0) {
        delete this;
      }
      return left;
    }

    HRESULT STDMETHODCALLTYPE Invoke(A a, B b) override {
      return f(a, b);
    }

  private:
    // The interfaces have no virtual destructor, but the object is only deleted through its final type
    ~callback_t() = default;
    std::atomic<ULONG> references {1};
    F f;
  };

  template<class Interface, class A, class B, class F>
  auto make_callback(F f) {
    return new callback_t<Interface, F, A, B>(std::move(f));
  }

  fs::path install_dir() {
    WCHAR path[MAX_PATH];
    GetModuleFileNameW(nullptr, path, ARRAYSIZE(path));
    return fs::path {path}.parent_path();
  }

  std::string read_file(const fs::path &path) {
    std::ifstream file {path, std::ios::binary};
    return {std::istreambuf_iterator<char> {file}, {}};
  }

  /**
   * @brief Reduce a PEM certificate to its base64 characters, so that line breaks don't matter.
   */
  std::string normalize_pem(const std::string &pem) {
    std::string result;
    std::size_t begin = pem.find("-----BEGIN CERTIFICATE-----");
    if (begin == std::string::npos) {
      return result;
    }
    begin += 27;
    for (auto c : pem.substr(begin, pem.find("-----END", begin) - begin)) {
      if (!isspace(static_cast<unsigned char>(c))) {
        result += c;
      }
    }
    return result;
  }

  /**
   * @brief Get the web UI port, which is one above the configured base port.
   */
  int ui_port() {
    std::ifstream config {install_dir() / L"config" / L"sunshine.conf"};
    std::string line;
    while (std::getline(config, line)) {
      auto key_end = line.find_first_of(" \t=");
      auto value = line.find('=');
      if (value != std::string::npos && line.substr(0, key_end) == "port") {
        if (auto port = atoi(line.c_str() + value + 1); port > 0 && port < 65535) {
          return port + 1;
        }
      }
    }
    return 47990;
  }

  bool port_open(int port) {
    auto s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) {
      return false;
    }
    sockaddr_in address {};
    address.sin_family = AF_INET;
    address.sin_port = htons(static_cast<u_short>(port));
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    auto connected = connect(s, reinterpret_cast<sockaddr *>(&address), sizeof(address)) == 0;
    closesocket(s);
    return connected;
  }

  void start_service() {
    auto manager = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    // The installer allows normal users to start (not to change) the service
    auto service = manager ? OpenServiceW(manager, SERVICE, SERVICE_START) : nullptr;
    auto started = service && (StartServiceW(service, 0, nullptr) || GetLastError() == ERROR_SERVICE_ALREADY_RUNNING);
    if (service) {
      CloseServiceHandle(service);
    }
    if (manager) {
      CloseServiceHandle(manager);
    }

    if (!started) {
      auto host = install_dir() / L"zeroapollo-host.exe";
      SHELLEXECUTEINFOW info {};
      info.cbSize = sizeof(info);
      info.fMask = SEE_MASK_NOASYNC;
      info.lpVerb = L"runas";
      info.lpFile = host.c_str();
      info.lpParameters = L"--shortcut-admin";
      info.nShow = SW_HIDE;
      ShellExecuteExW(&info);
    }
  }

  void wait_for_host() {
    const auto port = ui_port();
    auto ready = port_open(port);
    if (!ready) {
      start_service();
      for (int i = 0; i < 120 && !ready; ++i) {
        Sleep(500);
        ready = port_open(port);
      }
    }
    PostMessageW(window, WM_HOST_READY, ready, port);
  }

  void open_in_browser(const std::wstring &url) {
    // Only web links and Artemis pairing links, never local files or programs
    if (url.starts_with(L"https://") || url.starts_with(L"http://") || url.starts_with(L"art://")) {
      ShellExecuteW(nullptr, L"open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }
  }

  bool is_local(const std::wstring &url) {
    return url == origin || url.starts_with(origin + L"/");
  }

  void show_status(const wchar_t *text) {
    status_text = text;
    InvalidateRect(window, nullptr, TRUE);
  }

  void fall_back_to_browser() {
    open_in_browser(origin + start_path);
    DestroyWindow(window);
  }

  void navigate(const std::wstring &path) {
    if (!path.starts_with(L"/")) {
      return;
    }
    start_path = path;
    if (webview && host_ready) {
      webview->Navigate((origin + path).c_str());
    }
  }

  void resize_webview() {
    if (controller) {
      RECT bounds;
      GetClientRect(window, &bounds);
      controller->put_Bounds(bounds);
    }
  }

  HRESULT on_controller_created(HRESULT result, ICoreWebView2Controller *created) {
    if (FAILED(result) || !created) {
      fall_back_to_browser();
      return S_OK;
    }

    controller = created;
    controller->AddRef();
    controller->get_CoreWebView2(&webview);

    ICoreWebView2Controller2 *controller2 = nullptr;
    if (SUCCEEDED(controller->QueryInterface(IID_ICoreWebView2Controller2, reinterpret_cast<void **>(&controller2)))) {
      controller2->put_DefaultBackgroundColor({255, GetRValue(BACKGROUND), GetGValue(BACKGROUND), GetBValue(BACKGROUND)});
      controller2->Release();
    }

    ICoreWebView2Settings *settings = nullptr;
    if (SUCCEEDED(webview->get_Settings(&settings))) {
      settings->put_AreDevToolsEnabled(FALSE);
      settings->put_IsStatusBarEnabled(FALSE);
      settings->put_AreDefaultContextMenusEnabled(FALSE);
      settings->Release();
    }

    EventRegistrationToken token;

    // The host uses a self-signed certificate. Accept exactly that one, and only from this PC.
    ICoreWebView2_14 *webview14 = nullptr;
    if (FAILED(webview->QueryInterface(IID_ICoreWebView2_14, reinterpret_cast<void **>(&webview14)))) {
      fall_back_to_browser();
      return S_OK;
    }
    auto on_certificate = make_callback<ICoreWebView2ServerCertificateErrorDetectedEventHandler, ICoreWebView2 *, ICoreWebView2ServerCertificateErrorDetectedEventArgs *>(
      [](ICoreWebView2 *, ICoreWebView2ServerCertificateErrorDetectedEventArgs *args) -> HRESULT {
        LPWSTR uri = nullptr;
        LPWSTR pem = nullptr;
        ICoreWebView2Certificate *certificate = nullptr;
        args->get_RequestUri(&uri);
        args->get_ServerCertificate(&certificate);
        if (certificate) {
          certificate->ToPemEncoding(&pem);
          certificate->Release();
        }
        const std::wstring pem_w {pem ? pem : L""};
        const auto presented = normalize_pem({pem_w.begin(), pem_w.end()});
        const auto trusted = uri && is_local(uri) && !presented.empty() && presented == trusted_certificate;
        CoTaskMemFree(uri);
        CoTaskMemFree(pem);
        return args->put_Action(trusted ? COREWEBVIEW2_SERVER_CERTIFICATE_ERROR_ACTION_ALWAYS_ALLOW : COREWEBVIEW2_SERVER_CERTIFICATE_ERROR_ACTION_CANCEL);
      }
    );
    webview14->add_ServerCertificateErrorDetected(on_certificate, &token);
    on_certificate->Release();
    webview14->Release();

    // Anything that isn't the UI itself belongs in the real browser
    auto on_new_window = make_callback<ICoreWebView2NewWindowRequestedEventHandler, ICoreWebView2 *, ICoreWebView2NewWindowRequestedEventArgs *>(
      [](ICoreWebView2 *, ICoreWebView2NewWindowRequestedEventArgs *args) -> HRESULT {
        LPWSTR uri = nullptr;
        if (SUCCEEDED(args->get_Uri(&uri)) && uri) {
          open_in_browser(uri);
          CoTaskMemFree(uri);
        }
        return args->put_Handled(TRUE);
      }
    );
    webview->add_NewWindowRequested(on_new_window, &token);
    on_new_window->Release();

    auto on_navigation = make_callback<ICoreWebView2NavigationStartingEventHandler, ICoreWebView2 *, ICoreWebView2NavigationStartingEventArgs *>(
      [](ICoreWebView2 *, ICoreWebView2NavigationStartingEventArgs *args) -> HRESULT {
        LPWSTR uri = nullptr;
        if (SUCCEEDED(args->get_Uri(&uri)) && uri) {
          if (!is_local(uri)) {
            args->put_Cancel(TRUE);
            open_in_browser(uri);
          }
          CoTaskMemFree(uri);
        }
        return S_OK;
      }
    );
    webview->add_NavigationStarting(on_navigation, &token);
    on_navigation->Release();

    resize_webview();
    webview->Navigate((origin + start_path).c_str());
    return S_OK;
  }

  void create_webview() {
    using create_t = HRESULT(STDAPICALLTYPE *)(PCWSTR, PCWSTR, ICoreWebView2EnvironmentOptions *, ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler *);

    auto loader = LoadLibraryExW((install_dir() / L"WebView2Loader.dll").c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    auto create = loader ? reinterpret_cast<create_t>(reinterpret_cast<void *>(GetProcAddress(loader, "CreateCoreWebView2EnvironmentWithOptions"))) : nullptr;
    PWSTR local_app_data = nullptr;
    if (!create || FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local_app_data))) {
      fall_back_to_browser();
      return;
    }
    const auto user_data = fs::path {local_app_data} / L"ZeroApollo" / L"Window";
    CoTaskMemFree(local_app_data);

    auto on_environment = make_callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler, HRESULT, ICoreWebView2Environment *>(
      [](HRESULT result, ICoreWebView2Environment *environment) -> HRESULT {
        if (FAILED(result) || !environment) {
          fall_back_to_browser();
          return S_OK;
        }
        auto on_controller = make_callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler, HRESULT, ICoreWebView2Controller *>(on_controller_created);
        environment->CreateCoreWebView2Controller(window, on_controller);
        on_controller->Release();
        return S_OK;
      }
    );
    if (FAILED(create(nullptr, user_data.c_str(), nullptr, on_environment))) {
      fall_back_to_browser();
    }
    on_environment->Release();
  }

  void paint_status(HDC dc) {
    RECT area;
    GetClientRect(window, &area);
    auto font = CreateFontW(-MulDiv(12, GetDpiForWindow(window), 72), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    auto old = SelectObject(dc, font);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(0x9a, 0xa1, 0xab));
    DrawTextW(dc, status_text.c_str(), -1, &area, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    SelectObject(dc, old);
    DeleteObject(font);
  }

  LRESULT CALLBACK window_proc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
    switch (message) {
      case WM_HOST_READY:
        if (!wparam) {
          show_status(L"ZeroApollo could not start. Restart the PC, or run the installer again to repair it.");
          return 0;
        }
        host_ready = true;
        origin = std::format(L"https://localhost:{}", static_cast<int>(lparam));
        trusted_certificate = normalize_pem(read_file(install_dir() / L"config" / L"ui-cert.pem"));
        create_webview();
        return 0;

      case WM_COPYDATA:
        {
          auto data = reinterpret_cast<const COPYDATASTRUCT *>(lparam);
          if (data->dwData == NAVIGATE && data->cbData % sizeof(WCHAR) == 0) {
            navigate({static_cast<const WCHAR *>(data->lpData), data->cbData / sizeof(WCHAR)});
          }
          return TRUE;
        }

      case WM_SIZE:
        resize_webview();
        return 0;

      case WM_SETFOCUS:
        if (controller) {
          controller->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);
        }
        return 0;

      case WM_DPICHANGED:
        {
          auto area = reinterpret_cast<const RECT *>(lparam);
          SetWindowPos(hwnd, nullptr, area->left, area->top, area->right - area->left, area->bottom - area->top, SWP_NOZORDER | SWP_NOACTIVATE);
          return 0;
        }

      case WM_GETMINMAXINFO:
        {
          auto dpi = GetDpiForWindow(hwnd);
          reinterpret_cast<MINMAXINFO *>(lparam)->ptMinTrackSize = {MulDiv(720, dpi, 96), MulDiv(520, dpi, 96)};
          return 0;
        }

      case WM_PAINT:
        {
          PAINTSTRUCT paint;
          auto dc = BeginPaint(hwnd, &paint);
          if (!webview) {
            paint_status(dc);
          }
          EndPaint(hwnd, &paint);
          return 0;
        }

      case WM_DESTROY:
        if (controller) {
          controller->Close();
        }
        PostQuitMessage(0);
        return 0;

      default:
        return DefWindowProcW(hwnd, message, wparam, lparam);
    }
  }
}  // namespace

int WINAPI WinMain(HINSTANCE instance, HINSTANCE, LPSTR, int show) {
  SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_APPLICATION_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);

  int argc = 0;
  auto argv = CommandLineToArgvW(GetCommandLineW(), &argc);
  if (argc > 1 && argv[1][0] == L'/') {
    start_path = argv[1];
  }
  LocalFree(argv);

  // Bring an already open window to the front
  CreateMutexW(nullptr, FALSE, L"Local\\ZeroApolloWindow");
  if (GetLastError() == ERROR_ALREADY_EXISTS) {
    if (auto other = FindWindowW(WINDOW_CLASS, nullptr)) {
      if (IsIconic(other)) {
        ShowWindow(other, SW_RESTORE);
      }
      SetForegroundWindow(other);
      if (start_path != L"/") {
        COPYDATASTRUCT data {NAVIGATE, static_cast<DWORD>(start_path.size() * sizeof(WCHAR)), start_path.data()};
        SendMessageTimeoutW(other, WM_COPYDATA, 0, reinterpret_cast<LPARAM>(&data), SMTO_ABORTIFHUNG, 2000, nullptr);
      }
    }
    return 0;
  }

  SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
  if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) {
    return 1;
  }
  WSADATA wsa_data;
  WSAStartup(MAKEWORD(2, 2), &wsa_data);

  WNDCLASSEXW window_class {};
  window_class.cbSize = sizeof(window_class);
  window_class.lpfnWndProc = window_proc;
  window_class.hInstance = instance;
  window_class.hCursor = LoadCursorW(nullptr, reinterpret_cast<LPCWSTR>(IDC_ARROW));
  window_class.hIcon = LoadIconW(instance, L"SuperDuperAmazing");
  window_class.hbrBackground = CreateSolidBrush(BACKGROUND);
  window_class.lpszClassName = WINDOW_CLASS;
  RegisterClassExW(&window_class);

  const auto dpi = GetDpiForSystem();
  RECT work_area;
  SystemParametersInfoW(SPI_GETWORKAREA, 0, &work_area, 0);
  const int width = std::min(MulDiv(1180, dpi, 96), static_cast<int>(work_area.right - work_area.left));
  const int height = std::min(MulDiv(800, dpi, 96), static_cast<int>(work_area.bottom - work_area.top));
  window = CreateWindowExW(
    0,
    WINDOW_CLASS,
    L"ZeroApollo",
    WS_OVERLAPPEDWINDOW,
    work_area.left + (work_area.right - work_area.left - width) / 2,
    work_area.top + (work_area.bottom - work_area.top - height) / 2,
    width,
    height,
    nullptr,
    nullptr,
    instance,
    nullptr
  );
  if (!window) {
    return 1;
  }

  // Dark title bar in the same color as the page. Older Windows versions ignore the second attribute.
  BOOL dark = TRUE;
  DwmSetWindowAttribute(window, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &dark, sizeof(dark));
  COLORREF caption = BACKGROUND;
  DwmSetWindowAttribute(window, 35 /* DWMWA_CAPTION_COLOR */, &caption, sizeof(caption));

  // The start menu shortcut or the tray may ask for a hidden window, which makes no sense here
  ShowWindow(window, show == SW_HIDE ? SW_SHOWNORMAL : show);
  UpdateWindow(window);
  std::thread {wait_for_host}.detach();

  MSG message;
  while (GetMessageW(&message, nullptr, 0, 0) > 0) {
    TranslateMessage(&message);
    DispatchMessageW(&message);
  }
  return 0;
}
