// RinkSide Setup: the one file players pass around. It downloads the current release
// (the install zip the server serves, see tools/deploy/publish_update.ps1) into
// %LOCALAPPDATA%\Programs\RinkSide, adds desktop and Start menu shortcuts, and opens the
// launcher, which then installs the game from the player's own ISO and keeps itself up
// to date. Run again once installed, it only opens the launcher.
//
// No dependencies beyond Windows (WinHTTP, the shell, tar.exe for the zip), the C runtime
// linked in: it runs on a clean Windows 10/11.

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <commctrl.h>
#include <objbase.h>
#include <shellapi.h>
#include <shlobj.h>
#include <winhttp.h>

#include <atomic>
#include <filesystem>
#include <string>
#include <thread>

#pragma comment(lib, "winhttp.lib")
#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "ole32.lib")

namespace fs = std::filesystem;

namespace {

#ifndef RINKSIDE_SERVER
#define RINKSIDE_SERVER L"nhllegacy.duckdns.org"
#endif
constexpr wchar_t kZipPath[] = L"/updates/download/RinkSide.zip";
constexpr wchar_t kLauncher[] = L"RinkSide.exe";
constexpr UINT WM_SETUP_PROGRESS = WM_APP + 1;  // wParam: per mille
constexpr UINT WM_SETUP_DONE = WM_APP + 2;      // lParam: error text (new'd), or null

HWND g_wnd, g_text, g_bar, g_button;
std::atomic<bool> g_cancel{false};
bool g_busy = false;

fs::path InstallDir() {
  PWSTR local = nullptr;
  fs::path dir;
  if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local))) dir = fs::path(local) / L"Programs" / L"RinkSide";
  CoTaskMemFree(local);
  return dir;
}

void Fail(std::wstring* error, const std::wstring& what) {
  if (error->empty()) *error = what + L" (error " + std::to_wstring(GetLastError()) + L")";
}

// GET https://server/path into `file`, reporting progress to the window.
bool Download(const fs::path& file, std::wstring* error) {
  HINTERNET session = WinHttpOpen(L"RinkSide-Setup/1.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                  WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
  HINTERNET connect = session ? WinHttpConnect(session, RINKSIDE_SERVER, INTERNET_DEFAULT_HTTPS_PORT, 0) : nullptr;
  HINTERNET request = connect ? WinHttpOpenRequest(connect, L"GET", kZipPath, nullptr, WINHTTP_NO_REFERER,
                                                   WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE)
                              : nullptr;
  bool ok = false;
  DWORD status = 0, size = sizeof(status);
  if (!request || !WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
      !WinHttpReceiveResponse(request, nullptr)) {
    Fail(error, L"Couldn't reach " RINKSIDE_SERVER L". Check your internet connection");
  } else if (!WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                  WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX) ||
             status != 200) {
    *error = L"The server has no release to download right now (HTTP " + std::to_wstring(status) + L")";
  } else {
    wchar_t len_text[32] = {};
    DWORD len_size = sizeof(len_text);
    unsigned long long total = 0, got = 0;
    if (WinHttpQueryHeaders(request, WINHTTP_QUERY_CONTENT_LENGTH, WINHTTP_HEADER_NAME_BY_INDEX, len_text, &len_size,
                            WINHTTP_NO_HEADER_INDEX))
      total = _wcstoui64(len_text, nullptr, 10);
    HANDLE out = CreateFileW(file.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (out == INVALID_HANDLE_VALUE) {
      Fail(error, L"Couldn't write " + file.wstring());
    } else {
      static char buffer[1 << 16];
      ok = true;
      for (;;) {
        DWORD read = 0, written = 0;
        if (g_cancel) { ok = false; *error = L"Cancelled"; break; }
        if (!WinHttpReadData(request, buffer, sizeof(buffer), &read)) { ok = false; Fail(error, L"The download stopped"); break; }
        if (read == 0) break;
        if (!WriteFile(out, buffer, read, &written, nullptr) || written != read) { ok = false; Fail(error, L"Couldn't save the download (disk full?)"); break; }
        got += read;
        if (total) PostMessageW(g_wnd, WM_SETUP_PROGRESS, WPARAM(got * 900 / total), 0);
      }
      CloseHandle(out);
      if (ok && total && got != total) { ok = false; *error = L"The download was cut short; try again"; }
    }
  }
  if (request) WinHttpCloseHandle(request);
  if (connect) WinHttpCloseHandle(connect);
  if (session) WinHttpCloseHandle(session);
  return ok;
}

// Runs a command line hidden, waiting for it; true when it exits 0.
bool Run(std::wstring cmd) {
  STARTUPINFOW si{sizeof(si)};
  si.dwFlags = STARTF_USESHOWWINDOW;
  si.wShowWindow = SW_HIDE;
  PROCESS_INFORMATION pi{};
  if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) return false;
  WaitForSingleObject(pi.hProcess, INFINITE);
  DWORD code = 1;
  GetExitCodeProcess(pi.hProcess, &code);
  CloseHandle(pi.hThread);
  CloseHandle(pi.hProcess);
  return code == 0;
}

