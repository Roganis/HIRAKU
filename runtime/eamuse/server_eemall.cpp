// SPDX-License-Identifier: GPL-3.0-or-later
// Konami's ee'MALL station on the server (C33: 1st Avenue, runtime/pc/ezusb_c33.c) (server.h).
#include "eamuse/eemall.h"
#include "eamuse/readers.h"
#include "eamuse/server_parts.h"
#include "shell/sys.h"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <map>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <iterator>

namespace hk::ea {

// ee'MALL 1st Avenue (C33:J:A:E): pop'n music 9's e-AMUSE3 library (SSReAmuse.dll) with the
// station's own calls (SSRNet.dll). Its start-up so far:
//   - services.get: the station's library looks up pcbtracker, posevent, numbering, package and
//     userdata, and SSRNet its own modules' "local", "shopinf" and "userid";
//   - pcbtracker.alive (expire), package.list (pkgtype "auto": nothing to download);
//   - shopinf.getsservip <model srcip/>: the shop server's address (<sservip ipaddr/>, dotted), where
//     the station downloads the shop's catalogue by plain HTTP. This server is the shop server too:
//     its address as the station reached it (a dotted host), else 127.0.0.1 (hiraku-pc's DLL sends
//     the station's port-80 connections to the server wherever they go: runtime/pc/net.c). The
//     station pings it, then GETs /sum/file.xml (a <datasync> of <list url path size sum/>, sum the
//     MD5 of the file in lower-case hex), /file.xml, and in it looks for /C33/file.xml, its own
//     catalogue's list: there is none here, which the station takes as "no shop data for this
//     station" and starts (RECORDS, GOODS, POLICE BOX and the DJ game stay closed; SSRNet.dll 0x10007556).
// A visit (eemall_visit below): the card's player, the KONAMI ID, tickets, points, the inventory.
std::string Server::answer_eemall(const Game &g, const Call &c, const Request &r, const std::string &host) {
    const std::string &m = r.module, &f = r.method;
    if (std::string a = eemall_visit(g, c, r); !a.empty()) return a;
    if (m == "services" && f == "get") {
        // a station boots against this server: from now on its songs are locked until bought in
        // the pop'n games that share this folder (station mode's -1, eemall_station)
        if (store_->get(tables::eemall_station, {}).empty()) {
            store_->put(tables::eemall_station, {}, to_line({{"model", c.model}}));
            if (log) log("ee'MALL: a station booted against this server: its songs are locked until bought (setting station)");
        }
        return services(host, {"pcbtracker", "posevent", "numbering", "package", "userdata", "local", "shopinf", "userid"});
    }
    return eemall_boot(r, host);
}

// The start-up's calls both programs make alike: pcbtracker.alive, package.list, shopinf.getsservip
std::string Server::eemall_boot(const Request &r, const std::string &host) {
    const std::string &m = r.module, &f = r.method;
    if (m == "pcbtracker" && f == "alive") return "<pcbtracker status=\"0\" expire=\"600\"/>";
    if (m == "package" && f == "list") return "<package status=\"0\"/>";
    if (m == "shopinf" && f == "getsservip") {
        std::string ip = host.substr(0, host.find(':'));
        bool dotted = !ip.empty() && ip.size() <= 15;
        for (char c : ip) dotted = dotted && ((c >= '0' && c <= '9') || c == '.');
        return "<shopinf status=\"0\"><sservip ipaddr=\"" + (dotted ? ip : std::string("127.0.0.1")) + "\"/></shopinf>";
    }
    return "";
}

// ee'MALL 2nd avenue (D33:J:A:A, runtime/pc/ezusb_c33.c too): its own e-AMUSE3 library (eam3lib.dll,
// eenet.dll), the same start-up as 1st Avenue's but for the services it looks up: its game's calls
// are one module, D33, in clear (eemall2_visit below). Not a station for the shop's "locked until
// bought" (station mode is 1st Avenue's, which sells the songs)
std::string Server::answer_eemall2(const Game &g, const Call &c, const Request &r, const std::string &host) {
    if (r.module == "services" && r.method == "get")
        return services(host, {"pcbtracker", "posevent", "package", "userid", "local", "shopinf", "D33"});
    if (r.module == "userid") {
        // the station's KONAMI ID page (userid.adduser / addcard, encrypted, eam3mod.dll): its card is
        // written as eenet.dll writes card text, a byte's halves as '0' + nibble (eenet.dll 0x10001060:
        // "0"-"9" then ":;<=>?"); the users' table holds hex digits, as pop'n 9 and 1st Avenue write them
        Request n = r;
        for (char &ch : n.attrs["card"])
            if (ch >= ':' && ch <= '?') ch = (char)('A' + (ch - ':'));
        return answer_shared(g, c, n, host);
    }
    if (r.module == "D33") return eemall2_visit(r);
    return eemall_boot(r, host);
}

// The shop server's files (the station's GET has no Host header and LF line ends; it needs a
// Content-Length and the header's end as CR LF, SSRNet.dll 0x10009260). With a catalogue in the shop
// folder (tools/eemall_catalogue.py: its three lists, plain XML, and the station's files, most of
// them in the station's cipher) and station mode on, that folder's file of the path. Else two
// tiny lists: one naming the other, and that one empty (no /C33/file.xml: no catalogue for the
// station, which then keeps RECORDS, GOODS and POLICE BOX shut)
bool Server::eemall_shop_file(const std::string &path, std::string &body) {
    static const char empty[] = "<datasync></datasync>";   // 21 bytes, MD5 cadefd108db93db56ef7dd2cdb5b16fa
    // a path of the folder's: letters, digits, '.', '_', '-', folders by '/', no part starting with '.'
    bool fit = path.size() > 1 && path.size() < 200 && path[0] == '/' && !eemall_shop.empty();
    for (size_t i = 0; fit && i < path.size(); i++) {
        const char ch = path[i];
        fit = std::isalnum((unsigned char)ch) || ch == '_' || ch == '-' || (ch == '.' && path[i - 1] != '/') || (ch == '/' && i + 1 < path.size() && path[i + 1] != '/');
    }
    // 2nd avenue's files (D33/: list.xml, an <info> of <list path size sum size0 sum0/>, no url, and
    // the files it names): the shop folder's when it has them, else a list of none (its shop is a
    // later step; the station can't start without its catalogue, D33/downdata.xml, though)
    if (fit && !eemall_shop.empty() && path.compare(0, 5, "/D33/") == 0 && sys::exists(eemall_shop + path)) {
        std::ifstream in(eemall_shop + path, std::ios::binary);
        if (in) return body.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()), true;
    }
    if (path == "/D33/list.xml") return body = "<info date=\"2003-12-01\" ver_major=\"1\" ver_minor=\"0\"></info>", true;
    if (fit && sys::exists(eemall_shop + "/sum/file.xml") && eemall_station()) {   // the catalogue's files
        std::ifstream in(eemall_shop + path, std::ios::binary);
        if (in) return body.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()), true;
        return false;
    }
    if (path == "/file.xml") return body = empty, true;
    if (path == "/sum/file.xml")
        return body = "<datasync><list url=\"/file.xml\" path=\"file.xml\" size=\"21\" sum=\"cadefd108db93db56ef7dd2cdb5b16fa\"/></datasync>", true;
    return false;
}

