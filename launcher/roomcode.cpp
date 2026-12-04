// SPDX-License-Identifier: GPL-3.0-or-later
// A NET TAISEN room's code (roomcode.h)
#include "roomcode.h"

#include <QHostAddress>
#include <QRandomGenerator>
#include <QRegularExpression>

#include <cstring>

namespace room {

namespace {

// 32 signs, none that looks like another: no 0 (O), no 1 (I, l); L stays, since l is read as L
const char kLetters[] = "23456789ABCDEFGHJKLMNPQRSTUVWXYZ";

enum : quint8 { kIPv4 = 0, kIPv6 = 1, kName = 2, kKindMask = 3, kPortGiven = 4, kRelayGiven = 8 };

QString base32(const QByteArray &bytes) {
    QString out;
    quint32 acc = 0;
    int bits = 0;
    for (const char c : bytes) {
        acc = (acc << 8) | (quint8)c;
        bits += 8;
        while (bits >= 5) {
            out += QLatin1Char(kLetters[(acc >> (bits - 5)) & 31]);
            bits -= 5;
        }
    }
    if (bits > 0) out += QLatin1Char(kLetters[(acc << (5 - bits)) & 31]);
    return out;
}

// The letters (as normalised) back to bytes; false: a sign that isn't one of them
bool unbase32(const QString &letters, QByteArray *bytes) {
    quint32 acc = 0;
    int bits = 0;
    bytes->clear();
    for (const QChar ch : letters) {
        const char *at = ch.unicode() < 128 ? strchr(kLetters, (char)ch.unicode()) : nullptr;
        if (!at || !*at) return false;
        acc = (acc << 5) | (quint32)(at - kLetters);
        bits += 5;
        if (bits >= 8) {
            bytes->append((char)((acc >> (bits - 8)) & 255));
            bits -= 8;
        }
    }
    return true;   // (the last letter's bits beyond a whole byte: nothing)
}

void put16(QByteArray &b, quint16 v) {
    b.append((char)(v >> 8));
    b.append((char)(v & 255));
}

quint16 get16(const QByteArray &b, int at) { return (quint16)(((quint8)b[at] << 8) | (quint8)b[at + 1]); }

}  // namespace

Kind kindOf(const QString &host) {
    if (host.isEmpty()) return Kind::Bad;
    static const QRegularExpression dotted(R"(^\d{1,3}(\.\d{1,3}){3}$)");
    QHostAddress a;
    if (dotted.match(host).hasMatch()) return a.setAddress(host) && a.protocol() == QAbstractSocket::IPv4Protocol ? Kind::IPv4 : Kind::Bad;
    if (host.contains(':')) return a.setAddress(host) && a.protocol() == QAbstractSocket::IPv6Protocol && a.scopeId().isEmpty() ? Kind::IPv6 : Kind::Bad;
    // a name: labels of letters, digits and '-' (not at either end), 63 at most each, one letter somewhere
    static const QRegularExpression name(R"(^(?=.*[A-Za-z])([A-Za-z0-9]([A-Za-z0-9-]{0,61}[A-Za-z0-9])?)(\.[A-Za-z0-9]([A-Za-z0-9-]{0,61}[A-Za-z0-9])?)*\.?$)");
    return host.size() <= kMaxName && name.match(host).hasMatch() ? Kind::Name : Kind::Bad;
}

QString encode(const Address &a) {
    const Kind kind = kindOf(a.host);
    if (kind == Kind::Bad || a.secret.size() != kSecretBytes || a.port == 0 || a.relayPort == 0) return {};
    QByteArray b;
    b.append((char)kVersion);
    quint8 what = kind == Kind::IPv4 ? kIPv4 : kind == Kind::IPv6 ? kIPv6 : kName;
    if (a.port != kPort) what |= kPortGiven;
    if (a.relayPort != kRelayPort) what |= kRelayGiven;
    b.append((char)what);
    if (kind == Kind::IPv4) {
        const quint32 v = QHostAddress(a.host).toIPv4Address();
        for (int s = 24; s >= 0; s -= 8) b.append((char)((v >> s) & 255));
    } else if (kind == Kind::IPv6) {
        const Q_IPV6ADDR v = QHostAddress(a.host).toIPv6Address();
        b.append((const char *)v.c, 16);
    } else {
        QByteArray n = a.host.toLower().toLatin1();
        if (n.endsWith('.')) n.chop(1);   // (the root's dot: the same host)
        b.append((char)n.size());
        b.append(n);
    }
    if (what & kPortGiven) put16(b, a.port);
    if (what & kRelayGiven) put16(b, a.relayPort);
    b.append(a.secret);
    put16(b, qChecksum(b));   // CRC-16/X-25 (ISO 3309)
    return grouped(base32(b));
}

Problem decode(const QString &text, Address *out) {
    QString letters;
    for (const QChar ch : text) {
        if (ch.isSpace() || ch == '-' || ch == QChar(0x2010) || ch == QChar(0x2013) || ch == QChar(0x2212)) continue;   // (dashes as typed or pasted)
        letters += ch.toUpper();
    }
    if (letters.isEmpty()) return Problem::Empty;
    QByteArray b;
    if (!unbase32(letters, &b)) return Problem::Letters;
    if (b.size() < 4) return Problem::Short;
    const QByteArray body = b.left(b.size() - 2);
    if (qChecksum(body) != get16(b, b.size() - 2)) return Problem::Checksum;
    if ((quint8)body[0] != kVersion) return Problem::Version;
    if (body.size() < 2) return Problem::Malformed;
    const quint8 what = (quint8)body[1];
    if (what & ~(kKindMask | kPortGiven | kRelayGiven)) return Problem::Malformed;
    int at = 2;
    auto need = [&](int n) { return at + n <= body.size(); };
    Address a;
    switch (what & kKindMask) {
    case kIPv4: {
        if (!need(4)) return Problem::Malformed;
        quint32 v = 0;
        for (int i = 0; i < 4; i++) v = (v << 8) | (quint8)body[at + i];
        a.host = QHostAddress(v).toString();
        at += 4;
        break;
    }
    case kIPv6: {
        if (!need(16)) return Problem::Malformed;
        a.host = QHostAddress((const quint8 *)body.constData() + at).toString();
        at += 16;
        break;
    }
    case kName: {
        if (!need(1)) return Problem::Malformed;
        const int n = (quint8)body[at++];
        if (!need(n)) return Problem::Malformed;
        a.host = QString::fromLatin1(body.mid(at, n));
        at += n;
        if (kindOf(a.host) != Kind::Name) return Problem::Malformed;
        break;
    }
    default: return Problem::Malformed;
    }
    if (what & kPortGiven) {
        if (!need(2)) return Problem::Malformed;
        a.port = get16(body, at), at += 2;
    }
    if (what & kRelayGiven) {
        if (!need(2)) return Problem::Malformed;
        a.relayPort = get16(body, at), at += 2;
    }
    if (body.size() - at != kSecretBytes || a.port == 0 || a.relayPort == 0) return Problem::Malformed;
    a.secret = body.mid(at, kSecretBytes);
    if (out) *out = a;
    return Problem::None;
}

QString keyOf(const QByteArray &secret) { return "room-" + base32(secret).toLower(); }

QByteArray newSecret() {
    QByteArray s(kSecretBytes, 0);
    for (char &c : s) c = (char)(QRandomGenerator::system()->generate() & 255);
    return s;
}

QString plainAddress(const Address &a) {
    return (kindOf(a.host) == Kind::IPv6 ? "[" + a.host + "]" : a.host) + ":" + QString::number(a.port);
}

QString spelled(const QByteArray &bytes) { return base32(bytes); }

QString grouped(const QString &letters) {
    QString out;
    for (int i = 0; i < letters.size(); i += 4) out += (i ? "-" : "") + letters.mid(i, 4);
    return out;
}

}  // namespace room
