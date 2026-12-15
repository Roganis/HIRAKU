// SPDX-License-Identifier: GPL-3.0-or-later
// A game's program where Windows put it (docs/MODS.md, "The PC games"): a mod's addresses are the
// program's own, as a disassembler shows them at its preferred base (ImageBase); a DLL loaded
// elsewhere (Wine 11.22 moves every DLL that has a relocation table when the EXE starting it is
// DYNAMIC_BASE, as hiraku-pc32.exe and hiraku-pc64.exe are) has each such address moved by its
// load address less its base, and a patch's bytes at the fields its base relocation table names
// (an absolute operand: `add [0x10de78dc], ebx`) read and written as the loader relocated them.
// Pure functions on the image's mapped bytes (the PE headers and the relocation table there), for
// the 32-bit DLLs (runtime/pc/cabinet.c) and the 64-bit loader (runtime/pc64/patches.c); an EXE
// at its own base (pop'n 15-18, the PC IIDX games) changes nothing.
#pragma once
#include <stddef.h>
#include <stdint.h>

struct hk_image {
    const uint8_t *map;      // the image as mapped (its first byte at `real`)
    uint64_t preferred;      // ImageBase
    uint64_t real;           // where it is
    uint32_t size;           // SizeOfImage
    uint32_t relocs, relocs_size;   // the base relocation table (RVA, bytes); 0: none
};

// The headers of the image mapped at `map` (whose address is `real`): 0 when it isn't a PE image
// (then *im moves nothing)
int hk_image_open(struct hk_image *im, const void *map, uint64_t real);
// The preferred base as the program's file on disk has it (path: the file's), where the mapped
// header says otherwise: Wine writes the base it moved an EXE marked DYNAMIC_BASE to into that EXE's
// mapped header (2026-12-01), so the header alone can't tell it moved. 1: the file read (and
// im->preferred its base), 0 not (im as it was)
int hk_image_file_base(struct hk_image *im, const char *path);
// An address as the mod writes it (at the preferred base): where it is now. Outside the image's
// preferred range: as it is
uint64_t hk_image_move(const struct hk_image *im, uint64_t addr);
// ... and back: a real address as the mod would write it (for the logs); outside the image: as it is
uint64_t hk_image_unmove(const struct hk_image *im, uint64_t addr);
// The patch's bytes at [rva, rva + n) of the image, made what the loader made them: `original`
// (may be NULL) the bytes the mod expects there at the preferred base, each relocated field it
// covers moved as the loader moved it; `replace` (may be NULL) moved at a relocated field only
// where it still holds an address in the image (a replace that keeps an absolute operand; a nop
// written over one stays as it is). A field partly outside the range takes its other bytes from the
// mapped image. Returns how many relocated fields the range covers (0: the bytes are as they were)
int hk_image_fix_patch(const struct hk_image *im, uint32_t rva, size_t n, uint8_t *original, uint8_t *replace);
// ... `original` with bytes not carried (mask[k] 0: a `??` of the mod's; mask NULL: every byte
// carried): those take the mapped image's, as a field's bytes outside the range do, so the carried
// bytes of a relocated field the `??` share are relocated with the right carry
int hk_image_fix_patch_masked(const struct hk_image *im, uint32_t rva, size_t n, uint8_t *original, const uint8_t *mask,
                              uint8_t *replace);

// A patch's bytes as hiraku-pc's list (HK_PC_PATCHES) has them (docs/MODS.md, [[patch]]): hex, and in
// an ORIGINAL "??" for a byte the mod doesn't carry (not compared; put back as it was found).
// *bytes: n bytes (0 at a "??"); *mask: NULL when every byte is carried, else n bytes, 1 carried and
// 0 not (mask NULL: "??" refused, as in a REPLACE). Returns n, or -1 (not hex; *bytes, *mask freed)
int hk_patch_unhex(const char *h, uint8_t **bytes, uint8_t **mask);
// Whether mem holds `want` at each carried byte (mask NULL: every byte)
int hk_patch_match(const uint8_t *mem, const uint8_t *want, const uint8_t *mask, size_t n);
// The patch going in: the bytes at its "??" as they are in mem now, kept in `original`, so the
// original put back (a [[rate]]'s patch taken out) is the program's own bytes there, never the pattern's
void hk_patch_keep(uint8_t *original, const uint8_t *mask, const uint8_t *mem, size_t n);