// ---- a visit (SSRNet.dll is the station's network library)
//
// The card: the station reads the magnetic card itself (pop'n music 9's layout, runtime/pc/ezusb_c33.c)
// and refuses one never played on a game (its header's first byte without 0x40 or 0x80: SSRIo.dll
// 0x10003920), so every card that reaches personaldata.read was registered by a game. It sends the
// card's first five bytes (card_header) and the next 58 (card_data) as hex; the card's number is
// bytes 6-13 backwards, as pop'n 9 numbers it: the station's player is that card's player in every
// HIRAKU game (one card for all: pop'n 9's userdata-NUMBER, the KONAMI IDs' users).
// The station's own record is kept by game and card (tables::player, "player-C33-NUMBER", as pop'n
// 10-14's mileage): points, tickets, plays, its character, its items, the day of its last visit.
namespace {

// The card's number from card_data (bytes 5.. of the card): bytes 6-13 backwards, two hex digits a
// byte, as pop'n 9 and the station's later calls write it (card_id, 16 hex digits). "": not a number
std::string eemall_card_number(const std::string &card_data) {
    if (card_data.size() < 18) return "";
    std::string n;
    for (int i = 8; i >= 1; i--) {
        const std::string b = card_data.substr(2 * i, 2);
        for (char ch : b)
            if (!std::isxdigit((unsigned char)ch)) return "";
        n += (char)std::toupper((unsigned char)b[0]);
        n += (char)std::toupper((unsigned char)b[1]);
    }
    return n.find_first_not_of('0') == std::string::npos ? "" : n;
}

// The game that registered the card, from its header's bits 10-27 (SSRIo.dll 0x100037c0: three
// letters of six bits, + 0x20): "C00" for pop'n music 9's, whose model the station knows (C00:J:A:A)
std::string eemall_card_model(const std::string &card_header) {
    if (card_header.size() < 8) return "";
    uint32_t h = (uint32_t)std::strtoul(card_header.substr(0, 8).c_str(), nullptr, 16);
    std::string code;
    for (int bit = 10; bit < 28; bit += 6) code += (char)(((h >> (32 - bit - 6)) & 0x3f) + 0x20);
    return code == "C00" ? "C00:J:A:A" : code;
}

std::string hex_md5(const std::string &s) {
    static const char *hx = "0123456789abcdef";
    std::string o;
    for (uint8_t b : md5(std::vector<uint8_t>(s.begin(), s.end()))) o += hx[b >> 4], o += hx[b & 15];
    return o;
}

// Days since 1970 of a "YYYY-MM-DD" (-1: not one)
long eemall_day(const std::string &date) {
    int y, mo, d;
    if (std::sscanf(date.c_str(), "%d-%d-%d", &y, &mo, &d) != 3) return -1;
    std::tm t{};
    t.tm_year = y - 1900, t.tm_mon = mo - 1, t.tm_mday = d, t.tm_hour = 12;
    return (long)(sys::from_utc(t) / 86400);
}

// The items kept, "model/number,model/number...", as pairs
std::vector<std::pair<std::string, std::string>> eemall_items(const std::string &list) {
    std::vector<std::pair<std::string, std::string>> v;
    for (size_t at = 0; at < list.size();) {
        size_t e = list.find(',', at);
        if (e == std::string::npos) e = list.size();
        const std::string one = list.substr(at, e - at);
        if (const size_t sl = one.find('/'); sl != std::string::npos) v.emplace_back(one.substr(0, sl), one.substr(sl + 1));
        at = e + 1;
    }
    return v;
}

// The pop'n songs the station sells (docs/EAMUSE3.md, "ee'MALL"): a game's eemall.get item N is a
// song of that game family, numbered from its first ee'MALL song: pop'n 10's own (C20), and pop'n
// 11's, which 12 and 13 read too (D11). The station stamps every record it sells pop'n 9's model
// (eemall.exe 0x40a4bd), so the catalogue's own number says which: family's base + N
// (tools/eemall_catalogue.py makes them so: D11's item 5 is the station's 11005)
struct EemallFamily {
    const char *model;
    long base;
};
constexpr EemallFamily EEMALL_FAMILIES[] = {{"D11", 11000}, {"C20", 20000}};
constexpr long EEMALL_FAMILY_ITEMS = 999;

// The family whose items a game reads: pop'n 10 its own, pop'n 11-13 pop'n 11's ("": none)
std::string eemall_family(const std::string &model) {
    const std::string m = model.substr(0, 3);
    if (m == "C20") return "C20";
    if (m == "D11" || m == "E12" || m == "E13") return "D11";
    return "";
}

// A station number to its family and item (false: not a pop'n song of the catalogue's)
bool eemall_song(long station, std::string &family, long &item) {
    for (const EemallFamily &f : EEMALL_FAMILIES)
        if (station > f.base && station <= f.base + EEMALL_FAMILY_ITEMS) return family = f.model, item = station - f.base, true;
    return false;
}

}  // namespace

namespace {
// The station's setting `name` as a number (the owner's file: "1\n"; anything else: `otherwise`)
long eemall_setting(const Store &st, const char *name, long otherwise) {
    const Game *g = game_by_id("eemall");
    const std::string v = g ? setting(st, *g, name) : "";
    char *end = nullptr;
    const long n = std::strtol(v.c_str(), &end, 10);
    return end == v.c_str() ? otherwise : n;
}
}  // namespace

bool eemall_station_mode(const Store &st, const std::string &shop) {
    const long on = eemall_setting(st, "station", -1);
    if (on == 1) return true;
    if (on == 0) return false;
    return !st.get(tables::eemall_station, {}).empty() || (!shop.empty() && sys::exists(shop + "/sum/file.xml"));
}

bool eemall_songs_open(const Store &st) { return eemall_setting(st, "songs_open", 0) == 1; }

bool Server::eemall_station() const { return eemall_station_mode(*store_, eemall_shop); }

