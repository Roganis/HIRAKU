// SPDX-License-Identifier: GPL-3.0-or-later
// A game's default mods (launcher/config.h, docs/MODS.md "Mods on by default"): the mods of the game's
// own folder its game.toml names in default_mods are on with no choice saved, beside a saved one, and
// stay off once the player unticks them (on again when ticked); a player's folder of the same name is
// an ordinary mod, off until chosen; a game without default_mods is as before. And they keep the
// game's own saves: the --nvram the launcher passes and the saves' folder are those of the game
// without them (the same file minus its default_mods line), with no mods, with a mod chosen, with the
// default one unticked, with Settings' saves folder or without.
//   test_default_mods DIR SOURCE portable|home
//     DIR     made HIRAKU's root (games/ copied from SOURCE: pop'n music 3's game.toml and two of its
//             mods, beatmania's game.toml); portable: DIR/user makes it a portable install (settings
//             and saves in DIR/user). home: HOME and XDG_* in DIR (not on Windows, whose folders
//             don't follow them: there it does nothing)
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>

#include <cstdio>

#include "config.h"

static int g_failed = 0;
#define CHECK(x) \
    do { \
        if (!(x)) g_failed++, fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); \
    } while (0)
#define SAME(a, b) \
    do { \
        const QString a_ = (a), b_ = (b); \
        if (a_ != b_) g_failed++, fprintf(stderr, "FAIL %s:%d: %s = \"%s\", not \"%s\"\n", __FILE__, __LINE__, #a, qPrintable(a_), qPrintable(b_)); \
    } while (0)

static QByteArray read(const QString &path) {
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
}
static void write(const QString &path, const QByteArray &text) {
    QDir().mkpath(QFileInfo(path).path());
    QFile f(path);
    if (f.open(QIODevice::WriteOnly)) f.write(text);
}

// what the launcher passes for a game's mods and saves (launcher/mainwindow.cpp, the game's arguments)
static QStringList arguments(const QString &game) {
    QStringList a;
    for (const QString &m : cfg::modsOn(game)) a << "--mod" << cfg::modPath(game, m);
    if (const QString nv = cfg::nvramArgument(game); !nv.isEmpty()) a << "--nvram" << nv;
    return a;
}

struct Seen {
    QStringList args;
    QString saves;
};
static Seen seen(const QString &game) { return {arguments(game), cfg::saveDir(game)}; }
static void same(const Seen &after, const Seen &before, int line) {
    if (after.args != before.args || after.saves != before.saves) {
        g_failed++;
        fprintf(stderr, "FAIL %s:%d: with the default mod [%s] saves %s; without it [%s] saves %s\n", __FILE__, line,
                qPrintable(after.args.join(' ')), qPrintable(after.saves), qPrintable(before.args.join(' ')), qPrintable(before.saves));
    }
}

int main(int argc, char **argv) {
    if (argc < 4) return 2;
    const QString root = QDir(QString::fromLocal8Bit(argv[1])).absolutePath(), source = QString::fromLocal8Bit(argv[2]);
    const bool portable = QByteArray(argv[3]) == "portable";
#ifdef Q_OS_WIN
    if (!portable) {
        printf("default mods (home): not on Windows (its folders don't follow HOME)\n");
        return 0;
    }
#endif
    QDir(root).removeRecursively();
    const QString hk = root + "/hk";
    // pop'n music 3's own file and mods, and a game without default_mods
    const QByteArray toml = read(source + "/games/popn3/game.toml");
    if (!toml.contains("default_mods")) {
        fprintf(stderr, "FAIL: %s/games/popn3/game.toml has no default_mods\n", qPrintable(source));
        return 1;
    }
    write(hk + "/games/popn3/game.toml", toml);
    for (const char *m : {"song-start-wait", "quick-keysounds"})
        write(hk + "/games/popn3/mods/" + m + "/mod.toml", read(source + "/games/popn3/mods/" + m + "/mod.toml"));
    write(hk + "/games/bm1stmix/game.toml", read(source + "/games/bm1stmix/game.toml"));
    write(hk + "/games/bm1stmix/mods/iidx-1p-side/mod.toml", "name = \"x\"\ngame = \"bm1stmix\"\n");
    if (portable) QDir().mkpath(hk + "/user");
    else {
        qputenv("HOME", (root + "/home").toLocal8Bit());
        qputenv("XDG_CONFIG_HOME", (root + "/home/.config").toLocal8Bit());
        qputenv("XDG_DATA_HOME", (root + "/home/.local/share").toLocal8Bit());
    }
    qputenv("HIRAKU_ROOT", hk.toLocal8Bit());
    QCoreApplication app(argc, argv);
    // before anything is written: the settings folder must be this test's own, never a player's
    if (cfg::portable() != portable || !QDir::cleanPath(cfg::configDir()).startsWith(root + "/") ||
        !QDir::cleanPath(cfg::nvramDir("popn3")).startsWith(root + "/")) {
        fprintf(stderr, "FAIL: the settings %s or saves %s aren't under %s: not run, so as not to touch them\n",
                qPrintable(cfg::configDir()), qPrintable(cfg::nvramDir("popn3")), qPrintable(root));
        return 1;
    }
    QSettings &s = cfg::settings();
    const QString fix = hk + "/games/popn3/mods/song-start-wait", keys = hk + "/games/popn3/mods/quick-keysounds";
    // the game without its default_mods line: what the launcher did before them
    QByteArray without;
    for (const QByteArray &l : toml.split('\n'))
        if (!l.trimmed().startsWith("default_mods")) without += l + '\n';
    without.chop(1);
    auto fixOn = [&](bool on) { write(hk + "/games/popn3/game.toml", on ? toml : without); };

    SAME(cfg::defaultMods("popn3").join(","), "song-start-wait");
    SAME(cfg::defaultMods("bm1stmix").join(","), "");
    for (const QString &base : {QString(), root + "/saves"}) {   // the saves' default place, then Settings' folder
        s.clear();
        if (!base.isEmpty()) s.setValue("paths/nvram", base);
        const QString own = cfg::nvramDir("popn3");
        // no choice saved: the fix on, its folder passed, the saves the game's own as without it
        fixOn(false);
        const Seen none = seen("popn3");
        CHECK(cfg::modsOn("popn3").isEmpty());
        SAME(none.saves, own);
        SAME(none.args.join(' '), base.isEmpty() ? QString() : "--nvram " + own);   // (none at all in the default place)
        fixOn(true);
        SAME(cfg::modsOn("popn3").join(","), "song-start-wait");
        SAME(arguments("popn3").mid(0, 2).join(' '), "--mod " + fix);
        same({arguments("popn3").mid(2), cfg::saveDir("popn3")}, none, __LINE__);
        // beside a mod chosen: after it, the saves the chosen mod's as without the fix
        s.setValue("mods/popn3", QStringList{"quick-keysounds"});
        fixOn(false);
        const Seen keysOnly = seen("popn3");
        SAME(keysOnly.saves, QFileInfo(own).path() + "/popn3+quick-keysounds");
        fixOn(true);
        SAME(cfg::modsOn("popn3").join(","), "quick-keysounds,song-start-wait");
        SAME(arguments("popn3").mid(0, 4).join(' '), "--mod " + keys + " --mod " + fix);
        same({arguments("popn3").mid(4), cfg::saveDir("popn3")}, {keysOnly.args.mid(2), keysOnly.saves}, __LINE__);
        // unticked (the Mods dialog's OK with it left out): off, and stays off
        cfg::setModsOn("popn3", {});
        s.sync();
        CHECK(cfg::modsOn("popn3").isEmpty());
        same(seen("popn3"), none, __LINE__);
        SAME(s.value("modsOff/popn3").toStringList().join(","), "song-start-wait");
        cfg::setModsOn("popn3", {"quick-keysounds"});   // another mod ticked: the fix still off
        SAME(cfg::modsOn("popn3").join(","), "quick-keysounds");
        same(seen("popn3"), keysOnly, __LINE__);
        // ticked again: on, nothing turned off
        cfg::setModsOn("popn3", {"song-start-wait", "quick-keysounds"});
        SAME(cfg::modsOn("popn3").join(","), "song-start-wait,quick-keysounds");
        CHECK(!s.contains("modsOff/popn3"));
        SAME(cfg::saveDir("popn3"), keysOnly.saves);
        // the player's own folder of the name: theirs, an ordinary mod: off until chosen, its own saves
        s.remove("mods/popn3");
        const QString mine = cfg::modsDir("popn3") + "/song-start-wait";
        write(mine + "/mod.toml", read(fix + "/mod.toml"));
        CHECK(cfg::defaultMods("popn3").isEmpty());
        CHECK(cfg::modsOn("popn3").isEmpty());
        same(seen("popn3"), none, __LINE__);
        cfg::setModsOn("popn3", {"song-start-wait"});
        SAME(arguments("popn3").join(' '), "--mod " + mine + " --nvram " + QFileInfo(own).path() + "/popn3+song-start-wait");
        cfg::setModsOn("popn3", {});
        CHECK(!s.contains("modsOff/popn3"));   // (not a default mod: nothing kept off)
        QDir(mine).removeRecursively();
        // a default mod named but not there (no mod.toml), or named below a [table]: none
        write(hk + "/games/popn3/game.toml", QByteArray(without).replace("[roms]", "[roms]\ndefault_mods = [\"song-start-wait\"]"));
        CHECK(cfg::defaultMods("popn3").isEmpty());
        write(hk + "/games/popn3/game.toml", QByteArray(toml).replace("song-start-wait", "gone"));
        CHECK(cfg::defaultMods("popn3").isEmpty());
        fixOn(true);
        // a game without default_mods: as before (nothing on; a mod chosen, its saves)
        s.remove("mods/bm1stmix");
        SAME(arguments("bm1stmix").join(' '), base.isEmpty() ? QString() : "--nvram " + cfg::nvramDir("bm1stmix"));
        cfg::setModsOn("bm1stmix", {"iidx-1p-side"});
        CHECK(!s.contains("modsOff/bm1stmix"));
        SAME(arguments("bm1stmix").join(' '), "--mod " + hk + "/games/bm1stmix/mods/iidx-1p-side --nvram " +
                                                    QFileInfo(cfg::nvramDir("bm1stmix")).path() + "/bm1stmix+iidx-1p-side");
    }
    if (g_failed) fprintf(stderr, "%d failed\n", g_failed);
    else printf("default mods (%s): all passed\n", portable ? "portable" : "home");
    return g_failed ? 1 : 0;
}
