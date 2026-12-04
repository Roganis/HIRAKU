// SPDX-License-Identifier: GPL-3.0-or-later
#include "modsdialog.h"

#include <QDesktopServices>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QUrl>
#include <QVBoxLayout>

#include "config.h"
#include "modsettings.h"
#include "modsettingsdialog.h"

ModsDialog::Info ModsDialog::read(const QString &dir) {
    Info i;
    i.folder = QFileInfo(dir).fileName();
    QFile f(dir + "/mod.toml");
    if (!f.open(QIODevice::ReadOnly)) return i;
    for (const QByteArray &raw : f.readAll().split('\n')) {
        const QString line = QString::fromUtf8(raw).trimmed();
        if (line.startsWith("[")) break;   // the top's keys only
        const int eq = line.indexOf('=');
        if (eq < 0) continue;
        const QString key = line.left(eq).trimmed();
        QString v = line.mid(eq + 1).trimmed();
        if (!v.startsWith('"')) continue;
        v = v.mid(1, v.indexOf('"', 1) - 1);
        if (key == "name") i.name = v;
        else if (key == "version") i.version = v;
        else if (key == "description") i.description = v;
        else if (key == "game") i.game = v;
    }
    if (i.name.isEmpty()) i.name = i.folder;
    return i;
}

QString ModsDialog::summary(const QString &game) {
    QStringList names;
    for (const QString &m : cfg::modsOn(game)) names << read(cfg::modPath(game, m)).name;
    return names.join(", ");
}

ModsDialog::ModsDialog(const QString &game, const QString &title, QWidget *parent) : QDialog(parent), m_game(game) {
    // TR: %1 is the game's title
    setWindowTitle(tr("Mods for %1").arg(title));
    auto *v = new QVBoxLayout(this);
    auto *head = new QLabel(tr("Mods change the game as it runs, without changing its data. The ones ticked run, in this "
                               "order (the first one wins where two change the same thing, as with ifs_layeredfs). With "
                               "any on, the game keeps "
                               "its saves apart from the clean game's (started from a copy of them)."));
    head->setWordWrap(true);
    v->addWidget(head);
    auto *row = new QHBoxLayout;
    m_list = new QListWidget;
    row->addWidget(m_list, 1);
    auto *side = new QVBoxLayout;
    auto *up = new QPushButton(tr("Up")), *down = new QPushButton(tr("Down"));   // TR: buttons moving the chosen mod in the list
    connect(up, &QPushButton::clicked, this, [this] { move(-1); });
    connect(down, &QPushButton::clicked, this, [this] { move(1); });
    side->addWidget(up);
    side->addWidget(down);
    // the chosen mod's [[setting]]s, whether it's on or not (they're the mod's)
    m_settings = new QPushButton(tr("Settings…"));
    m_settings->setToolTip(tr("The chosen mod's settings, kept for the game's next start with it on"));
    m_settings->setEnabled(false);
    connect(m_settings, &QPushButton::clicked, this, [this] {
        const int r = m_list->currentRow();
        if (r < 0) return;
        ModSettingsDialog d(m_game, m_list->item(r)->data(Qt::UserRole).toString(), this);
        if (d.exec() == QDialog::Accepted) selected(r);
    });
    side->addSpacing(12);
    side->addWidget(m_settings);
    side->addStretch(1);
    row->addLayout(side);
    v->addLayout(row, 1);
    m_about = new QLabel;
    m_about->setWordWrap(true);
    m_about->setMinimumHeight(48);
    v->addWidget(m_about);
    connect(m_list, &QListWidget::currentRowChanged, this, &ModsDialog::selected);
    auto *bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    auto *open = bb->addButton(tr("Open the mods folder"), QDialogButtonBox::ActionRole);
    connect(open, &QPushButton::clicked, this, [this] {
        QDir().mkpath(cfg::modsDir(m_game));
        QDesktopServices::openUrl(QUrl::fromLocalFile(cfg::modsDir(m_game)));
    });
    auto *refresh = bb->addButton(tr("Look again"), QDialogButtonBox::ActionRole);   // TR: a button: read the mods folder again
    connect(refresh, &QPushButton::clicked, this, &ModsDialog::fill);
    connect(bb, &QDialogButtonBox::accepted, this, &ModsDialog::accept);
    connect(bb, &QDialogButtonBox::rejected, this, &QDialog::reject);
    v->addWidget(bb);
    resize(560, 420);
    fill();
}

