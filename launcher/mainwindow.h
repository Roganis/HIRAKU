// SPDX-License-Identifier: GPL-3.0-or-later
// The game list: pick a game, play it; controls, lights and settings.
#pragma once

#include <QHash>
#include <QJsonObject>
#include <QMainWindow>
#include <QProcess>
#include <QElapsedTimer>
#include <QTimer>

#include "gamemenu.h"
#include "games.h"

class QAction;
class QDockWidget;
class QFile;
class QLabel;
class QLineEdit;
class QMenu;
class QStackedWidget;
class QPlainTextEdit;
class QToolButton;
class QTreeWidget;
class QTreeWidgetItem;
class UpdateCheck;
class GameCards;
class GameHead;
struct Card;
class MusicPlayer;
class EemallWatch;
namespace eemall { struct Status; }
class RoomDialog;

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    MainWindow();
    ~MainWindow() override;
    void play(const QString &id);
    // A NET TAISEN room from the command line (hiraku --host-room / --join-room: a cabinet's shortcut):
    // hosted with the room's saved choices, or joined with a code; then `game` started in it, if one
    // is named. The host's code is printed ("room: CODE") for whoever started it
    void hostRoom(const QString &game);
    void joinRoom(const QString &code, const QString &game);
    // the game menu, opening on that game (the one just left); `notice` is said in it first
    void openMenu(const QString &left, const QString &notice = QString());
    QString lastGame() const;
    // ingest a game's files (tools/ingest.py): ROM sets, CHDs, images, folders
    void addGameFiles(const QStringList &paths);
    void setEcho(bool on) { m_echo = on; }   // the log on stderr too (hiraku --add from a terminal)
protected:
    void closeEvent(QCloseEvent *e) override;
    void resizeEvent(QResizeEvent *e) override;   // a small window (640x480): the Details panel a share of it
    void changeEvent(QEvent *e) override;         // the desktop's colours changed (night mode): the icons again
    QRgb m_iconInk = 0;                           // the text colour the icons were last drawn in
    bool m_narrow = false;
    void dragEnterEvent(QDragEnterEvent *e) override;
    void dropEvent(QDropEvent *e) override;
    bool eventFilter(QObject *o, QEvent *e) override;   // the keys typed in the window (secretKeys)
