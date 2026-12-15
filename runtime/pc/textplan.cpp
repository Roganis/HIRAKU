// SPDX-License-Identifier: GPL-3.0-or-later
// The 64-bit PC loader's [[text]]s: found in the module's file, in place or moved (textplan.h)
#include "textplan.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <map>
#include <set>
#include <unordered_set>

#include "x86dec.h"

namespace hk::pc {

namespace {
uint32_t u16(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8; }
uint32_t u32(const uint8_t *p) { return u16(p) | u16(p + 2) << 16; }
uint64_t u64(const uint8_t *p) { return u32(p) | (uint64_t)u32(p + 4) << 32; }
std::string hex(const std::vector<uint8_t> &b) {
    std::string h;
    char x[3];
    for (uint8_t v : b) snprintf(x, sizeof x, "%02x", v), h += x;
    return h;
}
std::string at_text(uint32_t rva) {
    char a[32];
    snprintf(a, sizeof a, "+0x%x", rva);
    return a;
}
}  // namespace

bool PeFile::open(const std::string &file) {
    *this = PeFile();
    const uint8_t *b = (const uint8_t *)file.data();
    const size_t n = file.size();
    if (n < 0x40 || b[0] != 'M' || b[1] != 'Z') return false;
    const uint32_t pe = u32(b + 0x3c);
    if ((uint64_t)pe + 24 + 0x70 > n || memcmp(b + pe, "PE\0\0", 4)) return false;
    const uint32_t nsec = u16(b + pe + 6), opt_size = u16(b + pe + 20);
    const uint8_t *opt = b + pe + 24;
    const uint32_t magic = u16(opt);
    uint32_t ndirs;
    const uint8_t *dirs;
    if (magic == 0x20b) pe64 = true, base = u64(opt + 24), ndirs = u32(opt + 108), dirs = opt + 112;
    else if (magic == 0x10b) base = u32(opt + 28), ndirs = u32(opt + 92), dirs = opt + 96;
    else return false;
    size = u32(opt + 56);
    const uint64_t sh = (uint64_t)pe + 24 + opt_size;
    if (sh + 40ull * nsec > n || (uint64_t)(dirs - b) + 8ull * std::min<uint32_t>(ndirs, 16) > n) return false;
    for (uint32_t k = 0; k < nsec; k++) {
        const uint8_t *h = b + sh + 40ull * k;
        Section s;
        s.vsize = u32(h + 8), s.va = u32(h + 12);
        const uint32_t raw = u32(h + 16), ptr = u32(h + 20), ch = u32(h + 36);
        if (!s.vsize) s.vsize = raw;
        s.code = (ch & 0x20000000u) || (ch & 0x20u);
        if (ptr < n) {
            s.raw = (uint32_t)std::min<uint64_t>({raw, s.vsize, n - ptr});
            s.data = b + ptr;
        }
        if ((uint64_t)s.va + s.vsize > size) continue;   // (a section past the image: left out)
        sections.push_back(s);
    }
    // the base relocation table: its 8-byte fields (DIR64); 4-byte ones (HIGHLOW) aren't pointers
    // a 64-bit image's code reads
    if (ndirs > 5 && !(u16(b + pe + 22) & 1)) {
        const uint32_t rel = u32(dirs + 5 * 8), rel_size = u32(dirs + 5 * 8 + 4);
        const uint8_t *r = rel_size ? at(rel, rel_size) : nullptr;
        for (uint32_t a = 0; r && a + 8 <= rel_size;) {
            const uint32_t page = u32(r + a), block = u32(r + a + 4);
            if (block < 8 || block > rel_size - a) break;
            for (uint32_t e = a + 8; e + 2 <= a + block; e += 2) {
                const uint32_t entry = u16(r + e);
                if (entry >> 12 == 10) ptr_fields.push_back(page + (entry & 0xfff));
            }
            a += block;
        }
        std::sort(ptr_fields.begin(), ptr_fields.end());
    }
    return true;
}

const uint8_t *PeFile::at(uint32_t rva, size_t n) const {
    for (const Section &s : sections)
        if (rva >= s.va && (uint64_t)rva - s.va + n <= s.raw) return s.data + (rva - s.va);
    return nullptr;
}

bool PeFile::rva_of(uint64_t addr, uint32_t &rva) const {
    if (addr < size) rva = (uint32_t)addr;
    else if (addr >= base && addr - base < size) rva = (uint32_t)(addr - base);
    else return false;
    return true;
}

namespace {

// A string found: its text's number, its first byte's RVA, its length (bytes, without its zero)
struct Place {
    size_t text;
    uint32_t rva, len;
};

}  // namespace

TextPlan plan_texts(const PeFile &pe, const std::vector<hk::mods::TextPatch> &texts, const std::string &module) {
    TextPlan plan;
    auto say = [&](const hk::mods::TextPatch &t, const std::string &what) {
        plan.said.push_back(t.mod + ": \"" + t.label + "\" " + what + " (" + t.line + ")");
    };
    // 1. the places: whole strings (a zero unit before and after), in the sections that aren't code
    std::vector<Place> places;
    std::map<uint32_t, size_t> claimed;   // a place's RVA -> the text that has it (the first mod's wins)
    // (the list is the mods' last first, as they're laid on: a later text wins a place, so they're
    // looked at from the end)
    for (size_t k = texts.size(); k-- > 0;) {
        const hk::mods::TextPatch &t = texts[k];
        const uint32_t u = t.unit == 2 ? 2 : 1, len = (uint32_t)t.find.size();
        uint32_t from = 0, to = pe.size;
        if (t.to) {
            if (!pe.rva_of(t.from, from) || !pe.rva_of(t.to - 1, to)) {
                say(t, "has 'from' or 'to' outside " + module);
                continue;
            }
            to++;
        }
        std::vector<uint32_t> found;
        for (const PeFile::Section &s : pe.sections) {
            if (s.code || !s.data) continue;
            const uint32_t lo = std::max(from, s.va), hi = std::min<uint64_t>(to, (uint64_t)s.va + s.raw);
            for (uint32_t r = lo + (u - lo % u) % u; (uint64_t)r + len + u <= hi; r += u) {
                const uint8_t *p = s.data + (r - s.va);
                if (*p != t.find[0] || memcmp(p, t.find.data(), len)) continue;
                auto zero = [&](const uint8_t *q) { return !q[0] && (u == 1 || !q[1]); };
                if (!zero(p + len) || (r >= s.va + u && !zero(p - u))) continue;
                found.push_back(r);
            }
        }
        if (found.empty()) {
            say(t, "isn't in " + module);
            continue;
        }
        if (found.size() > 1 && !t.every) {
            say(t, "found in " + std::to_string(found.size()) + " places (give 'from' and 'to', or every = true)");
            continue;
        }
        for (uint32_t r : found) {
            if (claimed.count(r)) continue;   // (another mod's, first in the list)
            claimed[r] = k;
            places.push_back({k, r, len});
        }
    }
    // 2. what points at them: the relocation table's pointers, as (target, field)
    std::vector<std::pair<uint32_t, uint32_t>> ptr_to;
    for (uint32_t f : pe.ptr_fields)
        if (const uint8_t *p = pe.at(f, 8)) {
            const uint64_t v = u64(p);
            if (v >= pe.base && v - pe.base < pe.size) ptr_to.emplace_back((uint32_t)(v - pe.base), f);
        }
    std::sort(ptr_to.begin(), ptr_to.end());
    auto ptrs_in = [&](uint32_t lo, uint32_t hi) {   // the pointers at [lo, hi)
        std::vector<std::pair<uint32_t, uint32_t>> v;
        for (auto it = std::lower_bound(ptr_to.begin(), ptr_to.end(), std::make_pair(lo, 0u)); it != ptr_to.end() && it->first < hi; ++it) v.push_back(*it);
        return v;
    };
    // 3. each place's room: the string, its zero, and the zeros after it up to the next 8-byte
    // boundary, but never over a place something else points at
    struct Want { size_t place; uint32_t room; };
    std::vector<Want> to_move;
    for (size_t i = 0; i < places.size(); i++) {
        const Place &pl = places[i];
        const hk::mods::TextPatch &t = texts[pl.text];
        const uint32_t u = t.unit == 2 ? 2 : 1;
        uint32_t room = pl.len + u;
        const uint32_t edge = (pl.rva + room + 7) & ~7u;
        while (pl.rva + room + u <= edge) {
            const uint8_t *q = pe.at(pl.rva + room, u);
            if (!q || q[0] || (u == 2 && q[1]) || !ptrs_in(pl.rva + room, pl.rva + room + u).empty()) break;
            room += u;
        }
        if (t.replace.size() + u <= room) continue;   // fits (step 5: rip targets may cut it)
        to_move.push_back({i, room});
    }
    // 4. the code's rip-relative operands at the strings (all places: one could cut another's room;
    // those to be moved need theirs all): a sweep of the code sections, an instruction after another
    struct Ref { uint32_t field, end, target; };
    std::vector<Ref> rips;
    std::vector<std::pair<uint32_t, uint32_t>> ranges;   // the places' [start, end of room)
    for (const Place &pl : places) ranges.emplace_back(pl.rva, pl.rva + pl.len + 16);
    std::sort(ranges.begin(), ranges.end());
    auto in_ranges = [&](uint64_t t) {
        auto it = std::upper_bound(ranges.begin(), ranges.end(), std::make_pair((uint32_t)std::min<uint64_t>(t, UINT32_MAX), UINT32_MAX));
        while (it != ranges.begin()) {
            --it;
            if (t >= it->first && t < it->second) return true;
            if (it->second + 4096 < t) break;   // (ranges are short: those far below can't hold it)
        }
        return false;
    };
    std::set<uint32_t> swept;   // the fields the sweep read as rip operands
    if (pe.pe64 && !places.empty())
        for (const PeFile::Section &s : pe.sections) {
            if (!s.code || !s.data) continue;
            for (uint32_t i = 0; i < s.raw;) {
                hk_x86 x;
                const int n = hk_x86_decode(s.data + i, s.raw - i, 64, &x);
                if (!n) { i++; continue; }
                if (x.rip && x.disp_size == 4) {
                    const int32_t d = (int32_t)u32(s.data + i + x.disp_at);
                    const int64_t tgt = (int64_t)s.va + i + n + d;
                    if (tgt >= 0 && in_ranges((uint64_t)tgt)) {
                        rips.push_back({s.va + i + x.disp_at, s.va + i + (uint32_t)n, (uint32_t)tgt});
                        swept.insert(s.va + i + x.disp_at);
                    }
                }
                i += (uint32_t)n;
            }
        }
    // 3b. rip targets after a string's zero cut its room as pointers do
    for (size_t i = 0; i < places.size(); i++) {
        const Place &pl = places[i];
        const hk::mods::TextPatch &t = texts[pl.text];
        const uint32_t u = t.unit == 2 ? 2 : 1;
        bool moving = false;
        for (const Want &w : to_move) moving |= w.place == i;
        if (moving) continue;
        uint32_t room = pl.len + u;
        const uint32_t edge = (pl.rva + room + 7) & ~7u;
        while (pl.rva + room + u <= edge) {
            const uint8_t *q = pe.at(pl.rva + room, u);
            bool named = false;
            for (const Ref &r : rips) named |= r.target >= pl.rva + room && r.target < pl.rva + room + u;
            if (!q || q[0] || (u == 2 && q[1]) || named || !ptrs_in(pl.rva + room, pl.rva + room + u).empty()) break;
            room += u;
        }
        const size_t w = std::max<size_t>(pl.len + u, t.replace.size() + u);
        if (w > room) {
            to_move.push_back({i, room});
            continue;
        }
        hk::mods::MemoryPatch p;
        p.mod = t.mod, p.module = module, p.address = pl.rva, p.once = true;
        const uint8_t *orig = pe.at(pl.rva, w);
        p.original.assign(orig, orig + w);
        p.replace = t.replace;
        p.replace.resize(w, 0);
        plan.patches.push_back(std::move(p));
    }
    // 5. the moves: their references, all of them made out, or the text refused
    std::unordered_set<uint32_t> starts;
    for (const Want &w : to_move) starts.insert(places[w.place].rva);
    // a 4-byte value in the code that could address a string moved (from an instruction the sweep
    // didn't read): the string's references can't be known for sure
    std::map<uint32_t, uint32_t> doubtful;   // string -> one such field
    if (pe.pe64 && !starts.empty())
        for (const PeFile::Section &s : pe.sections) {
            if (!s.code || !s.data) continue;
            for (uint32_t p = 0; p + 4 <= s.raw; p++) {
                const int64_t v = (int64_t)s.va + p + 4 + (int32_t)u32(s.data + p);
                for (int imm : {0, 1, 2, 4}) {
                    const int64_t tgt = v + imm;
                    if (tgt < 0 || tgt > UINT32_MAX || !starts.count((uint32_t)tgt) || swept.count(s.va + p)) continue;
                    for (uint32_t back = 1; back <= 14 && back <= p; back++) {   // an instruction it is the operand of
                        hk_x86 x;
                        const int n = hk_x86_decode(s.data + p - back, s.raw - (p - back), 64, &x);
                        if (n && x.rip && x.disp_size == 4 && x.disp_at == back && (uint32_t)n == back + 4 + (uint32_t)imm) {
                            doubtful.emplace((uint32_t)tgt, s.va + p);
                            break;
                        }
                    }
                }
            }
        }
    for (const Want &w : to_move) {
        const Place &pl = places[w.place];
        const hk::mods::TextPatch &t = texts[pl.text];
        const uint32_t u = t.unit == 2 ? 2 : 1, end = pl.rva + pl.len + u;
        char room[96];
        snprintf(room, sizeof room, "at %s has room for %u bytes, the replacement is %zu", at_text(pl.rva).c_str(), w.room - u, t.replace.size());
        if (!pe.pe64) {
            say(t, std::string(room) + " (and a 32-bit module's texts aren't moved)");
            continue;
        }
        TextMove m;
        m.mod = t.mod, m.line = t.line, m.label = t.label, m.module = module, m.rva = pl.rva;
        const uint8_t *orig = pe.at(pl.rva, pl.len + u);
        m.original.assign(orig, orig + pl.len + u);
        m.replace = t.replace;
        m.replace.resize(t.replace.size() + u, 0);
        std::string why;
        for (const auto &[tgt, field] : ptrs_in(pl.rva, end)) {
            if (tgt != pl.rva) why = "a pointer at " + at_text(field) + " names its middle (" + at_text(tgt) + ")";
            else m.ptrs.push_back(field);
        }
        if (!t.refs.empty()) {   // the mod's own list of the code using it
            for (uint64_t a : t.refs) {
                uint32_t r;
                const uint8_t *c = pe.rva_of(a, r) ? pe.at(r, 1) : nullptr;
                hk_x86 x;
                int n = 0;
                for (const PeFile::Section &s : pe.sections)
                    if (c && s.code && r >= s.va && r < s.va + s.raw) n = hk_x86_decode(c, s.va + s.raw - r, 64, &x);
                char a_[32];
                snprintf(a_, sizeof a_, "0x%llx", (unsigned long long)a);
                if (!n || !x.rip || x.disp_size != 4) {
                    why = std::string("its ref ") + a_ + " isn't an instruction with a rip-relative operand";
                    break;
                }
                if ((int64_t)r + n + (int32_t)u32(c + x.disp_at) != (int64_t)pl.rva) {
                    why = std::string("its ref ") + a_ + " doesn't address it";
                    break;
                }
                m.rips.push_back({r + x.disp_at, r + (uint32_t)n});
            }
        } else {
            for (const Ref &r : rips)
                if (r.target > pl.rva && r.target < end) why = "the code at " + at_text(r.field) + " uses its middle (" + at_text(r.target) + ")";
                else if (r.target == pl.rva) m.rips.push_back({r.field, r.end});
            if (doubtful.count(pl.rva))
                why = "the code's bytes at " + at_text(doubtful[pl.rva]) + " may use it too (decoded from another start): give refs";
        }
        if (why.empty() && m.ptrs.empty() && m.rips.empty()) why = "no reference to it was found (give refs)";
        if (!why.empty()) {
            say(t, std::string(room) + "; not moved: " + why);
            continue;
        }
        char a[160];
        snprintf(a, sizeof a, "at %s is moved (%zu pointer%s, %zu code reference%s%s)", at_text(pl.rva).c_str(), m.ptrs.size(),
                 m.ptrs.size() == 1 ? "" : "s", m.rips.size(), m.rips.size() == 1 ? "" : "s", t.refs.empty() ? " found" : " listed");
        say(t, a);
        plan.moves.push_back(std::move(m));
    }
    return plan;
}

std::string move_list(const std::vector<TextMove> &moves) {
    std::string s;
    char a[64];
    for (const TextMove &m : moves) {
        snprintf(a, sizeof a, " %x ", m.rva);
        s += "move " + m.module + a + hex(m.original) + " " + hex(m.replace) + "\n";
        for (uint32_t p : m.ptrs) snprintf(a, sizeof a, "ptr %x\n", p), s += a;
        for (const TextMove::Rip &r : m.rips) snprintf(a, sizeof a, "rip %x %x\n", r.field, r.end), s += a;
        s += "end\n";
    }
    return s;
}

}  // namespace hk::pc
