// SPDX-License-Identifier: GPL-3.0-or-later
// NET TAISEN rooms (room.h): the session's rule, the server's and the games' arguments, the server
// as the launcher's child, and Join's check
#include "room.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHostAddress>
#include <QNetworkInterface>
#include <QPointer>
#include <QRegularExpression>
#include <QTcpSocket>

#include <algorithm>

namespace room {

QString gameUrl(const Session &s) {
    switch (s.mode) {
    case Session::Hosting: return "127.0.0.1:" + QString::number(s.where.port);
    case Session::Joined: return plainAddress(s.where);
    case Session::None: break;
    }
    return {};
}

static QString savedUrl(const QSettings &s) { return s.value("eamuse/url", s.value("eamuse/server")).toString(); }

QStringList serverArguments(const QSettings &s, const Session &session, bool battles) {
    return serverFor(s, {}, session, battles).arguments();
}

QString serverKey(const QSettings &s, const Session &session, bool battles) { return serverFor(s, {}, session, battles).key; }

static QString groupOf(const QString &id) { return "gameServer/" + id + "/"; }

GameServer gameServer(const QSettings &s, const QString &id) {
    GameServer g;
    if (id.isEmpty()) return g;
    const QString at = groupOf(id), use = s.value(at + "use").toString();
    if (use == "inside") g.use = GameServer::Inside;
    else if (use == "other" && !s.value(at + "url").toString().trimmed().isEmpty()) {   // (no address: as in Settings)
        g.use = GameServer::Other;
        g.url = s.value(at + "url").toString().trimmed();
        g.pcbid = s.value(at + "pcbid").toString().trimmed();
        g.key = s.value(at + "key").toString().trimmed();
        g.smartea = s.value(at + "smartea", false).toBool();
    }
    return g;
}

void setGameServer(QSettings &s, const QString &id, const GameServer &g) {
    if (id.isEmpty()) return;
    const QString at = groupOf(id);
    s.remove("gameServer/" + id);   // (what was there before, all of it)
    if (g.use == GameServer::Inside) s.setValue(at + "use", "inside");
    else if (g.use == GameServer::Other && !g.url.trimmed().isEmpty()) {
        s.setValue(at + "use", "other");
        s.setValue(at + "url", g.url.trimmed());
        if (!g.pcbid.trimmed().isEmpty()) s.setValue(at + "pcbid", g.pcbid.trimmed());
        if (!g.key.trimmed().isEmpty()) s.setValue(at + "key", g.key.trimmed());
        if (g.smartea) s.setValue(at + "smartea", true);
    }
}

Server serverFor(const QSettings &s, const QString &id, const Session &session, bool battles) {
    Server out;
    // 1. a NET TAISEN room, for a game that battles there
    if (battles && session.mode != Session::None) {
        out.from = Server::Room;
        out.url = gameUrl(session);
        out.relayPort = session.where.relayPort;
        out.key = session.key;
        out.pcbid = s.value("eamuse/pcbid").toString();
        return out;
    }
    // 2. the game's own
    const QString settingsUrl = savedUrl(s).trimmed();
    const GameServer own = gameServer(s, id);
    if (own.use == GameServer::Other) {
        out.from = Server::Game;
        out.url = own.url;
        out.pcbid = own.pcbid;
        out.key = own.key;
        out.smartea = own.smartea;
        return out;
    }
    if (own.use == GameServer::Inside) {
        out.from = Server::Game;
        // Settings' PCBID goes along only when Settings' server is the server inside HIRAKU too
        if (settingsUrl.isEmpty()) out.pcbid = s.value("eamuse/pcbid").toString();
        return out;
    }
    // 3. Settings'
    out.url = settingsUrl;
    out.pcbid = s.value("eamuse/pcbid").toString();
    if (!out.url.isEmpty()) {
        out.key = s.value("eamuse/key").toString();
        out.smartea = s.value("eamuse/smartea", false).toBool();
    }
    return out;
}

QStringList Server::arguments() const {
    QStringList a;
    if (url.isEmpty()) return a;
    a << "-url" << url;
    if (from == Room) {   // (no -smartea: a room that can't be reached is said, not hidden behind the server inside HIRAKU)
        if (relayPort != kRelayPort) a << "-earelay" << QString::number(relayPort);
    } else if (smartea)
        a << "-smartea";
    return a;
}

bool battles(const QString &netBattle) { return netBattle == "relay"; }

QStringList hostArguments(const HostPlan &p) {
    // (--shop-lan: the room's cabinets, all behind its key, are one shop: in-shop battles between them)
    // (--all-cabinets: a cabinets.txt the host made for the server inside HIRAKU doesn't shut the guests out)
    QStringList a{"--port", QString::number(p.port), "--data", p.data, "--key-file", p.keyFile, "--shop-lan", "--all-cabinets", "--quiet", "--parent"};
    if (p.relayPort != kRelayPort) a << "--relay-port" << QString::number(p.relayPort);
    return a;
}

bool writeKeyFile(const QString &file, const QString &key) {
    QDir().mkpath(QFileInfo(file).absolutePath());
    QFile f(file);
    // (made empty and private before the key goes in)
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
    f.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    const QByteArray text = "# the launcher's NET TAISEN room: its key, made from the room's code\n" + key.toLatin1() + "\n";
    return f.write(text) == text.size() && f.flush();
}

QStringList lanAddresses() {
    QList<QHostAddress> found;
    for (const QNetworkInterface &i : QNetworkInterface::allInterfaces()) {
        if (!(i.flags() & QNetworkInterface::IsUp) || !(i.flags() & QNetworkInterface::IsRunning) || (i.flags() & QNetworkInterface::IsLoopBack))
            continue;
        for (const QNetworkAddressEntry &e : i.addressEntries())
            if (e.ip().protocol() == QAbstractSocket::IPv4Protocol && !e.ip().isLoopback() && !e.ip().isLinkLocal() && !found.contains(e.ip()))
                found << e.ip();
    }
    // a home network's first (192.168, then 10, then 172.16-31), the rest after
    auto rank = [](const QHostAddress &a) {
        const quint32 v = a.toIPv4Address();
        if ((v >> 16) == 0xc0a8) return 0;
        if ((v >> 24) == 10) return 1;
        if ((v >> 20) == 0xac1) return 2;
        return 3;
    };
    std::stable_sort(found.begin(), found.end(), [&](const QHostAddress &x, const QHostAddress &y) { return rank(x) < rank(y); });
    QStringList out;
    for (const QHostAddress &a : found) out << a.toString();
    return out;
}

bool countIn(const QString &line, int *cabinets, int *waiting) {
    static const QRegularExpression re(R"(relay: (\d+) cabinets?, (\d+) waiting in a lobby)");
    const auto m = re.match(line);
    if (!m.hasMatch()) return false;
    *cabinets = m.captured(1).toInt();
    *waiting = m.captured(2).toInt();
    return true;
}

}  // namespace room