private:
    void secretKeys(int key);   // ↑↑↓↓←→←→ B A: the AVS2 PC games listed, or hidden again
    void refresh();
    void themeChanged();   // View > Look: what the launcher paints itself, again (theme.h)
    void applyFilter();
    void updateActions();
    void showDetails();
    const Game *selected() const;
    QList<QTreeWidgetItem *> gameItems() const;   // the list's games (not their series' and systems' rows)
    QTreeWidgetItem *itemFor(const QString &id) const;
    void selectGame(QTreeWidgetItem *it);         // ... with its series opened to show it
    const Game *find(const QString &id) const;
    void nvidiaNotice(const Game &g);
    bool wineMissing(const Game &g);    // a PC game on Linux without Wine: told how to get it   // the PC games on Windows: NVIDIA's present method, told (nvidia.h)
    QStringList arguments(const Game &g) const;
    void stop();
    void contextMenu(const QPoint &pos);
    void fillGameMenu(QMenu *menu, const Game &g);   // the game's menu: the Game menu, and right-click
    void refreshStatuses();                          // the Status column (first boot, mods...)
    void gameChanged();                              // ... and the details, after a change to the game's setup
    void showEmpty();                                // no game added: the list's place says how to add one
    void fillCards();                                // the cards (gamecards.h): the list's games shown, as it has them
    void showAsCards(bool on);                       // View > Cards / List (ui/view)
    void placeMusic(bool bar);                       // ... the music as a bar along the bottom, or its panel
    void exitReport(const QString &title, int code, QProcess::ExitStatus st);   // why a game stopped, and its log
    void controls(const QString &family);   // the Controls dialog, which can end by starting a game to try them
    void log(const QString &text);
    void convertRecordings();   // File > Convert recordings for sharing (recording.h)

    QList<Game> m_games;
    QTreeWidget *m_list;
    QStackedWidget *m_listStack;   // the list, the page shown while no game is added, or the cards
    GameCards *m_cards;            // the games as cards: the list stays the one picked from, behind them
    GameHead *m_head;              // ... and the chosen one large, over its details
    Card cardOf(const Game &g) const;
    QAction *m_asCards, *m_asList;
    QList<QAction *> m_looks;      // View > Look's, in theme::Look's order
    QWidget *m_detailsPane;        // the details beside the list (in m_detailsDock; hidden with that page)
    QStringList m_collapsed;     // the series and systems the player closed (ui/collapsed)
    bool m_arranging = false;    // the list being filled or filtered: not the player opening a series
    int m_secret = 0;            // how far into secretKeys' sequence the last keys were
    QLabel *m_details;
    QLineEdit *m_filter;
    QPlainTextEdit *m_log;
    MusicPlayer *m_music;          // the music (music.h), in its dock under the details and the log
    QDockWidget *m_musicDock;
    QFile *m_runLog = nullptr;   // the running game's log file (cfg::logsDir): what the log pane gets
    QString m_lastRunLog;        // ... its path, kept after the game ends
    QString m_runOutput;         // the running game's output (its tail), for why it stopped
    void openRunLog(const QString &game);
    void closeRunLog();
    QDockWidget *m_logDock;
    QDockWidget *m_detailsDock;    // the game's details, beside the list
    static constexpr int kLayout = 1;   // saveState's version: 1, the details and log beside the list
    QAction *m_play, *m_stop, *m_controls, *m_lights, *m_showAll;
    QToolButton *m_logo;
    int m_logoH = 0;
    QProcess m_proc;
    QProcess m_ingest;                // tools/ingest.py, one batch at a time
    QList<QStringList> m_ingestQueue;
    QString m_ingestOutput;
    void startIngest();
    QString askPlace(const QStringList &paths);   // move, stay, "" (no question: a BIOS or keys), or "cancel"
    // the details' list of the game's files (tools/checklist.py): in the background, kept by game
    QProcess m_files;
    QString m_filesGame;              // the game it runs for
    bool m_filesBig = false;          // ... hashing the big files too
    QHash<QString, QJsonObject> m_fileLists;
    QProcess m_shop;                  // tools/eemall_catalogue.py --if-stale: the ee'MALL station's shop, as the launcher starts
    void makeShop(bool again);        // ... run (again: made whether stale or not), its outcome in the log
    // ... at another price than the setting's (one changed in the web pages, hiraku-eamuse --set): made
    // again as the status shows it, and before the station starts (eemall::shopPriceCall)
    QString m_shopPriceRun;           // the call the tool last ran for (never twice for the same)
    QString shopPriceRun(const eemall::Status &st, const QString &when);   // started (or running already): the log's line
    QString m_startAfterShop;         // the station, started once the shop is made (or after a time)
    int m_shopWaits = 0;              // (each wait's time limit its own)
    bool m_shopWaited = false;        // play(): the wait is over, start now
    QString m_shopNote;               // ... and what the log says of it (the log is emptied as a game starts)
    // The ee'MALL station (eemall.h): its state, asked in the background, for the station's panel and
    // pop'n music 9 to 14's line; its settings; the notice before it starts from the window
    EemallWatch *m_eemall;
    QString eemallHtml(const Game &g) const;
    void stationSettings();
    void playChosen(const QString &id);   // play(), started from the launcher's window: a notice first where one is due
    QAction *m_settingsAct = nullptr;     // File > Settings (the station's panel opens it at card 0)
    // NET TAISEN rooms (room.h): their window, opened on a page (0 its own, 1 host, 2 join), the
    // status bar's word on the room, and the chosen game's line about it
    RoomDialog *m_roomDialog = nullptr;
    QLabel *m_roomLabel = nullptr;
    void openRoom(int page);
    void roomChanged();
    QString roomHtml(const Game &g) const;
    void checkFiles(const QString &id, bool big);
    QString filesHtml(const Game &g);
    QString m_running;          // game id, while one runs
    // The game menu (gamemenu.h; runtime/menu/menu.h): a list of the games driven by the cabinet's
    // own controls, shown when a game was left by its 10-key's 5, 7 and 3, or at the launcher's
    // start (Settings > General, or hiraku --menu). The game it gives is started; closed with
    // none, the launcher's window is back
    QProcess m_menu;
    QString m_menuList, m_menuChoice;   // the files it reads and writes
    QString m_menuFont, m_menuLogo;     // ... and its text's fonts and HIRAKU's name, drawn for it (menufont.h)
    // The boxes over a game's picture in the launcher's look (runtime/host/uibox.h): their fonts
    // and icons, and HIRAKU's name, drawn for this screen once a run of the launcher; told to each
    // game (HK_UI_*) with the look
    void boxLook(QProcessEnvironment &env);
    QString m_boxFont, m_boxLogo;
    double m_boxScale = 0;
    QList<int> m_order;                 // m_games in the list's order (refresh)
    // Black over each screen while one full-screen program gives way to the next (gamemenu::CoverPlan
    // says where, cover.h puts it there)
    QList<QWidget *> m_covers;
    gamemenu::CoverPlan m_coverPlan;
    quint64 m_coverTops = 0;            // counts the times it went on top (coverTo's fallback timer)
    QTimer m_coverRetry;                // under a program whose window isn't there yet: tried again
    QElapsedTimer m_coverUnderSince;    // ... since
    QByteArray m_procLine, m_menuLine;  // a line of the programs' output not ended yet
    QString m_menuSaid;                 // the menu's output, for its log
    bool m_fromMenu = false;            // the game running was chosen in the menu: it goes back there when it ends
    bool m_choosing = false;            // play() is starting the game chosen in the menu
    void menuClosed(int code, QProcess::ExitStatus st);
    void cover(bool on);                // on: on top (a program left for the next), off: down (the launcher's window is back)
    void coverTo(gamemenu::Cover at);   // ... where the plan says
    void coverSaid(QByteArray &partial, const QByteArray &more);   // a program's output, read for the plan's lines
    void planBack();                    // Windows' power plan as it was before a game (powerplan.h)
    // updates (updater.h): the bar that says a new version is out, the release it names
    void checkForUpdate(bool asked);
    void offerUpdate();
    UpdateCheck *m_check = nullptr;
    QWidget *m_updateBar = nullptr;
    QLabel *m_updateText = nullptr;
    QJsonObject m_release;
    bool m_checkAsked = false;
    bool m_updateBegun = false;
    bool m_stopping = false;
    bool m_killed = false;   // stop() ended it: it hadn't gone 5 s after being asked
    quint64 m_run = 0;       // counts the games started: stop()'s timer ends only the run it was set for
    QString m_unitInstall;      // the game whose run installs its network unit's data (hasNetworkUnit)
    bool m_echo = false;
};