std::string Server::eemall_get_bought(const std::string &model, const std::string &card) {
    const std::string family = eemall_family(model);
    std::string items;
    size_t count = 0;
    if (!family.empty() && safe_name(card))
        for (const Record &s : from_lines(store_->get(tables::eemall_owned, {card})))
            if (attr(s, "family") == family && num(s, "num") > 0 && count < 99) items += "<item num=\"" + std::to_string(num(s, "num")) + "\"/>", count++;
    // the card's points: as the station last wrote them, and what its plays earned since (the
    // station collects those at its next visit: personaldata.playnum)
    const std::vector<Record> p = safe_name(card) ? from_lines(store_->get(tables::player, {"C33", card})) : std::vector<Record>{};
    const long point = p.empty() ? 0 : num(p[0], "point"), pending = p.empty() ? 0 : num(p[0], "pending");
    return "<eemall status=\"0\" now_point=\"" + std::to_string(point) + "\" add_point=\"" + std::to_string(pending) + "\">" + items + "</eemall>";
}

std::string Server::eemall_get_all(const std::string &card) {
    // songs_open: every one of pop'n 12's and 13's ee'MALL songs (pop'n 11's numbering, items 1-87),
    // and the card's points as in station mode (none without a station)
    std::string items;
    for (long n = 1; n <= EEMALL_OPEN_ITEMS; n++) items += "<item num=\"" + std::to_string(n) + "\"/>";
    const std::vector<Record> p = eemall_station() && safe_name(card) ? from_lines(store_->get(tables::player, {"C33", card})) : std::vector<Record>{};
    const long point = p.empty() ? 0 : num(p[0], "point"), pending = p.empty() ? 0 : num(p[0], "pending");
    return "<eemall status=\"0\" now_point=\"" + std::to_string(point) + "\" add_point=\"" + std::to_string(pending) + "\">" + items + "</eemall>";
}

void Server::eemall_played(const std::string &card) {
    if (!safe_name(card) || !eemall_station()) return;
    const Game *g = game_by_id("eemall");
    const long points = g ? std::strtol(setting(*store_, *g, "credit_points").c_str(), nullptr, 10) : 0;
    if (points <= 0) return;
    std::vector<Record> v = from_lines(store_->get(tables::player, {"C33", card}));
    Record p = v.empty() ? Record{} : v[0];
    p["pending"] = std::to_string(std::min(num(p, "pending") + points, 99999L));
    store_->put(tables::player, {"C33", card}, to_line(p));
}

// Tickets and points last 60 days after a visit (the program's own rule, shown on its screens).
// The station doesn't check it: it only gives back the date and time this server sends
// (personaldata.ticket/write's date, time and ofs, SSRNet.dll 0x10002790), so the server does
constexpr long EEMALL_KEEP_DAYS = 60;

