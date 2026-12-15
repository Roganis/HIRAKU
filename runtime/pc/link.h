// SPDX-License-Identifier: GPL-3.0-or-later
// What hiraku-pc and its DLLs in a PC game's process share (PLAN.md section 30): the cabinet's
// controls, lamps, coins and card, a few words each way, and the game's pictures, which HIRAKU's
// window shows. hiraku-pc makes it a file and the DLLs map that file (runtime/pc/cabinet.c), which
// works the same under Wine on Linux, where the file is in /dev/shm, and on Windows. Plain C: the
// DLLs are C, built 32-bit (and hiraku-pc64.exe, runtime/pc64/, 64-bit: the same layout).
//
// The pictures go in step: the game draws one, the DLL copies it to the pixels, counts it in
// frame_seq and waits for frame_go = frame_seq. hiraku-pc shows the picture, and gives that when
// its pacing (runtime/host/pacing.h) starts the next frame, as an emulated machine's frame starts:
// the game reads its controls then and draws at once, its picture shown at the next refresh. With
// --game-ahead, hiraku-pc gives it as soon as it has its copy: the game draws the next while this
// one is shown (a frame ahead of the screen, as on its own monitor, never further), a frame later
// from the controls to the screen but with a whole frame for its drawing.
#pragma once
#include <stdint.h>

#define HK_PC_LINK_MAGIC 0x4b50484bu   // "HKPK"
#define HK_PC_LINK_VERSION 21u
#define HK_PC_WATCHES 8u                           // [[rate]]'s words of the game's memory

// The pad's bits, as Konami's ezusb.dll gives them to pop'n music (usbPadRead)
#define HK_PC_PAD_SERVICE (1u << 6)
#define HK_PC_PAD_TEST (1u << 7)
#define HK_PC_PAD_BUTTON(n) (1u << (7 + (n)))   // buttons 1-9: bits 8-16
// the 64-bit PC pop'n's cabinet (runtime/pc64/): its big red and blue buttons, its headphones
#define HK_PC_PAD_RED (1u << 17)
#define HK_PC_PAD_BLUE (1u << 18)
#define HK_PC_PAD_HEADPHONES (1u << 19)

// The C02 cabinet's pad (beatmania IIDX 9th style, runtime/pc/ezusb_c02.c), as its usbPadRead gives
// it: the keys 1-7 of player 1 (p 1) and 2, the starts, VEFX, Effect, test and service
#define HK_PC_C02_KEY(p, k) (1u << (7 + 7 * ((p) - 1) + (k)))   // player 1: bits 8-14, player 2: 15-21
#define HK_PC_C02_START(p) (1u << (23 + (p)))                    // 24, 25
#define HK_PC_C02_VEFX (1u << 26)
#define HK_PC_C02_EFFECT (1u << 27)
#define HK_PC_C02_TEST (1u << 28)
#define HK_PC_C02_SERVICE (1u << 29)

// The reader's 10-key: bits 0-9 its digits, then these
#define HK_PC_KEY_00 (1u << 10)
#define HK_PC_KEY_DECIMAL (1u << 11)
#define HK_PC_KEY_CLEAR (1u << 12)     // the C02 cabinet's 10-key

#define HK_PC_PAD_EVENTS 64u   // a power of two