// --- the launcher's room ---

Room &Room::instance() {
    static Room *one = [] {   // (the application's child: gone with it, after leave())
        auto *r = new Room;
        r->setParent(QCoreApplication::instance());
        return r;
    }();
    return *one;
}

Room::Room() {
    m_proc.setProcessChannelMode(QProcess::SeparateChannels);
    m_timeout.setSingleShot(true);
    m_timeout.setInterval(15000);
    connect(&m_timeout, &QTimer::timeout, this, [this] { fail(tr("hiraku-eamuse didn't say it was listening in time")); });
    // the relay's line comes with the games' port's (one flush): its absence a moment after is the
    // relay's port in another program's hands
    m_relayWait.setSingleShot(true);
    m_relayWait.setInterval(1500);
    connect(&m_relayWait, &QTimer::timeout, this, [this] {
        // TR: %1 is a TCP port number (5740), %2 what the program said (in English), or nothing
        fail(tr("The NET TAISEN relay couldn't listen on TCP port %1: another program may use it. %2")
                 .arg(m_pending.where.relayPort)
                 .arg(m_err.trimmed().section('\n', -1)));
    });
    connect(&m_proc, &QProcess::readyReadStandardOutput, this, &Room::said);
    connect(&m_proc, &QProcess::readyReadStandardError, this, [this] {
        m_err += QString::fromLocal8Bit(m_proc.readAllStandardError());
        if (m_err.size() > 4000) m_err = m_err.right(4000);
    });
    connect(&m_proc, &QProcess::errorOccurred, this, [this](QProcess::ProcessError e) {
        if (e == QProcess::FailedToStart) fail(tr("hiraku-eamuse could not be started: %1").arg(m_proc.errorString()));
    });
    connect(&m_proc, &QProcess::finished, this, [this] {
        if (m_stopping) return;
        m_err += QString::fromLocal8Bit(m_proc.readAllStandardError());   // (its last words, read before they're shown)
        const QString last = m_err.trimmed().section('\n', -1);
        if (m_done && !m_sawServer && last.contains(": the games' port ")) {
            // TR: %1 is a TCP port number (5739), %2 what the program said (in English), or nothing
            fail(tr("The room's server couldn't listen on TCP port %1: another program may use it. %2").arg(m_pending.where.port).arg(last));
            return;
        }
        if (m_done) {
            // TR: %1 is what the program said last (in English), or nothing
            fail(tr("hiraku-eamuse stopped before the room opened. %1").arg(last));
            return;
        }
        // an open room whose server went: out of it, said by the change
        m_session = {};
        m_lost = true;
        m_notice = tr("The room's server stopped. %1").arg(last);
        m_cabinets = m_waiting = -1;
        emit changed();
    });
}

