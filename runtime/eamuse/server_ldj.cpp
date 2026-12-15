// SPDX-License-Identifier: GPL-3.0-or-later
// A later PC beatmania IIDX (model LDJ, games.cpp's iidx-pc-later row) on the server (server.h): its
// own modules, named after its version (games.cpp's module_prefix + pc, music, shop, grade, lobby,
// streaming, gameSystem), matched here by their suffix (module_suffix()).
//
// Each method's answer has a parser of the game's own (a method table per module: name, then three
// routines, the parser last). A field the parser reads and doesn't find fails the call (the game's log:
// "receiver returns failure"); a part it may do without is left out until it is kept. The answer's
// status is read too: the game turns it into a result its card flow branches on (0 fine; oldget's 1
// "this card can't be used").
//
// A card's life (docs/EAMUSE3.md): cardmng inquire (server_popn.cpp: 112 for a card the server doesn't
// know, binded 1 when the card has this game's player). A new card: the terms, a new PIN (getrefid),
// NAME ENTRY, pc reg (rid name pid: the answer's id is the player's IIDX ID). A card the server knows
// without this game's player (binded 0): the PIN (authpass; a wrong one is 116), pc delete, cardmng
// bindmodel, pc oldget and pc getname: an older game's player is shown (its name and prefecture) with
// "change DJ NAME and area?", then pc takeover. Then pc get rid: the player, the scores (music
// getrank), and after each stage music reg, after a dan course grade raised, at the credit's end pc
// save iidxid (the options and the settings pc get reads in the same shape, given back by it).
// The players are kept as the older PC IIDX games' are (server_iidx.cpp): a line a player in the
// game's iidx-LDJ-players, by the card's ref id (rid) with the IIDX ID, so what reads those reads
// these (readers.cpp), and a card with a player of an older PC IIDX game and none of this one is
// offered it (oldget, getname, takeover: the name, IIDX ID and prefecture carried over).
#include "eamuse/server_parts.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <map>