std::string Server::eemall_visit(const Game &, const Call &, const Request &r) {
    const std::string &m = r.module, &f = r.method;
    // the server's clock (as ntp.get gives it the cabinets: hiraku-pc's is Japan's): the day, and the
    // time as the station's library writes them (pop'n 9's userdata time, "+9" its zone)
    const time_t now_t = now ? (time_t)now() : time(nullptr);
    const std::tm jst = sys::utc(now_t);
    char today[16], stamp[40];
    std::snprintf(today, sizeof today, "%04d-%02d-%02d", jst.tm_year + 1900, jst.tm_mon + 1, jst.tm_mday);
    std::snprintf(stamp, sizeof stamp, "%s %02d:%02d:%02d+9", today, jst.tm_hour, jst.tm_min, jst.tm_sec);
    auto record = [&](const std::string &card) {
        std::vector<Record> v = from_lines(store_->get(tables::player, {"C33", card}));
        return v.empty() ? Record{} : v[0];
    };
    auto keep_record = [&](const std::string &card, const Record &p) { store_->put(tables::player, {"C33", card}, to_line(p)); };
    auto owner = [&](const std::string &card) -> Record {   // the card's KONAMI ID (server.cpp's userid)
        for (const Record &u : from_lines(store_->get(tables::users, {})))
            if (("," + attr(u, "cards") + ",").find("," + card + ",") != std::string::npos) return u;
        return {};
    };
    if (m == "personaldata" && f == "read") {
        // (parser SSRNet.dll 0x10002360; read by 0x1000d2e0): status 0 with a konami_id = the player,
        // whose password the station checks itself (pass: the MD5 of the 4 characters typed, lower-case
        // hex, 0x1000bee0); konami_id "" = a card with no KONAMI ID (the station offers to make one or
        // to add the card to one: userid.adduser / addcard); any other status = an error screen
        const std::string card = eemall_card_number(attr(r.attrs, "card_data"));
        if (card.empty() || !safe_name(card)) return "<personaldata status=\"300\"/>";
        Record p = record(card);
        // a visit more than 60 days after the last: its tickets and points are gone
        const long last = eemall_day(attr(p, "date")), day = eemall_day(today);
        if (last >= 0 && day - last > EEMALL_KEEP_DAYS && (attr(p, "point") != "0" || attr(p, "ticket") != "0")) {
            if (log) log("ee'MALL: card " + card + ": last visit " + attr(p, "date") + ", over " + std::to_string(EEMALL_KEEP_DAYS) + " days: its points and tickets are gone");
            p["point"] = "0", p["ticket"] = "0";
        }
        if (attr(p, "date").empty()) p["date"] = today;
        p["seq"] = std::to_string(std::strtol(attr(p, "seq").c_str(), nullptr, 10) + 1);
        p["model"] = eemall_card_model(attr(r.attrs, "card_header"));
        keep_record(card, p);
        eemall_visitor_[src_] = card;   // (restrant.get names no card: this station's visitor)
        const Record u = owner(card);
        auto n = [&](const char *k) { const std::string v = attr(p, k); return v.empty() ? std::string("0") : v; };
        std::string items;
        size_t count = 0;
        for (const auto &it : eemall_items(attr(p, "items")))
            if (count < 99) items += "<item num=\"" + esc(it.second) + "\" model=\"" + esc(it.first) + "\"/>", count++;
        return "<personaldata status=\"0\" konami_id=\"" + esc(attr(u, "user")) + "\" pass=\"" + (u.empty() ? "" : hex_md5(attr(u, "pass"))) +
               "\" date=\"" + esc(attr(p, "date")) + "\" model=\"" + esc(attr(p, "model")) + "\" play_num=\"" + n("plays") + "\" point=\"" + n("point") +
               "\" chara_num=\"" + n("chara_num") + "\" chara_model=\"" + esc(attr(p, "chara_model")) + "\" post_num=\"0\" item_num=\"" +
               std::to_string(count) + "\" ticket_num=\"" + n("ticket") + "\" card_id=\"" + card + "\" seq=\"" + esc(attr(p, "seq")) +
               "\" id_s=\"1\" record_shop=\"1\" userdata_flag=\"0\" id_limit=\"0\" time=\"" + stamp + "\">" + items + "</personaldata>";
    }
    if (m == "personaldata" && f == "clist") {   // the KONAMI ID's cards (0x10001ef0): <item card_id model title/>, card_num
        std::string items;
        int count = 0;
        for (const Record &u : from_lines(store_->get(tables::users, {})))
            if (attr(u, "user") == attr(r.attrs, "user_id") && !attr(u, "user").empty()) {
                const std::string cards = attr(u, "cards");
                for (size_t at = 0; at < cards.size();) {
                    size_t e = cards.find(',', at);
                    if (e == std::string::npos) e = cards.size();
                    const std::string cd = cards.substr(at, e - at);
                    // a card the station has read gives its game's model: the station then asks
                    // personaldata.playnum (points from that card's plays elsewhere) for it
                    if (!cd.empty() && safe_name(cd)) items += "<item card_id=\"" + esc(cd) + "\" model=\"" + esc(attr(record(cd), "model")) + "\"/>", count++;
                    at = e + 1;
                }
            }
        return "<personaldata status=\"0\" card_num=\"" + std::to_string(count) + "\">" + items + "</personaldata>";
    }
    if (m == "personaldata" && f == "playnum") {
        // points earned on other games by a card of the KONAMI ID (0x10002170: point, kept with the
        // card's entry of clist, 0x1000c150): in station mode the points its pop'n credits earned
        // since (eemall_played), handed over once
        const std::string card = attr(r.attrs, "card_id");
        if (!eemall_station() || card.empty() || !safe_name(card)) return "<personaldata status=\"0\" point=\"0\"/>";
        Record p = record(card);
        const long pending = num(p, "pending");
        if (pending > 0) {
            p["pending"] = "0";
            keep_record(card, p);
            if (log) log("ee'MALL: card " + card + ": " + std::to_string(pending) + " points from its plays handed to the station");
        }
        return "<personaldata status=\"0\" point=\"" + std::to_string(std::max(pending, 0L)) + "\"/>";
    }
    if (m == "personaldata" && (f == "ticket" || f == "write" || f == "i_set")) {
        // ticket (coins became tickets, 0x10002790), write (the visit's end, 0x10002930) and its second
        // element i_set (the player's whole inventory: model<i>, item_no<i>). All answer status only.
        const std::string card = attr(r.attrs, "card_id");
        if (f == "i_set") {
            // i_set names no card: it follows the write in the same call, of the card that write named
            std::string items, popn;
            const long count = num(r.attrs, "item_num");
            for (long i = 0; i < count && i < 999; i++) {
                const std::string model = attr(r.attrs, ("model" + std::to_string(i)).c_str()), no = attr(r.attrs, ("item_no" + std::to_string(i)).c_str());
                if (no.empty() || model.find_first_of(",/\t\n") != std::string::npos || no.find_first_not_of("0123456789") != std::string::npos) continue;
                items += (items.empty() ? "" : ",") + model + "/" + no;
                if (model.compare(0, 3, "C00") == 0) popn += no + "\n";
            }
            if (!eemall_card_.empty()) {
                Record p = record(eemall_card_);
                p["items"] = items;
                keep_record(eemall_card_, p);
                const bool station = eemall_station();
                if (station) {
                    // station mode: the pop'n songs the card now holds, by family and item, for the
                    // games' eemall.get. The station's inventory is the whole truth (a song sold back
                    // or thrown away is gone)
                    std::string owned;
                    for (const auto &it : eemall_items(items)) {
                        std::string family;
                        long item = 0;
                        if (it.first.compare(0, 3, "C00") == 0 && eemall_song(std::strtol(it.second.c_str(), nullptr, 10), family, item))
                            owned += to_line({{"family", family}, {"num", std::to_string(item)}, {"station", it.second}});
                    }
                    if (owned != store_->get(tables::eemall_owned, {eemall_card_})) store_->put(tables::eemall_owned, {eemall_card_}, owned);
                }
                // as before (no station mode): pop'n music 9's items also go on the list the pop'n
                // games read (tables::eemall, one number a line); numbers already there (the owner's) stay
                if (!station && !popn.empty()) {
                    std::string list = store_->get(tables::eemall, {eemall_card_});
                    for (size_t at = 0; at < popn.size();) {
                        const size_t e = popn.find('\n', at);
                        const std::string no = popn.substr(at, e - at);
                        if (("\n" + list).find("\n" + no + "\n") == std::string::npos) list += (list.empty() || list.back() == '\n' ? "" : "\n") + no + "\n";
                        at = e + 1;
                    }
                    store_->put(tables::eemall, {eemall_card_}, list);
                }
                eemall_card_.clear();
            }
            return "<personaldata status=\"0\"/>";
        }
        if (card.empty() || !safe_name(card)) return "<personaldata status=\"1\"/>";
        eemall_card_ = card;
        Record p = record(card);
        p["ticket"] = std::to_string(num(r.attrs, "ticket_num"));
        if (f == "write") {
            p["point"] = std::to_string(num(r.attrs, "point"));
            p["plays"] = std::to_string(num(r.attrs, "play_num"));
            p["chara_num"] = std::to_string(num(r.attrs, "chara_num"));
            p["chara_model"] = attr(r.attrs, "chara_model");
            if (p["chara_model"].find_first_of("\t\n") != std::string::npos) p["chara_model"].clear();
        }
        p["date"] = today;   // the visit's day: tickets and points last 60 days from it
        keep_record(card, p);
        return "<personaldata status=\"0\"/>";
    }
    // the places' calls, with nothing in them: what the program reads when there is nothing
    if (m == "userinfo" && f == "get") return "<userinfo status=\"0\" length=\"0\" data=\"\"/>";   // the INFORMATION text
    if (m == "postdata2" && f == "get") return "<postdata2 status=\"0\" post_num=\"0\"/>";             // POST OFFICE: no mail
    if (m == "recieved" && f == "get") return "<recieved status=\"0\"/>";                              // nothing received
    if (m == "address" && f == "get") return "<address status=\"0\"/>";                                // no address book
    if (m == "lostdata" && f == "read") return "<lostdata status=\"0\" lost_num=\"0\"/>";              // POLICE BOX: nothing lost
    if (m == "restrant" && f == "get") {
        // RESTAURANT (eemall.exe 0x445236..0x4454b2, the menu 0x4447c0, eating 0x4421b0): sub_code is
        // the visit's event. 0..99: the free service, one dish served at once with no menu: 0 dish 2
        // (pays 500 points), 1-3 dish 8 (300), 4-99 dish 9 (200) (0x445570). 100 and up: the menu,
        // prices from the table at 0x4e1ab0 (dish 0..9: 60 50 -1000000 -5 25 30 20 40 -5 -5;
        // negative = SOLD OUT; an order the points don't cover is refused, 0x444991); the price is
        // taken when the dish is served (0x444e23), which pays back price x score / 140 (0x442251).
        // Two specials: 100 or 9999 make dish 2 cost 1000000 and orderable without the points; the
        // dish-washing job follows, and a reminder to have the points next time (0x4449b7,
        // 0x4427c3, 0x445236); 101 or 9999 make dish 3 cost 5, and ordering it is the eating
        // contest (0x4447e4). 103: closed; 102: the station's own code when the call fails (both
        // specials sold out). Dishes 8 and 9 are never on sale. Konami's rule for the codes is lost:
        // restaurant_gift (1, default: the free dish 0 once a day per card, the visitor of this
        // station's last personaldata.read; 0 never; 2 every visit) and, for the menu,
        // restaurant_specials (3, default: both 9999; 1 the job 100; 2 the contest 101; 0 neither 102)
        const Game *g = game_by_id("eemall");
        const std::string v = g ? setting(*store_, *g, "restaurant_gift") : "";
        const long rule = v.empty() ? 1 : std::strtol(v.c_str(), nullptr, 10);
        const auto who = eemall_visitor_.find(src_);
        bool gift = rule == 2;
        if (rule == 1 && who != eemall_visitor_.end()) {
            Record p = record(who->second);
            if (attr(p, "gift") != today) {
                gift = true;
                p["gift"] = today;
                keep_record(who->second, p);
            }
        }
        if (gift) return "<restrant status=\"0\" sub_code=\"0\"/>";
        const std::string s = g ? setting(*store_, *g, "restaurant_specials") : "";
        const long specials = s.empty() ? 3 : std::strtol(s.c_str(), nullptr, 10);
        static const char *const menu[] = {"102", "100", "101", "9999"};
        return std::string("<restrant status=\"0\" sub_code=\"") + menu[specials & 3] + "\"/>";
    }
    return "";
}

