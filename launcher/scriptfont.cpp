// SPDX-License-Identifier: GPL-3.0-or-later
#include "scriptfont.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>

#include "config.h"
#include "menufont.h"

namespace scriptfont {

namespace {

// The characters drawn (ASCII is always in a menu font file): Latin with its accents, Greek,
// Cyrillic, punctuation, symbols and arrows, Japanese (kana, the CJK ideographs: Chinese and
// Japanese's kanji), Korean's syllables, full-width forms. Not emoji: a script shows a box for those
const char32_t kRanges[][2] = {
    {0x00a0, 0x024f}, {0x0370, 0x03ff}, {0x0400, 0x04ff}, {0x1e00, 0x1eff}, {0x2000, 0x206f}, {0x20a0, 0x20cf}, {0x2100, 0x218f},
    {0x2190, 0x21ff}, {0x2460, 0x24ff}, {0x2500, 0x257f}, {0x25a0, 0x26ff}, {0x3000, 0x30ff}, {0x31f0, 0x31ff}, {0x4e00, 0x9fff},
    {0xac00, 0xd7a3}, {0xff00, 0xffef},
};
constexpr const char *kVersion = "1";   // (the characters or the drawing changed: a new one)

QString characters() {
    QString s;
    for (const auto &r : kRanges)
        for (char32_t c = r[0]; c <= r[1]; c++) s += QString::fromUcs4(&c, 1);
    return s;
}
QString key(const QFont &base) {
    return QString("script font %1, %2 px, %3, Qt %4\n").arg(kVersion).arg(kPixels).arg(base.toString(), qVersion());
}

}  // namespace

bool write(const QFont &base, const QString &path) {
    const menufont::Sizes one{1, {kPixels, 0, 0, 0}, {QFont::Normal, QFont::Normal, QFont::Normal, QFont::Normal}};
    const QByteArray bytes = menufont::build(base, characters(), one);
    QDir().mkpath(QFileInfo(path).path());
    QSaveFile f(path);
    return f.open(QIODevice::WriteOnly) && f.write(bytes) == bytes.size() && f.commit();
}

QString ensure(const QFont &base, bool *made) {
    if (made) *made = false;
    const QString path = cfg::cacheDir() + "/script-font.hkmf", keyFile = cfg::cacheDir() + "/script-font.key";
    QFile k(keyFile);
    if (QFileInfo::exists(path) && k.open(QIODevice::ReadOnly) && QString::fromUtf8(k.readAll()) == key(base)) return path;
    k.close();
    if (!write(base, path)) return {};
    QSaveFile kf(keyFile);
    if (kf.open(QIODevice::WriteOnly)) kf.write(key(base).toUtf8()), kf.commit();
    if (made) *made = true;
    return path;
}

}  // namespace scriptfont