Room::~Room() { stopServer(); }

void Room::host(const room::HostPlan &plan, const room::Address &shown, std::function<void(const QString &)> done) {
    leave();
    m_pending.mode = room::Session::Hosting;
    m_pending.where = shown;
    m_pending.key = room::keyOf(shown.secret);
    m_done = std::move(done);
    m_out.clear(), m_err.clear(), m_notice.clear();
    m_lost = false;
    m_sawServer = false;
    m_cabinets = m_waiting = -1;
    if (!room::writeKeyFile(plan.keyFile, m_pending.key)) {
        // TR: %1 is a file's path
        fail(tr("The room's key couldn't be written to %1").arg(QDir::toNativeSeparators(plan.keyFile)));
        return;
    }
    m_timeout.start();
    m_proc.start(plan.program, room::hostArguments(plan));
}

void Room::said() {
    m_out += m_proc.readAllStandardOutput();
    for (int nl; (nl = m_out.indexOf('\n')) >= 0;) {
        const QString line = QString::fromLocal8Bit(m_out.left(nl)).trimmed();
        m_out.remove(0, nl + 1);
        int c = 0, w = 0;
        if (room::countIn(line, &c, &w)) {
            m_cabinets = c, m_waiting = w;
            emit changed();
        } else if (line.contains(": refused: ")) {
            m_notice = line.section(": refused: ", 1);
            emit changed();
        } else if (m_done && line.contains(": e-AMUSE3 on ")) {
            m_sawServer = true;
            m_relayWait.start();
        } else if (m_done && line.contains(": NET TAISEN lobby and relay on ")) {
            m_timeout.stop();
            m_relayWait.stop();
            m_session = m_pending;
            m_cabinets = 0, m_waiting = 0;
            auto done = std::move(m_done);
            m_done = nullptr;
            emit changed();
            done({});
        }
    }
    if (m_out.size() > 65536) m_out.clear();   // (no line: nothing kept of it)
}

void Room::fail(const QString &why) {
    m_timeout.stop();
    m_relayWait.stop();
    if (!m_done) return;   // (said once)
    auto done = std::move(m_done);
    m_done = nullptr;
    stopServer();
    done(why);
}

void Room::join(const room::Address &where, const QString &key) {
    leave();
    m_session.mode = room::Session::Joined;
    m_lost = false;
    m_session.where = where;
    m_session.key = key;
    emit changed();
}

void Room::leave() {
    if (m_done) fail(tr("The room was closed before it opened"));
    stopServer();
    const bool was = in();
    m_session = {};
    m_cabinets = m_waiting = -1;
    if (was) emit changed();
}

void Room::stopServer() {
    if (m_proc.state() == QProcess::NotRunning) return;
    m_stopping = true;   // (no "stopped" for an end asked for)
    m_proc.closeWriteChannel();   // hiraku-eamuse --parent: its stdin's end
    if (!m_proc.waitForFinished(3000)) {
        m_proc.kill();
        m_proc.waitForFinished(2000);
    }
    m_stopping = false;
}

// --- Join's check ---

RoomReach::RoomReach(const room::Address &where, int seconds, std::function<void(const QString &)> done, QObject *parent)
    : QObject(parent), m_where(where), m_seconds(seconds), m_done(std::move(done)) {
    QTimer::singleShot(0, this, &RoomReach::next);
}

void RoomReach::next() {
    if (m_step == 2) {
        auto done = std::move(m_done);
        deleteLater();
        done({});
        return;
    }
    const quint16 port = m_step == 0 ? m_where.port : m_where.relayPort;
    auto *s = new QTcpSocket(this);
    auto *t = new QTimer(this);
    t->setSingleShot(true);
    auto finish = [this, s, t, port](const QString &why) {
        t->stop();
        s->disconnect(this);
        s->abort();
        s->deleteLater();
        t->deleteLater();
        if (why.isEmpty()) {
            m_step++;
            next();
            return;
        }
        auto done = std::move(m_done);
        deleteLater();
        // TR: %1 is host:port, %2 why (Qt's words, or "no answer in N seconds")
        done(tr("%1 doesn't answer: %2").arg(room::plainAddress({m_where.host, port, port, {}}), why));
    };
    connect(s, &QTcpSocket::connected, this, [finish] { finish({}); });
    connect(s, &QTcpSocket::errorOccurred, this, [finish, s] { finish(s->errorString()); });
    connect(t, &QTimer::timeout, this, [this, finish] {
        // TR: %1 is a number of seconds (5)
        finish(tr("no answer in %1 seconds").arg(m_seconds));
    });
    t->start(m_seconds * 1000);
    s->connectToHost(m_where.host, port);
}
