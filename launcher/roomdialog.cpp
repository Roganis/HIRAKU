// SPDX-License-Identifier: GPL-3.0-or-later
// The NET TAISEN room's window (roomdialog.h)
#include "roomdialog.h"

#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileInfo>
#include <QFontDatabase>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPointer>
#include <QPushButton>
#include <QRegularExpression>
#include <QSpinBox>
#include <QStackedWidget>
#include <QVBoxLayout>

#include "config.h"
#include "language.h"
#include "room.h"

namespace {

QLabel *text(const QString &t, QWidget *parent = nullptr) {
    auto *l = new QLabel(t, parent);
    l->setWordWrap(true);
    l->setTextInteractionFlags(Qt::TextSelectableByMouse);
    return l;
}

QString hostProgram() { return QDir(cfg::binDir()).filePath(cfg::exeName("hiraku-eamuse")); }
QString keyFile() { return cfg::configDir() + "/room/key.txt"; }

// The room's secret, kept so that a code given to friends stays good from one evening to the next
QByteArray keptSecret(bool fresh) {
    auto &s = cfg::settings();
    QByteArray secret = QByteArray::fromHex(s.value("room/secret").toByteArray());
    if (fresh || secret.size() != room::kSecretBytes) {
        secret = room::newSecret();
        s.setValue("room/secret", QString::fromLatin1(secret.toHex()));
    }
    return secret;
}

constexpr const char *kOther = "other";   // the address combo's last row: an address or name typed in

}  // namespace

RoomDialog::RoomDialog(const QList<Game> &games, QWidget *parent) : QDialog(parent), m_games(games) {
    setWindowTitle(tr("NET TAISEN room"));
    auto *v = new QVBoxLayout(this);
    m_pages = new QStackedWidget;
    m_pages->addWidget(m_start = startPage());
    m_pages->addWidget(m_host = hostPage());
    m_pages->addWidget(m_hosting = hostingPage());
    m_pages->addWidget(m_join = joinPage());
    m_pages->addWidget(m_joined = joinedPage());
    v->addWidget(m_pages);
    connect(&Room::instance(), &Room::changed, this, &RoomDialog::follow);
    resize(680, 580);   // (the wrapped texts: room to read them on every page)
    follow();
}

QString RoomDialog::battleGames(const QList<Game> &games, bool readyOnly, bool inShop) {
    QStringList names;
    for (const Game &g : games)
        if (room::battles(inShop ? g.shopBattle : g.netBattle) && (!readyOnly || g.status == Game::Ready)) names << g.title;
    return names.join(", ");
}

QString RoomDialog::problemText(int problem) {
    switch ((room::Problem)problem) {
    case room::Problem::None: return {};
    case room::Problem::Empty: return tr("Paste the room's code first.");
    case room::Problem::Letters: return tr("That isn't a room code: a room code has only the letters A to Z (no I or O) and the digits 2 to 9.");
    case room::Problem::Short: return tr("That code is too short: some of it is missing.");
    case room::Problem::Checksum: return tr("A letter of that code is wrong or missing. Copy it again from the host.");
    case room::Problem::Version: return tr("That code was made by a newer HIRAKU. Update HIRAKU to join this room.");
    case room::Problem::Malformed: return tr("That code holds no room. Copy it again from the host.");
    }
    return {};
}

QString RoomDialog::gamesLine() const {
    const QString ready = battleGames(m_games, true);
    if (!ready.isEmpty()) {
        // TR: %1 is a list of games' titles
        QString t = tr("Your games that battle in a room: %1. Start one as usual: it goes to the room. Your other games keep "
                       "Settings' server.")
                        .arg(ready);
        if (const QString shop = battleGames(m_games, true, true); !shop.isEmpty())
            // TR: %1 is a list of games' titles; 店内対戦 is the games' own name for the mode (keep it)
            t += " " + tr("In %1 the room is one shop, too: NET TAISEN offers the in-shop battle (店内対戦) between the room's "
                          "cabinets.")
                            .arg(shop);
        return t;
    }
    return tr("None of your games can battle in a room yet: NET TAISEN is in pop'n music 12 to 18 (pop'n 12 from its event "
              "phase 2: right-click it, then Unlocks).");
}