// the ones on first, in their order, then the rest by name: the player's, then those that come
// with HIRAKU (a folder of the player's with the same name wins); a mod for another game is left out
void ModsDialog::fill() {
    m_list->clear();
    const QStringList on = cfg::modsOn(m_game);
    QStringList folders = on;
    // (then the mods for every game: docs/MODS.md, "Mods for every game")
    for (const QString &dir : {cfg::modsDir(m_game), cfg::bundledModsDir(m_game), cfg::modsDir(cfg::kAnyGame), cfg::bundledModsDir(cfg::kAnyGame)})
        for (const QString &f : QDir(dir).entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name))
            if (!folders.contains(f)) folders << f;   // any folder: a mod.toml, or files laid over the game's
    for (const QString &f : folders) {
        const QString path = cfg::modPath(m_game, f);
        const Info i = read(path);
        const bool any = cfg::modForAnyGame(m_game, f);
        if (any ? i.game != "*" : !i.game.isEmpty() && i.game != m_game && i.game != "*") continue;
        const bool bundled = !path.startsWith(cfg::modsDir(m_game) + "/") && !path.startsWith(cfg::modsDir(cfg::kAnyGame) + "/");
        const QString name = i.name + (i.version.isEmpty() ? "" : " " + i.version);
        // TR: a mod in the list: %1 is its name and version
        QString shown = bundled ? tr("%1  (comes with HIRAKU)").arg(name) : name + "  (" + f + ")";

        if (any) {
            // TR: a mod for every game that comes with HIRAKU, in the list: %1 its name and version
            const QString ours = tr("%1  (comes with HIRAKU, every game)");

            // TR: a mod for every game of the player's, in the list: %1 its name and version, %2 its folder
            const QString theirs = tr("%1  (%2, every game)");

            shown = bundled ? ours.arg(name) : theirs.arg(name, f);
        }
        // what it reads from outside the game, in its row too (docs/MODS.md, "Messages")
        if (ModSettings ms; ms.load(path, cfg::modSettingsFile(m_game, f)))
            for (const hk::modsettings::Messages &m : ms.messages()) {
                // TR: after a mod's name in the list: it shows Twitch chat
                const QString twitch = tr("[reads Twitch chat]");

                // TR: after a mod's name in the list: it takes messages from other programs on this PC
                const QString local = tr("[listens on this PC]");

                if (m.source == "twitch") shown += "  " + twitch;
                else if (m.source == "local" && ms.active(m)) shown += "  " + local;
            }
        auto *it = new QListWidgetItem(shown);
        it->setData(Qt::UserRole, f);
        it->setFlags(it->flags() | Qt::ItemIsUserCheckable);
        it->setCheckState(on.contains(f) ? Qt::Checked : Qt::Unchecked);
        m_list->addItem(it);
    }
    if (m_list->count() == 0)
        // TR: %1 is the mods folder's path
        m_about->setText(tr("No mods for this game yet: put each in a folder of its own in %1: its mod.toml, or the "
                            "game's files at their own paths, pictures as PNG (docs/MODS.md).").arg(cfg::modsDir(m_game)));
    else if (m_list->currentRow() < 0)
        m_list->setCurrentRow(0);
}

void ModsDialog::selected(int r) {
    if (r < 0) {
        m_about->clear();
        m_settings->setEnabled(false);
        return;
    }
    const QString folder = m_list->item(r)->data(Qt::UserRole).toString(), dir = cfg::modPath(m_game, folder);
    const Info i = read(dir);
    QString text = i.description.isEmpty() ? tr("(no description)") : i.description;
    ModSettings settings;
    QString err;
    const bool ok = settings.load(dir, cfg::modSettingsFile(m_game, folder), &err);
    // TR: %1 is why (the mod file reader's message, in English)
    if (!ok) text += "\n\n" + tr("Its mod.toml can't be read: %1").arg(err);
    // TR: %1 is the mod's settings and their values, "name: value, name: value"
    else if (!settings.empty()) text += "\n\n" + tr("Settings: %1").arg(settings.summary());
    // what it reads from outside the game: HIRAKU connects for it while the game runs with it on
    if (ok)
        for (const hk::modsettings::Messages &m : settings.messages()) {
            const QString channel = settings.channel(m);
            if (m.source == "local" && settings.active(m))
                // TR: a mod that takes messages from other programs on this PC: %1 the port
                text += "\n\n" + tr("Takes messages from other programs on this PC: they send them to 127.0.0.1, port %1 (nothing from "
                                     "other computers or from web pages).").arg(settings.port(m));
            if (m.source == "twitch")
                text += "\n\n" + (channel.isEmpty()
                                       // TR: a mod that shows Twitch chat, no channel set yet
                                       ? tr("Reads Twitch chat: no channel set yet (Settings…).")
                                       // TR: a mod that shows Twitch chat: %1 the channel's name
                                       : tr("Reads Twitch chat: the channel %1. While the game runs with it on, HIRAKU connects to Twitch's "
                                            "chat server as an anonymous reader (no account, nothing sent but the channel's name).").arg(channel));
        }
    // TR: a mod for every game: it doesn't change the game, so the game's saves are its own
    if (ok && cfg::modForAnyGame(m_game, folder)) text += "\n\n" + tr("A mod for every game: it changes nothing of the game's, which keeps its own saves.");
    m_about->setText(text);
    m_settings->setEnabled(!ok || !settings.empty());   // (refused: the panel says why)
}

void ModsDialog::move(int by) {
    const int r = m_list->currentRow(), to = r + by;
    if (r < 0 || to < 0 || to >= m_list->count()) return;
    QListWidgetItem *it = m_list->takeItem(r);
    m_list->insertItem(to, it);
    m_list->setCurrentRow(to);
}

void ModsDialog::accept() {
    QStringList on;
    for (int r = 0; r < m_list->count(); r++)
        if (m_list->item(r)->checkState() == Qt::Checked) on << m_list->item(r)->data(Qt::UserRole).toString();
    cfg::setModsOn(m_game, on);
    QDialog::accept();
}