// ---- 2nd avenue's visit (eenet.dll is its network library; its D33 module goes in clear, EUC-JP)
//
// The card is read as 1st Avenue reads it (pop'n music 9's layout, the same 5 + 58 bytes in
// D33.login), so its player is the same: points and tickets are 1st Avenue's record of the card
// (player-C33-CARD), the KONAMI ID the `users` table's. 2nd avenue's own things, its avatar ("malls":
// name, face, area, birthday, comments), its items and its address book, are kept apart
// (player-D33-CARD); its eid, which its later calls name the player by, is the card's number.
namespace {
// Card text as eenet.dll writes it (0x10001060) and eemall2.exe reads it back (0x40abd0): a byte's
// halves as '0' + nibble, "0"-"9" then ":;<=>?" where hex has A-F
std::string eemall2_card_text(const std::string &hex) {
    std::string t;
    for (char ch : hex) t += (char)('0' + (std::isdigit((unsigned char)ch) ? ch - '0' : std::toupper((unsigned char)ch) - 'A' + 10));
    return t;
}
std::string eemall2_card_hex(const std::string &text) {
    std::string h;
    for (char ch : text) h += ch >= '0' && ch <= '?' ? "0123456789ABCDEF"[ch - '0'] : ch;
    return h;
}
}  // namespace