// ---- the pages ----

QWidget *RoomDialog::startPage() {
    auto *w = new QWidget;
    auto *v = new QVBoxLayout(w);
    v->addWidget(text(tr("<b>Battle friends on other PCs</b>")));
    v->addWidget(text(tr("Two or three players on different PCs meet in pop'n music's NET TAISEN. One PC hosts the room and "
                         "gives the others its code; they join with it. In a room the games that battle use the room's server; "
                         "nothing changes in Settings, and leaving the room puts them back.")));
    v->addWidget(text(gamesLine()));
    v->addWidget(text(tr("In each game, turn e-AMUSEMENT on in its test mode once (docs/EAMUSE.md, \"Turning it on\"), then "
                         "choose NET TAISEN with a card in.")));
    m_startSays = text("");
    m_startSays->setStyleSheet("color: palette(link)");
    v->addWidget(m_startSays);
    auto *row = new QHBoxLayout;
    auto *hostB = new QPushButton(tr("Host a room…"));
    auto *joinB = new QPushButton(tr("Join a room…"));
    connect(hostB, &QPushButton::clicked, this, &RoomDialog::showHostSetup);
    connect(joinB, &QPushButton::clicked, this, &RoomDialog::showJoin);
    row->addWidget(hostB);
    row->addWidget(joinB);
    row->addStretch();
    auto *close = new QPushButton(tr("Close"));
    connect(close, &QPushButton::clicked, this, &QDialog::close);
    row->addWidget(close);
    v->addStretch();
    v->addLayout(row);
    return w;
}

QWidget *RoomDialog::hostPage() {
    auto &s = cfg::settings();
    auto *w = new QWidget;
    auto *v = new QVBoxLayout(w);
    v->addWidget(text(tr("<b>Host a room</b>")));
    v->addWidget(text(tr("This PC runs the room's server while the room is open; your friends' games connect to it. Choose the "
                         "address that goes in the code.")));
    auto *f = new QFormLayout;
    m_address = new QComboBox;
    for (const QString &a : room::lanAddresses())
        // TR: %1 is an IPv4 address (192.168.1.20)
        m_address->addItem(tr("%1 (this PC on its network)").arg(a), a);
    m_address->addItem(tr("Another address or host name (play over the internet)"), kOther);
    if (const int at = m_address->findData(s.value("room/address").toString()); at >= 0) m_address->setCurrentIndex(at);
    f->addRow(tr("Address for the code:"), m_address);
    m_public = new QLineEdit(s.value("room/public").toString());
    m_public->setPlaceholderText(tr("your public address, or a host name that leads to it"));
    f->addRow(tr("Public address:"), m_public);
    auto showPublic = [this, f] {
        const bool other = m_address->currentData().toString() == kOther;
        f->setRowVisible(m_public, other);
    };
    connect(m_address, &QComboBox::currentIndexChanged, this, showPublic);
    showPublic();
    m_port = new QSpinBox;
    m_port->setRange(1, 65535);
    m_port->setValue(s.value("room/port", room::kPort).toInt());
    m_relay = new QSpinBox;
    m_relay->setRange(1, 65535);
    m_relay->setValue(s.value("room/relayPort", room::kRelayPort).toInt());
    auto *ports = new QHBoxLayout;
    // TR: before a TCP port number's box: the games' e-AMUSEMENT calls
    ports->addWidget(new QLabel(tr("games")));
    ports->addWidget(m_port);
    // TR: before a TCP port number's box: NET TAISEN's relay
    ports->addWidget(new QLabel(tr("relay")));
    ports->addWidget(m_relay);
    ports->addStretch();
    f->addRow(tr("TCP ports:"), ports);
    v->addLayout(f);
    v->addWidget(text(tr("<b>On one network</b> (a home, a party): nothing to set up. <b>Over the internet:</b> on your router, "
                         "forward the two TCP ports above to this PC, and give your public address or a host name that leads to "
                         "it (your router's page shows the address). On Windows, the first time, Windows asks whether "
                         "hiraku-eamuse may use the network: allow it.")));
    v->addWidget(text(tr("Your cards, players and scores stay as they are: the room's server keeps its data where the server inside "
                         "HIRAKU does. Your friends' players are kept on this PC too.")));
    if (!cfg::nvramBase().isEmpty())
        v->addWidget(text(tr("With a save folder of your own (Settings, General), each game keeps its own e-AMUSEMENT data in its "
                             "save folder: in the room your games use the shared folder's instead.")));
    m_hostSays = text("");
    m_hostSays->setStyleSheet("color: palette(link)");
    v->addWidget(m_hostSays);
    auto *row = new QHBoxLayout;
    auto *back = new QPushButton(tr("Back"));
    connect(back, &QPushButton::clicked, this, [this] { m_pages->setCurrentWidget(m_start); });
    m_open = new QPushButton(tr("Open the room"));
    m_open->setDefault(true);
    connect(m_open, &QPushButton::clicked, this, &RoomDialog::openRoom);
    row->addWidget(back);
    row->addStretch();
    row->addWidget(m_open);
    v->addStretch();
    v->addLayout(row);
    return w;
}

