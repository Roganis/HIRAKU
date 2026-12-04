// SPDX-License-Identifier: GPL-3.0-or-later
// Where the launcher finds things and keeps its settings.
//   ~/.config/hiraku/launcher.ini        settings
//   ~/.config/hiraku/controls/<set>.txt  bindings files (runtime/host/input.h), one per controls set
//   ~/.config/hiraku/lights/<family>.txt    lights files (runtime/host/lights.h)
// In a portable install (a HIRAKU folder holding a folder `user`: runtime/shell/userdir.h) these
// are in user/config instead, and the saves in user/data: the folder is the whole install.
#pragma once

#include <QMap>
#include <QSet>
#include <QSettings>
#include <QString>
#include <QStringList>

#include <functional>

namespace cfg {

QSettings &settings();
QString configDir();
bool portable();                            // a portable install: settings and saves in rootDir()/user
QString rootDir();                         // the HIRAKU checkout: games/, dumps/
QString binDir();                          // where hiraku-<game> executables are
QString nvramBase();                       // "" = the runtime's default (~/.local/share/hiraku, or user/data)
QString nvramDir(const QString &game);     // where the game's NVRAM is (or will be)
// Mods (docs/MODS.md): their folder for a game (<saves>/mods/<game>), the ones on, in order
// (folder names), and where the game's saves are with them on: a folder of their own,
// <game>+<mod>+<mod>, apart from the clean game's (nvramDir)
QString modsDir(const QString &game);         // the player's mods: <saves>/mods/<game>
QString bundledModsDir(const QString &game);  // the ones that come with HIRAKU: games/<game>/mods
QString modPath(const QString &game, const QString &mod);   // the player's, else the bundled one, else one for every game
// Mods for every game (game = "*": docs/MODS.md "Mods for every game"): in a folder named so where a
// game's would be (<saves>/mods/all, games/all/mods), listed under every game's Mods; they keep the
// game's own saves (saveDir) and their settings once for all games (modSettingsFile)
constexpr const char *kAnyGame = "all";
bool modForAnyGame(const QString &game, const QString &mod);
// The launcher's files made for the games and kept (the mods' scripts' font): <data>/cache
QString cacheDir();
// A game's default mods (its game.toml's top-level default_mods: fixes, docs/MODS.md "Mods on by
// default"): those of games/<game>/mods it names whose mod.toml is there, while the player has no
// folder of that name (theirs is then an ordinary mod). On unless the player unticked them (the
// settings' modsOff/<game>), and they keep the game's own saves (saveDir), as a mod for every game does
QStringList defaultMods(const QString &game);
// the mods on: the player's choice in its order, then the default mods neither in it nor turned off.
// setModsOn keeps the choice, and each default mod left out of it as turned off (ticked: on again)
QStringList modsOn(const QString &game);
void setModsOn(const QString &game, const QStringList &mods);
QString saveDir(const QString &game);
// the game's --nvram (the launcher's arguments), "" for none: the mods' saves when a mod the player
// chose is on (saveDir), else the game's own folder when Settings names a saves folder
QString nvramArgument(const QString &game);
// A mod's settings (its [[setting]]s' values, its actions' bindings), as the game keeps them:
// <data>/mod-settings/<game>/<mod folder>.txt, <data> the runtime's own (hk::user_data_dir: the
// portable package's user/data, else the system's), whatever Settings' save folder is
QString modSettingsFile(const QString &game, const QString &mod);
// The e-AMUSEMENT cards' own floppy disks and memory cards (--card-media, runtime/shell/cardmedia.h):
// a folder a card, <saves>/card-media/NUMBER, or with Settings' save folder <it>/<game>/cards/NUMBER
QString cardMediaDir(const QString &game);
// The last runs' logs (the launcher's log pane, a file a run: <yyyyMMdd-HHmmss>-<game>.log), beside
// the saves: <data>/logs. The launcher keeps the newest kRunLogs.
QString logsDir();
// The data folder of the server inside HIRAKU that the games share in the saves' default places
// (<data>/eamuse: pop'n music 9-18, the PC games; docs/EAMUSE3.md): the launcher's e-AMUSEMENT pages
// (launcher/webpages.h) show it
QString eamuseDir();
// The games' pictures for the game menu, beside the saves: <data>/menu-pictures. The player's own are
// <id>.png (.jpg, .bmp); auto/ holds what HIRAKU made (a title screen a run kept, runtime/host/menupic.h,
// and the player's own as the menu reads them)
QString menuPicturesDir();
QString recordingsDir();                    // the games' video recordings (F6: --record-folder; runtime/host/record.h)
QString screenshotsDir();                   // the games' screenshots (F5: --screenshot-folder; runtime/host/screenshot.h)
// The launcher's music (launcher/music.h) when Settings > Audio names no folder: <data>/music
QString musicDir();
constexpr int kRunLogs = 10;
QString controlsFile(const QString &family);  // the family's controls set's file
QString controlsSetFile(const QString &set);  // a set's file, the beatmania three's whether apart or not
void mergeControls();                       // once: a set's members' old files joined into the set's
QString lightsFile(const QString &family);
QString lightsSocket();                    // $XDG_RUNTIME_DIR/hiraku-lights.sock; on Windows 127.0.0.1:PORT
QString exeName(const QString &base);      // a program's file name: base, or base.exe on Windows
// Python 3 for tools/*.py: the program and the arguments before the script's ("python3"; on
// Windows the package's own python\python.exe, else the "py -3" launcher, else "python"). Empty
// if there's none.
QStringList python();

QString familyName(const QString &family); // "pop'n music"
// The in-game shader settings' controls (runtime/host/shaderview.h): their actions, in order,
// each with its label and its default binding ("" none); the launcher's own are
// shaderKeys/<action> (absent: the default), passed on as --shader-key ACTION=BINDING
struct ShaderKey { const char *action, *label, *binding; };
const QList<ShaderKey> &shaderKeys();
QList<QPair<QString, QStringList>> familySeries();   // ("beatmania", {djbm, iidx, bm3}), ...
QStringList families();                    // every family, in familySeries() order

// Families whose cabinets differ only in extras share their controls: one bindings file, and each
// game ignores the inputs it doesn't have (beatmania: IIDX's keys 6 and 7, III's foot pedal;
// pop'n music: DJ Main's reset switch, Python's 10-key)
bool isBeatmania(const QString &family);             // djbm, iidx, bm3
bool beatmaniaApart();                              // the three have a controls set each (else one, "beatmania")
void setBeatmaniaApart(bool apart);                 // ... a new one started from the shared file
QString controlsSet(const QString &family);          // djbm, iidx, bm3 -> beatmania; djpopn, pypopn -> popn
QString controlsSet(const QString &family, bool apart);   // ... the beatmania three apart or not, as given
// Two families played on one cabinet (the game menu's "games that fit"): the same controls set, or
// two of the beatmania three, whose sets may be apart while the cabinet is still the one
bool sameCabinet(const QString &a, const QString &b);
QStringList controlsSetMembers(const QString &set);  // popn -> djpopn, popn, pypopn; ddr -> ddr
QString controlsSetName(const QString &set);         // "pop'n music"
QString controlsMemberName(const QString &family);   // within its set: "IIDX", "Konami Python"
QList<QPair<QString, QStringList>> controlsSeries(); // the sets, as familySeries() (one list, no header)
QList<QPair<QString, QStringList>> controlsSeries(bool apart);

// The Controls dialog's sets as it shows and edits them until its Save: each set's bindings (read when
// first shown), the ones changed, and whether the beatmania three are shown apart (its tick box).
// Nothing is written before save(): the box saved every set changed so far and set the three apart
// (their files copied) the moment it was ticked, without asking, and Cancel undid neither.
struct ControlsEdits {
    using Bindings = QMap<QString, QStringList>;   // control name -> bindings
    QMap<QString, Bindings> edits;                 // set -> its bindings, once shown
    QSet<QString> dirty;                           // sets changed since the last save
    QSet<QString> copied;                          // the three's started from the shared set by setApart
    bool apart = beatmaniaApart();                 // the three shown apart, saved or not

    QString set(const QString &family) const { return controlsSet(family, apart); }
    QList<QPair<QString, QStringList>> series() const { return controlsSeries(apart); }
    bool unsaved() const { return !dirty.isEmpty() || apart != beatmaniaApart(); }
    // Ticked: each of the three without a file of its own starts from the shared set as shown here,
    // with its changes not saved yet (`read`: a set's bindings from its file, when not shown yet).
    // Unticked: the shared set again, and a copy not changed since it was started is dropped
    void setApart(bool on, const std::function<Bindings(const QString &set)> &read);
    // The sets changed, each to its own file (`text`: what is written for a set), then the setting.
    // False if a file couldn't be written (`error`: which, and why), the setting left as it was
    bool save(const std::function<QByteArray(const QString &set, const Bindings &)> &text, QString *error);
};

}  // namespace cfg
