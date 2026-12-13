// Small platform layer for the Backbreaker app code (Linux and Windows builds).
#pragma once

#include <cstddef>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <process.h>
#include <shellapi.h>
#else
#include <spawn.h>
#include <sys/uio.h>
#include <sys/wait.h>
#include <unistd.h>
#include <fstream>
#include <iterator>
extern char** environ;
#endif

namespace portable {

// Copies n bytes from this process's own memory, returning false instead of crashing when the
// source is not readable (used to scan guest memory).
inline bool SafeRead(void* dst, const void* src, size_t n) {
#ifdef _WIN32
  SIZE_T done = 0;
  return ReadProcessMemory(GetCurrentProcess(), src, dst, n, &done) && done == n;
#else
  iovec local{dst, n}, remote{const_cast<void*>(src), n};
  return process_vm_readv(getpid(), &local, 1, &remote, 1, 0) == static_cast<ssize_t>(n);
#endif
}

// Full path of the running executable.
inline std::filesystem::path ExePath() {
#ifdef _WIN32
  wchar_t buf[32768];
  const DWORD len = GetModuleFileNameW(nullptr, buf, static_cast<DWORD>(std::size(buf)));
  return len ? std::filesystem::path(std::wstring(buf, len)) : std::filesystem::path();
#else
  std::error_code ec;
  return std::filesystem::read_symlink("/proc/self/exe", ec);
#endif
}

// The process's command line, program name first.
inline std::vector<std::string> CommandLine() {
  std::vector<std::string> args;
#ifdef _WIN32
  int argc = 0;
  if (wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc)) {
    for (int i = 0; i < argc; ++i) args.push_back(std::filesystem::path(argv[i]).string());
    LocalFree(argv);
  }
#else
  std::ifstream cmdline("/proc/self/cmdline", std::ios::binary);
  const std::string raw((std::istreambuf_iterator<char>(cmdline)), std::istreambuf_iterator<char>());
  size_t start = 0;
  for (size_t i = 0; i < raw.size(); ++i) {
    if (raw[i] == '\0') {
      args.push_back(raw.substr(start, i - start));
      start = i + 1;
    }
  }
#endif
  return args;
}

inline void SetEnv(const char* name, const char* value, bool overwrite) {
#ifdef _WIN32
  if (!overwrite && std::getenv(name)) return;
  _putenv_s(name, value);
#else
  setenv(name, value, overwrite ? 1 : 0);
#endif
}

inline void UnsetEnv(const char* name) {
#ifdef _WIN32
  _putenv_s(name, "");
#else
  unsetenv(name);
#endif
}

// Runs a program (searched in PATH) and waits for it. Returns its exit code, or -1 if it could not run.
inline int RunAndWait(const std::vector<std::string>& args) {
  if (args.empty()) return -1;
#ifdef _WIN32
  std::vector<const char*> argv;
  std::vector<std::string> quoted;
  for (const std::string& a : args) quoted.push_back("\"" + a + "\"");
  for (const std::string& a : quoted) argv.push_back(a.c_str());
  argv.push_back(nullptr);
  const intptr_t rc = _spawnvp(_P_WAIT, args[0].c_str(), argv.data());
  return rc < 0 ? -1 : static_cast<int>(rc);
#else
  std::vector<std::string> copy = args;
  std::vector<char*> argv;
  for (std::string& a : copy) argv.push_back(a.data());
  argv.push_back(nullptr);
  pid_t pid = -1;
  int status = 0;
  if (posix_spawnp(&pid, argv[0], nullptr, nullptr, argv.data(), environ) != 0) return -1;
  if (waitpid(pid, &status, 0) != pid || !WIFEXITED(status)) return -1;
  return WEXITSTATUS(status);
#endif
}

}  // namespace portable