QWidget *RoomDialog::hostingPage() {
    auto *w = new QWidget;
    auto *v = new QVBoxLayout(w);
    v->addWidget(text(tr("<b>The room is open.</b> Give your friends its code; they choose Join a room and paste it.")));
    auto *row = new QHBoxLayout;
    m_code = new QLineEdit;
    m_code->setReadOnly(true);
    QFont mono = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    mono.setPointSizeF(mono.pointSizeF() * 1.25);
    m_code->setFont(mono);
    auto *copy = new QPushButton(tr("Copy the code"));
    connect(copy, &QPushButton::clicked, this, [this] { QApplication::clipboard()->setText(m_code->text()); });
    row->addWidget(m_code, 1);
    row->addWidget(copy);
    v->addLayout(row);
    m_plain = text("");
    v->addWidget(m_plain);
    m_count = text("");
    v->addWidget(m_count);
    m_hostingGames = text("");
    v->addWidget(m_hostingGames);
    m_forward = text("");
    v->addWidget(m_forward);
    auto *buttons = new QHBoxLayout;
    auto *fresh = new QPushButton(tr("New code"));
    fresh->setToolTip(tr("Close the room and open it again with a new code: the old code no longer gets in"));
    connect(fresh, &QPushButton::clicked, this, [this] {
        if (QMessageBox::question(this, windowTitle(),
                                  tr("Open the room again with a new code? Whoever is in the room now loses it, and the old code "
                                     "no longer gets in.")) != QMessageBox::Yes)
            return;
        keptSecret(true);
        Room::instance().leave();
        openRoom();
    });
    auto *closeRoom = new QPushButton(tr("Close the room"));
    connect(closeRoom, &QPushButton::clicked, this, [] { Room::instance().leave(); });
    auto *hide = new QPushButton(tr("Hide"));
    hide->setToolTip(tr("The room stays open; File, NET TAISEN room… or the status bar brings this back"));
    connect(hide, &QPushButton::clicked, this, &QDialog::close);
    buttons->addWidget(fresh);
    buttons->addWidget(closeRoom);
    buttons->addStretch();
    buttons->addWidget(hide);
    v->addStretch();
    v->addLayout(buttons);
    return w;
}

