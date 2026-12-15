// SPDX-License-Identifier: GPL-3.0-or-later
// What a problem report (report.h) is cleaned of before the person sees it: where their files are,
// who they are, their cards, their network. Text in, text out (Qt's core only), so it is tested on
// its own: tests/launcher/test_cleaner.cpp.
#pragma once

#include <QMap>
#include <QString>
#include <QStringList>

namespace report {

// What a report replaces, and the cards met so far (their numbers in a report, in turn)
struct Cleaner {
    QStringList folders;          // HIRAKU's own: <hiraku>
    QStringList homes;            // the home folder, as each tool writes it
    QStringList names;            // the user's and the computer's names, in that order
    // the e-AMUSEMENT servers the launcher names (Settings', each game's own: an arcade's private
    // network may be one): <server> wherever they are written, with no port or http:// to tell them
    QStringList servers;          // host names or addresses (hostOf)
    QMap<QString, int> cards;
    QString clean(const QString &text);
    static Cleaner forThisComputer();
    // a server's host from an address as Settings takes it (host:port[/path], http://host:port/path,
    // [v6]:port): "" if none
    static QString hostOf(const QString &url);
};

}  // namespace report
