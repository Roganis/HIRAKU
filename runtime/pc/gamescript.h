// SPDX-License-Identifier: GPL-3.0-or-later
// The mods' game scripts (docs/MODS.md, "Game scripts"): a mod's `game_script = "game.lua"`, Lua
// 5.4 inside the PC game's own process, in a DLL of its own (hiraku-lua32.dll, runtime/pc/
// gamescript.c) that HIRAKU's cabinet DLL loads only when the mods have one (HK_PC_GAME_SCRIPTS:
// runtime/pc/hooks.c). What the two DLLs hand each other: the cabinet's side (its log, the
// guarded copy, the program's place, the link's mods area) and the scripts' (load them, a hook's
// call, on_load and on_picture).
#pragma once
#include <stddef.h>
#include <stdint.h>

#include "link.h"

#define HK_LUA_VERSION 2u

// a hook's call's answer (hk_lua_api.hook)
enum { HK_LUA_GO_ON = 0, HK_LUA_SKIP = 1, HK_LUA_RET = 2 };

struct hk_lua_host {
    unsigned version;
    void (*log)(const char *fmt, ...);
    // n bytes from src to dst, 0 when either isn't there to read or write (a vectored exception
    // handler turns the fault into the answer)
    int (*guard_copy)(void *dst, const void *src, unsigned n);
    // the program: where it is, how big, its preferred base (addresses as a disassembler shows it)
    uintptr_t base, size, preferred;
    struct hk_pc_mods *mods;   // the link's (or the cabinet DLL's own when there's no hiraku-pc)
    // a counter's runs so far: the sum of the hooks of script `script` that count `name`
    uint64_t (*counter)(int script, const char *name);
    // (version 2) a [[find]] of the mod whose folder's name is `folder`, by its name: its place as the
    // mod would write it; 0 none
    int (*found)(const char *folder, const char *name, uint32_t *addr);
};

struct hk_lua_api {
    unsigned version;
    // The scripts in the list (lines "INDEX<tab>MOD FOLDER<tab>MOD NAME<tab>FILE<tab>NEEDS"), each run
    // once (its functions defined; one that fails is refused, said): how many loaded
    int (*load)(const char *list);
    // a global function of script k's: a reference for hook(), 0 none (or the script isn't running)
    int (*function_ref)(int script, const char *name);
    // A hook's call before the instruction at `at` (the program's address as the mod wrote it): the
    // function fn(r, at), r the registers in `frame` (pushad's eight, eflags; the game's esp is
    // frame[3] + 12). HK_LUA_SKIP: go on at *target (this run's address); HK_LUA_RET: return with
    // eax = *value, popping *pop bytes of arguments; else HK_LUA_GO_ON (also when the script is stopped)
    int (*hook)(int script, int ref, uint32_t *frame, uint32_t at, uint32_t *target, uint32_t *value, uint32_t *pop);
    void (*on_load)(void);      // each script's on_load, once its hooks are in
    void (*picture)(void);      // each script's on_picture, before each picture (the game's thread)
};

// The game scripts' DLL's one export: its functions, the cabinet's side given (NULL: those given
// before, for a test calling it again)
typedef const struct hk_lua_api *(*hk_lua_open_t)(const struct hk_lua_host *host);
