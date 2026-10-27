// Minimal Win32 child process with piped stdin/stdout (stderr discarded): the
// launcher runs the installer (nhl-legacy-builder.exe) through it.

#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <algorithm>
#include <string>

namespace launcher {

class Subprocess {
 public:
  Subprocess() = default;
  Subprocess(const Subprocess&) = delete;
  Subprocess& operator=(const Subprocess&) = delete;
  ~Subprocess() { Stop(); }

  // command_line is passed to CreateProcessW verbatim (quote paths yourself).
  // merge_stderr: the child's stderr goes to the stdout pipe too (text output only;
  // binary protocols on stdout keep it off).
  bool Start(const std::wstring& command_line, bool merge_stderr = false) {
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE in_read = nullptr, out_write = nullptr;
    if (!CreatePipe(&in_read, &stdin_write_, &sa, 1 << 20)) return false;
    if (!CreatePipe(&stdout_read_, &out_write, &sa, 1 << 20)) return false;
    // Our ends must not be inherited, or the child keeps its own pipes open.
    SetHandleInformation(stdin_write_, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(stdout_read_, HANDLE_FLAG_INHERIT, 0);
    HANDLE nul = CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0,
                             nullptr);

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = in_read;
    si.hStdOutput = out_write;
    si.hStdError = merge_stderr ? out_write : nul;
    std::wstring cmd = command_line;  // CreateProcessW may modify the buffer
    BOOL ok = CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW,
                             nullptr, nullptr, &si, &pi_);
    CloseHandle(in_read);
    CloseHandle(out_write);
    if (nul != INVALID_HANDLE_VALUE) CloseHandle(nul);
    return ok != FALSE;
  }

  // Blocking; false once the child has exited / the pipe broke.
  bool Write(const void* data, size_t size) {
    const uint8_t* p = static_cast<const uint8_t*>(data);
    while (size) {
      DWORD n = 0;
      if (!WriteFile(stdin_write_, p, static_cast<DWORD>(std::min<size_t>(size, 1 << 20)), &n,
                     nullptr)) {
        return false;
      }
      p += n;
      size -= n;
    }
    return true;
  }

  // Blocking; returns bytes read, 0 at end of stream.
  size_t Read(void* data, size_t size) {
    DWORD n = 0;
    if (!ReadFile(stdout_read_, data, static_cast<DWORD>(size), &n, nullptr)) return 0;
    return n;
  }

  // Reads exactly size bytes; false at end of stream.
  bool ReadExact(void* data, size_t size) {
    uint8_t* p = static_cast<uint8_t*>(data);
    while (size) {
      size_t n = Read(p, size);
      if (!n) return false;
      p += n;
      size -= n;
    }
    return true;
  }

  // Waits for the child to exit (after reading its output to the end); its exit
  // code, or -1 if it was never started.
  int Wait() {
    if (!pi_.hProcess) return -1;
    WaitForSingleObject(pi_.hProcess, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(pi_.hProcess, &code);
    return static_cast<int>(code);
  }

  void CloseStdin() {
    if (stdin_write_) CloseHandle(stdin_write_);
    stdin_write_ = nullptr;
  }

  void Stop() {
    CloseStdin();
    if (pi_.hProcess) {
      if (WaitForSingleObject(pi_.hProcess, 2000) != WAIT_OBJECT_0) {
        TerminateProcess(pi_.hProcess, 1);
      }
      CloseHandle(pi_.hProcess);
      CloseHandle(pi_.hThread);
      pi_ = {};
    }
    if (stdout_read_) CloseHandle(stdout_read_);
    stdout_read_ = nullptr;
  }

 private:
  HANDLE stdin_write_ = nullptr;
  HANDLE stdout_read_ = nullptr;
  PROCESS_INFORMATION pi_{};
};

}  // namespace launcher
