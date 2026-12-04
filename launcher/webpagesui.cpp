// SPDX-License-Identifier: GPL-3.0-or-later
// The e-AMUSEMENT pages, the launcher's side (webpages.h): where the program and the pages are, the
// note beside the button, the browser opened
#include "webpages.h"

#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QMessageBox>
#include <QPointer>
#include <QUrl>
#include <QWidget>

#include <cstdio>

#include "config.h"
#include "language.h"

namespace webpages {

Where where() {
    Where w;
    w.server = QDir(cfg::binDir()).filePath(cfg::exeName("hiraku-server"));
    // the pages' folder as hiraku-server finds its own (server/api.cpp, find_web), the checkout's last
    for (const QString &d : {cfg::binDir() + "/web", cfg::binDir() + "/../share/hiraku-server/web", cfg::rootDir() + "/web"})
        if (QFileInfo::exists(d + "/index.html")) {
            w.web = QDir::cleanPath(d);
            break;
        }
    w.data = cfg::eamuseDir();
    return w;
}

QString missing(const Where &w) {
    QStringList gone;
    if (!QFileInfo(w.server).isFile()) gone << QDir::toNativeSeparators(w.server);
    // TR: what is missing beside the launcher: the folder of the web pages' files
    if (w.web.isEmpty()) gone << language::tr("WebPages", "the web pages' folder (web, with its index.html)");
    if (gone.isEmpty()) return {};
    // TR: %1 is the file or folder not found (a path, or the words above)
    return language::tr("WebPages", "The e-AMUSEMENT pages need hiraku-server and its web pages beside the launcher, and this copy of HIRAKU "
                             "doesn't have them: %1 not found.")
        .arg(gone.join(", "));
}

QString note(const QString &serverUrl, bool ownSaveFolder) {
    QString n = language::tr("WebPages", "This PC's own e-AMUSEMENT data in your browser: the server's settings, the cards and their PINs, "
                                  "the players and their scores. Only this PC can open them.");
    const QString url = serverUrl.trimmed();
    if (!url.isEmpty())
        // TR: %1 is the server's address as Settings has it (EA Service URL)
        n += " " + language::tr("WebPages", "The games use the server at %1 now, not the one inside HIRAKU: its own pages are that server's. "
                                     "These show what the server inside HIRAKU keeps on this PC.")
                       .arg(url.toHtmlEscaped());
    if (ownSaveFolder)
        n += " " + language::tr("WebPages", "With a save folder of your own (General), each game keeps its own e-AMUSEMENT data in its save "
                                     "folder: these pages show the shared folder only.");
    return n;
}

void open(QWidget *parent, const QString &page) {
    const Where w = where();
    if (const QString why = missing(w); !why.isEmpty()) {
        QMessageBox::warning(parent, "HIRAKU", why);
        return;
    }
    QPointer<QWidget> over(parent);
    WebPages::instance().address(w, [over, page](const QString &got, const QString &error) {
        // (the sign-in address leads on to the pages keeping its #...: server/api.cpp, local_signin)
        const QString url = got.isEmpty() || page.isEmpty() ? got : got + "#/" + page;
        if (got.isEmpty()) {
            QMessageBox::warning(over, "HIRAKU", language::tr("WebPages", "The e-AMUSEMENT pages couldn't be opened: %1").arg(error));
            return;
        }
        if (qEnvironmentVariableIntValue("HK_WEBPAGES_PRINT") == 1) {   // (tests: never a browser)
            printf("web pages: %s\n", (page.isEmpty() ? url : got + " #/" + page.section('?', 0, 0)).toUtf8().constData());   // (no card's number)
            fflush(stdout);
            return;
        }
        if (!QDesktopServices::openUrl(QUrl(url)))
            // TR: %1 is the pages' address (http://127.0.0.1:PORT/...), to paste in a browser
            QMessageBox::information(over, "HIRAKU", language::tr("WebPages", "No browser opened. Open this address in one (it works once, "
                                                                       "for five minutes): %1").arg(url));
    });
}

}  // namespace webpages
