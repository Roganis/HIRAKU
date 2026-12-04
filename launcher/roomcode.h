// SPDX-License-Identifier: GPL-3.0-or-later
// A NET TAISEN room's code (launcher/room.h, docs/EAMUSE.md "Rooms"): what the host copies and a
// friend pastes. It holds where the room's server is (an IPv4 or IPv6 address, or a host name), its
// two TCP ports (the games' calls and NET TAISEN's relay; left out when they are the room's own,
// 5739 and 5740) and the room's secret, from which both sides make the server's key (shell/keyed.h):
// who hasn't the code can't get in.
//
// The bytes: a version (1), what follows (the address's kind, which ports are given), the address
// (4 or 16 bytes, or a length and the name), the ports given (big-endian), the secret (8 bytes), then
// a CRC-16/X-25 of all before it (as the NET TAISEN lobby's packets, Qt's qChecksum). Written in 32
// letters and digits with none that look alike (no 0 or O, no 1, I or l), in groups of four:
// "B2KQ-7XHM-...". Reading takes small letters too, and any spaces and dashes.
//
// Qt Core only (tests/launcher/test_room.cpp); what it says is wrong is a Problem, put in words by
// the launcher (roomdialog.cpp)
#pragma once

#include <QByteArray>
#include <QString>

namespace room {

constexpr quint16 kPort = 5739;         // the room's own: the games' calls (hiraku-eamuse --port)
constexpr quint16 kRelayPort = 5740;    // ... and NET TAISEN's relay (hiraku-eamuse's default)
constexpr int kSecretBytes = 8;         // 64 bits, stretched by the key (PBKDF2, keyed.h's kRounds)
constexpr quint8 kVersion = 1;
constexpr int kMaxName = 100;           // a host name's letters at most

struct Address {
    QString host;                       // "192.168.1.20", "2001:db8::5", "my-pc.example.net"
    quint16 port = kPort;
    quint16 relayPort = kRelayPort;
    QByteArray secret;                  // kSecretBytes bytes
    bool operator==(const Address &o) const {
        return host == o.host && port == o.port && relayPort == o.relayPort && secret == o.secret;
    }
};

enum class Kind { IPv4, IPv6, Name, Bad };
// What a host is: a dotted IPv4 address, an IPv6 address, a host name (letters, digits, '-', '.';
// at most kMaxName), or none of them
Kind kindOf(const QString &host);

enum class Problem {
    None,
    Empty,         // nothing pasted
    Letters,       // a character that isn't in a room code
    Short,         // too short to be one (letters missing)
    Checksum,      // a letter wrong or missing: the CRC doesn't hold
    Version,       // made by a newer HIRAKU (another version byte)
    Malformed,     // the right CRC but bytes that make no room (cut short, an unknown kind)
};

// The code for `a` ("" if its host is Bad or its secret isn't kSecretBytes)
QString encode(const Address &a);
// A code (as pasted) back; Problem::None and *out set when it is one
Problem decode(const QString &text, Address *out);
// The server's key that both sides use, made from the secret: "room-" and its 13 letters
QString keyOf(const QByteArray &secret);
// A new secret, from the system's random numbers
QByteArray newSecret();
// "host:port" (IPv6 in brackets: "[2001:db8::5]:5739"), the plain address said beside the code
QString plainAddress(const Address &a);
// The letters as typed for reading: groups of four joined by '-'
QString grouped(const QString &letters);
// Bytes in the code's letters, not grouped (encode's last step; tests make codes by hand with it)
QString spelled(const QByteArray &bytes);

}  // namespace room