void Shortcut(const fs::path& link, const fs::path& target) {
  IShellLinkW* sl = nullptr;
  if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&sl)))) return;
  sl->SetPath(target.c_str());
  sl->SetWorkingDirectory(target.parent_path().c_str());
  sl->SetDescription(L"RinkSide - NHL Legacy online");
  IPersistFile* pf = nullptr;
  if (SUCCEEDED(sl->QueryInterface(IID_PPV_ARGS(&pf)))) {
    pf->Save(link.c_str(), TRUE);
    pf->Release();
  }
  sl->Release();
}

void AddShortcuts(const fs::path& launcher) {
  for (KNOWNFOLDERID id : {FOLDERID_Desktop, FOLDERID_Programs}) {
    PWSTR dir = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(id, 0, nullptr, &dir))) Shortcut(fs::path(dir) / L"RinkSide.lnk", launcher);
    CoTaskMemFree(dir);
  }
}

// The zip holds one folder (RinkSide-<version>) with the launcher: its contents go into
// the install folder, over an older copy.
std::wstring Install() {
  std::wstring error;
  CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
  const fs::path dir = InstallDir();
  wchar_t tmp[MAX_PATH] = {};
  GetTempPathW(MAX_PATH, tmp);
  const fs::path work = fs::path(tmp) / L"RinkSide-Setup";
  std::error_code ec;
  fs::remove_all(work, ec);
  fs::create_directories(work / L"unpacked", ec);
  const fs::path zip = work / L"RinkSide.zip";
  if (dir.empty()) {
    error = L"Couldn't find your AppData folder";
  } else if (Download(zip, &error)) {
    PostMessageW(g_wnd, WM_SETUP_PROGRESS, 920, 0);
    wchar_t sys[MAX_PATH] = {};
    GetSystemDirectoryW(sys, MAX_PATH);
    if (!Run(L"\"" + (fs::path(sys) / L"tar.exe").wstring() + L"\" -xf \"" + zip.wstring() + L"\" -C \"" +
             (work / L"unpacked").wstring() + L"\"")) {
      error = L"Couldn't unpack the download (Windows 10 version 1803 or newer is needed)";
    } else {
      fs::path root;
      for (const auto& e : fs::recursive_directory_iterator(work / L"unpacked", ec))
        if (e.path().filename() == kLauncher) { root = e.path().parent_path(); break; }
      if (root.empty()) {
        error = L"The download doesn't hold " + std::wstring(kLauncher);
      } else {
        fs::create_directories(dir, ec);
        fs::copy(root, dir, fs::copy_options::recursive | fs::copy_options::overwrite_existing, ec);
        if (ec) error = L"Couldn't copy RinkSide into " + dir.wstring() + L" (is it running? close it and try again)";
        else AddShortcuts(dir / kLauncher);
      }
    }
  }
  fs::remove_all(work, ec);
  CoUninitialize();
  return error;
}

void Launch(const fs::path& launcher) {
  ShellExecuteW(nullptr, L"open", launcher.c_str(), nullptr, launcher.parent_path().c_str(), SW_SHOWNORMAL);
}

void SetText(const std::wstring& s) { SetWindowTextW(g_text, s.c_str()); }

