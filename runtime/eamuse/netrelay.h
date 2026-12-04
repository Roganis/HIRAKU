// SPDX-License-Identifier: GPL-3.0-or-later
// NET TAISEN online (pop'n 12-14; docs/EAMUSE3.md): cabinets on different PCs meet through
// hiraku-eamuse, which keeps the lobby and passes the datagrams the games send each other.
//
// Each cabinet (the Python core with -url, the server being hiraku-eamuse) holds a TCP
// connection to the server's relay, at Lobby::PORT on the server's host: the port the services
// list's globby URL names, so the game's lobby and the relay are one address. The relay gives
// each cabinet an address of its own, 10.57.x.y, as the world would see a shop's router; the
// cabinet's portfw get answers it (the core puts it in), so the games tell each other to send
// there. A datagram from a game goes to the relay with the address and port the game sent it
// to: to the lobby's port at an address that isn't a cabinet's, the relay's lobby answers it;
// to a cabinet's address, it goes to that cabinet, its sender the sending cabinet's address.
// Broadcasts (a shop's LAN) go nowhere, unless the relay is a shop's LAN for its key's cabinets (shop_lan).
//
// Nothing here is in lockstep: datagrams arrive when the network brings them, and each cabinet
// takes them at its next frame, as real cabinets took theirs. (The LAN cable, python/lancable.h, is
// the reproducible way, for cabinets on one PC or a LAN.)
//
// Over the connection: a hello each way, then datagrams, each a header (sender, receiver, their
// ports, the size) and its bytes. With a key (shell/keyed.h) all of that goes behind it, and a relay
// that has one takes nothing else: who hasn't the key puts no datagram into a cabinet's netcode.
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "eamuse/packet.h"
#include "shell/keyed.h"

namespace hk::ea {

// The cabinet's side
class RelayClient {
public:
    ~RelayClient();
    // Connect to the relay at host:port within `seconds`, behind `key` if it is one; false: *error says why
    bool open(const std::string &host, uint16_t port, int seconds, std::string *error, const net::Key &key = {});
    bool is_open() const { return fd_ >= 0; }
    // the address the relay gave this cabinet (192.168.50.2 = 0xc0a83202 style)
    uint32_t address() const { return address_; }
    // A frame's end: ours out, whatever came since in (never blocks on the network for long)
    void exchange(std::vector<Packet> &out, std::vector<Packet> &in);

private:
    void reader();
    bool put(const void *p, size_t n);   // through the key, if there is one
    bool take(void *p, size_t n);
    int fd_ = -1;
    std::unique_ptr<net::Keyed> keyed_;
    uint32_t address_ = 0;
    std::thread thread_;
    std::mutex mutex_;
    std::vector<Packet> came_;
    bool lost_ = false;
};

// The server's side (hiraku-eamuse): accepts cabinets and passes datagrams, on a thread of its own
class RelayServer {
public:
    // listen at bind_addr:port (0: any free one); false: a message was printed
    bool start(const std::string &bind_addr, uint16_t port);
    uint16_t port() const { return port_; }   // where it listens
    std::function<void(const std::string &)> log;
    // Whether a connection from this address (host byte order) is taken (eamuse/access.h); unset: any.
    // Set before start()
    std::function<bool(uint32_t ip)> admit;
    // The server's key: with one, only connections behind it are cabinets. Set before start()
    net::Key key;
    // Machines' keys (hiraku-server's, shell/keyed.h): with these, a cabinet with a machine's key
    // ("HKK2") is taken behind it; unset, it is turned away. machines_only: whether only those are
    // taken now. Set before start(); called on the relay's thread
    net::MachineKeys machine_key;
    std::function<bool()> machines_only;
    // A connection let go for the key's sake, and why ("without the key", "with another key")
    std::function<void(uint32_t ip, const char *why)> turned_away;
    // How many cabinets are here and how many wait in a lobby for others (a match forming), said
    // when either changes (the launcher's room: hiraku-eamuse --parent). Set before start(); called
    // on the relay's thread
    std::function<void(int cabinets, int waiting)> counted;
    // A shop's LAN for the cabinets of one key (hiraku-eamuse --shop-lan; the launcher's rooms): a
    // broadcast a cabinet sends (to 255.255.255.255, or to 10.57's own broadcast addresses: x.y.z.255)
    // reaches the other cabinets that came behind the same key, as on one shop's network, so the
    // games' in-shop battles (pop'n 15's local search to port 2096) find each other; their replies
    // and what follows go to the cabinets' own addresses, as any datagram. Cabinets in clear are one
    // shop together only on a server that has no key; a machine's own key (hiraku-server's) is a shop
    // of its own. Off: broadcasts go nowhere, as before. Set before start()
    bool shop_lan = false;
    // Whether an address is one a broadcast goes to (above); the relay never gives a cabinet one
    static bool broadcast(uint32_t a) { return a == 0xffffffffu || ((a >> 16) == 0x0a39 && (a & 255) == 255); }

private:
    void run();
    int listen_fd_ = -1;
    uint16_t port_ = 0;
    std::thread thread_;
};

}  // namespace hk::ea
