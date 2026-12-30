#include "friends.h"

#include <cstring>
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <wchar.h>
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#include <cerrno>
#endif

#ifdef _WIN32
using AddrLen = int;
#else
using AddrLen = socklen_t;
#endif

namespace friends {

bool IsIPv4(const std::string& text) {
  in_addr addr{};
  return inet_pton(AF_INET, text.c_str(), &addr) == 1;
}

namespace {

constexpr char kPing[] = "BBHB1 P";   // "are you there?" (the other side answers with R)
constexpr char kReply[] = "BBHB1 R";  // "yes, my launcher is running"
// A ping or reply is the prefix above plus the sender's score text (about 800 bytes at most).
constexpr std::size_t kMaxDatagram = 2048;

// 100.64.0.0/10: the range Tailscale uses by default.
bool InTailscaleRange(std::uint32_t host_order_ip) {
  return (host_order_ip & 0xFFC00000u) == 0x64400000u;
}

#ifdef _WIN32
bool WinsockReady() {
  static const bool ok = [] {
    WSADATA data{};
    return WSAStartup(MAKEWORD(2, 2), &data) == 0;
  }();
  return ok;
}

std::string Utf8(const wchar_t* text) {
  if (!text || !*text) return {};
  const int size = WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
  if (size <= 1) return {};
  std::string out(size - 1, '\0');
  WideCharToMultiByte(CP_UTF8, 0, text, -1, out.data(), size, nullptr, nullptr);
  return out;
}

std::string SocketError() { return "error " + std::to_string(WSAGetLastError()); }
#else
std::string SocketError() { return std::strerror(errno); }
#endif

}  // namespace

std::optional<VpnAddress> FindTailscale() {
  std::optional<VpnAddress> by_name, by_range;
#ifdef _WIN32
  ULONG size = 15000;
  std::vector<unsigned char> buffer;
  ULONG result = ERROR_BUFFER_OVERFLOW;
  for (int attempt = 0; attempt < 3 && result == ERROR_BUFFER_OVERFLOW; ++attempt) {
    buffer.resize(size);
    result = GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER,
                                  nullptr, reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data()), &size);
  }
  if (result != NO_ERROR) return std::nullopt;
  for (auto* adapter = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data()); adapter; adapter = adapter->Next) {
    if (adapter->OperStatus != IfOperStatusUp) continue;
    const std::string name = Utf8(adapter->FriendlyName);
    const std::string description = Utf8(adapter->Description);
    const bool tailscale = name.find("Tailscale") != std::string::npos ||
                           description.find("Tailscale") != std::string::npos;
    for (auto* unicast = adapter->FirstUnicastAddress; unicast; unicast = unicast->Next) {
      if (!unicast->Address.lpSockaddr || unicast->Address.lpSockaddr->sa_family != AF_INET) continue;
      const auto* sin = reinterpret_cast<const sockaddr_in*>(unicast->Address.lpSockaddr);
      char text[INET_ADDRSTRLEN] = {};
      inet_ntop(AF_INET, &sin->sin_addr, text, sizeof text);
      if (tailscale) {
        if (!by_name) by_name = VpnAddress{text, name, true};
      } else if (InTailscaleRange(ntohl(sin->sin_addr.S_un.S_addr))) {
        if (!by_range) by_range = VpnAddress{text, name, false};
      }
    }
  }
  return by_name ? by_name : by_range;
#else
  ifaddrs* list = nullptr;
  if (getifaddrs(&list) != 0) return std::nullopt;
  for (ifaddrs* it = list; it; it = it->ifa_next) {
    if (!it->ifa_addr || it->ifa_addr->sa_family != AF_INET || !(it->ifa_flags & IFF_UP)) continue;
    char text[INET_ADDRSTRLEN] = {};
    const auto* sin = reinterpret_cast<const sockaddr_in*>(it->ifa_addr);
    inet_ntop(AF_INET, &sin->sin_addr, text, sizeof text);
    const std::string name = it->ifa_name ? it->ifa_name : "";
    if (name.rfind("tailscale", 0) == 0) {
      if (!by_name) by_name = VpnAddress{text, name, true};
    } else if (InTailscaleRange(ntohl(sin->sin_addr.s_addr))) {
      if (!by_range) by_range = VpnAddress{text, name, false};
    }
  }
  freeifaddrs(list);
  return by_name ? by_name : by_range;
#endif
}

Presence::~Presence() { Stop(); }

