// SPDX-License-Identifier: GPL-3.0-or-later
// The launcher's Python that can't start (launcher/pythonstart.h): Python's own words recognised (as
// the embeddable Python 3.14 prints them, checked on real Windows), an embeddable Python's folder
// with its standard library missing, empty, or a folder of that name, the plain words that say
// what to do, and the one short run that tells.
//
//   test_pythonstart DIR      DIR: a folder to make files in. Exit 0 when all hold
#include <QDir>
#include <QFile>

#include <cstdio>

#include "pythonstart.h"

namespace {

int failed = 0;
void check(bool ok, const char *what) {
    printf("%s%s\n", ok ? "ok    " : "FAIL  ", what);
    failed += !ok;
}

void write(const QString &path, const QByteArray &bytes) {
    QDir().mkpath(QFileInfo(path).path());
    QFile f(path);
    if (f.open(QIODevice::WriteOnly)) f.write(bytes);
}

// what python.exe printed with python314.zip renamed away (a Windows 11 VM, 2026-12-07; the folder's name made up)
const char *kMissing =
    "Python path configuration:\n  PYTHONHOME = 'C:\\pkg\\hiraku\\python'\n  PYTHONPATH = (not set)\n"
    "  program name = 'C:\\pkg\\hiraku\\python\\python.exe'\n  isolated = 1\n  environment = 0\n  user site = 1\n"
    "  safe_path = 1\n  import site = 0\n  is in build tree = 0\n  stdlib dir = 'C:\\pkg\\hiraku\\python\\Lib'\n"
    "  sys.path = [\n    'C:\\\\pkg\\\\hiraku\\\\python\\\\python314.zip',\n    'C:\\\\pkg\\\\hiraku\\\\python',\n  ]\n"
    "Fatal Python error: Failed to import encodings module\nPython runtime state: core initialized\n"
    "ModuleNotFoundError: No module named 'encodings'\n\nCurrent thread 0x000021dc (most recent call first):\n  <no Python frame>\n";
// ... its local headers zeroed (the archive's directory whole)
const char *kDamaged =
    "Fatal Python error: Failed to import encodings module\nPython runtime state: core initialized\n"
    "Traceback (most recent call last):\n  File \"<frozen zipimport>\", line 648, in _get_data\n"
    "zipimport.ZipImportError: bad local file header: 'C:\\\\pkg\\\\hiraku\\\\python\\\\python314.zip'\n";
// a tool's own failure after a start: not Python's
const char *kScript =
    "Traceback (most recent call last):\n  File \"C:\\pkg\\hiraku\\tools\\unlock.py\", line 12, in <module>\n"
    "    import tomllib\nModuleNotFoundError: No module named 'tomllib'\n";

// an embeddable Python's folder as python.org's zip has it, the standard library as given
QString embeddable(const QString &root, const QByteArray *stdlib, bool asFolder = false, bool folderHolds = false) {
    const QString py = root + "/python";
    QDir(root).removeRecursively();
    write(py + "/python.exe", "MZ");
    write(py + "/python314._pth", "python314.zip\r\n.\r\n\r\n# Uncomment to run site.main() automatically\r\n#import site\r\n");
    if (stdlib) write(py + "/python314.zip", *stdlib);
    if (asFolder) {
        QDir().mkpath(py + "/python314.zip");
        if (folderHolds) write(py + "/python314.zip/encodings/__init__.pyc", "pyc");
    }
    return py + "/python.exe";
}

}  // namespace

int main(int argc, char **argv) {
    if (argc < 2) return 2;
    const QString dir = QString::fromLocal8Bit(argv[1]) + "/pythonstart";
    QDir(dir).removeRecursively();
    QDir().mkpath(dir);

    check(pystart::failedToStart(kMissing), "the standard library missing: Python didn't start");
    check(pystart::failedToStart(kDamaged), "the standard library damaged: Python didn't start");
    check(!pystart::failedToStart(kScript), "a tool's own ModuleNotFoundError: not Python's start");
    check(!pystart::failedToStart("{\"unlocks\": []}"), "a tool's answer: not a failure");

    const QByteArray zip("PK\x03\x04 the standard library"), none;
    const QString root = dir + "/hiraku";
    QString exe = embeddable(root, &zip);
    check(pystart::unusableArchives(exe).isEmpty(), "python314.zip there: nothing to say");
    exe = embeddable(root, nullptr);
    check(pystart::unusableArchives(exe) == QStringList{"python314.zip"}, "python314.zip missing: named");
    exe = embeddable(root, &none);
    check(pystart::unusableArchives(exe) == QStringList{"python314.zip"}, "python314.zip of 0 bytes: named");
    exe = embeddable(root, nullptr, true);
    check(pystart::unusableArchives(exe) == QStringList{"python314.zip"}, "an empty folder python314.zip: named");
    exe = embeddable(root, nullptr, true, true);
    check(pystart::unusableArchives(exe).isEmpty(), "a folder python314.zip of the library's contents: Python reads it");
    QFile::remove(root + "/python/python314._pth");
    check(pystart::unusableArchives(exe).isEmpty(), "no ._pth (not the embeddable Python): nothing to say");

    // the words: the package's own Python (the launcher in <root>/bin), or the system's
    exe = embeddable(root, nullptr);
    const QString bin = root + "/bin", whole = QDir::cleanPath(QFileInfo(root).absoluteFilePath());
    check(pystart::packageOf(exe, bin) == whole, "<root>/python/python.exe is the package's own");
    check(pystart::packageOf("/usr/bin/python3", bin).isEmpty(), "the system's Python is not");
    const QString own = pystart::text(exe, bin);
    check(own.contains("python314.zip") && own.contains(QDir::toNativeSeparators(whole)) &&
              own.contains("unpack the release's package") && own.contains("stay as they are"),
          "the package's own: the file named, the folder, what to do, the saves kept");
    check(!own.contains("Fatal") && !own.contains("encodings"), "... and none of Python's dump");
    const QString sys = pystart::text("/usr/bin/python3", bin);
    check(sys.contains(QDir::toNativeSeparators("/usr/bin/python3")) && sys.contains("Install Python 3 again") && !sys.contains("unpack"),
          "the system's: install it again, nothing about the package");

#ifndef _WIN32
    // the short run: a Python that prints the dump and ends with 1, one that starts (a shell script each)
    write(dir + "/broken.sh", QByteArray("printf '%s' \"") + "Fatal Python error: Failed to import encodings module" + "\" >&2\nexit 1\n");
    write(dir + "/fine.sh", "exit 0\n");
    const QStringList broken{"/bin/sh", dir + "/broken.sh"}, fine{"/bin/sh", dir + "/fine.sh"};
    check(pystart::problem(broken).contains("Fatal Python error"), "a Python that doesn't start: its text");
    check(pystart::problem(broken).contains("Fatal Python error"), "... looked at again (a failure isn't remembered)");
    check(pystart::problem(fine).isEmpty(), "a Python that starts: nothing");
    QFile::remove(dir + "/fine.sh");
    check(pystart::problem(fine).isEmpty(), "... remembered: not run again");
    check(!pystart::problem({dir + "/no-such-python"}).isEmpty(), "a program that isn't there: said");
#endif
    QDir(dir).removeRecursively();
    printf("%s\n", failed ? "FAILED" : "all held");
    return failed ? 1 : 0;
}
