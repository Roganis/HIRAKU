// SPDX-License-Identifier: GPL-3.0-or-later
// The picture handed over on the GPU (hiraku-pc --gpu-picture, runtime/pc/link.h v17): the 64-bit
// PC loader copies the game's picture on the graphics card into textures it shares, instead of
// reading it back into the link's pixels, and the window copies the texture of each frame into its
// own picture (picture.cpp's newest kept picture) on the card too. Windows only, and only where the
// window presents through its DXGI swap chain (swapchain.h: its Direct3D 11 device opens the
// textures, OpenGL takes them through WGL_NV_DX_interop2). Everything after that copy - the kept
// pictures, the shaders, in-between pictures, overlays, the swap chain - is as with pixels.
//
// Between the core (hiraku-pc's), main.cpp and the window, all on the window's thread:
//   - the core says which texture holds the frame it is showing (frame), around its show();
//   - whatever needs the frame's pixels on the CPU says so (need): a digest, a recording, a
//     screenshot asked for, a mod's game layer...; the core then asks the loader for the pixels as
//     well from its next picture, and those frames come the old way;
//   - the window says when it can't use the textures (refuse): the loader goes back to the pixels.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace hk::host::gpupic {

constexpr int TEXTURES = 3;

// The loader's textures as the core last found them in the link (generation: the link's gpu_ready)
struct Textures {
    uint64_t handle[TEXTURES] = {};
    int w = 0, h = 0;
    uint32_t format = 0;
    uint32_t generation = 0;
};
inline Textures g_textures;

// The frame being shown: its picture is texture g_index (-1: the pixels given with it are its
// picture), g_w x g_h
inline int g_index = -1, g_w = 0, g_h = 0;
inline void frame(int index, int w, int h) { g_index = index, g_w = w, g_h = h; }

// Why the frame's pixels are wanted on the CPU (bits): while any is set, the pixels come too
enum Need : unsigned {
    DIGEST = 1u << 0,        // --digest
    SCRIPT = 1u << 1,        // --script (its snapshots)
    SNAPS = 1u << 2,         // --snap-every
    RECORD = 1u << 3,        // a recording (F6, --record)
    ASKED = 1u << 4,         // F5, F6 or F12 pressed on a frame that came without its pixels
    MENU_PICTURE = 1u << 5,  // the game menu's picture of the game, about to be taken
    MODS = 1u << 6,          // mods' scripts drawing in the game layer (laid over a copy of the pixels): need_mods
    SPLIT = 1u << 7,         // a monitor in a window of its own (the pixels split)
    CORE = 1u << 8,          // the core's own (its latency log's snapshots)
    BENCH = 1u << 9,         // HK_BETWEEN_BENCH
    SHOTS = 1u << 10,        // HK_SCREENSHOT_FRAMES
};
inline unsigned g_need = 0;
inline void need(unsigned why, bool on) { g_need = on ? (g_need | why) : (g_need & ~why); }
// The mods whose scripts draw in the game layer (modscript::game_layer_mods()): MODS while there are
// any, and their names in need_names (a log's reader sees whose the cost is). The other scripts
// read no pixels: they don't set it
inline std::string g_mods_who;
inline void need_mods(const std::vector<std::string> &mods) {
    g_mods_who.clear();
    for (const std::string &m : mods) g_mods_who += (g_mods_who.empty() ? "" : ", ") + m;
    need(MODS, !mods.empty());
}
inline const char *need_names(unsigned n) {
    static std::string s;
    static const char *names[] = {"a digest", "a script", "--snap-every", "a recording", "a key asked for a picture",
                                  "the game menu's picture", "mods' scripts drawing in the game layer", "split windows", "the latency log",
                                  "HK_BETWEEN_BENCH", "HK_SCREENSHOT_FRAMES"};
    s.clear();
    for (unsigned i = 0; i < sizeof names / sizeof *names; i++)
        if (n & (1u << i)) {
            s += (s.empty() ? "" : ", ") + std::string(names[i]);
            if ((1u << i) == MODS && !g_mods_who.empty()) s += " (" + g_mods_who + ")";
        }
    return s.c_str();
}

// The window: it can't use the textures (why), for the rest of the run
inline std::string g_refused;

// --gpu-picture-flip (or HK_GPU_PICTURE_FLIP=1): the window's copy turned the other way up
inline bool g_flip = false;
inline void refuse(const std::string &why) {
    if (g_refused.empty()) g_refused = why.empty() ? "it can't" : why;
}

// The window's account: frames whose picture it copied from a texture, frames that came by a
// texture it couldn't take (shown with the last pixels instead), and each copy's time on the CPU
// (the lock, the copy's commands, the unlock), ms
inline uint64_t g_copied = 0, g_missed = 0;
inline std::vector<float> g_copy_ms;

}  // namespace hk::host::gpupic
