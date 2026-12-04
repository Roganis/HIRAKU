// SPDX-License-Identifier: GPL-3.0-or-later
// Mods' [[hook]]s in a PC game's own process (docs/MODS.md, "The PC games"; runtime/pc/hooks.c):
// hiraku-pc hands the list (HK_PC_HOOKS, a file of a line a hook), the first-loaded of HIRAKU's
// DLLs puts each in place as the program is loaded, before its code runs (hk_cabinet_start), and
// looks again before each picture for one whose bytes weren't there yet. With no list, nothing.
#pragma once
#include <stddef.h>
#include <stdint.h>

// The hooks in place, from HK_PC_HOOKS's list. The [[patch]]es' places (where they are in this run,
// and their lengths), which no hook may cover
void hk_hooks_start(const uintptr_t *patch_at, const size_t *patch_n, int npatches);
// Before each picture: a hook waiting for its bytes, looked at again. 0 when none waits
int hk_hooks_picture(void);

// The mods' [[find]]s (HK_PC_FINDS: a line each, "K<tab>NAME<tab>PATTERN<tab>OFFSET<tab>NTH<tab>READ<tab>
// FROM<tab>TO<tab>MOD FOLDER<tab>MOD NAME"), looked for in the program as it's loaded, before the patches and hooks
// that name them ("@K" for an address in their lists). Each said in the log and the link
void hk_finds_start(void);
// The K-th find's place, as the mod would write it (the program's preferred base): 0 when it wasn't found
int hk_find_address(int k, uint32_t *addr);
// The place of the find named `name` of the mod whose folder's name is `mod` (the game scripts' hk.found): 0 none
int hk_find_named(const char *mod, const char *name, uint32_t *addr);
