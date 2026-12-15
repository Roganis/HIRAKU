// SPDX-License-Identifier: GPL-3.0-or-later
// The mods' [[hook]]s as hiraku-pc hands them to the game's process (runtime/pc/hooks.c reads the
// list: HK_PC_HOOKS, mods-hooks.txt in the save folder), and what the game's side says of each
// (link.h: hook_state) in words, for hiraku-pc's log
#pragma once
#include <cinttypes>
#include <cstdio>
#include <string>
#include <vector>

#include "host/mods.h"
#include "pc/hookplace.h"
#include "pc/link.h"

namespace hk::pc {

// A line a hook, in the order they run (hooks.c's comment has the words)
inline std::string hook_list(const std::vector<hk::mods::HookSpec> &hooks) {
    std::string t;
    char b[160];
    for (size_t i = 0; i < hooks.size(); i++) {
        const hk::mods::HookSpec &h = hooks[i];
        if (h.find_at >= 0) snprintf(b, sizeof b, "@%d", h.find_at);   // (a [[find]]'s place)
        else snprintf(b, sizeof b, "%08x", h.at);
        t += b;
        if (!h.original.empty()) {
            t += " orig=";
            for (uint8_t v : h.original) snprintf(b, sizeof b, "%02x", v), t += b;
        }
        using Op = hk::mods::HookSpec::Op;
        t += std::string(" do=") + (h.op == Op::set ? "set" : h.op == Op::add ? "add" : h.op == Op::sub ? "sub" : h.op == Op::count ? "count"
                                     : h.op == Op::call                                                       ? "call"
                                                                                                               : "none");
        if (h.op == Op::set || h.op == Op::add || h.op == Op::sub) {
            if (h.reg >= 0) snprintf(b, sizeof b, " reg=%d", h.reg);
            else snprintf(b, sizeof b, " mem=%08x/%d", h.address, h.size);
            t += b;
            if (h.base >= 0) snprintf(b, sizeof b, " base=%d", h.base), t += b;
            snprintf(b, sizeof b, " value=%" PRId64 "%s", h.follows ? hk::mods::hook_operand(i) : h.value, h.follows ? " follow=1" : "");
            t += b;
        }
        if (h.when) {
            if (h.when_setting) snprintf(b, sizeof b, " when=set");
            else if (h.when_reg >= 0) snprintf(b, sizeof b, " when=reg:%d", h.when_reg);
            else snprintf(b, sizeof b, " when=mem:%08x/%d", h.when_address, h.when_size);
            t += b;
            if (h.when_base >= 0) snprintf(b, sizeof b, " when_base=%d", h.when_base), t += b;
            if (h.min != INT64_MIN) snprintf(b, sizeof b, " min=%" PRId64, h.min), t += b;
            if (h.max != INT64_MAX) snprintf(b, sizeof b, " max=%" PRId64, h.max), t += b;
        }
        if (h.find_skip >= 0) snprintf(b, sizeof b, " skip=@%d", h.find_skip), t += b;
        else if (h.skip_to) snprintf(b, sizeof b, " skip=%08x", h.skip_to), t += b;
        if (h.ret) snprintf(b, sizeof b, " ret=1 pop=%u", h.pop), t += b;
        if (h.op == Op::call) t += " fn=" + h.fn;
        if (h.script >= 0) snprintf(b, sizeof b, " script=%d", h.script), t += b;
        if (h.op == Op::count && !h.counter.empty()) t += " counter=" + h.counter;
        std::string name = h.mod;
        for (char &c : name)
            if (c == '\r' || c == '\n') c = ' ';
        t += " mod=" + name + "\n";
    }
    return t;
}

// The game scripts' list (runtime/pc/gamescript.c reads it): "INDEX<tab>MOD FOLDER<tab>MOD NAME<tab>
// FILE<tab>NEEDS" (needs: the mod's requires, commas), the file as the game's process names it
// (path: the core's conversion to a Windows path)
template <class Path> std::string game_script_list(const std::vector<hk::mods::GameScript> &scripts, Path path) {
    std::string t;
    for (size_t i = 0; i < scripts.size(); i++) {
        std::string needs, name = scripts[i].mod, folder = scripts[i].folder;
        for (const std::string &n : scripts[i].needs) needs += (needs.empty() ? "" : ",") + n;
        for (std::string *x : {&name, &folder})
            for (char &c : *x)
                if (c == '\t' || c == '\r' || c == '\n') c = ' ';
        t += std::to_string(i) + "\t" + folder + "\t" + name + "\t" + path(scripts[i].file) + "\t" + needs + "\n";
    }
    return t;
}

// The [[find]]s' list (runtime/pc/hooks.c hk_finds_start reads it): "K<tab>NAME<tab>PATTERN<tab>OFFSET<tab>
// NTH<tab>READ<tab>FROM<tab>TO<tab>MOD FOLDER<tab>MOD NAME"
inline std::string find_list(const std::vector<hk::mods::FindSpec> &finds) {
    std::string t;
    char b[64];
    for (size_t i = 0; i < finds.size(); i++) {
        const hk::mods::FindSpec &f = finds[i];
        std::string pat, name = f.mod;
        for (size_t k = 0; k < f.bytes.size(); k++) {
            if (f.mask[k]) snprintf(b, sizeof b, "%s%02x", k ? " " : "", f.bytes[k]);
            else snprintf(b, sizeof b, "%s??", k ? " " : "");
            pat += b;
        }
        for (char &c : name)
            if (c == '\t' || c == '\r' || c == '\n') c = ' ';
        snprintf(b, sizeof b, "\t%" PRId64 "\t%d\t%d\t%08x\t%08x\t", f.offset, f.nth, f.read, f.from, f.to);
        t += std::to_string(i) + "\t" + f.name + "\t" + pat + b + f.folder + "\t" + name + "\n";
    }
    return t;
}

// A hook's state (link.h hook_state) in words: "" in place, else why not
inline std::string hook_refusal(unsigned state) {
    if (state == HK_PC_HOOK_IN) return "";
    if (state == HK_PC_HOOK_NONE) return "the game's process never looked at it (it didn't start, or isn't a game HIRAKU's DLL is in)";
    if (state == HK_PC_HOOK_WAITING) return "its original bytes never were there (another program's code, or a revision of it)";
    if (state < HK_PC_HOOK_REFUSED) return "?";
    const unsigned why = state - HK_PC_HOOK_REFUSED;
    if (why == HK_PC_HOOK_WHY_MEMORY) return "its memory isn't the program's own (or is read-only and it writes it)";
    if (why == HK_PC_HOOK_WHY_ROOM) return "no room for its code (too many hooks)";
    if (why == HK_PC_HOOK_WHY_LINE) return "its line in the list couldn't be read";
    if (why == HK_PC_HOOK_WHY_ORIGINAL) return "its original bytes weren't there when another hook at its address went in";
    if (why == HK_PC_HOOK_WHY_FUNCTION) return "its game script has no such function (or didn't load: pc.log says why)";
    if (why == HK_PC_HOOK_WHY_LUA) return "the game scripts' DLL (hiraku-lua32.dll, hiraku-lua64.dll) couldn't be loaded";
    if (why == HK_PC_HOOK_WHY_FIND) return "the [[find]] it names wasn't found (once)";
    if (why == HK_PC_HOOK_WHY_PROGRAM) return "its original bytes aren't there: this isn't the program the mod was made for";
    return hk_place_why((int)why);
}

}  // namespace hk::pc
