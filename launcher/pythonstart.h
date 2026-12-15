// SPDX-License-Identifier: GPL-3.0-or-later
// The launcher's Python (cfg::python(): on Windows the package's own, python.org's embeddable one in
// <the HIRAKU folder>\python) when the interpreter itself can't start: its standard library
// (python314.zip beside python.exe, named in python314._pth) missing, empty, cut short, unreadable,
// held by another program, or a folder of that name an unpacker made of it. Python then prints its
// path configuration and "Fatal Python error: Failed to import encodings module" before any line of
// the script runs, and every tool the launcher runs fails the same way (adding games, unlocks, the
// files' list, updates). What it is, said in plain words, with what to do; Python's own text kept as
// the details. Qt's core only: tested on its own (tests/launcher/test_pythonstart.cpp); the box and
// the panel that show it are in pythonbox.h.
#pragma once

#include <QDir>
#include <QFileInfo>
#include <QHash>
#include <QProcess>
#include <QStringList>

#include "language.h"

namespace pystart {

// Python's output says the interpreter didn't start (not a script's own error: that is a traceback
// after a start, and the tool's own words say what went wrong)
inline bool failedToStart(const QString &out) {
    return out.contains("Fatal Python error") || out.contains("Failed to import encodings module") ||
           out.contains("Could not find platform independent libraries");
}

// An embeddable Python's folder (python.exe beside pythonXY._pth): the archives its ._pth names that
// aren't usable, by name. An archive is usable as a file with something in it, or as a folder that
// holds its contents (an unpacker that "unpacks archives inside archives" makes that; Python reads it
// as well). "" lines, comments, "import site" and folders are not checked. No ._pth: nothing to say
inline QStringList unusableArchives(const QString &pythonExe) {
    const QDir dir = QFileInfo(pythonExe).absoluteDir();
    QStringList bad;
    for (const QFileInfo &pth : dir.entryInfoList({"python*._pth"}, QDir::Files)) {
        QFile f(pth.filePath());
        if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) continue;
        for (const QString &raw : QString::fromUtf8(f.readAll()).split('\n')) {
            const QString l = raw.trimmed();
            if (l.isEmpty() || l.startsWith('#') || l.startsWith("import ") || !l.endsWith(".zip", Qt::CaseInsensitive)) continue;
            const QFileInfo a(dir.filePath(l));
            const bool ok = a.isFile() ? a.size() > 0 : a.isDir() && QFileInfo::exists(a.filePath() + "/encodings");
            if (!ok) bad << l;
        }
    }
    return bad;
}

// "" if `py` (cfg::python()'s answer) starts, else what it printed (Python's own text: the details).
// A start is remembered for the launcher's run (one short run of Python, the first time); a failure
// isn't: the next call looks again, so a folder put right meanwhile is seen
inline QString problem(const QStringList &py, int waitMs = 15000) {
    static QHash<QString, bool> good;
    if (py.isEmpty() || good.value(py.join('\n'))) return {};
    QProcess p;
    p.setProcessChannelMode(QProcess::MergedChannels);
    p.start(py[0], py.mid(1) + QStringList{"-c", "pass"});
    if (!p.waitForStarted(waitMs)) return p.errorString();   // (not there, or refused: said as the system says it)
    if (!p.waitForFinished(waitMs)) {
        p.kill();
        p.waitForFinished(2000);
        return {};   // (slow, not broken: the tool's own run says more)
    }
    const QString out = QString::fromLocal8Bit(p.readAll()).trimmed();
    if (p.exitStatus() == QProcess::NormalExit && p.exitCode() == 0) {
        good.insert(py.join('\n'), true);
        return {};
    }
    return out.isEmpty() ? QString("exit status %1").arg(p.exitCode()) : out;
}

// The HIRAKU folder of a package's own Python (<root>/python/python.exe, <root>/python/bin/python3),
// "" for another (the system's)
inline QString packageOf(const QString &pythonExe, const QString &launcherDir) {
    const QString exe = QDir::cleanPath(QFileInfo(pythonExe).absoluteFilePath());
    for (const QString &d : {launcherDir + "/..", launcherDir}) {
        const QString root = QDir::cleanPath(QFileInfo(d).absoluteFilePath());
        if (exe.startsWith(root + "/python/", Qt::CaseInsensitive)) return root;
    }
    return {};
}

// One line, for a place with little room (the files' list, a log line)
inline QString shortText() {
    return language::tr("PythonStart", "HIRAKU's Python could not start (its folder is incomplete): unpack the "
                                       "release's package again over the HIRAKU folder.");
}

// What is wrong and what to do, in plain words: `pythonExe` the program that didn't start,
// `launcherDir` the launcher's folder (QCoreApplication::applicationDirPath())
inline QString text(const QString &pythonExe, const QString &launcherDir) {
    const QString root = packageOf(pythonExe, launcherDir);
    if (root.isEmpty())
        // TR: %1 is the Python program's path (one installed on the PC, not HIRAKU's own)
        return language::tr("PythonStart", "Python (%1) could not start, so the launcher's tools (adding games, unlocks, "
                                           "updates) can't run. Install Python 3 again (python.org).")
            .arg(QDir::toNativeSeparators(pythonExe));
    const QStringList bad = unusableArchives(pythonExe);
    const QString pyDir = QDir::toNativeSeparators(QFileInfo(pythonExe).absolutePath());
    QString what = bad.isEmpty()
                       // TR: %1 is the folder of HIRAKU's own Python (<the HIRAKU folder>\python)
                       ? language::tr("PythonStart", "A file it needs in %1 is missing, damaged, or held by another program "
                                                     "(an antivirus, a sync tool).").arg(pyDir)
                       // TR: %1 is a file's name (python314.zip: Python's standard library), %2 its folder
                       : language::tr("PythonStart", "Its standard library, %1, is missing or damaged in %2.")
                             .arg(bad.join(", "), pyDir);
    // TR: %1 says which file is wrong; %2 is the HIRAKU folder; the package is the .zip or .tar.xz from the release page
    return language::tr("PythonStart", "HIRAKU's own Python could not start, so the launcher's tools (adding games, "
                                       "unlocks, updates) can't run. %1\n\nTo put it right, unpack the release's package "
                                       "again over the HIRAKU folder (%2), replacing the files when asked. Your games, "
                                       "saves and settings stay as they are: the package has none of them.")
        .arg(what, QDir::toNativeSeparators(root));
}

}  // namespace pystart