struct hk_pc_link {
    uint32_t magic, version;   // set by hiraku-pc once the rest is ready
    // hiraku-pc to the game
    volatile uint32_t pad;          // HK_PC_PAD_* held
    volatile uint32_t coins;        // coins put in since the start
    volatile uint32_t keypad;       // HK_PC_KEY_* and digits held, player 1's reader
    volatile uint32_t card_seq;     // moves on when a card is held to the reader: card_uid is it
    uint8_t card_uid[8];
    // The game's window has the keyboard, so the DLL reads the keys bound to pad bits itself: for
    // each pad bit, up to two Windows virtual-key codes (0: none)
    uint8_t keys[32][2];
    uint8_t coin_keys[2];           // a coin each time one goes down
    uint8_t card_keys[2];           // card_uid held to the reader each time one goes down
    uint8_t keypad_keys[12][2];     // the 10-key: digits 0-9, then 00 and the decimal point
    // the game to hiraku-pc
    volatile uint32_t lamps;        // usbLamp's last bits
    volatile uint32_t ext_io;       // usbSetExtIo's last bits
    volatile uint32_t frames;       // pictures shown
    volatile uint32_t game_alive;   // moves on while the game polls its board
    // the pictures: the game's last, 0x00RRGGBB, frame_w x frame_h, at HK_PC_PIXELS from the start
    volatile uint32_t frame_w, frame_h;
    volatile uint32_t frame_seq;    // the DLL: pictures copied in
    volatile uint32_t frame_go;     // hiraku-pc: the last picture shown, the game may draw the next
    volatile uint32_t host_shows;   // hiraku-pc shows the pictures (else the game's own window does)
    // The sound: HIRAKU's DirectSound in the DLL (runtime/pc/dsound.c) mixes the game's buffers, as
    // far as hiraku-pc asks (735 frames a frame shown: 44.1 kHz at 60), into a ring of
    // HK_PC_AUDIO_FRAMES stereo float frames at HK_PC_AUDIO, which hiraku-pc plays
    volatile uint32_t audio_want;   // hiraku-pc: frames of sound asked for since the start
    volatile uint32_t audio_made;   // the DLL: frames mixed into the ring since the start
    volatile uint32_t audio_taken;  // hiraku-pc: frames taken out of the ring
    // A picture's sound comes with it: hiraku-pc sets audio_frame_end to the sound's end at the
    // frame that picture will be shown in, and the DLL, as the game counts the picture, moves
    // audio_want there and mixes, so what the game started while making it (a keysound, with the
    // controls read) comes with it. 0: not so. The DLL sets sound_on once the game has its sound
    volatile uint32_t audio_frame_end;
    volatile uint32_t sound_on;
    // The DLL, for each picture: microseconds from frame_go seen to the game's first read of its
    // pad, and to the picture counted (hiraku-pc's exit report)
    volatile uint32_t pad_read_us, drawn_us;
    // The DLL: where in the ring (audio_made then) the first sound the game started after a button
    // went down begins, counted in key_sound_seq (hiraku-pc's exit report: a button to its sound)
    volatile uint32_t key_sound_at, key_sound_seq;
    // Between the DLLs' own state (each of HIRAKU's DLLs has its own copy of the cabinet's code:
    // the pad is read in ezusb.dll's, the hooks are the first loaded's): frame_go seen (counted,
    // and when, the low 32 bits of QueryPerformanceCounter), and buttons gone down
    volatile uint32_t go_count, go_qpc, key_edges;
    // Mods (HK_PC_PATCHES): the DLL sets patch_done[i] once the i-th memory patch is in place
    volatile uint8_t patch_done[256];
    // When the pad changed, for the board's samples (pop'n 16-18) and for judging presses by when
    // they happened (--press-time). Times are hiraku-pc's, in microseconds (its steady clock, the
    // low 32 bits): go_host_us is when it gave the latest frame_go, and the DLL that sees that go
    // sets go_seen_host_us to it with go_qpc, so either DLL can tell hiraku-pc's time from its own.
    // Each change of the pad's buttons goes in pad_ev at pad_ev_seq (then counted), with its time:
    // the controller's own, a little before hiraku-pc hands it on
    // The game's last read of its pad: when (hiraku-pc's time) and pad_ev_seq then, the changes it
    // could have seen
    volatile uint32_t go_host_us, go_seen_host_us;
    volatile uint32_t pad_read_host_us, pad_ev_seen;
    volatile uint32_t pad_ev_seq;
    struct { volatile uint32_t us, pad; } pad_ev[HK_PC_PAD_EVENTS];
    // hiraku-pc, with frame_go: the picture the game draws next won't be shown (a 120 Hz game's
    // first of two on a slower display): the 64-bit loader doesn't read it back
    volatile uint32_t not_shown;
    // The C02 cabinet's (v7): hiraku-pc's turntables (0-255, players 1 and 2) and effector sliders
    // (0-15); the game's 16-segment ticker (9 characters), its top unit's lamps (spotlights 1-8) and
    // neon, and the LEDs (bits 0-3: the starts, VEFX, Effect; usbLamp's keys are in lamps)
    volatile uint8_t turntable[2], slider[5];
    volatile char ticker[9];
    volatile uint8_t top_lamp, top_neon, led;
    // (v8) the C02 cabinet's player 2: the 10-key (as keypad) and the card (as card_seq)
    volatile uint32_t keypad2, card_seq2;
    // (v9) Mods' high frame rates ([[rate]], docs/MODS.md): the words of the game's memory a rate
    // watches (hiraku-pc sets watch_addr; the DLL copies each word into watch_val before each
    // picture, 0 where it can't be read), and the game's pictures a second now (thousandths:
    // 60000 the cabinet's, more while a rate is on; the DLL counts the cabinet's ticks from it)
    volatile uint32_t watch_addr[HK_PC_WATCHES], watch_val[HK_PC_WATCHES];
    volatile uint32_t game_hz_milli;
    // (v10) player 2's IC card for a second reader (beatmania IIDX 13: libacio's unit 1), as card_uid
    uint8_t card_uid2[8];
    // (v11) In-between pictures for a display faster than the game (--smooth-motion, docs/SMOOTH.md),
    // drawn again by the game's own device (runtime/pc/d3d8.c). hiraku-pc sets smooth; then with each
    // picture it counts, the DLL lists the quads it drew at HK_PC_QUAD_LIST (quads_n of them, for the
    // picture frame_seq becomes: quads_seq; none for a picture it can't draw again). While the game
    // waits for frame_go, hiraku-pc asks for the picture again with each quad moved (HK_PC_QUAD_MOVE)
    // by moving between_req on; the DLL draws it into the pixels at HK_PC_BETWEEN and sets
    // between_done to it (between_ok: drawn, else none)
    volatile uint32_t smooth;
    volatile uint32_t quads_n, quads_seq;
    volatile uint32_t between_req, between_done, between_ok;
    // (v12) The cabinet's sound effects (beatmania IIDX's effector), as the game sets them in its
    // sound driver (runtime/pc/effector.c) and hiraku-pc applies them to the sound it takes
    // (runtime/host/effector.h): the effect (the effector's program, 0 none: the game's environment
    // as the DLL makes it out), the key shift (semitones), the equaliser on and its 10 bands' gains
    // (dB), and the game's volume, the effector's play volume (thousandths of its usual; 0: as usual).
    // fx_seq moves on with each change
    volatile int32_t fx_program, fx_key, fx_eq_on;
    volatile int8_t fx_eq_db[10];
    volatile uint32_t fx_volume_milli;
    volatile uint32_t fx_seq;
    // (v13) The frame beatmania IIDX DJ TROOPERS and EMPRESS count their charts' times in (ns; 0: not
    // such a game, or no chart read yet): 16.6528 ms with the monitor check's result 0 (output mode
    // VGA, or AUTO measuring a 60.05 Hz monitor), 16.6806 ms with 1 (S-VIDEO, 59.94 Hz)
    // (runtime/pc/cabinet.c chart_frame). hiraku-pc runs the game at the rate its music keeps with the
    // charts then. (v16) GOLD: its check's result, given as the same two frames
    volatile uint32_t chart_frame_ns;
    // (v14) The CPU time the game's process has used so far, all its threads (ms), and when that
    // was read (ms, the process's tick count); the DLL writes them about once a second, 0 until
    // then: hiraku-pc's line on the performance overlay (runtime/host/statsview.h), the game's work
    // being in a process of its own
    volatile uint32_t cpu_ms, cpu_at_ms;
    // (v15) The C33 cabinet's touch panel (Konami's ee'MALL station, runtime/pc/ezusb_c33.c).
    // hiraku-pc's touch, in the panel's own units as TouchPanel.dll reports them (0-228 across, 0-300
    // down; the DLL turns them into the panel's raw numbers), touch_down while held, touch_seq moved on with each change. Keys typed for the
    // program's touch keyboard: type_ring[type_seq % 16] each, then type_seq counted (the key's
    // character as the keyboard names it). The DLL sets typing while the program reads that keyboard:
    // hiraku-pc then takes the PC keyboard's letters as typing
    volatile int32_t touch_x, touch_y;
    volatile uint32_t touch_down, touch_seq;
    volatile uint32_t type_seq;
    volatile uint8_t type_ring[16];
    volatile uint32_t typing;
    // (v16) beatmania IIDX GOLD, DJ TROOPERS, EMPRESS: their start-up's monitor check, as the cabinet's
    // set-up left it (runtime/pc/c02_setup.c): 0 no such check (or not known yet), 1 the operator's
    // output mode was AUTO and HIRAKU set it (no check), 2 the operator's VGA/DVI, 3 the operator's
    // S-VIDEO (59.94 Hz), 4 AUTO kept (HK_PC_MONITOR_CHECK=1: the game measures); + HK_PC_CHECK_DVI
    // when the game names its digital mode DVI (GOLD) rather than VGA
    volatile uint32_t monitor_check;
    // (v17) The 64-bit loader's frame, timed for each picture it reads back (microseconds; hiraku-pc's
    // exit report): the read-back in two parts, GetRenderTargetData and LockRect (the wait for the
    // GPU to finish the picture and its transfer to system memory), then the copy into the pixels
    // (both 0 for a picture not read back); and its wait for the go of this picture's frame (from
    // the picture before handed to that go seen). drawn_us holds the read-back too: the game's own
    // drawing is drawn_us less the two parts
    volatile uint32_t rb_get_us, rb_copy_us, go_wait_us;
    // (v17) The 64-bit loader moves this on as it starts writing the pixels (odd) and again when it
    // is done (even): hiraku-pc shows the pixels where they are while the game waits for its go, and
    // so knows whether a picture it keeps showing is still there
    volatile uint32_t pixels_gen;
    // (v18) The picture handed over on the GPU (hiraku-pc --gpu-picture, Windows): the 64-bit loader
    // doesn't read the main screen's picture back into the pixels; it copies it on the graphics card
    // into one of HK_PC_GPU_TEXTURES textures it shares, and hiraku-pc's window copies that into its
    // own picture (runtime/host/gpupicture.h). hiraku-pc sets gpu_on (before the game starts). The
    // loader then makes the textures (Direct3D 9Ex render targets with shared handles, which are
    // system-wide: gpu_handle_lo/hi[i], the handle's low and high 32 bits), gpu_w x gpu_h, a
    // D3DFORMAT gpu_format, and moves gpu_ready on (0: none yet; each new set of textures, another
    // number). With each picture it copies the back buffer into one, waits until the card has done it,
    // and sets gpu_frame to its index + 1 (0: this picture is in the pixels, as before), with the
    // copy's time (the copy and the flush) and the wait's in gpu_copy_us and gpu_wait_us (gpu_wait_late
    // counts the waits given up after 50 ms). It never copies into gpu_shown - 1 (the texture
    // hiraku-pc took its last picture from: it may show it again) nor into the one it handed last.
    // hiraku-pc sets gpu_pixels while it needs the pixels too (a recording, a screenshot, a test's):
    // the loader reads the picture back as before then, and gpu_refused once its window can't use the
    // textures. The loader sets gpu_failed when making or copying fails (HK_PC_GPU_FAILED_*); either
    // way the pixels again for the rest of the run
    volatile uint32_t gpu_on, gpu_ready, gpu_w, gpu_h, gpu_format;
    volatile uint32_t gpu_handle_lo[3], gpu_handle_hi[3];
    volatile uint32_t gpu_frame, gpu_shown, gpu_pixels, gpu_refused, gpu_failed;
    volatile uint32_t gpu_copy_us, gpu_wait_us, gpu_wait_late;
    // (v19) Windows: two events that end a wait early (the link's fields stay what counts; an event
    // only says "look now"). hiraku-pc makes them, named for its run (empty: none, as on Linux, or
    // HK_PC_PICTURE_EVENT=0), and the 64-bit loader opens them: picture_event, set by the loader as
    // soon as it has counted a picture in frame_seq (hiraku-pc waits on it, 1 ms at most, in place
    // of its nap), and go_event, set by hiraku-pc with each frame_go (the loader waits on it in place
    // of its naps). The loader sets events_open once it has opened both: until then, and for the
    // 32-bit games' DLLs, which don't, hiraku-pc waits as before
    char picture_event[48], go_event[48];
    volatile uint32_t events_open;
    // (v21) The go's lateness, measured by the 64-bit loader as it sees a go (runtime/pc64/gowait.h):
    // microseconds from the later of the go given (go_host_us) and its wait's start to the go seen,
    // on hiraku-pc's clock (0xffffffff: not seen, the wait given up), and the frame_go it was for
    // (hiraku-pc's "the game late" lines: picture go_late_seq + 1's). The 32-bit games' DLLs leave both 0
    volatile uint32_t go_seen_late_us, go_late_seq;
};
#define HK_PC_GPU_TEXTURES 3u
#define HK_PC_GPU_FAILED_MAKE 1u      // the textures couldn't be made (CreateTexture, its surface, the query)
#define HK_PC_GPU_FAILED_COPY 2u      // StretchRect failed
#define HK_PC_GPU_FAILED_QUERY 3u     // the query that says the copy is done failed
#define HK_PC_GPU_FAILED_FORMAT 4u    // the back buffer isn't a picture the textures can take (size, format)
#define HK_PC_GPU_FAILED_REFUSED 5u   // hiraku-pc said it can't use them (gpu_refused)
#define HK_PC_CHECK_DVI 0x100u

