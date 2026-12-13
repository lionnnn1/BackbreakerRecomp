// Preload shim for glibc programs started directly on Android (no proot): Android has no /tmp, so
// X11's local socket /tmp/.X11-unix/X0 lives under Termux's tmp folder. connect() and bind() on a
// Unix socket path under /tmp/ are redirected to $BB_TMP_DIR (default: Termux's $PREFIX/tmp).
#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>

static const char* tmp_dir(void) {
  const char* d = getenv("BB_TMP_DIR");
  return d && *d ? d : "/data/data/com.termux/files/usr/tmp";
}

static socklen_t rewrite(const struct sockaddr* addr, socklen_t len, struct sockaddr_un* out) {
  if (!addr || addr->sa_family != AF_UNIX) return 0;
  const struct sockaddr_un* un = (const struct sockaddr_un*)addr;
  if (strncmp(un->sun_path, "/tmp/", 5) != 0) return 0;
  memset(out, 0, sizeof(*out));
  out->sun_family = AF_UNIX;
  int n = snprintf(out->sun_path, sizeof(out->sun_path), "%s/%s", tmp_dir(), un->sun_path + 5);
  if (n <= 0 || (size_t)n >= sizeof(out->sun_path)) return 0;
  (void)len;
  return (socklen_t)(offsetof(struct sockaddr_un, sun_path) + n + 1);
}

int connect(int fd, const struct sockaddr* addr, socklen_t len) {
  static int (*real)(int, const struct sockaddr*, socklen_t);
  if (!real) real = dlsym(RTLD_NEXT, "connect");
  struct sockaddr_un un;
  socklen_t n = rewrite(addr, len, &un);
  return n ? real(fd, (struct sockaddr*)&un, n) : real(fd, addr, len);
}
