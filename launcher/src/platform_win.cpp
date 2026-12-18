// Windows side of the launcher's platform code. The package layout is:
//   BackbreakerLauncher.exe, SDL3.dll   (this launcher)
//   bin\backbreaker.exe + DLLs          (the game, its config backbreaker.toml and user\ next to it)
//   game\                               (the user's installed game files)
//   logs\                               (game and install logs)
#include "platform.h"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <shellapi.h>
#include <tlhelp32.h>

#include <cstdlib>
#include <cwctype>
#include <string>
#include <vector>

#include "platform_internal.h"

namespace fs = std::filesystem;

namespace {

std::wstring Widen(const std::string& s) {
  if (s.empty()) return {};
  const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
  std::wstring w(n, L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
  return w;
}

// Same rules as the Microsoft C runtime uses to split a command line.
std::wstring Quote(const std::wstring& arg) {
  if (!arg.empty() && arg.find_first_of(L" \t\n\v\"") == std::wstring::npos) return arg;
  std::wstring out = L"\"";
  for (size_t i = 0;; ++i) {
    size_t backslashes = 0;
    while (i < arg.size() && arg[i] == L'\\') ++i, ++backslashes;
    if (i == arg.size()) {
      out.append(backslashes * 2, L'\\');
      break;
    }
    out.append(arg[i] == L'"' ? backslashes * 2 + 1 : backslashes, L'\\');
    out.push_back(arg[i]);
  }
  out.push_back(L'"');
  return out;
}

bool IsGameName(const wchar_t* exe) { return _wcsicmp(exe, L"backbreaker.exe") == 0; }

std::vector<DWORD> GamePids() {
  std::vector<DWORD> pids;
  HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
  if (snap == INVALID_HANDLE_VALUE) return pids;
  PROCESSENTRY32W entry{};
  entry.dwSize = sizeof(entry);
  for (BOOL ok = Process32FirstW(snap, &entry); ok; ok = Process32NextW(snap, &entry)) {
    if (IsGameName(entry.szExeFile)) pids.push_back(entry.th32ProcessID);
  }
  CloseHandle(snap);
  return pids;
}

BOOL CALLBACK CloseWindowsOf(HWND hwnd, LPARAM pid) {
  DWORD owner = 0;
  GetWindowThreadProcessId(hwnd, &owner);
  if (owner == static_cast<DWORD>(pid) && IsWindowVisible(hwnd)) PostMessageW(hwnd, WM_CLOSE, 0, 0);
  return TRUE;
}

}  // namespace

fs::path ExePath() {
  std::wstring buf(32768, L'\0');
  const DWORD n = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
  if (n == 0) return {};
  buf.resize(n);
  return fs::path(buf);
}

void* OpenVulkanLibrary() { return reinterpret_cast<void*>(LoadLibraryW(L"vulkan-1.dll")); }
void* VulkanSymbol(void* lib, const char* name) {
  return reinterpret_cast<void*>(GetProcAddress(reinterpret_cast<HMODULE>(lib), name));
}
void CloseVulkanLibrary(void* lib) { FreeLibrary(reinterpret_cast<HMODULE>(lib)); }

bool IsGameRunning() { return !GamePids().empty(); }

namespace {

// Starts the game; the caller closes the process handle. False with `error` set when it did not start.
bool StartGame(const ProjectPaths& paths, const std::vector<std::string>& extra_args, PROCESS_INFORMATION& pi,
               std::string& error) {
  std::error_code ec;
  if (!fs::exists(paths.game_binary, ec)) {
    error = "Missing " + paths.game_binary.string();
    return false;
  }
  fs::create_directories(paths.logs_dir, ec);
  std::vector<std::wstring> args = {paths.game_binary.wstring(), L"--title.game_root=" + paths.game_dir.wstring(),
                                    L"--app.log_root=" + paths.logs_dir.wstring()};
  if (paths.data_dir != paths.root) args.push_back(L"--app.root=" + paths.data_dir.wstring());
  for (const std::string& a : extra_args) args.push_back(Widen(a));
  std::wstring cmd;
  for (const std::wstring& a : args) cmd += (cmd.empty() ? L"" : L" ") + Quote(a);
  const std::wstring dir = paths.game_binary.parent_path().wstring();
  STARTUPINFOW si{};
  si.cb = sizeof(si);
  if (!CreateProcessW(paths.game_binary.wstring().c_str(), cmd.data(), nullptr, nullptr, FALSE,
                      CREATE_NEW_PROCESS_GROUP, nullptr, dir.c_str(), &si, &pi)) {
    error = "Could not start the game (error " + std::to_string(GetLastError()) + ")";
    return false;
  }
  CloseHandle(pi.hThread);
  return true;
}

}  // namespace

long LaunchGame(const ProjectPaths& paths, const std::vector<std::string>& extra_args, std::string& error) {
  PROCESS_INFORMATION pi{};
  if (!StartGame(paths, extra_args, pi, error)) return -1;
  CloseHandle(pi.hProcess);
  return static_cast<long>(pi.dwProcessId);
}

int RunGame(const ProjectPaths& paths, const std::vector<std::string>& extra_args, std::string& error) {
  // The game writes this file and quits when the player restarts it (RestartGame in its main.cpp).
  const fs::path restart = paths.data_dir / ".restart";
  SetEnvironmentVariableW(L"BB_RESTART_FILE", restart.wstring().c_str());
  std::error_code ec;
  fs::remove(restart, ec);
  for (;;) {
    PROCESS_INFORMATION pi{};
    if (!StartGame(paths, extra_args, pi, error)) return 1;
    DWORD code = 0;
    WaitForSingleObject(pi.hProcess, INFINITE);
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    if (!fs::remove(restart, ec)) return static_cast<int>(code);
  }
}

int CloseGame(bool force) {
  int count = 0;
  for (DWORD pid : GamePids()) {
    if (force) {
      if (HANDLE h = OpenProcess(PROCESS_TERMINATE, FALSE, pid)) {
        if (TerminateProcess(h, 1)) ++count;
        CloseHandle(h);
      }
    } else {
      EnumWindows(CloseWindowsOf, static_cast<LPARAM>(pid));
      ++count;
    }
  }
  return count;
}

void ReapChildren() {}  // Windows has no zombies; process handles are closed at once.

void OpenFolder(const fs::path& folder) {
  std::error_code ec;
  fs::create_directories(folder, ec);
  ShellExecuteW(nullptr, L"open", folder.wstring().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}