QWidget *RoomDialog::joinPage() {
    auto *w = new QWidget;
    auto *v = new QVBoxLayout(w);
    v->addWidget(text(tr("<b>Join a room</b>")));
    v->addWidget(text(tr("Paste the code the host gave you.")));
    m_paste = new QLineEdit(cfg::settings().value("room/lastCode").toString());
    m_paste->setPlaceholderText("XXXX-XXXX-XXXX-…");
    m_paste->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    v->addWidget(m_paste);
    v->addWidget(text(tr("Or type the room's address and key, as the host's window shows them under the code (also any "
                         "hiraku-eamuse server: its address and key):")));
    auto *f = new QFormLayout;
    m_byAddress = new QLineEdit;
    m_byAddress->setPlaceholderText(tr("address:port, as 192.168.1.20:5739"));
    m_byKey = new QLineEdit;
    m_byKey->setPlaceholderText(tr("the key (none for a server without one)"));
    m_byRelay = new QSpinBox;
    m_byRelay->setRange(1, 65535);
    m_byRelay->setValue(room::kRelayPort);
    f->addRow(tr("Address:"), m_byAddress);
    f->addRow(tr("Key:"), m_byKey);
    f->addRow(tr("Relay's TCP port:"), m_byRelay);
    v->addLayout(f);
    v->addWidget(text(tr("In the room your games' players are kept on the host's PC: a card new there starts a new player. Your "
                         "own players stay on this PC as they are.")));
    m_joinSays = text("");
    m_joinSays->setStyleSheet("color: palette(link)");
    v->addWidget(m_joinSays);
    auto *row = new QHBoxLayout;
    auto *back = new QPushButton(tr("Back"));
    connect(back, &QPushButton::clicked, this, [this] { m_pages->setCurrentWidget(m_start); });
    m_joinButton = new QPushButton(tr("Join"));
    m_joinButton->setDefault(true);
    connect(m_joinButton, &QPushButton::clicked, this, &RoomDialog::joinNow);
    row->addWidget(back);
    row->addStretch();
    row->addWidget(m_joinButton);
    v->addStretch();
    v->addLayout(row);
    return w;
}

QWidget *RoomDialog::joinedPage() {
    auto *w = new QWidget;
    auto *v = new QVBoxLayout(w);
    m_joinedWhere = text("");
    v->addWidget(m_joinedWhere);
    m_joinedGames = text("");
    v->addWidget(m_joinedGames);
    v->addWidget(text(tr("The host's window shows who is in the room. If a game says it can't reach its server, the host's room "
                         "may have closed: leave the room, and ask the host.")));
    auto *row = new QHBoxLayout;
    auto *leave = new QPushButton(tr("Leave the room"));
    connect(leave, &QPushButton::clicked, this, [] { Room::instance().leave(); });
    auto *hide = new QPushButton(tr("Hide"));
    connect(hide, &QPushButton::clicked, this, &QDialog::close);
    row->addWidget(leave);
    row->addStretch();
    row->addWidget(hide);
    v->addStretch();
    v->addLayout(row);
    return w;
}

// ---- what is shown ----

void RoomDialog::follow() {
    const room::Session &s = Room::instance().session();
    if (s.mode == room::Session::Hosting) {
        hostedTexts();
        m_pages->setCurrentWidget(m_hosting);
    } else if (s.mode == room::Session::Joined) {
        // TR: %1 is the room's address (host:port)
        m_joinedWhere->setText(tr("<b>You are in the room at %1.</b>").arg(room::plainAddress(s.where).toHtmlEscaped()));
        m_joinedGames->setText(gamesLine());
        m_pages->setCurrentWidget(m_joined);
    } else if (m_pages->currentWidget() == m_hosting || m_pages->currentWidget() == m_joined) {
        m_pages->setCurrentWidget(m_start);
        // (left or closed on purpose: nothing to say; ended by itself: why)
        m_startSays->setText(Room::instance().lost() ? Room::instance().notice().toHtmlEscaped() : QString());
    }
}