LRESULT CALLBACK WndProc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
  switch (msg) {
    case WM_COMMAND:
      if (LOWORD(wp) == 1 && !g_busy) {
        g_busy = true;
        g_cancel = false;
        SetWindowTextW(g_button, L"Cancel");
        SetText(L"Downloading RinkSide...");
        SendMessageW(g_bar, PBM_SETPOS, 0, 0);
        std::thread([] {
          std::wstring error = Install();
          PostMessageW(g_wnd, WM_SETUP_DONE, 0, error.empty() ? 0 : LPARAM(new std::wstring(error)));
        }).detach();
      } else if (LOWORD(wp) == 1) {
        g_cancel = true;
      }
      return 0;
    case WM_SETUP_PROGRESS:
      SendMessageW(g_bar, PBM_SETPOS, wp, 0);
      if (wp >= 920) SetText(L"Installing...");
      return 0;
    case WM_SETUP_DONE: {
      g_busy = false;
      if (auto* error = reinterpret_cast<std::wstring*>(lp)) {
        SetText(*error + L".");
        SetWindowTextW(g_button, L"Try again");
        delete error;
        return 0;
      }
      SendMessageW(g_bar, PBM_SETPOS, 1000, 0);
      Launch(InstallDir() / kLauncher);
      DestroyWindow(w);
      return 0;
    }
    case WM_CLOSE:
      g_cancel = true;
      if (!g_busy) DestroyWindow(w);
      return 0;
    case WM_DESTROY:
      PostQuitMessage(0);
      return 0;
  }
  return DefWindowProcW(w, msg, wp, lp);
}

}  // namespace

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int show) {
  // Already installed: the launcher updates itself; just open it.
  const fs::path launcher = InstallDir() / kLauncher;
  std::error_code ec;
  if (!launcher.empty() && fs::exists(launcher, ec)) {
    Launch(launcher);
    return 0;
  }

  INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_PROGRESS_CLASS | ICC_STANDARD_CLASSES};
  InitCommonControlsEx(&icc);
  WNDCLASSW wc{};
  wc.lpfnWndProc = WndProc;
  wc.hInstance = inst;
  wc.hIcon = LoadIconW(inst, L"MAINICON");
  wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  wc.hbrBackground = GetSysColorBrush(COLOR_WINDOW);
  wc.lpszClassName = L"RinkSideSetup";
  RegisterClassW(&wc);

  const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
  RECT r{0, 0, 460, 170};
  AdjustWindowRect(&r, style, FALSE);
  g_wnd = CreateWindowW(wc.lpszClassName, L"RinkSide Setup", style, CW_USEDEFAULT, CW_USEDEFAULT, r.right - r.left,
                        r.bottom - r.top, nullptr, nullptr, inst, nullptr);
  NONCLIENTMETRICSW ncm{sizeof(ncm)};
  SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0);
  HFONT font = CreateFontIndirectW(&ncm.lfMessageFont);

  const std::wstring intro = L"RinkSide (NHL Legacy online) will be installed in\n" + InstallDir().wstring() +
                             L"\nYou'll need your own NHL Legacy ISO; the launcher asks for it next.";
  g_text = CreateWindowW(L"STATIC", intro.c_str(), WS_CHILD | WS_VISIBLE, 16, 14, 428, 64, g_wnd, nullptr, inst, nullptr);
  g_bar = CreateWindowW(PROGRESS_CLASSW, nullptr, WS_CHILD | WS_VISIBLE, 16, 88, 428, 18, g_wnd, nullptr, inst, nullptr);
  SendMessageW(g_bar, PBM_SETRANGE32, 0, 1000);
  g_button = CreateWindowW(L"BUTTON", L"Install", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON, 334, 122, 110,
                           32, g_wnd, HMENU(1), inst, nullptr);
  for (HWND h : {g_text, g_button}) SendMessageW(h, WM_SETFONT, WPARAM(font), TRUE);

  ShowWindow(g_wnd, show);
  MSG m;
  while (GetMessageW(&m, nullptr, 0, 0)) {
    if (IsDialogMessageW(g_wnd, &m)) continue;
    TranslateMessage(&m);
    DispatchMessageW(&m);
  }
  DeleteObject(font);
  return 0;
}
