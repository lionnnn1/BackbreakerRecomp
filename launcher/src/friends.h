// Friends over a VPN address (Tailscale first). Each launcher sends a small UDP heartbeat to every
// friend's address; a reply means that friend's launcher is running, which is their "online" state.
// No server is involved: the traffic only goes between the VPN addresses.
#pragma once

#include <chrono>
#include <cstdint>
#include <optional>
#include <utility>
#include <string>
#include <vector>

namespace friends {

inline constexpr std::uint16_t kDefaultPort = 18480;  // the launcher's presence port (not the game's 11000)

struct VpnAddress {
  std::string address;  // dotted IPv4, e.g. 100.101.102.103
  std::string adapter;  // the network interface it belongs to, e.g. tailscale0
  bool by_name = false;  // true when the adapter name says Tailscale; false when only the address range matched
};

// This machine's Tailscale address, or nothing. Linux: an interface named tailscale*, else an address in
// 100.64.0.0/10 (which some ISPs also use, so that match is only a guess). Windows: an adapter whose name
// or description says Tailscale, else the same address-range guess.
std::optional<VpnAddress> FindTailscale();

// True for a plain dotted IPv4 address like 100.1.2.3 (no name lookup, no port).
bool IsIPv4(const std::string& text);

struct Friend {
  std::string name;
  std::string address;  // the friend's VPN address
  std::uint16_t port = kDefaultPort;
};

// Presence over UDP. Call Tick() every frame or every few frames; it sends pings and reads replies
// without blocking.
class Presence {
 public:
  Presence() = default;
  ~Presence();
  Presence(const Presence&) = delete;
  Presence& operator=(const Presence&) = delete;

  bool Start(std::uint16_t port, std::string& error);
  void Stop();
  bool Running() const { return socket_ >= 0; }

  void SetFriends(std::vector<Friend> friends) { friends_ = std::move(friends); }
  const std::vector<Friend>& Friends() const { return friends_; }

  void Tick();
  // True when a reply or ping from this address arrived in the last 15 seconds.
  bool Online(const std::string& address) const;

  // Text sent with every ping and reply (our best scores). Friends' texts are kept by address; a text
  // from an address that is not in the friend list is ignored.
  void SetLocalPayload(std::string text) { local_payload_ = std::move(text); }
  // The last text a friend sent (empty when none yet). It is kept after the friend goes offline.
  std::string RemotePayload(const std::string& address) const;

  static constexpr std::chrono::seconds kPingEvery{5};
  static constexpr std::chrono::seconds kOnlineFor{15};

 private:
  std::intptr_t socket_ = -1;  // a file descriptor on Linux, a SOCKET on Windows (-1 = none)
  std::vector<Friend> friends_;
  std::chrono::steady_clock::time_point next_ping_{};
  // address -> last time we heard from it
  std::vector<std::pair<std::string, std::chrono::steady_clock::time_point>> seen_;
  std::string local_payload_;
  // address -> last text that friend sent
  std::vector<std::pair<std::string, std::string>> remote_payloads_;
};

}  // namespace friends
