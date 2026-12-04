// SPDX-License-Identifier: GPL-3.0-or-later
// The ee'MALL station in the launcher (docs/PLAY.md, "ee'MALL 1st Avenue"): what the chosen game's
// panel says of it (the station's card, KONAMI ID, shop, points and what is closed by design; for pop'n
// music 9 to 14 a line on what the game has to do with it), pop'n 12's and 13's "ee'MALL songs" switch
// on their Unlocks page, the station's settings, and the notices after an add and before a start.
// What it says comes from hiraku-eamuse --eemall-status (eemallstatus.h), never from a guess of the
// launcher's own; with that program missing or failing, nothing is shown.
#pragma once

#include <QCoreApplication>
#include <QDialog>
#include <QList>
#include <QObject>
#include <QProcess>
#include <QString>

#include "eemallstatus.h"

class QGroupBox;
class QMessageBox;
class QWidget;

// The status, kept, and asked again in the background (one run at a time)
class EemallWatch : public QObject {
    Q_OBJECT
public:
    explicit EemallWatch(QObject *parent = nullptr);
    ~EemallWatch() override;
    void refresh();                                       // ask again (while it runs: once more after)
    const eemall::Status &status() const { return m_status; }

    static eemall::Status readNow(int ms = 5000);        // the same, waited for (a dialog, a notice)
    static QString program();                             // hiraku-eamuse beside the launcher ("": missing)
    static QString card0();                               // Settings' card 0, as the games are given it
    static eemall::Card card0State();                     // ... as the station will take it
    static bool stationInstalled();                       // dumps/eemall/machine.txt
    // hiraku-eamuse --settings eemall / --set eemall NAME VALUE
    static QList<eemall::Setting> settings(QString *err);
    static bool set(const QString &name, const QString &value, QString *err);
signals:
    void changed();
private:
    QProcess m_proc;
    eemall::Status m_status;
    bool m_again = false;
};

// What is said, in the launcher's words
class Eemall {
    Q_DECLARE_TR_FUNCTIONS(Eemall)
public:
    // The station's part of its panel (rich text, links eemall-shop, eemall-card, eemall-card0,
    // eemall-settings): making, the shop tool running; canMake, the tool can run
    static QString stationHtml(const eemall::Status &, eemall::Card, const QString &card, bool making, bool canMake);
    // A pop'n music game's line (popn9..popn14; "" for another)
    static QString gameHtml(const QString &game, const eemall::Status &, eemall::Card, const QString &card);
    // Before the station starts from the launcher's window: worth a notice (no shop, a card it turns away)
    static bool startNoticeWanted(const eemall::Status &, eemall::Card);
    // ... the notice (not shown yet): "Start anyway" (QMessageBox::AcceptRole) or Cancel, "Don't show this again"
    static QMessageBox *startBox(QWidget *parent, const eemall::Status &, eemall::Card, const QString &card);
    // After an add that brought the station (or pop'n 12, 13 with it there): what it has now
    static QMessageBox *addedBox(QWidget *parent, const eemall::Status &, eemall::Card, const QString &card);
    // pop'n music 12's and 13's Unlocks page: the ee'MALL songs, and the switch (songs_open)
    // (null: hiraku-eamuse didn't answer)
    static QGroupBox *songsBox(const QString &game, QWidget *parent);

private:
    static QString shown(const QString &card);   // "…1234"
    static QString cardLine(eemall::Card, const QString &card);
    static QString shopLine(const eemall::Status &, bool making);
    static QString closedLine(bool shop);
    static QString creditsLine(const eemall::Status &);
};

// The station's settings (hiraku-eamuse --settings eemall), each with a plain label and a line on what
// it does; OK writes the ones changed
class StationSettingsDialog : public QDialog {
    Q_OBJECT
public:
    explicit StationSettingsDialog(QWidget *parent = nullptr);
    void accept() override;
    bool priceChanged() const { return m_priceChanged; }   // the shop is to be made again
    bool loaded() const { return !m_rows.isEmpty(); }
private:
    struct Row {
        eemall::Setting s;
        QWidget *edit;
    };
    QList<Row> m_rows;
    bool m_priceChanged = false;
};