// A quad the game drew (two triangles in screen space, one texture): the texture (its address, the
// same from picture to picture), and the place it covers in whole pixels
struct hk_pc_quad {
    uint32_t tex;
    int16_t x, y, w, h;
};

#define HK_PC_PIXELS 4096u                         // where the pixels start in the file
#define HK_PC_MAX_W 1920u
#define HK_PC_MAX_H 1200u
#define HK_PC_AUDIO (HK_PC_PIXELS + HK_PC_MAX_W * HK_PC_MAX_H * 4u)
#define HK_PC_AUDIO_RATE 44100u
#define HK_PC_AUDIO_FRAMES 16384u                  // a power of two
#define HK_PC_QUADS 1024u                          // in-between pictures: the quads listed at most
#define HK_PC_QUAD_LIST (HK_PC_AUDIO + HK_PC_AUDIO_FRAMES * 8u)   // struct hk_pc_quad[HK_PC_QUADS]
#define HK_PC_QUAD_MOVE (HK_PC_QUAD_LIST + HK_PC_QUADS * 12u)    // int16_t [HK_PC_QUADS][2]: x, y
#define HK_PC_BETWEEN (HK_PC_QUAD_MOVE + HK_PC_QUADS * 4u)       // the in-between picture, as the pixels
#define HK_PC_MODS (HK_PC_BETWEEN + HK_PC_MAX_W * HK_PC_MAX_H * 4u)   // struct hk_pc_mods (v20)
#define HK_PC_MODS_SIZE 65536u                                         // its room (it grows at its end)
#define HK_PC_LINK_SIZE (HK_PC_MODS + HK_PC_MODS_SIZE)