void RoomDialog::hostedTexts() {
    Room &r = Room::instance();
    const room::Session &s = r.session();
    m_code->setText(room::encode(s.where));
    m_code->setCursorPosition(0);   // (its start in view when it is longer than the box)
    if (s.where.relayPort == room::kRelayPort)
        // TR: %1 is the room's address (host:port), %2 its key (room-...)
        m_plain->setText(tr("Typed by hand instead: address <tt>%1</tt>, key <tt>%2</tt>")
                             .arg(room::plainAddress(s.where).toHtmlEscaped(), s.key.toHtmlEscaped()));
    else
        // TR: %1 is the room's address (host:port), %2 the relay's TCP port, %3 the room's key (room-...)
        m_plain->setText(tr("Typed by hand instead: address <tt>%1</tt>, relay's TCP port %2, key <tt>%3</tt>")
                             .arg(room::plainAddress(s.where).toHtmlEscaped())
                             .arg(s.where.relayPort)
                             .arg(s.key.toHtmlEscaped()));
    QString count;
    if (r.cabinets() < 0) count = tr("Cabinets in the room: not known yet");
    else if (r.cabinets() == 0) count = tr("No cabinet in the room yet. A game connects when it starts.");
    else {
        count = language::trn("RoomDialog", "%n cabinet in the room.", "%n cabinets in the room.", r.cabinets());
        if (r.waiting() > 0) count += " " + tr("A match is forming: %1 waiting for opponents in NET TAISEN.").arg(r.waiting());
    }
    if (const QString n = r.notice(); !n.isEmpty())
        // TR: %1 is what the room's server said last, in English ("a connection from 1.2.3.4 (the relay) without the key")
        count += "<br>" + tr("Last refused: %1").arg(n.toHtmlEscaped());
    m_count->setText(count);
    m_hostingGames->setText(gamesLine());
    // TR: %1 and %2 are TCP port numbers
    m_forward->setText(tr("Over the internet, your router forwards TCP ports %1 and %2 to this PC. Closing the launcher closes the room.")
                           .arg(s.where.port)
                           .arg(s.where.relayPort));
}

// ---- hosting ----

void RoomDialog::showHostSetup() {
    if (Room::instance().in()) return follow();
    m_hostSays->clear();
    m_pages->setCurrentWidget(m_host);
}

void RoomDialog::openRoom() {
    auto &s = cfg::settings();
    m_hostSays->clear();
    const QString program = hostProgram();
    if (!QFileInfo(program).isFile()) {
        // TR: %1 is the program's path
        m_hostSays->setText(tr("A room needs hiraku-eamuse beside the launcher, and this copy of HIRAKU doesn't have it: %1 not found.")
                                .arg(QDir::toNativeSeparators(program).toHtmlEscaped()));
        m_pages->setCurrentWidget(m_host);
        return;
    }
    const bool other = m_address->currentData().toString() == kOther;
    const QString host = other ? m_public->text().trimmed() : m_address->currentData().toString();
    const room::Kind kind = room::kindOf(host);
    QString wrong;
    if (host.isEmpty()) wrong = tr("Give the address or host name your friends reach this PC at.");
    else if (kind == room::Kind::IPv6)
        wrong = tr("IPv6 addresses don't work for rooms yet: the games and the relay connect over IPv4. Give an IPv4 address or a "
                   "host name.");
    else if (kind == room::Kind::Bad)
        // TR: %1 is what was typed
        wrong = tr("\"%1\" isn't an address or a host name.").arg(host.toHtmlEscaped());
    else if (m_port->value() == m_relay->value())
        wrong = tr("The two ports must differ.");
    if (!wrong.isEmpty()) {
        m_hostSays->setText(wrong);
        m_pages->setCurrentWidget(m_host);
        return;
    }
    s.setValue("room/address", m_address->currentData().toString());
    if (other) s.setValue("room/public", host);
    s.setValue("room/port", m_port->value());
    s.setValue("room/relayPort", m_relay->value());
    room::Address shown{host, (quint16)m_port->value(), (quint16)m_relay->value(), keptSecret(false)};
    room::HostPlan plan{program, cfg::eamuseDir(), keyFile(), shown.port, shown.relayPort};
    QDir().mkpath(plan.data);
    m_open->setEnabled(false);
    m_hostSays->setText(tr("Opening the room…"));
    m_pages->setCurrentWidget(m_host);
    QPointer<RoomDialog> me(this);
    Room::instance().host(plan, shown, [me](const QString &why) {
        if (!me) return;
        me->m_open->setEnabled(true);
        me->m_hostSays->setText(why.toHtmlEscaped());
        me->follow();
    });
}