std::string Server::eemall2_visit(const Request &r) {
    const std::string &f = r.method;
    const time_t now_t = now ? (time_t)now() : time(nullptr);
    const std::tm jst = sys::utc(now_t);
    char today[16];
    std::snprintf(today, sizeof today, "%04d-%02d-%02d", jst.tm_year + 1900, jst.tm_mon + 1, jst.tm_mday);
    auto record = [&](const char *game, const std::string &card) {
        std::vector<Record> v = from_lines(store_->get(tables::player, {game, card}));
        return v.empty() ? Record{} : v[0];
    };
    auto keep = [&](const char *game, const std::string &card, const Record &p) { store_->put(tables::player, {game, card}, to_line(p)); };
    auto user_of = [&](const std::string &card, size_t *seq) -> Record {   // the card's KONAMI ID, its place in the table
        size_t i = 0;
        for (const Record &u : from_lines(store_->get(tables::users, {}))) {
            i++;
            if (("," + attr(u, "cards") + ",").find("," + card + ",") != std::string::npos) return *seq = i, u;
        }
        return {};
    };
    // the player named by a later call's eid (the card's number, as login gave it)
    const std::string eid = attr(r.attrs, "eid");
    const bool eid_ok = !eid.empty() && safe_name(eid) && eid.size() <= 19;
    auto n = [](const Record &p, const char *k) { const std::string v = attr(p, k); return v.empty() ? std::string("0") : v; };
    if (f == "login") {
        // (eenet.dll's parser 0x100040b0; eemall2.exe's entrance 0x41c5a0, 0x41e7f0..): status 112 = a card
        // with no KONAMI ID (card_id, card_model, softidcode read; the station offers its KONAMI ID page:
        // userid.adduser / addcard); status 0 with userid_seq = a KONAMI ID new to 2nd avenue (played 1:
        // new to ee'MALL, 2: 1st Avenue's player, "data moved"; both lead to the avatar's set-up and
        // D33.first); status 0 with eid = a player of 2nd avenue. passwd: the station compares it with
        // the MD5 of the 4 characters typed, lower-case hex (0x40aa30). Any other status: an error screen
        const std::string card = eemall_card_number(attr(r.attrs, "card_data"));
        if (card.empty() || !safe_name(card)) return "<D33 status=\"110\"/>";
        const std::string model = eemall_card_model(attr(r.attrs, "card_header"));
        const std::string text = eemall2_card_text(card), code = model.substr(0, 3);
        eemall_visitor_[src_] = card;   // (D33.restaurant names no card)
        size_t seq = 0;
        const Record u = user_of(card, &seq);
        if (u.empty())
            return "<D33 status=\"112\" card_id=\"" + text + "\" card_model=\"" + esc(code) + "\" softidcode=\"" + esc(model.substr(0, 19)) + "\"/>";
        Record c33 = record("C33", card);
        const bool avenue1 = !attr(c33, "seq").empty();
        // a visit more than 60 days after the last: its tickets and points are gone (1st Avenue's rule)
        const long last = eemall_day(attr(c33, "date")), day = eemall_day(today);
        if (last >= 0 && day - last > EEMALL_KEEP_DAYS && (n(c33, "point") != "0" || n(c33, "ticket") != "0")) {
            if (log) log("ee'MALL: card " + card + ": last visit " + attr(c33, "date") + ", over " + std::to_string(EEMALL_KEEP_DAYS) + " days: its points and tickets are gone");
            c33["point"] = "0", c33["ticket"] = "0";
            keep("C33", card, c33);
        }
        const std::string who = "konami_id=\"" + esc(attr(u, "user")) + "\" passwd=\"" + hex_md5(attr(u, "pass")) + "\" card_id=\"" + text + "\" card_model=\"" + esc(code) + "\"";
        const Record d = record("D33", card);
        if (d.empty())
            return "<D33 status=\"0\" userid_seq=\"" + std::to_string(seq) + "\" " + who + " played=\"" + (avenue1 ? "2" : "1") + "\"/>";
        std::string items;
        for (const auto &it : eemall_items(attr(d, "items")))   // "number/wear"
            items += "<i n=\"" + esc(it.first) + "\" wear=\"" + (it.second == "1" ? "true" : "false") + "\"/>";
        return "<D33 status=\"0\" " + who + " eid=\"" + card + "\" point=\"" + n(c33, "point") + "\" ticket=\"" + n(c33, "ticket") + "\" mail=\"0\"><malls name=\"" +
               esc(attr(d, "name")) + "\" eyes_type=\"" + n(d, "eyes_type") + "\" hair_type=\"" + n(d, "hair_type") + "\" mouth_type=\"" + n(d, "mouth_type") +
               "\" area_code=\"" + n(d, "area_code") + "\" sex=\"" + n(d, "sex") + "\" birth_month=\"" + n(d, "birth_month") + "\" birth_day=\"" +
               n(d, "birth_day") + "\" comments=\"" + esc(attr(d, "comments")) + "\"/>" + items + "</D33>";
    }
    static const char *const MALLS[] = {"name", "eyes_type", "hair_type", "mouth_type", "area_code", "sex", "birth_month", "birth_day", "comments"};
    if (f == "first") {
        // the avatar made at a first visit (eemall2.exe 0x40a64a): the card (card_id in the station's
        // card text), its avatar. Its eid from now on is the card's number
        const std::string card = eemall2_card_hex(attr(r.attrs, "card_id"));
        if (card.empty() || !safe_name(card)) return "<D33 status=\"110\"/>";
        Record d = record("D33", card);
        for (const char *k : MALLS) d[k] = attr(r.attrs, k);
        d["since"] = today;
        keep("D33", card, d);
        if (log) log("ee'MALL 2nd avenue: card " + card + ": its first visit, an avatar made");
        return "<D33 status=\"0\"/>";
    }
    if (f == "write") {
        // the visit's saves (eemall2.exe 0x40a25a, 0x40a85f, 0x40a9bd): inc_point and inc_ticket are
        // what changed since the last (added to the card's record shared with 1st Avenue); <malls>
        // the avatar (update="true": all of it, else only the face's three parts); <item num type
        // wear> the player's items; <sendmail>/<readmail> the POST OFFICE's (no mail between players
        // here: not kept); shop_no and minigame_no where it was
        if (!eid_ok) return "<D33 status=\"110\"/>";
        Record c33 = record("C33", eid), d = record("D33", eid);
        const long point = std::clamp(num(c33, "point") + num(r.attrs, "inc_point"), 0L, 9999999L);
        const long ticket = std::clamp(num(c33, "ticket") + num(r.attrs, "inc_ticket"), 0L, 99999L);
        c33["point"] = std::to_string(point), c33["ticket"] = std::to_string(ticket), c33["date"] = today;
        keep("C33", eid, c33);
        std::string items;
        bool listed = false;
        for (const Element &e : elements(r.inner)) {
            if (e.name == "malls") {
                const bool all = attr(e.attrs, "update").compare(0, 4, "true") == 0;
                for (const char *k : MALLS)
                    if (all || !std::strcmp(k, "eyes_type") || !std::strcmp(k, "hair_type") || !std::strcmp(k, "mouth_type")) d[k] = attr(e.attrs, k);
                if (all || !attr(e.attrs, "dressed").empty()) d["dressed"] = attr(e.attrs, "dressed");
            } else if (e.name == "item") {
                const std::string no = attr(e.attrs, "num");
                listed = true;
                if (!no.empty() && no.size() <= 8 && no.find_first_not_of("0123456789abcdefABCDEF") == std::string::npos)
                    items += (items.empty() ? "" : ",") + no + "/" + (attr(e.attrs, "wear").compare(0, 4, "true") == 0 ? "1" : "0");
            }
        }
        if (listed) d["items"] = items;
        if (!d.empty()) keep("D33", eid, d);
        if (log)
            log("ee'MALL 2nd avenue: card " + eid + ": " + attr(r.attrs, "inc_point") + " points, " + attr(r.attrs, "inc_ticket") + " tickets (now " +
                std::to_string(point) + ", " + std::to_string(ticket) + "; place " + attr(r.attrs, "shop_no") + ", game " + attr(r.attrs, "minigame_no") + ")");
        return "<D33 status=\"0\"/>";
    }
    if (f == "logout") return "<D33 status=\"0\"/>";
    if (f == "infomsg") return "<D33 status=\"0\" message=\"\"/>";   // INFORMATION's message: none
    if (f == "getibook") {   // the item book: the items the player has
        std::string items;
        if (eid_ok)
            for (const auto &it : eemall_items(attr(record("D33", eid), "items"))) items += "<i n=\"" + esc(it.first) + "\"/>";
        return "<D33 status=\"0\">" + items + "</D33>";
    }
    if (f == "getabook" || f == "setabook") {
        // the address book (POST OFFICE's friends: up to 10 <address malls konami_id/>, setabook always
        // sends ten), kept with the avatar
        if (!eid_ok) return "<D33 status=\"110\"/>";
        Record d = record("D33", eid);
        if (f == "setabook") {
            std::string book;
            for (const Element &e : elements(r.inner))
                if (!attr(e.attrs, "konami_id").empty() && book.size() < 2000)
                    book += to_line({{"malls", attr(e.attrs, "malls")}, {"konami_id", attr(e.attrs, "konami_id")}});
            store_->put(tables::player, {"D33", eid + "-abook"}, book);
            return "<D33 status=\"0\"/>";
        }
        std::string out;
        for (const Record &a : from_lines(store_->get(tables::player, {"D33", eid + "-abook"})))
            out += "<address malls=\"" + esc(attr(a, "malls")) + "\" konami_id=\"" + esc(attr(a, "konami_id")) + "\"/>";
        return "<D33 status=\"0\">" + out + "</D33>";
    }
    if (f == "recvbox" || f == "sendbox") return "<D33 status=\"0\"/>";   // POST OFFICE: no mail between players
    if (f == "getpb") return "<D33 status=\"0\"/>";                        // POLICE BOX: nothing handed in
    if (f == "setpb") return "<D33 status=\"0\"/>";
    if (f == "checkid") {
        // the KONAMI ID page's check of a new ID: the status is the answer (113: taken, 0: free)
        for (const Record &u : from_lines(store_->get(tables::users, {})))
            if (attr(u, "user") == attr(r.attrs, "konami_id")) return "<D33 status=\"113\"/>";
        return "<D33 status=\"0\"/>";
    }
    if (f == "restaurant") {
        // RESTAURANT's event (event_code; the station takes a failed call as 102, eemall2.exe 0x40b1e3,
        // as 1st Avenue does): 1st Avenue's rule and settings (restrant.get above), the free dish once
        // a day per card over both stations
        const Game *g = game_by_id("eemall");
        const std::string v = g ? setting(*store_, *g, "restaurant_gift") : "";
        const long rule = v.empty() ? 1 : std::strtol(v.c_str(), nullptr, 10);
        const auto who = eemall_visitor_.find(src_);
        bool gift = rule == 2;
        if (rule == 1 && who != eemall_visitor_.end()) {
            Record p = record("C33", who->second);
            if (attr(p, "gift") != today) gift = true, p["gift"] = today, keep("C33", who->second, p);
        }
        if (gift) return "<D33 status=\"0\" event_code=\"0\"/>";
        const std::string s = g ? setting(*store_, *g, "restaurant_specials") : "";
        static const char *const menu[] = {"102", "100", "101", "9999"};
        return std::string("<D33 status=\"0\" event_code=\"") + menu[(s.empty() ? 3 : std::strtol(s.c_str(), nullptr, 10)) & 3] + "\"/>";
    }
    return "";
}

