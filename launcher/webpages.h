// SPDX-License-Identifier: GPL-3.0-or-later
// The e-AMUSEMENT pages for this PC (docs/SERVER.md, "On your own PC"): the launcher starts
// `hiraku-server local` over the data folder of the server inside HIRAKU (<saves>/eamuse), reads the
// one-time address it prints and opens it in the default browser. The program stays the launcher's
// child: asked again, it gives another address (a line "url" on its stdin); it is told whether a game
// runs ("game on" / "game off": no card's PIN is changed then); it stops when its stdin closes (the
// launcher quitting, or gone however it went).
//
// WebPages (webpages.cpp, Qt Core only: tests/launcher/test_webpages.cpp) runs the program; the
// launcher's side (webpagesui.cpp) finds it and the pages, and opens the browser.
#pragma once

#include <QObject>
#include <QProcess>
#include <QString>
#include <QStringList>
#include <QTimer>

#include <functional>
#include <vector>

class QWidget;

namespace webpages {

// What the launcher runs: the program, the pages' folder, the data folder
struct Where {
    QString server, web, data;
    bool operator==(const Where &o) const { return server == o.server && web == o.web && data == o.data; }
};

// The program's arguments for `where`: local --data DATA --web WEB --parent
QStringList arguments(const Where &);
// The address in a line the program printed ("": none in it)
QString addressIn(const QString &line);

// --- the launcher's side (webpagesui.cpp)

// The launcher's: hiraku-server beside it, the pages' folder (web beside it, ../share/hiraku-server/web,
// or the checkout's web/), the data folder of the server inside HIRAKU (cfg::eamuseDir)
Where where();
// What is missing for it, in a sentence for the player ("": nothing)
QString missing(const Where &);
// A line for beside the button (rich text): what the pages show; when Settings names another server
// (serverUrl: eamuse/url) that the games use instead, that those pages are that server's; with a save
// folder of the player's own (paths/nvram), that each game keeps its own data there. (A game given a
// server of its own, Game > e-AMUSEMENT server… (room.h, serverFor), keeps its data on that server:
// these pages are always the server inside HIRAKU's, whatever one game or Settings names.)
QString note(const QString &serverUrl, bool ownSaveFolder);
// Starts it (or asks the running one) and opens the address in the default browser; a message box
// over `parent` if it can't. HK_WEBPAGES_PRINT=1 (tests): the address printed on stdout, no browser.
// `page`: the pages' own place to open at (admin/cards?card=NUMBER: a card's page), "" their home
void open(QWidget *parent, const QString &page = QString());

}  // namespace webpages

class WebPages : public QObject {
    Q_OBJECT
public:
    static WebPages &instance();
    ~WebPages() override;

    using Done = std::function<void(const QString &url, const QString &error)>;
    // A one-time address of the pages for `where`: the running program's when it runs for the same,
    // else a new one started. done once, with the address or (url "") why not
    void address(const webpages::Where &, Done done);
    void setGameRunning(bool);
    // Its stdin closed, so it stops; killed if it hasn't within three seconds
    void stop();
    bool running() const { return m_proc.state() != QProcess::NotRunning; }
    qint64 processId() const { return running() ? m_proc.processId() : 0; }

private:
    WebPages();
    void said();
    void failAll(const QString &why);
    void tell(const QByteArray &line);

    QProcess m_proc;
    webpages::Where m_where;
    QByteArray m_out;
    QString m_err;
    std::vector<Done> m_waiting;
    QTimer m_timeout;
    bool m_game = false;
    bool m_stopping = false;
};
