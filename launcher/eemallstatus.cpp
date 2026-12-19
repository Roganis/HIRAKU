// SPDX-License-Identifier: GPL-3.0-or-later
#include "eemallstatus.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>

#include "shell/popn9card.h"

namespace eemall {

bool concerns(const QString &game) {
    static const QStringList games = {"eemall", "popn9", "popn10", "popn11", "popn12", "popn13", "popn14"};
    return games.contains(game);
}

Status parse(const QByteArray &json) {
    Status s;
    QJsonParseError err;
    const QJsonDocument doc = QJsonDocument::fromJson(json, &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) return s;
    const QJsonObject o = doc.object();
    if (!o.contains("station_mode") || !o["shop"].isObject()) return s;
    s.ok = true;
    s.stationMode = o["station_mode"].toBool();
    s.stationModeWhy = o["station_mode_why"].toString();
    s.songsOpen = o["songs_open"].toBool();
    const QJsonObject shop = o["shop"].toObject();
    s.shopMade = shop["made"].toBool();
    s.shopSongs = shop["songs"].isDouble() ? shop["songs"].toInt() : -1;
    for (const QJsonValue &g : shop["games"].toArray()) s.shopGames << g.toString();
    s.price = shop["price"].isDouble() ? shop["price"].toInt() : -1;
    s.madeAt = shop["made_at"].toString();
    s.whyNone = shop["why_none"].toString();
    s.detail = shop["detail"].toString();
    const QJsonObject set = o["settings"].toObject();
    for (auto it = set.begin(); it != set.end(); ++it)
        if (it->isDouble()) s.settings[it.key()] = it->toInt();
    const QJsonObject c = o["card"].toObject();
    if (!c.isEmpty() && c["valid"].toBool()) {
        s.hasCard = true;
        s.known = c["known"].toBool();
        s.konamiId = c["konami_id"].toBool();
        s.visited = c["visited"].toBool();
        s.points = c["points"].toInt();
        s.pointsWaiting = c["points_waiting"].toInt();
        s.tickets = c["tickets"].toInt();
        s.lastVisit = c["last_visit"].toString();
        s.keptUntil = c["kept_until"].toString();
        const QJsonObject songs = c["songs"].toObject();
        s.songs10 = songs["popn10"].toInt();
        s.songs12 = songs["popn12"].toInt();
        s.songs13 = songs["popn13"].toInt();
        s.owned = c["owned"].toArray().size();
        s.boughtD11 = c["bought"].toObject()["D11"].toInt();
    }
    return s;
}

QString shopPriceCall(const Status &s) {
    if (!s.ok || !s.shopMade || s.price <= 0 || !s.settings.contains("song_price")) return {};
    const int now = s.settings.value("song_price");
    if (now <= 0 || now == s.price) return {};
    return QString("%1>%2 %3").arg(s.price).arg(now).arg(s.madeAt);
}

QStringList statusArguments(const QString &data, const QString &root, const QString &card) {
    QStringList a{"--data", data, "--eemall-status"};
    if (!card.isEmpty()) a << card;
    if (!root.isEmpty()) a << "--root" << root;
    return a;
}

QString cardNumber(const QString &number) {
    static const QRegularExpression card("^[0-9A-F]{16}$");
    const QString n = number.trimmed().toUpper();
    return card.match(n).hasMatch() ? n : QString();
}

Card card(const QString &number, const std::string &saves) {
    if (number.trimmed().isEmpty()) return Card::NoNumber;
    const QString n = cardNumber(number);
    if (n.isEmpty()) return Card::NotANumber;
    return hk::popn9card::state(saves, n.toStdString()) == hk::popn9card::State::played ? Card::Ready : Card::NeverPlayed;
}

QList<Setting> parseSettings(const QByteArray &out, const QString &game) {
    QList<Setting> list;
    for (const QByteArray &raw : out.split('\n')) {
        const QStringList f = QString::fromUtf8(raw).remove('\r').split('\t');
        if (f.size() < 6 || f[0] != game) continue;
        Setting s;
        s.name = f[1], s.now = f[2], s.byDefault = f[3], s.help = f[5];
        s.label = f.size() > 6 ? f[6] : f[1];
        s.number = f[4] != "text";
        if (s.number) {
            const QStringList r = f[4].split("..");
            if (r.size() != 2) continue;
            bool a = false, b = false;
            s.min = r[0].toLong(&a), s.max = r[1].toLong(&b);
            if (!a || !b) continue;
        }
        list << s;
    }
    return list;
}

}  // namespace eemall