// ---- the station's state, read without serving (eemall.h): hiraku-eamuse --eemall-status, the pages
namespace {

std::string json_text(const std::string &s) {
    std::string o = "\"";
    for (unsigned char ch : s) {
        if (ch == '"' || ch == '\\') o += '\\', o += (char)ch;
        else if (ch < 0x20) {
            char b[8];
            std::snprintf(b, sizeof b, "\\u%04x", ch);
            o += b;
        } else o += (char)ch;
    }
    return o + "\"";
}

std::string file_text(const std::string &path) {
    std::ifstream in(path, std::ios::binary);
    return in ? std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()) : std::string();
}

std::vector<std::string> split(const std::string &s, char by) {
    std::vector<std::string> v;
    size_t at = 0;
    for (size_t e; (e = s.find(by, at)) != std::string::npos; at = e + 1) v.push_back(s.substr(at, e - at));
    v.push_back(s.substr(at));
    return v;
}

std::string trim(std::string s) {
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' ' || s.back() == '\t')) s.pop_back();
    size_t b = 0;
    while (b < s.size() && (s[b] == ' ' || s[b] == '\t')) b++;
    return s.substr(b);
}

// a file's time, as "YYYY-MM-DDTHH:MM:SSZ" ("" if none)
std::string file_time(const std::string &path) {
    namespace fs = std::filesystem;
    std::error_code ec;
    const auto t = fs::last_write_time(path, ec);
    if (ec) return "";
    const auto sys_t = std::chrono::system_clock::now() + std::chrono::duration_cast<std::chrono::system_clock::duration>(t - fs::file_time_type::clock::now());
    const std::tm u = sys::utc(std::chrono::system_clock::to_time_t(sys_t));
    char b[80];
    std::snprintf(b, sizeof b, "%04d-%02d-%02dT%02d:%02d:%02dZ", u.tm_year + 1900, u.tm_mon + 1, u.tm_mday, u.tm_hour, u.tm_min, u.tm_sec);
    return b;
}

// A game installed in HIRAKU's folder (dumps/<id>/machine.txt, as the launcher and tools/eemall_catalogue.py
// see it); hdd: one that names its disk (the catalogue reads pop'n 12's and 13's songs from it)
bool installed(const std::string &root, const char *id, bool hdd) {
    const std::string m = file_text(root + "/dumps/" + id + "/machine.txt");
    if (m.empty()) return sys::exists(root + "/dumps/" + id + "/machine.txt") && !hdd;
    if (!hdd) return true;
    for (const std::string &line : split(m, '\n'))
        if (const size_t eq = line.find('='); eq != std::string::npos && trim(line.substr(0, eq)) == "hdd" && !trim(line.substr(eq + 1)).empty()) return true;
    return false;
}

std::string day_text(long day) {
    const std::tm u = sys::utc((std::time_t)day * 86400 + 43200);
    char b[48];
    std::snprintf(b, sizeof b, "%04d-%02d-%02d", u.tm_year + 1900, u.tm_mon + 1, u.tm_mday);
    return b;
}

}  // namespace

std::string eemall_card(const std::string &c) {
    std::string o;
    for (char ch : c) {
        if (ch == ' ' || ch == '-') continue;
        if (!std::isalnum((unsigned char)ch)) return "";
        o += (char)std::toupper((unsigned char)ch);
    }
    return o.size() >= 8 && o.size() <= 32 && safe_name(o) ? o : "";
}

