// SPDX-License-Identifier: GPL-3.0-or-later
// The mods' scripts' font (docs/MODS.md, "Text in any language"): a game process has no font
// engine, so the launcher draws, once, the characters a script's :font_text may be given (chat in
// most alphabets, Japanese, Chinese, Korean) with this PC's fonts, in one size, as a menu font file
// (launcher/menufont.h, runtime/menu/font.h), and keeps it in <data>/cache/script-font.hkmf. A game
// started with a mod whose requires lists "fonts" is given it (HK_SCRIPT_FONT); a game started on its
// own finds it there too. Drawn again when the fonts or the characters change (its .key file).
#pragma once

#include <QFont>
#include <QString>

namespace scriptfont {

constexpr int kPixels = 32;   // its one size's height in pixels (scripts draw it smaller or larger)

// The file, made where it isn't yet (or is out of date): its path, "" when it can't be written; `made`
// true when it was drawn now. Needs a QGuiApplication (a second or two the first time)
QString ensure(const QFont &base, bool *made = nullptr);
// ... drawn into `path` whatever is there (hiraku --script-font FILE): false when it can't be written
bool write(const QFont &base, const QString &path);

}  // namespace scriptfont