bool Presence::Start(std::uint16_t port, std::string& error) {
  Stop();
#ifdef _WIN32
  if (!WinsockReady()) {
    error = "Windows networking (Winsock) did not start";
    return false;
  }
  const SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  if (s == INVALID_SOCKET) {
    error = "socket: " + SocketError();
    return false;
  }
  socket_ = static_cast<std::intptr_t>(s);
  // No SO_REUSEADDR here: on Windows it lets a second program take the port.
#else
  socket_ = socket(AF_INET, SOCK_DGRAM, 0);
  if (socket_ < 0) {
    error = "socket: " + SocketError();
    return false;
  }
  int yes = 1;
  setsockopt(static_cast<int>(socket_), SOL_SOCKET, SO_REUSEADDR, &yes, sizeof yes);
#endif
  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_addr.s_addr = htonl(INADDR_ANY);
  addr.sin_port = htons(port);
#ifdef _WIN32
  const bool bound = bind(static_cast<SOCKET>(socket_), reinterpret_cast<sockaddr*>(&addr), sizeof addr) == 0;
#else
  const bool bound = bind(static_cast<int>(socket_), reinterpret_cast<sockaddr*>(&addr), sizeof addr) == 0;
#endif
  if (!bound) {
    error = "port " + std::to_string(port) + " is busy: " + SocketError();
    Stop();
    return false;
  }
#ifdef _WIN32
  u_long nonblocking = 1;
  ioctlsocket(static_cast<SOCKET>(socket_), FIONBIO, &nonblocking);
#else
  fcntl(static_cast<int>(socket_), F_SETFL, fcntl(static_cast<int>(socket_), F_GETFL, 0) | O_NONBLOCK);
#endif
  next_ping_ = std::chrono::steady_clock::time_point{};  // ping right away
  return true;
}

void Presence::Stop() {
  if (socket_ < 0) return;
#ifdef _WIN32
  closesocket(static_cast<SOCKET>(socket_));
#else
  close(static_cast<int>(socket_));
#endif
  socket_ = -1;
}

void Presence::Tick() {
  if (socket_ < 0) return;
  const auto now = std::chrono::steady_clock::now();
#ifdef _WIN32
  const SOCKET s = static_cast<SOCKET>(socket_);
#else
  const int s = static_cast<int>(socket_);
#endif

  // Read everything waiting: answer pings, note who answered.
  for (;;) {
    char buf[kMaxDatagram];
    sockaddr_in from{};
    AddrLen len = sizeof from;
    const int n = recvfrom(s, buf, sizeof buf - 1, 0, reinterpret_cast<sockaddr*>(&from), &len);
    // Negative = nothing waiting (or an ICMP error from an old send): try again next tick.
    if (n <= 0) break;
    buf[n] = '\0';
    char text[INET_ADDRSTRLEN] = {};
    inet_ntop(AF_INET, &from.sin_addr, text, sizeof text);
    const std::string sender = text;
    if (n < 7 || std::strncmp(buf, "BBHB1 ", 6) != 0) continue;  // not ours
    if (buf[6] == 'P') {
      const std::string reply = std::string(kReply) + local_payload_;
      sendto(s, reply.data(), static_cast<int>(reply.size()), 0, reinterpret_cast<sockaddr*>(&from), len);
    }
    if (buf[6] == 'P' || buf[6] == 'R') {
      const std::string payload(buf + 7, static_cast<std::size_t>(n - 7));
      for (const Friend& f : friends_) {
        if (f.address != sender) continue;
        bool stored = false;
        for (auto& [address, text_seen] : remote_payloads_) {
          if (address == sender) { text_seen = payload; stored = true; break; }
        }
        if (!stored) remote_payloads_.emplace_back(sender, payload);
        break;
      }
    }
    bool found = false;
    for (auto& [address, when] : seen_) {
      if (address == sender) { when = now; found = true; break; }
    }
    if (!found) seen_.emplace_back(sender, now);
  }

  // Every few seconds, ping each friend.
  if (now >= next_ping_) {
    next_ping_ = now + kPingEvery;
    const std::string ping = std::string(kPing) + local_payload_;
    for (const Friend& f : friends_) {
      sockaddr_in to{};
      to.sin_family = AF_INET;
      to.sin_port = htons(f.port);
      if (inet_pton(AF_INET, f.address.c_str(), &to.sin_addr) != 1) continue;
      sendto(s, ping.data(), static_cast<int>(ping.size()), 0, reinterpret_cast<sockaddr*>(&to), sizeof to);
    }
  }
}

std::string Presence::RemotePayload(const std::string& address) const {
  for (const auto& [seen, text] : remote_payloads_) {
    if (seen == address) return text;
  }
  return {};
}

bool Presence::Online(const std::string& address) const {
  const auto now = std::chrono::steady_clock::now();
  for (const auto& [seen, when] : seen_) {
    if (seen == address) return now - when <= kOnlineFor;
  }
  return false;
}

}  // namespace friends