namespace hk::ea {

namespace {

// pc get's <pcdata>: every attribute is needed (the parser fails without one). Beside the player's
// IIDX ID, name, prefecture and play counts, the options pc save sends under the same names (and two
// of its own: s_achi / d_achi kept as sach / dach), with a new player's value (0: the game's choice)
const char *const OPTIONS[] = {
    "mode", "category", "pmode", "ngrade", "rtype", "naviflg", "bgnasst", "player_kind", "sp_opt", "dp_opt", "dp_opt2", "gpos",
    "s_sorttype", "d_sorttype", "s_pace", "d_pace", "s_gno", "d_gno", "s_sub_gno", "d_sub_gno", "s_gtype", "d_gtype",
    "s_sdlen", "d_sdlen", "s_sdtype", "d_sdtype", "s_timing", "d_timing", "s_notes", "d_notes", "s_judge", "d_judge",
    "s_judgeAdj", "d_judgeAdj", "s_hispeed", "d_hispeed", "s_liflen", "d_liflen", "s_disp_judge", "d_disp_judge",
    "s_opstyle", "d_opstyle", "s_graph_score", "d_graph_score", "s_auto_scrach", "d_auto_scrach", "s_gauge_disp",
    "d_gauge_disp", "s_lane_brignt", "d_lane_brignt", "s_camera_layout", "d_camera_layout", "s_ghost_score",
    "d_ghost_score", "s_tsujigiri_disp", "d_tsujigiri_disp", "s_auto_adjust", "d_auto_adjust", "s_timing_split",
    "d_timing_split", "s_visualization", "d_visualization", "s_classic_hispeed", "d_classic_hispeed",
    "movie_thumbnail", "s_laneobj_brignt", "d_laneobj_brignt"};
// the next version's (modules IIDX34...) <pcdata> reads these too (its parser fails without them; the
// earlier versions' answers are left as they were)
const char *const OPTIONS_34[] = {"mdetail", "s_bpm_notice", "d_bpm_notice", "s_sd_adjust", "d_sd_adjust", "s_disp_area_fix",
                                  "d_disp_area_fix", "s_always_disp_num", "d_always_disp_num"};
// the oldest version's (modules IIDX32...) reads one more, in place of naviflg and bgnasst (which it
// doesn't read: they stay, as attributes a parser doesn't ask for are passed over)
const char *const OPTIONS_32[] = {"bgnflg"};
// the version a module's name says (IIDX33pc: 33), 0 if none
int version_of(const std::string &module) {
    return module.rfind("IIDX", 0) == 0 ? std::atoi(module.c_str() + 4) : 0;
}
// where a player's <lightning_setting> is kept: each version's parser reads its own set of attributes
// (the brightnesses differ in all three), so a version gets back only the one it saved itself (the
// middle version's under the name it always had)
std::string lightning_key(int ver) {
    return ver == 33 || ver == 0 ? "x.lightning_setting" : "x.lightning_setting.v" + std::to_string(ver);
}

// the older PC IIDX games whose players a card may carry over (server_iidx.cpp's), the newest first:
// EMPRESS, DJ TROOPERS, GOLD, DistorteD, HAPPY SKY, RED, 10th style
const char *const OLDER[] = {"I00", "HDD", "GLD", "FDD", "ECO", "E11", "D01"};

// what pc save sends that is the call's, not the player's
bool not_kept(const std::string &k) {
    for (const char *x : {"method", "iidxid", "cltype", "lid", "cid", "ctype", "ccode", "bookkeep", "s_achi", "d_achi"})
        if (k == x) return true;
    return false;
}

std::string a(const char *name, const std::string &v) { return std::string(" ") + name + "=\"" + esc(v) + "\""; }

// A request's top-level children, each as its name and its whole text (<x ...>...</x> or <x .../>)
std::vector<std::pair<std::string, std::string>> top_children(const std::string &inner) {
    std::vector<std::pair<std::string, std::string>> out;
    int depth = 0;
    size_t start = 0;
    std::string name;
    for (size_t at = inner.find('<'); at != std::string::npos; at = inner.find('<', at + 1)) {
        const size_t gt = inner.find('>', at);
        if (gt == std::string::npos) break;
        const bool closing = inner[at + 1] == '/', self = inner[gt - 1] == '/';
        if (closing) {
            if (--depth == 0) out.push_back({name, inner.substr(start, gt + 1 - start)});
        } else {
            if (depth == 0) {
                start = at;
                const size_t e = inner.find_first_of(" />", at + 1);
                name = inner.substr(at + 1, e - at - 1);
            }
            if (self) {
                if (depth == 0) out.push_back({name, inner.substr(start, gt + 1 - start)});
            } else depth++;
        }
        at = gt;
    }
    return out;
}

// pc save's parts given back by pc get as they were sent (the same element, attributes and typed
// children in both: the game's save builder and get parser, checked one by one): the lightning
// cabinet's settings (headphone volume, sliders, lights, keyboard...), the notes radar of each
// style, the language, the secret songs' and LEGGENDARIA charts' flags (s64 x3 each). A part's text is kept whole (x.NAME, x.notes_radar.STYLE)
const char *const ECHOED[] = {"lightning_setting", "notes_radar", "language_setting", "secret", "leggendaria"};
// pc get's <secret> (flg1-flg5) and <leggendaria> (flg1, flg2), each flag s64 x3, every bit set: what the
// launcher's unlocks (settings unlock_songs, unlock_charts) give every player in place of the player's own
std::string all_flags(const char *name, int n) {
    std::string out = std::string("<") + name + ">";
    for (int k = 1; k <= n; k++) out += "<flg" + std::to_string(k) + " __type=\"s64\" __count=\"3\">-1 -1 -1</flg" + std::to_string(k) + ">";
    return out + "</" + name + ">";
}
// a list's words, split at commas and spaces
std::vector<std::string> words(const std::string &list) {
    std::vector<std::string> out;
    std::string w;
    for (const char c : list + ",") {
        if (c != ',' && c != ' ') w += c;
        else if (!w.empty()) out.push_back(w), w.clear();
    }
    return out;
}
std::string idstr(const std::string &id) { return id.size() == 8 ? id.substr(0, 4) + "-" + id.substr(4) : id; }

}  // namespace

std::string Server::answer_ldj(const Game &g, const Call &, const Request &r, const std::string &) {
    if (g.family != Family::iidx_pc_later) return "";
    const std::string mod = module_suffix(r.module), &m = r.module, &f = r.method;
    // a setting of the game's (games.cpp: unlock_songs, unlock_charts, paseli) set to 1
    auto on = [&](const char *name) { return setting_of(g, name).rfind("1", 0) == 0; };
    // The pretend PASELI (setting paseli, off by default). The cabinet asks for it itself
    // (pcbtracker alive ecflag="1"; its eacoin enable is 1 as it ships): pcbtracker's ecenable 1 lets it
    // offer PASELI, the card's ecflag 1 (cardmng inquire, server_popn.cpp) lets the card pay. The
    // e-AMUSE3 eacoin service as bemaniutils documents it, each answer's names checked against the
    // game's avs2-ea3 parsers: checkin (cardtype cardid passwd ectype, at the card's PIN) opens a session:
    // sequence, acstatus, acid, acname, balance, sessid; consume (sessid sequence payment service itemtype detail):
    // acstatus, autocharge, balance; getbalance: acstatus, balance; checkout, opcheckin, opcheckout:
    // status only. Every payment is accepted, written to paseli-log-LDJ (a line each: the card or session,
    // the payment, service, item and detail), and the balance never goes down. (On the rig the game then
    // offers PASELI, with the balance shown, and a PASELI row of its payment window, taken, sends the
    // consume: docs/EAMUSE3.md). paseli 2 (a test): the same, but every payment refused (consume's
    // acstatus 1, the balance 0), logged with refused=1, for the game's own refusal
    const bool refuse = setting_of(g, "paseli").rfind("2", 0) == 0;
    if (on("paseli") || refuse) {
        static const char *const BALANCE = "99999";
        if (m == "pcbtracker" && f == "alive")
            return "<pcbtracker status=\"0\" expire=\"1200\" ecenable=\"1\" eclimit=\"0\" limit=\"0\"" +
                   a("time", std::to_string((long long)(now ? now() : (int64_t)time(nullptr)))) + "/>";
        if (m == "eacoin") {
            const std::string card = attr(r.attrs, "cardid").empty() ? child(r.inner, "cardid") : attr(r.attrs, "cardid");
            if (f == "checkin" || f == "opcheckin")
                return "<eacoin status=\"0\"><sequence __type=\"s16\">1</sequence><acstatus __type=\"u8\">0</acstatus>"
                       "<acid __type=\"str\">HIRAKU</acid><acname __type=\"str\">HIRAKU</acname><balance __type=\"s32\">" +
                       std::string(BALANCE) + "</balance><sessid __type=\"str\">" + esc(safe_name(card) ? card : "HIRAKU") + "</sessid></eacoin>";
            if (f == "consume") {
                Record line;
                for (const char *k : {"sessid", "sequence", "payment", "service", "itemtype", "detail"})
                    if (const std::string v = child(r.inner, k).empty() ? attr(r.attrs, k) : child(r.inner, k); !v.empty()) line[k] = v;
                line["balance"] = refuse ? "0" : BALANCE;
                if (refuse) line["refused"] = "1";
                store_->put(tables::paseli_log, {g.model}, store_->get(tables::paseli_log, {g.model}) + to_line(line));
                return std::string("<eacoin status=\"0\"><acstatus __type=\"u8\">") + (refuse ? "1" : "0") +
                       "</acstatus><autocharge __type=\"u8\">0</autocharge><balance __type=\"s32\">" + (refuse ? "0" : BALANCE) +
                       "</balance></eacoin>";
            }
            if (f == "getbalance")
                return "<eacoin status=\"0\"><acstatus __type=\"u8\">0</acstatus><balance __type=\"s32\">" + std::string(BALANCE) + "</balance></eacoin>";
            return "<eacoin status=\"0\"/>";
        }
    }
    if (mod.empty()) return "";
    auto ok = [&](const std::string &attrs = "", const std::string &children = "") {
        return "<" + m + " status=\"0\"" + attrs + (children.empty() ? "/>" : ">" + children + "</" + m + ">");
    };
    auto status = [&](int n) { return "<" + m + " status=\"" + std::to_string(n) + "\"/>"; };
    const Key players_key{g.model};
    std::vector<Record> players = from_lines(store_->get(tables::iidx_players, players_key));
    auto player = [&](const char *k, const std::string &v) -> Record * {
        if (v.empty()) return nullptr;
        for (Record &p : players)
            if (attr(p, k) == v) return &p;
        return nullptr;
    };
    auto save_players = [&] {
        std::string text;
        for (const Record &p : players) text += to_line(p);
        store_->put(tables::iidx_players, players_key, text);
    };
    // the card's player in the older PC IIDX games (server_iidx.cpp's players), the newest first: by
    // ref id (DistorteD on) or by the card's number (10th style to HAPPY SKY); empty: none
    auto older = [&](const std::string &rid) -> Record {
        if (rid.empty()) return {};
        std::vector<std::string> card_ids;
        for (const Record &c : from_lines(store_->get(tables::cards, {})))
            if (attr(c, "refid") == rid) card_ids.push_back(attr(c, "cardid"));
        for (const char *model : OLDER)
            for (const Record &p : from_lines(store_->get(tables::iidx_players, {model}))) {
                bool mine = attr(p, "rid") == rid;
                for (const std::string &c : card_ids) mine = mine || (!c.empty() && attr(p, "card") == c);
                if (mine && !attr(p, "id").empty()) return p;
            }
        return {};
    };
    // a new player's IIDX ID: the next after every one this game's and the older games' players have,
    // so that an older game's player taken over later keeps its own (from 1000-0001)
    auto next_id = [&] {
        long n = 10000000;
        for (const Record &x : players) n = std::max(n, std::atol(attr(x, "id").c_str()));
        for (const char *model : OLDER)
            for (const Record &x : from_lines(store_->get(tables::iidx_players, {model}))) n = std::max(n, std::atol(attr(x, "id").c_str()));
        return std::to_string(n + 1);
    };
    // a player's dan grades (grade raised's, kept as g.STYLE.GRADE = "stages achievement"): top[0] / top[1]
    // the highest passed in SP / DP (all four stages; -1 none), and pc get's <g> u8 x4 a grade played:
    // style, grade, stages cleared, achievement (%)
    auto grade_rows = [](const Record &p, long top[2]) {
        top[0] = top[1] = -1;
        std::string rows;
        for (const auto &[k, v] : p) {
            long style = 0, gid = 0, stages = 0, achi = 0;
            if (std::sscanf(k.c_str(), "g.%ld.%ld", &style, &gid) != 2 || std::sscanf(v.c_str(), "%ld %ld", &stages, &achi) != 2) continue;
            if (style < 0 || style > 1 || gid < 0 || gid > 255) continue;
            if (stages >= 4) top[style] = std::max(top[style], gid);
            rows += "<g __type=\"u8\" __count=\"4\">" + std::to_string(style) + " " + std::to_string(gid) + " " +
                    std::to_string(std::clamp(stages, 0L, 255L)) + " " + std::to_string(std::clamp(achi, 0L, 255L)) + "</g>";
        }
        return rows;
    };
    // The rivals: chosen in the launcher (the game has no rival search of its own), kept in
    // iidx-LDJ-rivals, a line a player: id, sp and dp the rivals' IIDX IDs (comma-separated, in the
    // order the game numbers them). pc get's <rlist>: a <rival> each, the game's list holding 6 a style
    // (spdp 1 SP, 2 DP; more are dropped by the game, so by the server too): the rival's IIDX ID, DJ
    // NAME, prefecture, dan grades (sg, dg: -1 none) and DJ points (sa, da), <is_robo> (needed: not a
    // CPU). Its Qpro (qprodata) and the challenge parts are optional: left out. A rival with no player
    // of this game here any more is left out
    auto rivals = [&](const std::string &id) {
        std::string out;
        for (const Record &line : from_lines(store_->get(tables::iidx_rivals, players_key))) {
            if (attr(line, "id") != id) continue;
            for (int style = 0; style < 2; style++) {
                int n = 0;
                for (const std::string &buf : words(attr(line, style ? "dp" : "sp"))) {
                    const Record *x = player("id", buf);
                    if (n == 6 || !x || buf == id) continue;
                    long top[2];
                    grade_rows(*x, top);
                    out += "<rival" + a("spdp", style ? "2" : "1") + a("id", buf) + a("id_str", idstr(buf)) + a("djname", attr(*x, "name")) +
                           a("pid", attr(*x, "pid").empty() ? "0" : attr(*x, "pid")) + a("sg", std::to_string(top[0])) +
                           a("dg", std::to_string(top[1])) + a("sa", x->count("sach") ? attr(*x, "sach") : "0") +
                           a("da", x->count("dach") ? attr(*x, "dach") : "0") + "><is_robo __type=\"bool\">0</is_robo></rival>";
                    n++;
                }
            }
            break;
        }
        return out;
    };
    // The test V-discs (setting vdiscs, off at 0): a player's count, the one its last pc save sent when
    // that was kept under the same setting (orb.rest, orb.from), else the setting's N; -1 with the
    // setting at 0 (no orb_data given, none kept: the answers as before)
    auto vdiscs = [&](const Record &p) -> long {
        const std::string n = setting_of(g, "vdiscs");
        const long v = std::clamp(std::atol(n.c_str()), 0L, 9999L);
        if (v <= 0) return -1;
        return p.count("orb.rest") && std::atol(attr(p, "orb.from").c_str()) == v ? std::atol(attr(p, "orb.rest").c_str()) : v;
    };
    if (mod == "pc") {
        // common: what the network offers every cabinet; with the test setting vip_pass_black 1 the
        // presence flag <vip_pass_black/> (the BLACK pass's), else not answered here (as before)
        if (f == "common") return on("vip_pass_black") ? ok("", "<vip_pass_black/>") : "";
        // oldget rid: status 0, then the game asks getname: an older game's player there (older()) is
        // offered to carry over (takeover; seen on the rig). An empty name was meant to send the game to
        // NAME ENTRY (reg): not seen through yet (a card known to the server with no IIDX player at all).
        // (Status 1 makes the game say the card can't be used, and the credit is played as a guest)
        if (f == "oldget") return ok();
        // reg rid name pid (after NAME ENTRY): the player made, its IIDX ID the answer's id (8 digits;
        // id_str as written on the screen). A card that has its player keeps it (say_kept)
        if (f == "reg") {
            const std::string rid = attr(r.attrs, "rid");
            if (!safe_name(rid)) return status(1);
            Record *p = player("rid", rid);
            if (p) say_kept(tables::iidx_players, players_key);
            else {
                players.push_back({{"rid", rid}, {"id", next_id()}, {"name", attr(r.attrs, "name")}, {"pid", attr(r.attrs, "pid")}});
                p = &players.back();
                save_players();
            }
            return ok(a("id", attr(*p, "id")) + a("id_str", idstr(attr(*p, "id"))));
        }
        // takeover rid cid did name oiidxid_str pid lid (the older game's player taken): this game's player
        // made with the older one's IIDX ID (a new one if another player of this game has it), its name and
        // prefecture as the game sends them; the answer's id is the player's IIDX ID. Only the name, ID
        // and prefecture carry over (the game asks nothing else of the older player)
        if (f == "takeover") {
            const std::string rid = attr(r.attrs, "rid");
            if (!safe_name(rid)) return status(1);
            Record *p = player("rid", rid);
            if (p) say_kept(tables::iidx_players, players_key);
            else {
                std::string id = attr(older(rid), "id");
                if (id.size() != 8 || player("id", id)) id = next_id();
                players.push_back({{"rid", rid}, {"id", id}, {"name", attr(r.attrs, "name")}, {"pid", attr(r.attrs, "pid")}});
                p = &players.back();
                save_players();
            }
            return ok(a("id", attr(*p, "id")));
        }
        // getname rid: the card's player's name, IIDX ID and prefecture (all three needed)
        if (f == "getname") {
            Record o;
            const Record *p = player("rid", attr(r.attrs, "rid"));
            if (!p && !(o = older(attr(r.attrs, "rid"))).empty()) p = &o;
            if (!p) return ok(a("name", "") + a("idstr", "") + a("pid", std::to_string(shop_pref())));   // none (meant: NAME ENTRY; untested)
            return ok(a("name", attr(*p, "name")) + a("idstr", idstr(attr(*p, "id"))) + a("pid", attr(*p, "pid")));
        }
        // get rid ...: the player. Needed: <pcdata> (each of its attributes), <grade sgid dgid>, <rlist>
        // and <rlist_sub>; every other part may be left out (the game's own values then)
        if (f == "get") {
            const Record *p = player("rid", attr(r.attrs, "rid"));
            if (!p) return status(1);
            const std::string id = attr(*p, "id");
            std::string pc = a("id", id) + a("idstr", idstr(id)) + a("name", attr(*p, "name")) + a("pid", attr(*p, "pid"));
            for (const char *k : {"spnum", "dpnum", "sach", "dach"}) pc += a(k, p->count(k) ? attr(*p, k) : "0");
            for (const char *k : OPTIONS) {
                // (pc save sends the lift as s_lift / d_lift: pc get reads it as s_liflen / d_liflen)
                const std::string k2 = !strcmp(k, "s_liflen") ? "s_lift" : !strcmp(k, "d_liflen") ? "d_lift" : k;
                pc += a(k, p->count(k) ? attr(*p, k) : p->count(k2) ? attr(*p, k2.c_str()) : "0");
            }
            const int ver = version_of(m);
            const bool next = ver >= 34;
            if (next)
                for (const char *k : OPTIONS_34) pc += a(k, p->count(k) ? attr(*p, k) : "0");
            if (ver == 32)
                for (const char *k : OPTIONS_32) pc += a(k, p->count(k) ? attr(*p, k) : "0");
            // pc save's parts given back (ECHOED, vskin_setting) and the dellers' total
            std::string parts;
            // (the secret songs' and LEGGENDARIA charts' flags: the player's own as the game saved them, or
            // all set with the launcher's unlocks on)
            const bool songs = on("unlock_songs"), charts = on("unlock_charts");
            for (const auto &[k, v] : *p)
                if (k.rfind("x.", 0) == 0 && !(songs && k == "x.secret") && !(charts && k == "x.leggendaria") &&
                    (k.rfind("x.lightning_setting", 0) != 0 || k == lightning_key(ver)))
                    parts += v;
            if (songs) parts += all_flags("secret", 5);
            if (charts) parts += all_flags("leggendaria", 2);
            // (the next version's has three brightnesses under other names: given back only once its own
            // pc save has sent all three, never an earlier version's one in their place)
            static const char *const VSKIN_34[] = {"subbg_brightness", "concentration_brightness", "entrybg_brightness"};
            if (next) {
                std::string vs;
                for (const char *k : VSKIN_34)
                    if (const std::string v = attr(*p, ("vskin_setting." + std::string(k)).c_str()); !v.empty()) vs += a(k, v);
                    else { vs.clear(); break; }
                if (!vs.empty()) parts += "<vskin_customize_setting" + vs + "/>";
            } else if (ver != 32 && p->count("vskin_setting.entry_bg_brightness"))   // (the oldest has none)
                parts += "<vskin_customize_setting" + a("entry_bg_brightness", attr(*p, "vskin_setting.entry_bg_brightness")) + "/>";
            if (p->count("deller.deller")) parts += "<deller" + a("deller", attr(*p, "deller.deller")) + "/>";
            // the test V-discs (setting vdiscs, vdiscs() above): the player's count (rest_orb), none present
            if (const long n = vdiscs(*p); n >= 0) parts += "<orb_data" + a("rest_orb", std::to_string(n)) + a("present_orb", "0") + "/>";
            // the dan grades (grade_rows()), the rivals chosen for this player (rivals())
            long top[2];
            const std::string rows = grade_rows(*p, top);
            return ok("", "<pcdata" + pc + "/><grade" + a("sgid", std::to_string(top[0])) + a("dgid", std::to_string(top[1])) + ">" + rows +
                              "</grade><rlist>" + rivals(id) + "</rlist><rlist_sub/>" + parts);
        }
        // save iidxid cltype ... (the credit's end): the options kept under their names, the DJ points
        // (s_achi, d_achi) as sach / dach, and a credit counted on the side played (cltype 0 SP, 1 DP)
        if (f == "save") {
            if (Record *p = player("id", attr(r.attrs, "iidxid"))) {
                for (const auto &[k, v] : r.attrs)
                    if (!not_kept(k)) (*p)[k] = v;
                if (r.attrs.count("s_achi")) (*p)["sach"] = attr(r.attrs, "s_achi");
                if (r.attrs.count("d_achi")) (*p)["dach"] = attr(r.attrs, "d_achi");
                for (const auto &[name, text] : top_children(r.inner)) {
                    if (text.find_first_of("\t\n") != std::string::npos) continue;
                    const std::vector<Element> els = elements(text);
                    if (els.empty()) continue;
                    // (with the launcher's unlocks on, the flags the game sends back are the ones pc get gave:
                    // the player's own are left as they were, so that turning the unlock off gives them back)
                    if ((name == "secret" && on("unlock_songs")) || (name == "leggendaria" && on("unlock_charts"))) continue;
                    for (const char *e : ECHOED)
                        if (name == e)
                            (*p)[name == "notes_radar"         ? "x.notes_radar." + attr(els.front().attrs, "style")
                                 : name == "lightning_setting" ? lightning_key(version_of(m))
                                                               : "x." + name] = text;
                    // the background's brightness of the sub screen's entry (vskin_setting; pc get reads
                    // it as vskin_customize_setting)
                    if (name == "vskin_setting")
                        for (const auto &[k, v] : els.front().attrs) (*p)[name + "." + k] = v;
                    // the dellers: save's deller is the credit's gain (the same 400 a credit whatever pc get
                    // gave it, seen on the rig), pc get's the player's total
                    if (name == "deller")
                        (*p)["deller.deller"] = std::to_string(std::atol(attr(*p, "deller.deller").c_str()) +
                                                               std::max(0L, std::atol(attr(els.front().attrs, "deller").c_str())));
                    // the test V-discs: orb_data's rest_orb is the player's count after the play as the game
                    // made it (the ones earned on: add_orb_normal / add_orb_event say those; a BLACK pass's 100
                    // taken off by the game only with pc common's <vip_pass_black/>, seen on the rig), kept
                    // with the setting it began from; the use of a DJ VIP PASS (use_vip_pass) said in the log
                    // (the line is said with the setting at 0 too, the count then not kept: "0 -> N")
                    if (name == "orb_data") {
                        const Record &o = els.front().attrs;
                        const std::string used = child(text, "use_vip_pass");   // a bool child, not an attribute
                        const long was = std::max(0L, vdiscs(*p)), now = std::clamp(std::atol(attr(o, "rest_orb").c_str()), 0L, 9999L);
                        if (vdiscs(*p) >= 0) {
                            (*p)["orb.rest"] = std::to_string(now);
                            (*p)["orb.from"] = std::to_string(std::clamp(std::atol(setting_of(g, "vdiscs").c_str()), 0L, 9999L));
                        }
                        fprintf(stderr, "e-AMUSEMENT: %s pc save: IIDX ID %s: V-discs %ld -> %ld (earned %s + %s), DJ VIP PASS used: %s\n",
                                g.model, attr(*p, "id").c_str(), was, now, attr(o, "add_orb_normal").empty() ? "0" : attr(o, "add_orb_normal").c_str(),
                                attr(o, "add_orb_event").empty() ? "0" : attr(o, "add_orb_event").c_str(),
                                used.empty() ? "0" : used.c_str());
                    }
                }
                const char *plays = std::atol(attr(r.attrs, "cltype").c_str()) == 1 ? "dpnum" : "spnum";
                (*p)[plays] = std::to_string(std::atol(attr(*p, plays).c_str()) + 1);
                save_players();
            }
            return ok();
        }
        // visit pid iidxid lid: the shop's visit counts and their bonuses (all six needed): none
        if (f == "visit") return ok(a("anum", "0") + a("snum", "0") + a("pnum", "0") + a("aflg", "0") + a("sflg", "0") + a("pflg", "0"));
        return "";
    }
    if (mod == "music") {
        // The scores: a line a chart a player in iidx-LDJ-scores (as the older PC IIDX games keep theirs,
        // readers.cpp reads them): id (the IIDX ID), mid, cl (the chart: 0-4 SP BEGINNER NORMAL HYPER
        // ANOTHER LEGGENDARIA, 5-9 DP's), the best EX score (ex) with its PGREATs and GREATs, the best
        // clear (clear, as music reg's cflg: 0 NO PLAY, 1 FAILED, 2 ASSIST, 3 EASY, 4 CLEAR, 5 HARD,
        // 6 EX HARD, 7 FULL COMBO), the fewest misses (miss, -1 none), the best DJ level (dj: 0 AAA ...
        // 7 F), plays and clears (a clear 2 or more), the best's ghost (64 bytes), gauge ghost (768
        // bytes) and options, as hex, and its day (days since 1970)
        const Key scores_key{g.model};
        auto load_scores = [&] { return from_lines(store_->get(tables::iidx_scores, scores_key)); };
        // music reg iidxid mid clid pgnum gnum mnum cflg dj_level opt opt2 <ghost> <ghost_gauge>
        // <music_play_log play_style note_id ...> (after each stage of a card's credit): the best kept.
        // Every part of the answer is optional (the clear rates, the shop's and weekly rankings, events'
        // results): none
        if (f == "reg") {
            const std::string iidxid = attr(r.attrs, "iidxid"), mid = attr(r.attrs, "mid");
            if (!safe_name(iidxid) || !safe_name(mid) || !player("id", iidxid)) return ok();
            // the chart: music_play_log's play_style and note_id when it is there, else clid (0-4 SP, 5-9 DP)
            long cl = std::atol(attr(r.attrs, "clid").c_str());
            for (const Element &e : elements(r.inner))
                if (e.name == "music_play_log" && e.attrs.count("play_style") && e.attrs.count("note_id")) {
                    cl = 5 * std::atol(attr(e.attrs, "play_style").c_str()) + std::atol(attr(e.attrs, "note_id").c_str());
                    break;
                }
            if (cl < 0 || cl > 9) return ok();
            const long pg = std::atol(attr(r.attrs, "pgnum").c_str()), gr = std::atol(attr(r.attrs, "gnum").c_str());
            const long ex = 2 * pg + gr, cflg = std::atol(attr(r.attrs, "cflg").c_str());
            const long miss = r.attrs.count("mnum") ? std::atol(attr(r.attrs, "mnum").c_str()) : -1;
            const long dj = r.attrs.count("dj_level") ? std::atol(attr(r.attrs, "dj_level").c_str()) : 7;
            std::vector<Record> scores = load_scores();
            Record *s = nullptr;
            for (Record &x : scores)
                if (attr(x, "id") == iidxid && attr(x, "mid") == mid && std::atol(attr(x, "cl").c_str()) == cl) s = &x;
            if (!s) {
                scores.push_back({{"id", iidxid}, {"mid", mid}, {"cl", std::to_string(cl)}, {"ex", "-1"}, {"clear", "0"}, {"miss", "-1"},
                                  {"dj", "7"}, {"plays", "0"}, {"clears", "0"}});
                s = &scores.back();
            }
            auto n = [&](const char *k) { return std::atol(attr(*s, k).c_str()); };
            auto hex_of = [&](const char *k, size_t bytes) {   // a bin child's text, when it is that size
                const std::string h = child(r.inner, k);
                if (h.size() != 2 * bytes || h.find_first_not_of("0123456789abcdefABCDEF") != std::string::npos) return std::string();
                return h;
            };
            if (ex > n("ex")) {   // a new best EX score: it, its ghost and the day (days since 1970)
                (*s)["ex"] = std::to_string(ex), (*s)["pg"] = std::to_string(pg), (*s)["gr"] = std::to_string(gr);
                (*s)["ghost"] = hex_of("ghost", 64), (*s)["gauge"] = hex_of("ghost_gauge", 768);
                (*s)["opt"] = attr(r.attrs, "opt"), (*s)["opt2"] = attr(r.attrs, "opt2");
                (*s)["day"] = std::to_string((long long)(now ? now() : (int64_t)time(nullptr)) / 86400);
            }
            (*s)["clear"] = std::to_string(std::max(n("clear"), cflg));
            if (miss >= 0 && (n("miss") < 0 || miss < n("miss"))) (*s)["miss"] = std::to_string(miss);
            (*s)["dj"] = std::to_string(std::min(n("dj"), std::max(0L, dj)));
            (*s)["plays"] = std::to_string(n("plays") + 1);
            if (cflg >= 2) (*s)["clears"] = std::to_string(n("clears") + 1);
            std::string text;
            for (const Record &x : scores) text += to_line(x);
            store_->put(tables::iidx_scores, scores_key, text);
            return ok(a("mid", mid) + a("clid", attr(r.attrs, "clid")));
        }
        // getrank iidxid cltype (0 SP, 1 DP) iidxid0.. is_robo0.. (the rivals pc get gave, by their row):
        // music select's lamps and scores. <style type> (the side), then an <m __type="s32" __count="17">
        // a song a player: the row (-1 the player's own; 0-5 the rival the request names iidxidN), the
        // song, its five charts' clears, EX scores and miss counts (-1 none). The DJ level is the game's
        // own, from the EX score
        if (f == "getrank") {
            const long side = std::atol(attr(r.attrs, "cltype").c_str()) == 1 ? 1 : 0;
            const std::vector<Record> all = load_scores();
            std::string children = "<style" + a("type", std::to_string(side)) + "/>";
            auto rows = [&](const std::string &iidxid, int row) {
                if (iidxid.empty()) return;
                std::map<long, std::array<long, 15>> songs;
                for (const Record &x : all) {
                    const long cl = std::atol(attr(x, "cl").c_str()) - 5 * side;
                    if (attr(x, "id") != iidxid || cl < 0 || cl > 4) continue;
                    auto it = songs.find(std::atol(attr(x, "mid").c_str()));
                    if (it == songs.end()) {
                        std::array<long, 15> e{};
                        for (int k = 10; k < 15; k++) e[k] = -1;
                        it = songs.emplace(std::atol(attr(x, "mid").c_str()), e).first;
                    }
                    it->second[cl] = std::atol(attr(x, "clear").c_str());
                    it->second[5 + cl] = std::max(0L, std::atol(attr(x, "ex").c_str()));
                    it->second[10 + cl] = std::atol(attr(x, "miss").c_str());
                }
                // (the oldest version reads the row as s16 x17, the later ones as s32 x17)
                const bool s16 = version_of(m) == 32;
                for (const auto &[mid, e] : songs) {
                    children += std::string("<m __type=\"") + (s16 ? "s16" : "s32") + "\" __count=\"17\">" + std::to_string(row) + " " + std::to_string(mid);
                    for (long v : e) children += " " + std::to_string(s16 ? std::clamp(v, -32768L, 32767L) : v);
                    children += "</m>";
                }
            };
            rows(attr(r.attrs, "iidxid"), -1);
            for (int k = 0; k < 6; k++)
                if (player("id", attr(r.attrs, ("iidxid" + std::to_string(k)).c_str()))) rows(attr(r.attrs, ("iidxid" + std::to_string(k)).c_str()), k);
            return ok("", children);
        }
        // appoint mid clid ctype iidxid ... (a song's ghost asked for on music select): the player's best's
        // ghost (<mydata>, 64 bytes), its gauge ghost (<my_gauge_data>, 768) and options; every part is
        // optional: none when there is no best yet (the shop's and the top players' are Konami's: none)
        if (f == "appoint") {
            const std::string iidxid = attr(r.attrs, "iidxid"), mid = attr(r.attrs, "mid");
            const long cl = std::atol(attr(r.attrs, "clid").c_str());
            auto best = [&](const std::string &id) -> Record {
                for (const Record &x : load_scores())
                    if (attr(x, "id") == id && attr(x, "mid") == mid && std::atol(attr(x, "cl").c_str()) == cl && attr(x, "ghost").size() == 128) return x;
                return {};
            };
            auto opt = [](const Record &x, const char *k) { return attr(x, k).empty() ? std::string("0") : attr(x, k); };
            std::string out;
            if (const Record x = best(iidxid); !x.empty()) {
                out += "<mydata __type=\"bin\"" + a("my_option", opt(x, "opt")) + a("my_option2", opt(x, "opt2")) + ">" + attr(x, "ghost") + "</mydata>";
                if (attr(x, "gauge").size() == 2 * 768) out += "<my_gauge_data __type=\"bin\">" + attr(x, "gauge") + "</my_gauge_data>";
            }
            // a rival's ghost (ctype 100, the rival's IIDX ID in subtype: the target kinds as bemaniutils
            // documents them): <sdata> its best's EX score, name, prefecture and IIDX ID, the ghost (64
            // bytes) and its options, <gauge_data> (768)
            if (attr(r.attrs, "ctype") == "100")
                if (const Record *rv = player("id", attr(r.attrs, "subtype")))
                    if (const Record x = best(attr(*rv, "id")); !x.empty()) {
                        out += "<sdata __type=\"bin\"" + a("score", attr(x, "ex")) + a("pid", opt(*rv, "pid")) + a("name", attr(*rv, "name")) +
                               a("riidxid", attr(*rv, "id")) + a("option", opt(x, "opt")) + a("option2", opt(x, "opt2")) + ">" + attr(x, "ghost") + "</sdata>";
                        if (attr(x, "gauge").size() == 2 * 768) out += "<gauge_data __type=\"bin\">" + attr(x, "gauge") + "</gauge_data>";
                    }
            return ok("", out);
        }
        // the rest, the smallest answers their parsers take (stand-ins): crate (the charts' clear rates,
        // <c mid> with 20 s32 each: none), play / lplay / nosave / breg (a guest's or a light credit's
        // stage: nothing kept), arenaCPU, movieinfo, retry, getranksub
        if (f == "crate" || f == "play" || f == "lplay" || f == "nosave" || f == "breg") return ok();
        return "";
    }
    // grade raised iidxid gtype gid cstage achi ... (after a dan course: the style, the grade, the stages
    // cleared, 4 passed, and the achievement in %): the player's best of that grade kept (the most stages,
    // then the highest achievement). The answer's pnum (needed): the players who passed that grade here
    if (mod == "grade" && f == "raised") {
        const std::string style = attr(r.attrs, "gtype"), gid = attr(r.attrs, "gid");
        const long stages = std::atol(attr(r.attrs, "cstage").c_str()), achi = std::atol(attr(r.attrs, "achi").c_str());
        if (Record *p = player("id", attr(r.attrs, "iidxid")); p && (style == "0" || style == "1") && safe_name(gid)) {
            const std::string k = "g." + style + "." + gid;
            long s0 = -1, a0 = -1;
            if (p->count(k)) std::sscanf(attr(*p, k.c_str()).c_str(), "%ld %ld", &s0, &a0);
            if (stages > s0 || (stages == s0 && achi > a0)) {
                (*p)[k] = std::to_string(stages) + " " + std::to_string(achi);
                save_players();
            }
        }
        long passed = 0;
        for (const Record &x : players) {
            long s1 = 0, a1 = 0;
            const std::string k = "g." + style + "." + gid;
            if (x.count(k) && std::sscanf(attr(x, k.c_str()).c_str(), "%ld %ld", &s1, &a1) == 2 && s1 >= 4) passed++;
        }
        return ok(a("pnum", std::to_string(passed)));
    }
    // shop getclosingtime lid: the shop's closing time. <exist> is needed, a bool node: none
    if (mod == "shop" && f == "getclosingtime") return ok("", "<exist __type=\"bool\">0</exist>");
    return "";
}

}  // namespace hk::ea
