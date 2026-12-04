// SPDX-License-Identifier: GPL-3.0-or-later
// The NET TAISEN room's window (room.h, docs/EAMUSE.md "Rooms"): host a room or join one, the code to
// give friends, who is there, and the way out. Its pages follow the room's state: none (host or
// join), hosting's setup, hosting (the code, the plain address and key, the cabinets in the relay),
// joining (paste a code, or type an address and key), joined.
#pragma once

#include <QDialog>
#include <QList>
#include <QString>

#include "games.h"

class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QSpinBox;
class QStackedWidget;

class RoomDialog : public QDialog {
    Q_OBJECT
public:
    RoomDialog(const QList<Game> &games, QWidget *parent = nullptr);
    // The pages that the menu's actions open on (the room's own when in one)
    void showHostSetup();
    void showJoin();
    // Hosting with the setup page as it is (also --show room-hosting's)
    void openRoom();
    // A code pasted (--show room-join's picture) / the check started as Join does
    void setCode(const QString &code);
    void joinNow();

    // The games that battle in a room, among those given ("pop'n music 15 ADVENTURE, ..."), ready
    // to play first; "" none
    static QString battleGames(const QList<Game> &games, bool readyOnly, bool inShop = false);
    // What a decoding problem means, for the player
    static QString problemText(int problem);

private:
    void follow();          // the page of the room's state, its texts
    void hostedTexts();
    QWidget *startPage();
    QWidget *hostPage();
    QWidget *hostingPage();
    QWidget *joinPage();
    QWidget *joinedPage();
    QString gamesLine() const;

    QList<Game> m_games;
    QStackedWidget *m_pages;
    QWidget *m_start, *m_host, *m_hosting, *m_join, *m_joined;
    QLabel *m_startSays;   // why the room ended, when it ended by itself (its server stopped)
    // hosting's setup
    QComboBox *m_address;
    QLineEdit *m_public;
    QSpinBox *m_port, *m_relay;
    QLabel *m_hostSays;
    QPushButton *m_open;
    // hosting
    QLineEdit *m_code;
    QLabel *m_plain, *m_count, *m_hostingGames, *m_forward;
    // joining
    QLineEdit *m_paste, *m_byAddress, *m_byKey;
    QSpinBox *m_byRelay;
    QLabel *m_joinSays;
    QPushButton *m_joinButton;
    // joined
    QLabel *m_joinedWhere, *m_joinedGames;
    bool m_checking = false;
};