// ---- joining ----

void RoomDialog::showJoin() {
    if (Room::instance().in()) return follow();
    m_joinSays->clear();
    m_pages->setCurrentWidget(m_join);
}

void RoomDialog::setCode(const QString &code) { m_paste->setText(code); }

void RoomDialog::joinNow() {
    if (m_checking) return;
    room::Address where;
    QString key;
    const QString code = m_paste->text().trimmed();
    if (!code.isEmpty() || m_byAddress->text().trimmed().isEmpty()) {
        if (const room::Problem p = room::decode(code, &where); p != room::Problem::None) {
            m_joinSays->setText(problemText((int)p).toHtmlEscaped());
            return;
        }
        key = room::keyOf(where.secret);
    } else {   // typed by hand: host[:port] ([v6]:port), the relay's port, the key
        const QString a = m_byAddress->text().trimmed();
        static const QRegularExpression hostPort(R"(^(?:\[([^\]]+)\]|([^:\s]+))(?::(\d{1,5}))?$)");
        const auto m = hostPort.match(a);
        where.host = m.hasMatch() ? (m.captured(1).isEmpty() ? m.captured(2) : m.captured(1)) : a;
        const int port = m.captured(3).isEmpty() ? room::kPort : m.captured(3).toInt();
        where.port = (quint16)(port >= 1 && port <= 65535 ? port : 0);
        where.relayPort = (quint16)m_byRelay->value();
        key = m_byKey->text().trimmed();
        if (!m.hasMatch() || room::kindOf(where.host) == room::Kind::Bad || where.port == 0) {
            // TR: %1 is what was typed
            m_joinSays->setText(tr("\"%1\" isn't an address: type it as 192.168.1.20:5739, or a host name and its port.").arg(a.toHtmlEscaped()));
            return;
        }
        if (!key.isEmpty() && key.size() < 12) {
            m_joinSays->setText(tr("That key is too short: a server's key has 12 characters at least."));
            return;
        }
    }
    if (room::kindOf(where.host) == room::Kind::IPv6) {
        m_joinSays->setText(tr("This room's address is an IPv6 address, which rooms don't use yet: the games connect over IPv4. "
                               "Ask the host for a code with an IPv4 address or a host name."));
        return;
    }
    m_checking = true;
    m_joinButton->setEnabled(false);
    // TR: %1 is the room's address (host:port)
    m_joinSays->setText(tr("Checking that the room at %1 answers…").arg(room::plainAddress(where).toHtmlEscaped()));
    QPointer<RoomDialog> me(this);
    new RoomReach(where, 5, [me, where, key, code](const QString &why) {
        if (!me) return;
        me->m_checking = false;
        me->m_joinButton->setEnabled(true);
        if (!why.isEmpty()) {
            me->m_joinSays->setText((why + "\n" +
                                     tr("Is the room open, and the address right? Over the internet, the host's router must forward "
                                        "the room's two TCP ports."))
                                        .toHtmlEscaped()
                                        .replace("\n", "<br>"));
            return;
        }
        if (!code.isEmpty()) cfg::settings().setValue("room/lastCode", code);
        me->m_joinSays->clear();
        Room::instance().join(where, key);
    }, this);
}
