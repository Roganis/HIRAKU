// SPDX-License-Identifier: GPL-3.0-or-later
#include "ppc/analyze.h"

#include <cstdio>

namespace {

constexpr uint32_t BASE = 0x80000000u;

uint32_t rotate_mask(uint32_t ra, uint32_t rs, uint32_t sh, uint32_t mb, uint32_t me) {
    return 0x54000000u | rs << 21 | ra << 16 | sh << 11 | mb << 6 | me << 1;
}

bool check(const char *name, uint32_t extract, uint32_t compare, uint32_t scale,
           uint32_t guard, bool expected) {
    std::vector<uint8_t> image(0x100);
    const auto put = [&](size_t offset, uint32_t word) {
        for (size_t i = 0; i < 4; ++i)
            image[offset + i] = static_cast<uint8_t>(word >> (24 - 8 * i));
    };
    put(0x00, extract);
    put(0x04, compare);
    put(0x08, scale);
    put(0x0c, 0x3d078000u); // addis r8,r7,0x8000
    put(0x10, guard);
    put(0x14, 0x80e80040u); // lwz r7,0x40(r8)
    put(0x18, 0x7ce903a6u); // mtctr r7
    put(0x1c, 0x4e800420u); // bctr
    for (uint32_t i = 0; i < 4; ++i) {
        put(0x40 + 4 * i, BASE + 0x70 + 4 * i);
        put(0x70 + 4 * i, 0x4e800020u); // blr
    }
    put(0x60, 0x4e800020u);
    hk::analyze::Options options;
    options.base = BASE;
    options.entry = BASE;
    const auto result = hk::analyze::run(image, options);
    const bool found = result.spec.find("jt 8000001c 80000070 80000074 80000078 8000007c\n") != std::string::npos;
    if (found == expected && (expected || result.tables == 0))
        return true;
    std::fprintf(stderr, "%s: unexpected jump table analysis\n%s", name, result.spec.c_str());
    return false;
}

} // namespace

int main() {
    constexpr uint32_t compare = 0x28070003u; // cmplwi r7,3
    constexpr uint32_t guard = 0x41810050u;   // bgt 0x60
    const uint32_t extract = rotate_mask(7, 5, 24, 29, 31);
    const uint32_t scale = rotate_mask(7, 5, 26, 27, 29);
    bool ok = true;
    ok &= check("ordinary index", 0x60000000u, 0x28050003u,
                rotate_mask(7, 5, 2, 0, 29), guard, true);
    ok &= check("masked field", extract, compare, scale, guard, true);
    ok &= check("different source", rotate_mask(7, 6, 24, 29, 31), compare, scale, guard, false);
    ok &= check("different mask", rotate_mask(7, 5, 24, 28, 31), compare, scale, guard, false);
    ok &= check("different rotation", rotate_mask(7, 5, 23, 29, 31), compare, scale, guard, false);
    ok &= check("different compare", extract, 0x28060003u, scale, guard, false);
    ok &= check("wrong guard", extract, compare, scale, 0x41820050u, false);
    ok &= check("clobbered condition", extract, compare, scale | 1u, guard, false);
    return ok ? 0 : 1;
}
