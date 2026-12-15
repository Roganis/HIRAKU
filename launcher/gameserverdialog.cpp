// SPDX-License-Identifier: GPL-3.0-or-later
#include "gameserverdialog.h"

#include <QButtonGroup>
#include <QCheckBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QRegularExpression>
#include <QRegularExpressionValidator>
#include <QVBoxLayout>

#include "config.h"
#include "room.h"

GameServerDialog::GameServerDialog(const QString &game, const QString &title, bool battlesInRooms, bool networkUnit, QWidget *parent)
    : QDialog(parent), m_game(game) {
    auto &s = cfg::settings();
    const room::GameServer now = room::gameServer(s, game);
    // TR: %1 is the game's title
    setWindowTitle(tr("e-AMUSEMENT server: %1").arg(title));
    auto *v = new QVBoxLayout(this);
    auto *about = new QLabel(tr("The e-AMUSEMENT server this game calls. Every other game keeps the one in "
                                "Settings > e-AMUSEMENT."));
    about->setWordWrap(true);
    v->addWidget(about);

    const QString settingsUrl = s.value("eamuse/url", s.value("eamuse/server")).toString().trimmed();
    // TR: %1 is Settings' server: an address, or "the server inside HIRAKU"
    m_asSettings = new QRadioButton(tr("As in Settings (now: %1)").arg(settingsUrl.isEmpty() ? tr("the server inside HIRAKU") : settingsUrl));
    m_inside = new QRadioButton(tr("The server inside HIRAKU, whatever Settings names"));
    m_other = new QRadioButton(tr("Another server:"));
    auto *group = new QButtonGroup(this);
    for (QRadioButton *b : {m_asSettings, m_inside, m_other}) {
        group->addButton(b);
        v->addWidget(b);
    }

    // the other server: as Settings' fields are
    auto *form = new QFormLayout;
    form->setContentsMargins(24, 0, 0, 0);
    m_url = new QLineEdit(now.url);
    m_url->setPlaceholderText(tr("host:port or http://host:port/path"));
    m_url->setToolTip(tr("-url: a server on the network, such as hiraku-eamuse on another PC (docs/EAMUSE3.md). "
                         "The game's e-AMUSEMENT must be ON in test mode."));
    form->addRow(tr("EA Service URL:"), m_url);
    m_smartea = new QCheckBox(tr("The server inside HIRAKU when that one doesn't answer (-smartea)"));
    m_smartea->setChecked(now.smartea);
    form->addRow("", m_smartea);
    m_pcbid = new QLineEdit(now.pcbid);
    m_pcbid->setValidator(new QRegularExpressionValidator(QRegularExpression("[0-9A-Fa-f]{0,20}"), m_pcbid));
    m_pcbid->setPlaceholderText(tr("none: the game's own"));
    m_pcbid->setToolTip(tr("-p: the cabinet's PCBID for that server, 20 hex digits: a server that only takes the cabinets "
                           "it knows tells them apart by it. Settings' PCBID is never sent to this server."));
    form->addRow(tr("PCBID:"), m_pcbid);
    m_key = new QLineEdit(now.key);
    m_key->setEchoMode(QLineEdit::PasswordEchoOnEdit);
    m_key->setPlaceholderText(tr("none (a server without a key)"));
    m_key->setToolTip(tr("The key of a hiraku-eamuse that has one (its --new-key prints it). Settings' key is never sent "
                         "to this server."));
    form->addRow(tr("Server key:"), m_key);
    v->addLayout(form);

    QStringList notes;
    if (battlesInRooms)
        notes << tr("In a NET TAISEN room, this game uses the room's server while you are in the room, whatever is chosen here.");
    if (networkUnit) notes << tr("The server is used when the e-AMUSEMENT network unit is fitted (Game menu).");
    if (!notes.isEmpty()) {
        auto *n = new QLabel(notes.join("\n"));
        n->setWordWrap(true);
        v->addWidget(n);
    }
    v->addStretch(1);

    m_buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    connect(m_buttons, &QDialogButtonBox::accepted, this, &GameServerDialog::accept);
    connect(m_buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    v->addWidget(m_buttons);

    (now.use == room::GameServer::Inside ? m_inside : now.use == room::GameServer::Other ? m_other : m_asSettings)->setChecked(true);
    for (QRadioButton *b : {m_asSettings, m_inside, m_other}) connect(b, &QRadioButton::toggled, this, &GameServerDialog::update);
    connect(m_url, &QLineEdit::textChanged, this, &GameServerDialog::update);
    connect(m_pcbid, &QLineEdit::textChanged, this, &GameServerDialog::update);
    update();
    resize(std::max(520, sizeHint().width()), sizeHint().height());
}

// The other server's fields only with it chosen; OK once it has an address (no spaces in it) and a
// PCBID whole or none
void GameServerDialog::update() {
    const bool other = m_other->isChecked();
    for (QWidget *w : std::initializer_list<QWidget *>{m_url, m_pcbid, m_key, m_smartea}) w->setEnabled(other);
    const QString url = m_url->text().trimmed(), p = m_pcbid->text().trimmed();
    static const QRegularExpression space("\\s");
    const bool ok = !other || (!url.isEmpty() && !url.contains(space) && (p.isEmpty() || p.size() == 20));
    m_buttons->button(QDialogButtonBox::Ok)->setEnabled(ok);
}

void GameServerDialog::accept() {
    room::GameServer g;
    if (m_inside->isChecked()) g.use = room::GameServer::Inside;
    else if (m_other->isChecked()) {
        g.use = room::GameServer::Other;
        g.url = m_url->text().trimmed();
        g.pcbid = m_pcbid->text().trimmed().toUpper();
        g.key = m_key->text().trimmed();
        g.smartea = m_smartea->isChecked();
    }
    room::setGameServer(cfg::settings(), m_game, g);
    QDialog::accept();
}

QString GameServerDialog::summary(const QString &game) {
    switch (room::gameServer(cfg::settings(), game).use) {
    case room::GameServer::Other: return tr("<p><b>e-AMUSEMENT:</b> its own e-AMUSEMENT server, not Settings' (Game &gt; e-AMUSEMENT server…)</p>");
    case room::GameServer::Inside:
        return tr("<p><b>e-AMUSEMENT:</b> the server inside HIRAKU, whatever Settings names (Game &gt; e-AMUSEMENT server…)</p>");
    case room::GameServer::AsSettings: break;
    }
    return {};
}

QString GameServerDialog::note(const QString &game) {
    switch (room::gameServer(cfg::settings(), game).use) {
    // TR: a game's status note in the list (no comma: notes are joined by ", ")
    case room::GameServer::Other: return tr("its own e-AMUSEMENT server");
    // TR: a game's status note in the list (no comma: notes are joined by ", ")
    case room::GameServer::Inside: return tr("the e-AMUSEMENT server inside HIRAKU");
    case room::GameServer::AsSettings: break;
    }
    return {};
}