// (v20) The mods' side of the link, at HK_PC_MODS (docs/MODS.md, "The PC games"): their [[hook]]s in
// the game's process (runtime/pc/hooks.c), the i-th of the list hiraku-pc hands the game
// (HK_PC_HOOKS, mods-hooks.txt) in each array's i-th place. hiraku-pc sets hook_value[i], a hook's
// operand now when it follows a setting (the setting's value times its scale, rounded), before the
// game starts and again as an action moves it; the DLL reads it each time the hook runs. The DLL
// sets hook_state[i] (HK_PC_HOOK_*) and hook_detail[i] (where it went in this run, or the address
// of what refused it), and counts a count hook's runs in hook_runs_lo/hi[i] (the high word moved
// on as the low one wraps)
#define HK_PC_HOOKS 256u
#define HK_PC_HOOK_NONE 0u      // not looked at yet
#define HK_PC_HOOK_IN 1u        // in place
#define HK_PC_HOOK_WAITING 2u   // its `original` bytes not there (yet): looked at again before each picture
#define HK_PC_HOOK_REFUSED 16u  // refused: + its reason (runtime/pc/hookplace.h HK_PLACE_*, or HK_PC_HOOK_WHY_*)
#define HK_PC_HOOK_WHY_MEMORY 64u     // its memory isn't the program's (or is read-only and it writes)
#define HK_PC_HOOK_WHY_ROOM 65u       // no room for its code (HK_PC_HOOKS, the trampolines' memory)
#define HK_PC_HOOK_WHY_LINE 66u       // its line in the list couldn't be read
#define HK_PC_HOOK_WHY_ORIGINAL 67u   // its original bytes aren't there, and another hook at its address went in
#define HK_PC_HOOK_WHY_FUNCTION 68u   // a call: its game script has no such function, or the script didn't load
#define HK_PC_HOOK_WHY_LUA 69u        // a call: the game scripts' DLL (hiraku-lua32.dll) couldn't be loaded
#define HK_PC_HOOK_WHY_FIND 70u       // its at (or skip_to) a [[find]] that wasn't found (once)
#define HK_PC_HOOK_WHY_PROGRAM 71u    // (the 64-bit loader's) its original bytes aren't there: another program, left out
// The game scripts (game_script = "...", runtime/pc/gamescript.c): the shared store, a named number
// either side's script reads and writes (name "<mod folder>/<name>": a slot taken by setting its state
// from 0 to 1, its name written, then 2: ready); the settings of the mods with a game script, as
// hiraku-pc keeps them ("<script>/<name>", rewritten each frame); the game side's lines for
// hiraku-pc's log (msg[msg_seq % HK_PC_MSGS], then msg_seq counted); each game script's state
#define HK_PC_SHARED 64u
#define HK_PC_SETTINGS 128u
#define HK_PC_MSGS 16u
#define HK_PC_SCRIPTS 16u
#define HK_PC_FINDS 64u
#define HK_PC_ACTIONS 16u
#define HK_PC_FIND_FOUND 1u
#define HK_PC_FIND_NONE 2u    // not found: the tables using it are left out
#define HK_PC_FIND_MANY 3u    // found more than once without nth (or fewer than nth times): left out
#define HK_PC_FIND_READ 4u    // its read ("call", "u32") isn't there: left out
#define HK_PC_SCRIPT_RUNNING 1u
#define HK_PC_SCRIPT_STOPPED 2u   // an error, its budget or its memory while running: its calls do nothing
#define HK_PC_SCRIPT_REFUSED 3u   // it failed as it first ran (or its file couldn't be read)
struct hk_pc_slot {
    volatile uint32_t state;
    char name[60];
    volatile int64_t value;
};
struct hk_pc_mods {
    volatile int32_t hook_value[HK_PC_HOOKS];
    volatile uint32_t hook_runs_lo[HK_PC_HOOKS], hook_runs_hi[HK_PC_HOOKS];
    volatile uint32_t hook_detail[HK_PC_HOOKS];
    volatile uint8_t hook_state[HK_PC_HOOKS];
    struct hk_pc_slot shared[HK_PC_SHARED];
    struct { char name[56]; volatile int64_t value; } setting[HK_PC_SETTINGS];
    volatile uint32_t setting_n;
    volatile uint32_t msg_seq;
    char msg[HK_PC_MSGS][200];
    volatile uint32_t script_state[HK_PC_SCRIPTS];
    // (stage C) hiraku-pc: a value patch's number now (the i-th patch of HK_PC_PATCHES's list), a hook's
    // when = "setting:..."'s value now (the i-th hook); the DLL: what each [[find]] of HK_PC_FINDS's list
    // came to (HK_PC_FIND_*) and where (the program's address as the mod would write it); hiraku-pc:
    // the actions with a call, pressed and let go (action[action_seq % HK_PC_ACTIONS], then counted),
    // which the game scripts' DLL runs at the game's next picture
    volatile int32_t patch_value[256];
    volatile int32_t hook_when[HK_PC_HOOKS];
    volatile uint32_t find_state[HK_PC_FINDS], find_addr[HK_PC_FINDS];
    volatile uint32_t action_seq;
    struct { int32_t script, down; char fn[56]; } action[HK_PC_ACTIONS];
};
