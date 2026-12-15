// SPDX-License-Identifier: GPL-3.0-or-later
// The mods' [[text]]s for the 64-bit PC games' loader (docs/MODS.md, "[[text]]"): each string looked
// for in the module's file as Windows lays it out (PE32+, any size), then either written in place
// (a memory patch, when the replacement fits its room) or moved: the loader (runtime/pc64/texts.c)
// puts the replacement in a block of its own within 2 GB of the module and points every reference
// there. The references are found here, in the file: 8-byte pointers the base relocation table
// names (exact), and rip-relative operands found by decoding the module's code (runtime/pc/x86dec.h)
// or listed by the mod (refs). A text whose references can't be made out for sure is refused, the
// reason said. Pure functions on the file's bytes: the unit test runs them on made-up modules.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "host/mods.h"

namespace hk::pc {

// A PE image's file, its sections where Windows puts them (their raw bytes; the rest zeros)
struct PeFile {
    bool pe64 = false;
    uint64_t base = 0;   // ImageBase
    uint32_t size = 0;   // SizeOfImage
    struct Section {
        uint32_t va = 0, vsize = 0, raw = 0;   // raw: its bytes in the file (at most vsize)
        bool code = false;                     // executable
        const uint8_t *data = nullptr;
    };
    std::vector<Section> sections;
    std::vector<uint32_t> ptr_fields;   // the relocation table's 8-byte fields (DIR64), by RVA
    // false: not a PE image (the bytes are kept by the caller: data points into them)
    bool open(const std::string &file);
    // the n bytes at rva, where a section's file bytes have them all; else nullptr
    const uint8_t *at(uint32_t rva, size_t n) const;
    // an address as a mod writes it (an offset in the module, or one at its preferred base): its
    // RVA; false outside the image
    bool rva_of(uint64_t addr, uint32_t &rva) const;
};

// A text moved: the replacement (its zero at the end) where the original string was (rva, the
// bytes expected there: the string and its zero), each pointer (an 8-byte field's RVA) and each
// rip-relative operand (its 4-byte field's RVA, the RVA its instruction ends at) to point at it
struct TextMove {
    std::string mod, line, label, module;   // module "": the game's DLL
    uint32_t rva = 0;
    std::vector<uint8_t> original, replace;
    std::vector<uint32_t> ptrs;
    struct Rip { uint32_t field = 0, end = 0; };
    std::vector<Rip> rips;
};

struct TextPlan {
    std::vector<hk::mods::MemoryPatch> patches;   // in place (module + offset; once)
    std::vector<TextMove> moves;
    std::vector<std::string> said;   // what the log says: refusals, counts
};

// The plan for `texts` (those of one module, `module` its name for the patches: "" the game's DLL)
TextPlan plan_texts(const PeFile &pe, const std::vector<hk::mods::TextPatch> &texts, const std::string &module);

// The loader's list of moves (HK_PC64_TEXTS): per move a line "move MODULE RVA ORIGINAL REPLACE"
// (hex; MODULE "-": the game's DLL), then "ptr RVA" and "rip FIELD END" lines, then "end"
std::string move_list(const std::vector<TextMove> &moves);

}  // namespace hk::pc
