// SPDX-License-Identifier: GPL-3.0-or-later
// One game's e-AMUSEMENT server (Game > e-AMUSEMENT server…; docs/EAMUSE.md, "One game on another
// server"): as in Settings, the server inside HIRAKU, or another server with its own PCBID and key.
// What is stored and which server wins over which: room.h (room::GameServer, room::serverFor).
#pragma once

#include <QDialog>

class QCheckBox;
class QDialogButtonBox;
class QLineEdit;
class QRadioButton;

class GameServerDialog : public QDialog {
    Q_OBJECT
public:
    // battlesInRooms: the game's NET TAISEN goes through a room's server (room::battles);
    // networkUnit: a System 573 game whose server is its network unit's
    GameServerDialog(const QString &game, const QString &title, bool battlesInRooms, bool networkUnit, QWidget *parent = nullptr);
    void accept() override;
    // what a game's details say of its choice (rich text, never the address), "" for "As in Settings"
    static QString summary(const QString &game);
    // ... and its status note in the list ("" for "As in Settings")
    static QString note(const QString &game);

private:
    void update();
    QString m_game;
    QRadioButton *m_asSettings, *m_inside, *m_other;
    QLineEdit *m_url, *m_pcbid, *m_key;
    QCheckBox *m_smartea;
    QDialogButtonBox *m_buttons;
};