std::string eemall_status_json(const Store &st, const EemallAsk &ask) {
    const bool mode = eemall_station_mode(st, ask.shop), open = eemall_songs_open(st);
    const bool booted = !st.get(tables::eemall_station, {}).empty();
    const long station_setting = eemall_setting(st, "station", -1);
    const bool shop_made = !ask.shop.empty() && sys::exists(ask.shop + "/sum/file.xml");
    std::string o = "{\n";
    // station mode and why
    const char *why = station_setting == 1 ? "setting" : station_setting == 0 ? "off_by_setting" : booted ? "station_booted" : shop_made ? "shop" : "none";
    o += "  \"station_mode\": " + std::string(mode ? "true" : "false") + ",\n";
    o += "  \"station_mode_why\": " + json_text(why) + ",\n";
    o += "  \"station_booted\": " + std::string(booted ? "true" : "false") + ",\n";
    o += "  \"songs_open\": " + std::string(open ? "true" : "false") + ",\n";
    // the games installed (with --root)
    const bool has_root = !ask.root.empty();
    const bool i_station = has_root && installed(ask.root, "eemall", false), i12 = has_root && installed(ask.root, "popn12", true),
               i13 = has_root && installed(ask.root, "popn13", true);
    if (has_root)
        o += "  \"installed\": {\"eemall\": " + std::string(i_station ? "true" : "false") + ", \"popn12\": " + (i12 ? "true" : "false") +
             ", \"popn13\": " + (i13 ? "true" : "false") + "},\n";
    else o += "  \"installed\": null,\n";
    // the shop: its own summary (shop.txt), else counted from its catalogue.txt (a shop made before it)
    std::map<std::string, std::string> titles;   // "family/item": title
    {
        long songs = -1, price = -1;
        std::vector<std::string> games;
        std::string made, from;
        if (shop_made) {
            const std::string catalogue = file_text(ask.shop + "/catalogue.txt");
            long counted = 0;
            for (const std::string &line : split(catalogue, '\n')) {
                if (line.empty() || line[0] == '#') continue;
                const std::vector<std::string> f = split(trim(line), '\t');
                if (f.size() < 6) continue;
                counted++;
                titles[f[1] + "/" + f[2]] = f[4];
                if (price < 0) price = std::strtol(f[3].c_str(), nullptr, 10);
                for (const std::string &g : split(f[5], ','))
                    if (!g.empty() && std::find(games.begin(), games.end(), g) == games.end()) games.push_back(g);
            }
            const std::string summary = file_text(ask.shop + "/shop.txt");
            if (!summary.empty()) {
                from = "shop.txt";
                for (const std::string &line : split(summary, '\n')) {
                    const size_t eq = line.find('=');
                    if (eq == std::string::npos) continue;
                    const std::string k = trim(line.substr(0, eq)), v = trim(line.substr(eq + 1));
                    if (k == "songs") songs = std::strtol(v.c_str(), nullptr, 10);
                    else if (k == "price") price = std::strtol(v.c_str(), nullptr, 10);
                    else if (k == "made") made = v;
                    else if (k == "games") {
                        games.clear();
                        for (const std::string &g : split(v, ','))
                            if (!g.empty()) games.push_back(g);
                    }
                }
            } else if (!catalogue.empty()) {
                from = "catalogue.txt";
                songs = counted;
                made = file_time(ask.shop + "/catalogue.txt");
            }
        }
        std::string none, detail;
        if (!shop_made) {
            // (the tool's marker: why on its first line, then the price setting that run had)
            const std::string marker = file_text(ask.shop.empty() ? "" : ask.shop + ".tried");
            const std::string tried = trim(marker.substr(0, marker.find('\n')));
            if (has_root && !i_station) none = "no_station";
            else if (has_root && !i12 && !i13) none = "no_popn12_13";
            else if (!tried.empty()) none = tried == "no songs read" ? "no_songs_read" : "failed", detail = tried.substr(0, 300);
            else none = "not_made";
        }
        std::string gl;
        for (const std::string &g : games) gl += (gl.empty() ? "" : ", ") + json_text(g);
        o += "  \"shop\": {\n";
        o += "    \"made\": " + std::string(shop_made ? "true" : "false") + ",\n";
        o += "    \"served\": " + std::string(shop_made && mode ? "true" : "false") + ",\n";
        o += "    \"songs\": " + (songs >= 0 ? std::to_string(songs) : std::string("null")) + ",\n";
        o += "    \"games\": [" + gl + "],\n";
        o += "    \"price\": " + (price >= 0 ? std::to_string(price) : std::string("null")) + ",\n";
        o += "    \"made_at\": " + (made.empty() ? std::string("null") : json_text(made)) + ",\n";
        o += "    \"summary\": " + (from.empty() ? std::string("null") : json_text(from)) + ",\n";
        o += "    \"why_none\": " + (none.empty() ? std::string("null") : json_text(none)) + ",\n";
        o += "    \"detail\": " + (detail.empty() ? std::string("null") : json_text(detail)) + "\n";
        o += "  },\n";
    }
    // the settings, as the answers read them
    {
        const Game *g = game_by_id("eemall");
        std::string s;
        if (g)
            for (const Setting &x : g->settings) {
                const std::string v = trim(setting(st, *g, x.name));
                char *end = nullptr;
                const long n = std::strtol(v.c_str(), &end, 10);
                s += (s.empty() ? "" : ", ") + json_text(x.name) + ": " + (x.kind == Setting::number && end != v.c_str() && !*end ? std::to_string(n) : json_text(v));
            }
        o += "  \"settings\": {" + s + "}";
    }
    if (ask.card) {
        const std::string card = eemall_card(*ask.card);
        o += ",\n  \"card\": ";
        if (card.empty()) o += "{\"valid\": false}";
        else {
            bool known = false;
            for (const Identity &id : players(st))
                if (eemall_card(id.card) == card) { known = true; break; }
            const std::vector<Record> pv = from_lines(st.get(tables::player, {"C33", card}));
            const Record p = pv.empty() ? Record{} : pv[0];
            bool kid = false;
            for (const Record &u : from_lines(st.get(tables::users, {})))
                if (("," + attr(u, "cards") + ",").find("," + card + ",") != std::string::npos && !attr(u, "user").empty()) kid = true;
            known = known || !pv.empty() || kid;
            // the songs bought (by family), and the owner's hand list (station mode off)
            long d11 = 0, c20 = 0;
            std::string owned;
            for (const Record &s : from_lines(st.get(tables::eemall_owned, {card}))) {
                const std::string fam = attr(s, "family");
                const long item = num(s, "num");
                if (item <= 0) continue;
                if (fam == "D11") d11++;
                else if (fam == "C20") c20++;
                const auto t = titles.find(fam + "/" + std::to_string(item));
                owned += std::string(owned.empty() ? "" : ",\n") + "      {\"family\": " + json_text(fam) + ", \"item\": " + std::to_string(item) +
                         ", \"station\": " + std::to_string(num(s, "station")) + ", \"title\": " + (t == titles.end() ? std::string("null") : json_text(t->second)) + "}";
            }
            long listed = 0;
            for (const std::string &line : split(st.get(tables::eemall, {card}), '\n'))
                if (std::strtol(line.c_str(), nullptr, 10) > 0) listed++;
            // what each game is given now (eemall.get: songs_open, station mode, else the hand list)
            const long g12 = open ? EEMALL_OPEN_ITEMS : mode ? d11 : listed, g10 = mode ? c20 : listed;
            const long last = eemall_day(attr(p, "date"));
            o += "{\n";
            o += "    \"valid\": true,\n";
            o += "    \"known\": " + std::string(known ? "true" : "false") + ",\n";
            o += "    \"konami_id\": " + std::string(kid ? "true" : "false") + ",\n";
            o += "    \"visited\": " + std::string(!attr(p, "seq").empty() ? "true" : "false") + ",\n";
            o += "    \"points\": " + std::to_string(num(p, "point")) + ",\n";
            o += "    \"points_waiting\": " + std::to_string(num(p, "pending")) + ",\n";
            o += "    \"tickets\": " + std::to_string(num(p, "ticket")) + ",\n";
            o += "    \"last_visit\": " + (last >= 0 ? json_text(attr(p, "date")) : std::string("null")) + ",\n";
            o += "    \"kept_until\": " + (last >= 0 ? json_text(day_text(last + EEMALL_KEEP_DAYS)) : std::string("null")) + ",\n";
            o += "    \"bought\": {\"D11\": " + std::to_string(d11) + ", \"C20\": " + std::to_string(c20) + "},\n";
            o += "    \"owner_list\": " + std::to_string(listed) + ",\n";
            o += "    \"songs\": {\"popn10\": " + std::to_string(g10) + ", \"popn12\": " + std::to_string(g12) + ", \"popn13\": " + std::to_string(g12) + "},\n";
            o += "    \"owned\": [" + (owned.empty() ? std::string("]") : "\n" + owned + "\n    ]") + "\n";
            o += "  }";
        }
    }
    return o + "\n}\n";
}

}  // namespace hk::ea
