// SPDX-License-Identifier: GPL-3.0-or-later
#include "config.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QSaveFile>
#include <QRegularExpression>
#include <QStandardPaths>

#include <algorithm>

#ifndef Q_OS_WIN
#include <unistd.h>
#endif

#ifndef HK_ROOT
#define HK_ROOT "."
#endif

namespace cfg {

namespace {
// The root found without the settings (which may live in it): $HIRAKU_ROOT, else the checkout the
// launcher was built from (HK_ROOT; "" in a release's launcher, which knows no checkout), else the
// launcher's folder or its parent (a copied build, a package).
QString foundRoot() {
    QString env = qEnvironmentVariable("HIRAKU_ROOT");
    if (!env.isEmpty() && QDir(env + "/games").exists()) return env;
    const QString builtIn = QString(HK_ROOT);
    if (!builtIn.isEmpty() && QDir(builtIn + "/dumps").exists()) return builtIn;
    QDir app(QCoreApplication::applicationDirPath());
    if (app.exists("dumps")) return app.absolutePath();
    if (app.cdUp() && app.exists("dumps")) return app.absolutePath();
    if (!builtIn.isEmpty()) return builtIn;
    return app.absolutePath();   // (a package whose dumps/ is gone: still the folder above bin/)
}

// A portable install's folder, or "": the launcher's own folder or its parent when it holds a
// folder `user` (first: a package built on this PC must not take the checkout it came from),
// else the root above when it does
QString portableRoot() {
    static const QString r = [] {
        QDir app(QCoreApplication::applicationDirPath());
        if (app.exists("user") && app.exists("games")) return app.absolutePath();
        if (app.cdUp() && app.exists("user") && app.exists("games")) return app.absolutePath();
        QDir f(foundRoot());
        return f.exists("user") ? f.absolutePath() : QString();
    }();
    return r;
}
}  // namespace

bool portable() { return !portableRoot().isEmpty(); }

QString configDir() {
    if (portable()) return portableRoot() + "/user/config";
    return QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + "/hiraku";
}

QSettings &settings() {
    static QSettings s(configDir() + "/launcher.ini", QSettings::IniFormat);
    return s;
}

QString rootDir() {
    // a portable install is its own root, wherever it was moved. Otherwise the setting, else as
    // the game binaries find theirs (foundRoot). A setting without games/ is skipped: one left
    // from another copy of HIRAKU (an older package moved or deleted) would show an empty list.
    if (portable()) return portableRoot();
    QString r = settings().value("paths/root").toString();
    if (!r.isEmpty() && QDir(r + "/games").exists()) return r;
    return foundRoot();
}

QString binDir() {
    QString b = settings().value("paths/bin").toString();
    return b.isEmpty() ? QCoreApplication::applicationDirPath() : b;
}

QString nvramBase() { return settings().value("paths/nvram").toString(); }

QString nvramDir(const QString &game) {
    QString base = nvramBase();
    if (base.isEmpty())
        base = portable() ? portableRoot() + "/user/data"
                          : QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + "/hiraku";
    return base + "/" + game;
}

QString modsDir(const QString &game) {
    QString base = nvramBase();
    if (base.isEmpty())
        base = portable() ? portableRoot() + "/user/data"
                          : QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + "/hiraku";
    return base + "/mods/" + game;
}

QString bundledModsDir(const QString &game) { return rootDir() + "/games/" + game + "/mods"; }

// the saves' folder, whichever it is
static QString dataBase() {
    QString base = nvramBase();
    if (base.isEmpty())
        base = portable() ? portableRoot() + "/user/data"
                          : QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + "/hiraku";
    return base;
}

QString logsDir() { return dataBase() + "/logs"; }
QString eamuseDir() { return dataBase() + "/eamuse"; }
QString menuPicturesDir() { return dataBase() + "/menu-pictures"; }
QString recordingsDir() { return dataBase() + "/recordings"; }
QString screenshotsDir() { return dataBase() + "/screenshots"; }
QString musicDir() { return dataBase() + "/music"; }

QString modPath(const QString &game, const QString &mod) {
    // the game's own (the player's, then HIRAKU's), then those for every game (docs/MODS.md)
    for (const QString &dir : {modsDir(game), bundledModsDir(game), modsDir(kAnyGame), bundledModsDir(kAnyGame)})
        if (QFileInfo(dir + "/" + mod).isDir()) return dir + "/" + mod;
    return bundledModsDir(game) + "/" + mod;
}

bool modForAnyGame(const QString &game, const QString &mod) {
    const QString path = modPath(game, mod);
    return path.startsWith(modsDir(kAnyGame) + "/") || path.startsWith(bundledModsDir(kAnyGame) + "/");
}

// (the runtime's own data folder, hk::user_data_dir, as modSettingsFile's: a game started on its own
// finds it there too)
QString cacheDir() {
    return (portable() ? portableRoot() + "/user/data" : QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + "/hiraku") + "/cache";
}

QStringList defaultMods(const QString &game) {
    // (the top of games/<game>/game.toml, before its first [table]: default_mods = ["a", "b"])
    QStringList named;
    QFile f(rootDir() + "/games/" + game + "/game.toml");
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) return named;
    static const QRegularExpression key(R"(^\s*default_mods\s*=\s*\[([^\]]*)\])"), name(R"re("([^"]*)")re");
    while (!f.atEnd()) {
        const QString line = QString::fromUtf8(f.readLine());
        if (line.trimmed().startsWith('[')) break;
        if (auto m = key.match(line); m.hasMatch())
            for (auto it = name.globalMatch(m.captured(1)); it.hasNext();) named << it.next().captured(1);
    }
    QStringList mods;
    for (const QString &m : named)
        if (!m.isEmpty() && QFileInfo(bundledModsDir(game) + "/" + m + "/mod.toml").isFile() && !QFileInfo(modsDir(game) + "/" + m).isDir()) mods << m;
    return mods;
}

QStringList modsOn(const QString &game) {
    QStringList on;   // the ones still there
    for (const QString &m : settings().value("mods/" + game).toStringList())
        if (QFileInfo(modPath(game, m)).isDir()) on << m;
    const QStringList off = settings().value("modsOff/" + game).toStringList();
    for (const QString &m : defaultMods(game))
        if (!on.contains(m) && !off.contains(m)) on << m;
    return on;
}

void setModsOn(const QString &game, const QStringList &mods) {
    if (mods.isEmpty()) settings().remove("mods/" + game);
    else settings().setValue("mods/" + game, mods);
    // the default mods left out: turned off (until ticked again)
    const QStringList defaults = defaultMods(game);
    QStringList off;
    for (const QString &m : settings().value("modsOff/" + game).toStringList())
        if (!defaults.contains(m)) off << m;
    for (const QString &m : defaults)
        if (!mods.contains(m)) off << m;
    if (off.isEmpty()) settings().remove("modsOff/" + game);
    else settings().setValue("modsOff/" + game, off);
}

QString saveDir(const QString &game) {
    const QStringList on = modsOn(game);
    if (on.isEmpty()) return nvramDir(game);
    QString name = game;
    // (a mod for every game changes nothing of the game's: it keeps the game's own saves. So does a
    // fix the game comes with, its default mods: on or turned off, the same saves)
    const QStringList defaults = defaultMods(game);
    for (QString m : on)
        if (!modForAnyGame(game, m) && !defaults.contains(m)) name += "+" + m.replace(QRegularExpression("[^A-Za-z0-9_.-]"), "_");
    if (name == game) return nvramDir(game);
    return QFileInfo(nvramDir(game)).path() + "/" + name;
}

QString nvramArgument(const QString &game) {
    // (the default mods alone pass what the game had without them: nothing, or Settings' folder)
    const QStringList defaults = defaultMods(game);
    for (const QString &m : modsOn(game))
        if (!defaults.contains(m)) return saveDir(game);
    return nvramBase().isEmpty() ? QString() : nvramDir(game);
}

QString modSettingsFile(const QString &game, const QString &mod) {
    const QString base = portable() ? portableRoot() + "/user/data"
                                    : QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + "/hiraku";
    return base + "/mod-settings/" + (modForAnyGame(game, mod) ? QString(kAnyGame) : game) + "/" + mod + ".txt";
}

QString cardMediaDir(const QString &game) {
    // (as the game finds it: beside the saves when its save folder is in its default place)
    return nvramBase().isEmpty() ? QFileInfo(nvramDir(game)).path() + "/card-media" : saveDir(game) + "/cards";
}

QString controlsFile(const QString &family) { return controlsSetFile(controlsSet(family)); }
QString controlsSetFile(const QString &set) { return configDir() + "/controls/" + set + ".txt"; }

// The members of a set (beatmania, pop'n music) had a bindings file each before they shared the set's:
// the files there are joined into it, oldest first (a later line for an input replaces an earlier
// one), and the others kept as <family>.txt.old
void mergeControls() {
    for (auto &series : controlsSeries())
        for (const QString &set : series.second) {
            // (a set's file of its own is there already: its members' are theirs, kept apart. Nor
            // once the beatmania three have been set apart (the setting written, ticked or not): their
            // files are then that choice's, kept for the next time, even with no shared one yet;
            // the folders from before the shared set never had the setting)
            if (!controlsSetMembers(set).contains(set) && QFileInfo::exists(controlsFile(set))) continue;
            if (set == "beatmania" && settings().contains("controls/beatmaniaApart")) continue;
            QFileInfoList old;
            for (const QString &m : controlsSetMembers(set))
                if (QFileInfo f(configDir() + "/controls/" + m + ".txt"); f.exists()) old << f;
            if (old.isEmpty() || (old.size() == 1 && old[0].baseName() == set)) continue;
            std::sort(old.begin(), old.end(), [](auto &a, auto &b) { return a.lastModified() < b.lastModified(); });
            QByteArray text = "# HIRAKU controls for " + controlsSetName(set).toUtf8() + ", joined from ";
            for (int k = 0; k < old.size(); k++) text += (k ? ", " : "") + old[k].fileName().toUtf8();
            text += " (a later line replaces an earlier one).\n";
            for (auto &f : old) {
                QFile in(f.filePath());
                if (!in.open(QIODevice::ReadOnly)) return;
                text += "\n# from " + f.fileName().toUtf8() + "\n" + in.readAll() + "\n";
            }
            QSaveFile out(controlsFile(set));
            if (!out.open(QIODevice::WriteOnly) || out.write(text) != text.size() || !out.commit()) return;
            for (auto &f : old)
                if (f.baseName() != set) QFile::rename(f.filePath(), f.filePath() + ".old");
        }
}
QString lightsFile(const QString &family) { return configDir() + "/lights/" + family + ".txt"; }

QString lightsSocket() {
#ifdef Q_OS_WIN
    return "127.0.0.1:47817";   // Windows: TCP on this computer only (runtime/host/lights.h)
#else
    QString run = qEnvironmentVariable("XDG_RUNTIME_DIR");
    if (run.isEmpty()) return QDir::tempPath() + QString("/hiraku-lights-%1.sock").arg(getuid());
    return run + "/hiraku-lights.sock";
#endif
}

QString exeName(const QString &base) {
#ifdef Q_OS_WIN
    return base + ".exe";
#else
    return base;
#endif
}

QStringList python() {
#ifdef Q_OS_WIN
    // a package's own (tools/package-win.sh: python.org's embeddable Python in hiraku\python)
    for (const QString &d : {QCoreApplication::applicationDirPath() + "/../python", QCoreApplication::applicationDirPath() + "/python"})
        if (QFileInfo::exists(d + "/python.exe")) return {QDir::cleanPath(d + "/python.exe")};
    if (QString py = QStandardPaths::findExecutable("py"); !py.isEmpty()) return {py, "-3"};
    if (QString p = QStandardPaths::findExecutable("python"); !p.isEmpty()) return {p};
    return {};
#else
    // a release's own (tools/package.sh, HK_PYTHON_DIR: hiraku/python), else the system's
    for (const QString &d : {QCoreApplication::applicationDirPath() + "/../python", QCoreApplication::applicationDirPath() + "/python"})
        if (QFileInfo::exists(d + "/bin/python3")) return {QDir::cleanPath(d + "/bin/python3")};
    return {"python3"};
#endif
}

const QList<ShaderKey> &shaderKeys() {
    static const QList<ShaderKey> k = {
        // TR: the in-game shader settings' keys (Settings > Display): what each does to the settings box over the game
        {"show", QT_TRANSLATE_NOOP("cfg", "Show it, move it, hide it"), "key:F8"},
        {"up", QT_TRANSLATE_NOOP("cfg", "Previous setting"), "key:Up"},
        {"down", QT_TRANSLATE_NOOP("cfg", "Next setting"), "key:Down"},
        {"less", QT_TRANSLATE_NOOP("cfg", "Less"), "key:Left"},
        {"more", QT_TRANSLATE_NOOP("cfg", "More"), "key:Right"},
        {"saved", QT_TRANSLATE_NOOP("cfg", "Back to the saved value"), "key:Backspace"},
        {"default", QT_TRANSLATE_NOOP("cfg", "Back to the default"), "key:Delete"},
        {"save", QT_TRANSLATE_NOOP("cfg", "Save for all games"), "key:Return"},
        {"save_game", QT_TRANSLATE_NOOP("cfg", "Save for this game"), ""},
    };
    return k;
}

QString familyName(const QString &family) {
    if (family == "bm3") return "beatmania III";
    if (family == "popn") return "pop'n music (Firebeat)";
    if (family == "ppp") return "ParaParaParadise";
    if (family == "kbm") return "Keyboardmania";
    if (family == "djbm") return "beatmania (DJ Main)";
    if (family == "djpopn") return "pop'n music (DJ Main)";
    if (family == "djpstage") return "pop'n stage (DJ Main)";
    if (family == "ddr") return "Dance Dance Revolution (System 573)";
    if (family == "ddrsolo") return "Dance Dance Revolution Solo (System 573)";
    if (family == "ddrkids") return "Dance Dance Revolution Kids (Konami GS)";
    if (family == "pyddr") return "Dance Dance Revolution (Konami Python)";
    if (family == "dmx") return "Dance Maniax (System 573)";
    if (family == "mambo") return "Mambo a GoGo (System 573)";
    if (family == "drmn") return "DrumMania (System 573)";
    if (family == "gtrf") return "GuitarFreaks (System 573)";
    if (family == "pypopn") return "pop'n music (Konami Python)";
    if (family == "pcpopn") return "pop'n music (PC)";
    // TR: %1 is the series' name, as written ("pop'n music"): a cabinet with two screens, of the PC games
    if (family == "pcpopnhc") return QCoreApplication::translate("cfg", "%1 (PC, two screens)").arg("pop'n music");
    if (family == "iidx") return "beatmania IIDX";
    if (family == "eemall") return "ee'MALL";
    return family;
}

QList<QPair<QString, QStringList>> familySeries() {
    return {{"beatmania", {"djbm", "iidx", "bm3"}},
            {"pop'n music", {"djpopn", "popn", "pypopn", "pcpopn", "pcpopnhc", "djpstage"}},
            {QCoreApplication::translate("cfg", "Other games"), {"ddr", "ddrsolo", "ddrkids", "pyddr", "dmx", "drmn", "gtrf", "kbm", "mambo", "ppp", "eemall"}}};
}

bool isBeatmania(const QString &family) { return family == "djbm" || family == "iidx" || family == "bm3"; }

bool beatmaniaApart() { return settings().value("controls/beatmaniaApart", false).toBool(); }

// Each its own: a member without a file of its own starts from the shared one (and its controllers'
// layouts from the shared ones). Together again: the shared file as it was; the members' stay
// where they are for the next time.
void setBeatmaniaApart(bool apart) {
    if (apart) {
        const QString dir = configDir() + "/controls";
        for (const QString &m : {QString("djbm"), QString("iidx"), QString("bm3")}) {
            if (!QFileInfo::exists(dir + "/" + m + ".txt") && QFileInfo::exists(dir + "/beatmania.txt"))
                QFile::copy(dir + "/beatmania.txt", dir + "/" + m + ".txt");
            QDir from(dir + "/layouts/beatmania");
            for (const QString &f : from.entryList(QDir::Files)) {
                QDir().mkpath(dir + "/layouts/" + m);
                if (!QFileInfo::exists(dir + "/layouts/" + m + "/" + f)) QFile::copy(from.filePath(f), dir + "/layouts/" + m + "/" + f);
            }
        }
    }
    settings().setValue("controls/beatmaniaApart", apart);
}

QString controlsSet(const QString &family) { return controlsSet(family, beatmaniaApart()); }

QString controlsSet(const QString &family, bool apart) {
    if (isBeatmania(family)) return apart ? family : "beatmania";
    if (family == "djpopn" || family == "pypopn" || family == "pcpopn" || family == "pcpopnhc") return "popn";
    return family;
}

bool sameCabinet(const QString &a, const QString &b) {
    return (isBeatmania(a) && isBeatmania(b)) || controlsSet(a) == controlsSet(b);
}

// The first member's table gives the order (IIDX: the seven keys together)
QStringList controlsSetMembers(const QString &set) {
    if (set == "beatmania") return {"iidx", "djbm", "bm3"};
    if (set == "popn") return {"djpopn", "popn", "pypopn", "pcpopn", "pcpopnhc"};
    return {set};
}

QString controlsSetName(const QString &set) {
    if (set == "beatmania") return "beatmania";
    if (set == "popn") return "pop'n music";
    return familyName(set);
}

QString controlsMemberName(const QString &family) {
    if (family == "djbm" || family == "djpopn") return "DJ Main";
    if (family == "iidx") return "IIDX";
    if (family == "bm3") return "beatmania III";
    if (family == "popn") return "Firebeat";
    if (family == "pypopn") return "Konami Python";
    if (family == "pcpopn" || family == "pcpopnhc") return "PC";
    return familyName(family);
}

QList<QPair<QString, QStringList>> controlsSeries() { return controlsSeries(beatmaniaApart()); }

QList<QPair<QString, QStringList>> controlsSeries(bool apart) {
    const QStringList bm = apart ? QStringList{"djbm", "iidx", "bm3"} : QStringList{"beatmania"};
    return {{"", bm + QStringList{"popn", "djpstage", "ddr", "ddrsolo", "ddrkids", "pyddr", "dmx", "drmn", "gtrf", "kbm", "mambo", "ppp", "eemall"}}};
}

void ControlsEdits::setApart(bool on, const std::function<Bindings(const QString &)> &read) {
    apart = on;
    for (const QString &m : {QString("djbm"), QString("iidx"), QString("bm3")}) {
        if (!on) {   // (ticked and unticked again: nothing left to save for it)
            if (copied.contains(m) && edits.value(m) == edits.value("beatmania")) edits.remove(m), dirty.remove(m), copied.remove(m);
            continue;
        }
        // as setBeatmaniaApart() starts them: a copy of the shared file, here with the changes to it
        // not saved yet. Written at the Save as a set changed, so that what is saved is what was shown
        // (the setting may not change then, and with it nothing would be copied)
        if (edits.contains(m) || QFileInfo::exists(controlsSetFile(m))) continue;
        if (!dirty.contains("beatmania") && !QFileInfo::exists(controlsSetFile("beatmania"))) continue;
        if (!edits.contains("beatmania")) edits["beatmania"] = read("beatmania");
        edits[m] = edits.value("beatmania");
        dirty.insert(m), copied.insert(m);
    }
}

bool ControlsEdits::save(const std::function<QByteArray(const QString &, const Bindings &)> &text, QString *error) {
    bool member = false;
    for (const QString &set : std::as_const(dirty)) {
        QDir().mkpath(configDir() + "/controls");
        QSaveFile f(controlsSetFile(set));
        if (!f.open(QIODevice::WriteOnly | QIODevice::Text) || f.write(text(set, edits.value(set))) < 0 || !f.commit()) {
            if (error) *error = f.fileName() + ": " + f.errorString();
            return false;
        }
        member |= isBeatmania(set);
    }
    dirty.clear(), copied.clear();
    // the setting when it changed, or when one of the three's files was written with it never set (ticked,
    // changed and unticked again): mergeControls() leaves their files alone only once it has been
    if (apart != beatmaniaApart() || (member && !settings().contains("controls/beatmaniaApart"))) setBeatmaniaApart(apart);
    return true;
}

QStringList families() {
    QStringList l;
    for (auto &s : familySeries()) l += s.second;
    return l;
}

}  // namespace cfg
