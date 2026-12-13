#include "child_process.h"

#include <chrono>
#include <cstdlib>
#include <cstring>
#include <sstream>
#include <thread>

namespace fs = std::filesystem;

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

namespace {

std::wstring Widen(const std::string& s) {
  if (s.empty()) return {};
  const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
  std::wstring w(n, L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
  return w;
}

// Quotes one argument the way the Microsoft C runtime splits command lines.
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
    if (arg[i] == L'"') {
      out.append(backslashes * 2 + 1, L'\\');
    } else {
      out.append(backslashes, L'\\');
    }
    out.push_back(arg[i]);
  }
  out.push_back(L'"');
  return out;
}

}  // namespace

fs::path FindOnPath(const std::string& name) {
  wchar_t buf[MAX_PATH];
  const std::wstring wname = Widen(name);
  if (SearchPathW(nullptr, wname.c_str(), L".exe", MAX_PATH, buf, nullptr) > 0) return fs::path(buf);
  return {};
}

bool StartProcess(const std::vector<std::string>& args, const fs::path& log_file, const std::string& path_prepend,
                  ChildProcess& child, std::string& error) {
  SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
  HANDLE out = INVALID_HANDLE_VALUE;
  if (!log_file.empty()) {
    out = CreateFileW(log_file.wstring().c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa,
                      OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
  } else {
    out = CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);
  }
  HANDLE in = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);
  std::wstring cmd;
  for (const std::string& a : args) cmd += (cmd.empty() ? L"" : L" ") + Quote(Widen(a));
  fs::path exe = args.empty() ? fs::path() : fs::path(args[0]);
  if (!exe.has_parent_path()) {
    const fs::path found = FindOnPath(args[0]);
    if (!found.empty()) exe = found;
  }
  // PATH for the child: set on our own environment around CreateProcess (inherited).
  std::wstring old_path;
  if (!path_prepend.empty()) {
    wchar_t tmp[32767];
    const DWORD n = GetEnvironmentVariableW(L"PATH", tmp, 32767);
    old_path.assign(tmp, n);
    SetEnvironmentVariableW(L"PATH", (Widen(path_prepend) + L";" + old_path).c_str());
  }
  STARTUPINFOW si{};
  si.cb = sizeof(si);
  si.dwFlags = STARTF_USESTDHANDLES;
  si.hStdInput = in;
  si.hStdOutput = out;
  si.hStdError = out;
  PROCESS_INFORMATION pi{};
  const BOOL ok = CreateProcessW(exe.wstring().c_str(), cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW,
                                 nullptr, nullptr, &si, &pi);
  const DWORD err = GetLastError();
  if (!path_prepend.empty()) SetEnvironmentVariableW(L"PATH", old_path.c_str());
  if (out != INVALID_HANDLE_VALUE) CloseHandle(out);
  if (in != INVALID_HANDLE_VALUE) CloseHandle(in);
  if (!ok) {
    error = "Could not start " + (args.empty() ? std::string() : args[0]) + " (error " + std::to_string(err) + ")";
    return false;
  }
  CloseHandle(pi.hThread);
  child.handle = reinterpret_cast<intptr_t>(pi.hProcess);
  return true;
}

int PollProcess(ChildProcess& child, int& exit_code) {
  HANDLE h = reinterpret_cast<HANDLE>(child.handle);
  if (!h || child.handle == -1) return -1;
  const DWORD r = WaitForSingleObject(h, 0);
  if (r == WAIT_TIMEOUT) return 0;
  DWORD code = 1;
  GetExitCodeProcess(h, &code);
  CloseHandle(h);
  child.handle = -1;
  exit_code = static_cast<int>(code);
  return r == WAIT_OBJECT_0 ? 1 : -1;
}

#else  // POSIX

#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

extern char** environ;

fs::path FindOnPath(const std::string& name) {
  const char* path = std::getenv("PATH");
  if (!path) return {};
  std::stringstream ss(path);
  std::string dir;
  std::error_code ec;
  while (std::getline(ss, dir, ':')) {
    if (dir.empty()) continue;
    const fs::path candidate = fs::path(dir) / name;
    if (fs::exists(candidate, ec) && access(candidate.c_str(), X_OK) == 0) return candidate;
  }
  return {};
}

bool StartProcess(const std::vector<std::string>& args, const fs::path& log_file, const std::string& path_prepend,
                  ChildProcess& child, std::string& error) {
  posix_spawn_file_actions_t actions;
  posix_spawn_file_actions_init(&actions);
  posix_spawn_file_actions_addopen(&actions, 0, "/dev/null", O_RDONLY, 0);
  if (log_file.empty()) {
    posix_spawn_file_actions_addopen(&actions, 1, "/dev/null", O_WRONLY, 0);
  } else {
    posix_spawn_file_actions_addopen(&actions, 1, log_file.c_str(), O_WRONLY | O_CREAT | O_APPEND, 0644);
  }
  posix_spawn_file_actions_adddup2(&actions, 1, 2);
  std::vector<std::string> env_strings;
  for (char** e = environ; *e; ++e) {
    if (path_prepend.empty() || std::strncmp(*e, "PATH=", 5) != 0) env_strings.emplace_back(*e);
  }
  if (!path_prepend.empty()) {
    const char* path = std::getenv("PATH");
    env_strings.push_back("PATH=" + path_prepend + (path ? std::string(":") + path : ""));
  }
  std::vector<char*> envp;
  for (std::string& e : env_strings) envp.push_back(e.data());
  envp.push_back(nullptr);
  std::vector<std::string> copies = args;
  std::vector<char*> argv;
  for (std::string& a : copies) argv.push_back(a.data());
  argv.push_back(nullptr);
  pid_t pid = -1;
  const int rc = posix_spawnp(&pid, argv[0], &actions, nullptr, argv.data(), envp.data());
  posix_spawn_file_actions_destroy(&actions);
  if (rc != 0) {
    error = "Could not start " + args[0] + ": " + std::strerror(rc);
    return false;
  }
  child.handle = pid;
  return true;
}

int PollProcess(ChildProcess& child, int& exit_code) {
  if (child.handle <= 0) return -1;
  int status = 0;
  const pid_t r = waitpid(static_cast<pid_t>(child.handle), &status, WNOHANG);
  if (r == 0) return 0;
  child.handle = -1;
  if (r < 0) return -1;
  exit_code = WIFEXITED(status) ? WEXITSTATUS(status) : 128;
  return 1;
}

#endif

int WaitProcess(ChildProcess& child) {
  int code = -1;
  for (;;) {
    const int r = PollProcess(child, code);
    if (r != 0) return r == 1 ? code : -1;
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
  }
}
