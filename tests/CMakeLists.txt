# SPDX-License-Identifier: GPL-3.0-or-later

# A Windows build made on Linux: ctest starts the tests' programs under Wine, where there is one
# (the release workflow's Windows job does; by hand: WINEPREFIX=... WINEDEBUG=-all ctest, with no
# DISPLAY for nothing to show), through wine-run.sh: Wine's own processes get a file of its for the
# output, not ctest's pipe, which they would hold open after the test. The Python tests are the
# build machine's own: those that start one of the programs are left to the Linux build.
if(WIN32 AND CMAKE_CROSSCOMPILING)
  if(NOT CMAKE_CROSSCOMPILING_EMULATOR)
    find_program(HK_WINE wine)
    if(HK_WINE)
      set(CMAKE_CROSSCOMPILING_EMULATOR ${HK_WINE})
    endif()
  endif()
  # (Wine found here or named by the toolchain file, cmake/x86_64-w64-mingw32.cmake: either way
  # through wine-run.sh)
  if(CMAKE_CROSSCOMPILING_EMULATOR)
    list(GET CMAKE_CROSSCOMPILING_EMULATOR 0 hk_emulator)
    get_filename_component(hk_emulator ${hk_emulator} NAME)
    if(hk_emulator MATCHES "^wine(64)?$")
      set(CMAKE_CROSSCOMPILING_EMULATOR ${CMAKE_CURRENT_SOURCE_DIR}/wine-run.sh ${CMAKE_CROSSCOMPILING_EMULATOR})
    endif()
  endif()
endif()

# Instruction semantics vs QEMU. The reference cases are generated, not
# committed: tests/ppc/gen.py needs clang, ld.lld and qemu-ppc (no test without them).
find_program(HK_QEMU_PPC qemu-ppc)
find_program(HK_LD_LLD ld.lld)
if(HK_QEMU_PPC AND HK_LD_LLD)
add_executable(test_ppc ppc/test_ppc.cpp)
target_link_libraries(test_ppc PRIVATE hiraku_rt)

set(HK_PPC_CASES ${CMAKE_BINARY_DIR}/tests/ppc-cases)
add_custom_command(
  OUTPUT ${HK_PPC_CASES}/cases.bin ${HK_PPC_CASES}/names.txt
  COMMAND python3 ${CMAKE_CURRENT_SOURCE_DIR}/ppc/gen.py ${HK_PPC_CASES}
  DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/ppc/gen.py
  COMMENT "Generating PowerPC reference cases with qemu-ppc")
add_custom_target(ppc_cases DEPENDS ${HK_PPC_CASES}/cases.bin)
add_dependencies(test_ppc ppc_cases)
add_test(NAME ppc_semantics COMMAND test_ppc ${HK_PPC_CASES})
endif()
# Static PowerPC control-flow analysis (synthetic instructions; no game image).
add_executable(test_ppc_analyze ppc/test_analyze.cpp)
target_link_libraries(test_ppc_analyze PRIVATE hiraku_ppc)
add_test(NAME ppc_analyze COMMAND test_ppc_analyze)

# hiraku-recomp: a nopoll function still asks at its entry whether a mod changed it, and files that
# didn't change aren't written again (a made-up program)
find_package(Python3 COMPONENTS Interpreter QUIET)
if(TARGET Python3::Interpreter)
  set_property(TARGET Python3::Interpreter PROPERTY CROSSCOMPILING_EMULATOR "")   # (the build machine's Python)
endif()
if(Python3_Interpreter_FOUND AND NOT CMAKE_CROSSCOMPILING)
  add_test(NAME recomp_nopoll COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/ppc/test_recomp_nopoll.py
           $<TARGET_FILE:hiraku-recomp> ${CMAKE_C_COMPILER} ${CMAKE_SOURCE_DIR}/include)
endif()

# GCU renderer vs MAME: replay a MAME trace's GCU writes (oracle, not a ctest).
add_executable(gcu_replay gcu/gcu_replay.cpp)
target_link_libraries(gcu_replay PRIVATE hiraku_rt)

# HID output descriptors and reports (controller lights)
add_executable(test_hiddesc hid/test_hiddesc.cpp)
target_link_libraries(test_hiddesc PRIVATE hiraku_cabinet)
add_test(NAME hid_outputs COMMAND test_hiddesc)
# ... and their devices (runtime/host/hidout.cpp): the names lights files give them, two controllers
# of one model told apart, the reports each is sent; against pretend devices (no HID device is opened)
if(TARGET hiraku_hidout)
  add_executable(test_hidout hid/test_hidout.cpp)
  target_link_libraries(test_hidout PRIVATE hiraku_hidout)
  add_test(NAME hid_devices COMMAND test_hidout)
endif()

# GuitarFreaks and DrumMania's card units on Konami Python 2 (runtime/python/acioicca.h, gfdmcard.h):
# the games' own packets, one reader and two on a bus
add_executable(test_python_card_units python/test_card_units.cpp ${CMAKE_SOURCE_DIR}/runtime/python/acioicca.cpp
               ${CMAKE_SOURCE_DIR}/runtime/python/gfdmcard.cpp)
target_include_directories(test_python_card_units PRIVATE ${CMAKE_SOURCE_DIR}/runtime)
target_link_libraries(test_python_card_units PRIVATE hiraku_sys)
add_test(NAME python_card_units COMMAND test_python_card_units)

# Konami ACIO devices on the PC (runtime/host/acio.h). Real card readers: the serial reader's dialogue against a pretend reader on a pseudo-terminal
# (Linux only: Windows has no pseudo-terminals to pretend with)
if(NOT WIN32)
  add_executable(test_readers acio/test_readers.cpp)
  target_link_libraries(test_readers PRIVATE hiraku_shell)
  add_test(NAME card_readers COMMAND test_readers)
  add_test(NAME card_readers_one_bus COMMAND test_readers 2)   # a cabinet's two readers on one port
  # the 10-key's 5, 7 and 3 held at known times: when the game and the way out to the game menu see
  # them, a reader gone quiet, late answers; and a game with no 10-key of its own
  add_test(NAME card_readers_hold COMMAND test_readers hold)
  add_test(NAME card_readers_hold_nokeys COMMAND test_readers hold nokeys)
  # a cabinet's two readers on one bus as the hardware gives them (paced bytes, a USB adapter's clumps,
  # answers late and missing), PIN taps on both 10-keys: none out of step, none lost, taps soon in the game
  add_test(NAME card_readers_lag COMMAND test_readers lag usb late check 8)
  # beatmania IIDX's BIO2 I/O board against a pretend BI2A and a pretend machine
  add_executable(test_bio2 acio/test_bio2.cpp)
  target_link_libraries(test_bio2 PRIVATE hiraku_shell)
  add_test(NAME bio2_board COMMAND test_bio2)
endif()

# A pop'n music cabinet's USB I/O board (runtime/host/popnio.h) against a pretend board and a pretend machine
add_executable(test_popnio popnio/test_popnio.cpp)
target_link_libraries(test_popnio PRIVATE hiraku_shell)
add_test(NAME popn_io_board COMMAND test_popnio)
# Windows: the same through hiraku-ezusb.exe and a pretend 32-bit ezusb.dll (under Wine here); all
# three beside each other, where HIRAKU looks for the helper
if(WIN32 AND TARGET hiraku-ezusb)
  add_custom_command(OUTPUT ${CMAKE_BINARY_DIR}/fake_ezusb.dll
    COMMAND ${CMAKE_C_COMPILER} --target=i686-w64-mingw32 -O2 -shared -fuse-ld=lld -static
            -o ${CMAKE_BINARY_DIR}/fake_ezusb.dll ${CMAKE_CURRENT_SOURCE_DIR}/popnio/fake_ezusb.c
            ${CMAKE_CURRENT_SOURCE_DIR}/popnio/fake_ezusb.def
    DEPENDS popnio/fake_ezusb.c popnio/fake_ezusb.def)
  add_custom_target(fake_ezusb DEPENDS ${CMAKE_BINARY_DIR}/fake_ezusb.dll)
  add_executable(test_ezusb_helper popnio/test_ezusb_helper.cpp)
  target_link_libraries(test_ezusb_helper PRIVATE hiraku_shell)
  set_target_properties(test_ezusb_helper PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})
  add_dependencies(test_ezusb_helper fake_ezusb hiraku-ezusb)
  add_test(NAME popn_io_ezusb_helper COMMAND test_ezusb_helper ${CMAKE_BINARY_DIR}/fake_ezusb.dll)
endif()

# Windows: the DXGI swap chain's queue of a frame's other pictures (runtime/host/swapchain.h: smooth
# motion's in-between ones, presented by a thread of its own at their times) and display pacing's
# accounting of them, run as the window runs them against a pretend Direct3D device, swap chain,
# display and OpenGL (under Wine here: no graphics card needed); and the old way, each picture
# waited for on the game's thread
# Windows: hk-gpucheck, the picture handed over on the GPU (runtime/host/gpupicture.h) tried step by
# step on a real graphics card without a game (not a ctest: it needs a card; the cab-test package
# carries it for a cabinet)
if(WIN32)
  add_executable(hk-gpucheck swapchain/gpucheck.cpp)
  target_link_libraries(hk-gpucheck PRIVATE d3d9 d3d11 opengl32 gdi32)
  set_target_properties(hk-gpucheck PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})
endif()
if(WIN32 AND TARGET hiraku_host)
  add_executable(test_swapchain swapchain/test_swapchain.cpp swapchain/fake_d3d.c
                 ${CMAKE_SOURCE_DIR}/runtime/host/swapchain.cpp ${CMAKE_SOURCE_DIR}/runtime/host/pacing.cpp)
  target_include_directories(test_swapchain PRIVATE ${CMAKE_SOURCE_DIR}/runtime)
  target_link_libraries(test_swapchain PRIVATE SDL3::SDL3)
  set_target_properties(test_swapchain PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})   # (beside SDL3.dll)
  add_test(NAME swapchain_queue COMMAND test_swapchain queue)
  add_test(NAME swapchain_wait COMMAND test_swapchain wait)
  # ... and, at the game's own speed, a 58 Hz game on a 120 Hz display: the frames' work (the controls
  # read, the sound made) at the game's even pace, their pictures on the display's refreshes
  add_test(NAME swapchain_even COMMAND test_swapchain even 120 1.0)
  # ... the frames' own pictures presented by the game's thread (HK_DXGI_QUEUE_OWN=0), and the
  # cabinet's tight case: a frame's work, a refresh and its pictures' drawing more than a frame
  add_test(NAME swapchain_own COMMAND test_swapchain own)
  add_test(NAME swapchain_refused COMMAND test_swapchain refused)   # (the refusal an AMD driver's setting brings, told apart)
  add_test(NAME swapchain_adapter COMMAND test_swapchain adapter)   # (an AMD card found among DXGI's adapters, or not)
  add_test(NAME swapchain_tight COMMAND test_swapchain tight 120 5.0 900)
  # ... and a display that holds some of the game's thread's presents: the bursts after them late, and
  # the log's account of each (host/breaks.h) naming the present as what made them late
  add_test(NAME swapchain_held COMMAND test_swapchain held 120 3.0 600)
  # ... a window the display stops showing for a while (Alt+Tab, covered, minimized), then shows again:
  # its pictures presented again at once (the statistics that stood still meanwhile not believed), with
  # and without smooth motion and display sync; a composited desktop's statistics, late after each
  # vblank or brought up to date only by the next present: few pictures left out, never many in a row
  add_test(NAME swapchain_covered_lost COMMAND test_swapchain covered-lost 60 3.0 400 nosmooth)
  add_test(NAME swapchain_covered_live COMMAND test_swapchain covered-live 240 3.0 400)
  add_test(NAME swapchain_covered_jump COMMAND test_swapchain covered-jump 60 3.0 400)
  add_test(NAME swapchain_covered_nosync COMMAND test_swapchain covered-lost 60 3.0 400 nosync)
  add_test(NAME swapchain_occluded COMMAND test_swapchain occluded 60 3.0 400 nosmooth)
  add_test(NAME swapchain_composed COMMAND test_swapchain composed 60 3.0 1500 nosmooth)
  add_test(NAME swapchain_snapshot COMMAND test_swapchain snapshot 60 3.0 1500 nosmooth)
endif()
# Display pacing's judgement of the compositor's deadline (runtime/host/pacing.cpp) from made-up
# presentation feedback, as Wayland's fifo-v1 gives it: windows missed after a late commit leave the
# lead where it was; a modelled display's moving deadline followed in a few raises at 60, 120 and
# 240 Hz; and the old catch-up (HK_PACING_DRAIN=0). (Windows: the swap chain tests)
if(NOT WIN32 AND TARGET hiraku_host)
  add_executable(test_pacing host/test_pacing.cpp)
  target_include_directories(test_pacing PRIVATE ${CMAKE_SOURCE_DIR}/runtime)
  target_link_libraries(test_pacing PRIVATE SDL3::SDL3)
  add_test(NAME host_pacing COMMAND test_pacing)
  add_test(NAME host_pacing_no_drain COMMAND test_pacing)
  set_tests_properties(host_pacing_no_drain PROPERTIES ENVIRONMENT "HK_PACING_DRAIN=0")
endif()

# beatmania III's floppy controller and drive (runtime/dev/fdc.h) against a made-up disk: an empty
# drive as before, a cylinder read, written and read back, disk change, write protect
add_executable(test_fdc fdc/test_fdc.cpp)
target_link_libraries(test_fdc PRIVATE hiraku_rt)
add_test(NAME floppy_controller COMMAND test_fdc)

add_executable(test_com_uart core/test_com_uart.cpp)
target_link_libraries(test_com_uart PRIVATE hiraku_rt)
add_test(NAME firebeat_com_uart COMMAND test_com_uart)

add_executable(test_session_link core/test_session_link.cpp)
target_link_libraries(test_session_link PRIVATE hiraku_session)
add_test(NAME session_link COMMAND test_session_link)
set_tests_properties(session_link PROPERTIES TIMEOUT 20)

# ATA security (SECURITY UNLOCK) on a hard disk, as MAME does it (DJ Main complete MIX on)
add_executable(test_ata_security ata/test_ata_security.cpp)
target_link_libraries(test_ata_security PRIVATE hiraku_ata)
target_include_directories(test_ata_security PRIVATE ${CMAKE_SOURCE_DIR}/runtime)
add_test(NAME ata_security COMMAND test_ata_security)
# ... and the bus's state across commands a host cuts short (IDENTIFY after an untaken read, a soft
# reset mid-read, the empty unit chosen while data is going out)
add_executable(test_ata_state ata/test_ata_state.cpp)
target_link_libraries(test_ata_state PRIVATE hiraku_ata)
target_include_directories(test_ata_state PRIVATE ${CMAKE_SOURCE_DIR}/runtime)
add_test(NAME ata_state COMMAND test_ata_state)
# A disc image's sector format told from the file: 2048-byte sectors, raw mode 1, raw mode 2 (CD-ROM
# XA: its data 8 bytes further), alone and through a sheet
add_executable(test_disc_modes ata/test_disc_modes.cpp)
target_link_libraries(test_disc_modes PRIVATE hiraku_ata)
target_include_directories(test_disc_modes PRIVATE ${CMAKE_SOURCE_DIR}/runtime)
add_test(NAME disc_modes COMMAND test_disc_modes)
# The disk read-ahead (runtime/dev/diskahead.h) on a made-up image: the window kept after the
# game's reads, new streams, the file's end, off; a hard disk read through it gets its bytes
add_executable(test_diskahead dev/test_diskahead.cpp)
target_link_libraries(test_diskahead PRIVATE hiraku_ata)
target_include_directories(test_diskahead PRIVATE ${CMAKE_SOURCE_DIR}/runtime)
add_test(NAME disk_read_ahead COMMAND test_diskahead ${CMAKE_CURRENT_BINARY_DIR})

# The MSU DSP's timed output gain: real and predicted PCM, including rate changes.
add_executable(test_msu_dsp_gain core/test_msu_dsp_gain.cpp)
target_include_directories(test_msu_dsp_gain PRIVATE
  ${CMAKE_SOURCE_DIR}/third_party/mame/shim
  ${CMAKE_SOURCE_DIR}/third_party/mame/src/devices)
add_test(NAME msu_dsp_gain COMMAND test_msu_dsp_gain)

# Register-state decoding and observed session grouping, without audio or media.
add_executable(test_msu_routing core/test_msu_routing.cpp)
target_include_directories(test_msu_routing PRIVATE
  ${CMAKE_SOURCE_DIR}/third_party/mame/src/mame/konami)
add_test(NAME msu_routing COMMAND test_msu_routing)

# The Firebeat SPU board's up/down volume control (runtime/spu/volchip.h): steps, limits, channels
add_executable(test_volchip spu/test_volchip.cpp)
target_include_directories(test_volchip PRIVATE ${CMAKE_SOURCE_DIR}/runtime)
add_test(NAME spu_volume_chip COMMAND test_volchip)

# beatmania III's effects unit stand-in (runtime/spu/st224.h): the game's MIDI read, bypass to the
# bit, an echo where DELAY puts it, the same in pieces, every program, no clicks
add_executable(test_st224 spu/test_st224.cpp ${CMAKE_SOURCE_DIR}/runtime/spu/st224.cpp)
target_include_directories(test_st224 PRIVATE ${CMAKE_SOURCE_DIR}/runtime)
add_test(NAME spu_st224 COMMAND test_st224)

# The RF5C400's voices rendered in two parts (runtime/dev/rf5c400.h render_split: the sound's per-part
# volume, hk.volume(db, "music"/"se")): the parts summed are the plain render, one voice state
add_executable(test_rf5c400_split spu/test_rf5c400_split.cpp ${CMAKE_SOURCE_DIR}/runtime/dev/rf5c400.cpp)
target_include_directories(test_rf5c400_split PRIVATE ${CMAKE_SOURCE_DIR}/runtime)
add_test(NAME spu_rf5c400_split COMMAND test_rf5c400_split)

# The Twinkle SPU board's interrupt acknowledges (runtime/twinkle/spuctrl.h): a control register
# write that takes two enables down acknowledges both (issue 19: "E730:HDD READ ERROR")
add_executable(test_spuctrl twinkle/test_spuctrl.cpp)
target_include_directories(test_spuctrl PRIVATE ${CMAKE_SOURCE_DIR}/runtime)
add_test(NAME twinkle_spu_ctrl COMMAND test_spuctrl)

# The Twinkle sound board's effect chip stand-in (runtime/twinkle/m65851.h): the games' words read
# off the serial pins, the reset words untouched to the bit, the key's pitch, the delay's time,
# level and phase, the tone at 100 Hz and 10 kHz, the same in pieces
add_executable(test_m65851 twinkle/test_m65851.cpp ${CMAKE_SOURCE_DIR}/runtime/twinkle/m65851.cpp)
target_include_directories(test_m65851 PRIVATE ${CMAKE_SOURCE_DIR}/runtime)
add_test(NAME twinkle_m65851 COMMAND test_m65851)

# The DirectSound effects' sound as the 64-bit PC games' loader makes it (runtime/pc64/fxdsp.h): the
# I3DL2 reverb's tail as long as DecayTime says, silence for silence, full scale without NaN, the dry
# sound untouched at the lowest level and undelayed, the echo and EQ as Windows' own, every preset
add_executable(test_fxdsp pc/test_fxdsp.c ${CMAKE_SOURCE_DIR}/runtime/pc64/fxdsp.c)
target_include_directories(test_fxdsp PRIVATE ${CMAKE_SOURCE_DIR}/runtime/pc64)
if(UNIX)
  target_link_libraries(test_fxdsp PRIVATE m)
endif()
add_test(NAME pc_fxdsp COMMAND test_fxdsp)

# The C33 cabinet's small display (runtime/pc/c33video.h: ee'MALL's video board) drawn from a
# made-up board: tiles, palette rows, the bank, a hidden layer, a layer over another, the blank bit
add_executable(test_c33video pc/test_c33video.c ${CMAKE_SOURCE_DIR}/runtime/pc/c33video.c)
target_include_directories(test_c33video PRIVATE ${CMAKE_SOURCE_DIR}/runtime/pc)
add_test(NAME pc_c33_video COMMAND test_c33video)

# A mod's addresses and bytes in a game's DLL loaded away from its base (runtime/pc/imagebase.h):
# made-up PE32 and PE32+ images with a relocation table, "loaded" elsewhere
add_executable(test_imagebase pc/test_imagebase.c ${CMAKE_SOURCE_DIR}/runtime/pc/imagebase.c)
target_include_directories(test_imagebase PRIVATE ${CMAKE_SOURCE_DIR}/runtime/pc)
add_test(NAME pc_imagebase COMMAND test_imagebase)

# The PC games' hooks (docs/MODS.md, "The PC games"): the x86 decoder on hand-written instructions
# (runtime/pc/x86dec.h), and where a hook goes in a made-up program, its covered instructions moved
# and the places refused (runtime/pc/hookplace.h)
add_executable(test_x86dec pc/test_x86dec.c ${CMAKE_SOURCE_DIR}/runtime/pc/x86dec.c ${CMAKE_SOURCE_DIR}/runtime/pc/hookplace.c)
target_include_directories(test_x86dec PRIVATE ${CMAKE_SOURCE_DIR}/runtime/pc)
add_test(NAME pc_x86dec COMMAND test_x86dec)
# ... the same in 64-bit code (the 64-bit loader's hooks: runtime/pc64/hooks.c): rip-relative operands
# re-pointed, a call last pushing its 8-byte return address, the refusals, a function start inside
add_executable(test_hookplace64 pc/test_hookplace64.c ${CMAKE_SOURCE_DIR}/runtime/pc/x86dec.c ${CMAKE_SOURCE_DIR}/runtime/pc/hookplace.c)
target_include_directories(test_hookplace64 PRIVATE ${CMAKE_SOURCE_DIR}/runtime/pc)
add_test(NAME pc_hookplace64 COMMAND test_hookplace64)
# The mods' kept store (runtime/pc/modstore.h: hk.store_get/hk.store_set): its limits, its file's text,
# the safe write and the read after a write stopped halfway
add_executable(test_modstore pc/test_modstore.c ${CMAKE_SOURCE_DIR}/runtime/pc/modstore.c)
target_include_directories(test_modstore PRIVATE ${CMAKE_SOURCE_DIR}/runtime/pc)
add_test(NAME pc_modstore COMMAND test_modstore ${CMAKE_CURRENT_BINARY_DIR})
# The 64-bit loader's [[text]]s planned in a made-up module (runtime/pc/textplan.h): in place, moved
# with their pointers and rip-relative operands, refused when a reference can't be made out
add_executable(test_textplan pc/test_textplan.cpp ${CMAKE_SOURCE_DIR}/runtime/pc/textplan.cpp ${CMAKE_SOURCE_DIR}/runtime/pc/x86dec.c)
target_include_directories(test_textplan PRIVATE ${CMAKE_SOURCE_DIR}/runtime ${CMAKE_SOURCE_DIR}/runtime/pc)
add_test(NAME pc_textplan COMMAND test_textplan)

# The libraries a PC game's DLL needs that Windows can't find, and what installs them
# (runtime/pc/dllcheck.h: the 64-bit and 32-bit loaders' "Windows can't find" line), on made-up PE files
add_executable(test_dllcheck pc/test_dllcheck.c ${CMAKE_SOURCE_DIR}/runtime/pc/dllcheck.c)
target_include_directories(test_dllcheck PRIVATE ${CMAKE_SOURCE_DIR}/runtime/pc)
add_test(NAME pc_dllcheck COMMAND test_dllcheck)
# Which of the 64-bit PC games' windows a title names (runtime/pc64/wintitle.h: the main window hidden
# while HIRAKU shows its pictures, the sub screen placed, the touch screen's window)
add_executable(test_wintitle pc/test_wintitle.c)
target_include_directories(test_wintitle PRIVATE ${CMAKE_SOURCE_DIR}/runtime/pc64)
add_test(NAME pc_wintitle COMMAND test_wintitle)
# The 16-segment ticker's text out of the older cabinet's board outputs (runtime/pc64/ticker.h)
add_executable(test_ticker pc/test_ticker.c)
target_include_directories(test_ticker PRIVATE ${CMAKE_SOURCE_DIR}/runtime/pc64)
add_test(NAME pc_ticker COMMAND test_ticker)
# ... and where the sub screen's window goes on one monitor, beside HIRAKU's window (runtime/pc64/winplace.h)
add_executable(test_winplace pc/test_winplace.c)
target_include_directories(test_winplace PRIVATE ${CMAKE_SOURCE_DIR}/runtime/pc64)
add_test(NAME pc_winplace COMMAND test_winplace)
# ... and its wait for the go measured on hiraku-pc's clock, one clock or two apart (runtime/pc64/gowait.h)
add_executable(test_gowait pc/test_gowait.c)
target_include_directories(test_gowait PRIVATE ${CMAKE_SOURCE_DIR}/runtime/pc64)
add_test(NAME pc_gowait COMMAND test_gowait)
# The Direct3D 8 games' texture capabilities as the cabinet's card said (runtime/pc/texcaps.h)
add_executable(test_texcaps pc/test_texcaps.c)
target_include_directories(test_texcaps PRIVATE ${CMAKE_SOURCE_DIR}/runtime/pc)
add_test(NAME pc_texcaps COMMAND test_texcaps)

# The picture's shader engine: FrameCount, frame history, feedback (needs a display and OpenGL
# 3.3; skipped without them)
if(TARGET hiraku_host)
  add_executable(test_picture picture/test_picture.cpp)
  target_link_libraries(test_picture PRIVATE hiraku_host)
  add_test(NAME picture_engine COMMAND test_picture)
  set_tests_properties(picture_engine PROPERTIES SKIP_RETURN_CODE 77)
  if(HK_SANITIZE)   # (SDL and the graphics driver keep a few hundred bytes to the end: not HIRAKU's to free)
    set_tests_properties(picture_engine PROPERTIES ENVIRONMENT "ASAN_OPTIONS=detect_leaks=0")
  endif()
endif()

# Host controls (runtime/host/input.h) with a controller SDL makes up: bindings that share an input,
# a controller unplugged and plugged back in
if(TARGET hiraku_host)
  add_executable(test_bindings input/test_bindings.cpp)
  target_link_libraries(test_bindings PRIVATE hiraku_host)
  add_test(NAME input_bindings COMMAND test_bindings)
endif()

# The launcher's MIDI player's file reader (runtime/midi/smf.h): made-up files of each kind, cut
# ones, and starting part-way
add_executable(test_smf midi/test_smf.cpp)
target_link_libraries(test_smf PRIVATE hiraku_midi)
add_test(NAME midi_files COMMAND test_smf)
# ... and its volume for a synth that plays on its own (Windows'): in each part's volume controller
add_executable(test_part_volume midi/test_part_volume.cpp)
target_include_directories(test_part_volume PRIVATE ${CMAKE_SOURCE_DIR}/runtime)
add_test(NAME midi_part_volume COMMAND test_part_volume)
# The launcher's music volume (launcher/musicvolume.h): a volume saved while the slider did nothing
# set back once, the parts' meters scaled by the volume
add_executable(test_music_volume launcher/test_music_volume.cpp)
target_include_directories(test_music_volume PRIVATE ${CMAKE_SOURCE_DIR}/launcher)
add_test(NAME launcher_music_volume COMMAND test_music_volume)

# The video recorder (runtime/host/record.h): made-up frames and sound to a file, read back with the
# same FFmpeg libraries (frames, size, rate, times, pixels, every sound sample, sizes, a queue full)
if(HK_FFMPEG_FOUND)
  add_executable(test_record host/test_record.cpp)
  target_link_libraries(test_record PRIVATE hiraku_record PkgConfig::HK_FFMPEG)
  add_test(NAME host_record COMMAND test_record ${CMAKE_CURRENT_BINARY_DIR}/record)
  set_tests_properties(host_record PROPERTIES SKIP_RETURN_CODE 77)   # (an FFmpeg without the recorder's parts)
endif()
# Screenshots (runtime/host/screenshot.h, F5) and the PNG writer (runtime/host/png.h, encode): made-up
# pictures encoded and decoded back, the files' names and no file written over, a folder that is a
# file, one with letters outside ASCII, the saver's thread; then the files read by Python's own zlib
add_executable(test_screenshot host/test_screenshot.cpp)
target_link_libraries(test_screenshot PRIVATE hiraku_shell)
add_test(NAME host_screenshot COMMAND test_screenshot ${CMAKE_CURRENT_BINARY_DIR}/screenshot)
set_tests_properties(host_screenshot PROPERTIES FIXTURES_SETUP screenshot_files)
if(Python3_Interpreter_FOUND AND NOT CMAKE_CROSSCOMPILING)
  add_test(NAME host_screenshot_png COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/host/check_png.py ${CMAKE_CURRENT_BINARY_DIR}/screenshot)
  set_tests_properties(host_screenshot_png PROPERTIES FIXTURES_REQUIRED screenshot_files)
endif()

# The breaks in the sound sorted by what their frame shows (runtime/host/breaks.h: the exit report's
# classes and the slow-frame lines' late-burst causes) from made-up frames, and the log's line of test
# switches (runtime/shell/switches.h), a secret's value never in it
add_executable(test_breaks host/test_breaks.cpp)
target_include_directories(test_breaks PRIVATE ${CMAKE_SOURCE_DIR}/runtime)
add_test(NAME host_breaks COMMAND test_breaks)

# The performance overlay (runtime/host/statsview.h): what it reads of the system's files (made-up
# ones), its panel from made-up frames, its levels, and its place: the corners, a drag with the
# mouse, kept in a file
if(TARGET hiraku_host)
  add_executable(test_statsview host/test_statsview.cpp)
  target_link_libraries(test_statsview PRIVATE hiraku_host)
  add_test(NAME host_statsview COMMAND test_statsview ${CMAKE_CURRENT_BINARY_DIR}/statsview)
  # the boxes over a game's picture in the launcher's look (runtime/host/uibox.h)
  add_executable(test_uibox host/test_uibox.cpp)
  target_link_libraries(test_uibox PRIVATE hiraku_host)
  add_test(NAME host_uibox COMMAND test_uibox ${CMAKE_CURRENT_BINARY_DIR})
  # The game menu and the way out to it (runtime/menu/menu.h, runtime/host/menukey.h): the hold, the
  # launcher's list, and that every cabinet family the games name can drive the menu
  add_executable(test_menu menu/test_menu.cpp)
  target_link_libraries(test_menu PRIVATE hiraku_menu hiraku_shell)
  add_test(NAME game_menu COMMAND test_menu ${CMAKE_SOURCE_DIR}/games ${CMAKE_CURRENT_BINARY_DIR})
  # ... and hiraku-menu itself, driven by a script as an IIDX cabinet drives it: the game it gives
  # (a program made outside this folder: the tests' emulator, wine-run.sh, given to it here)
  set_property(TARGET hiraku-menu PROPERTY CROSSCOMPILING_EMULATOR ${CMAKE_CROSSCOMPILING_EMULATOR})
  add_test(NAME game_menu_pick COMMAND hiraku-menu --list ${CMAKE_CURRENT_SOURCE_DIR}/menu/list.txt --family iidx
           --script ${CMAKE_CURRENT_SOURCE_DIR}/menu/pick.his --frames 400 --out ${CMAKE_CURRENT_BINARY_DIR}/menu-run)
  set_tests_properties(game_menu_pick PROPERTIES PASS_REGULAR_EXPRESSION "menu: chosen iidx16")
endif()

# A sound device that stops taking the sound (a USB card pulled out, a driver to restart): when it
# counts as stopped and what is opened in its place (runtime/host/soundwatch.h), then the ALSA back
# end with a pretend libasound whose card the test takes away (host/fake_asound.c; HIRAKU loads
# libasound by name at run time, so LD_LIBRARY_PATH puts the pretend one first)
# The sound's direct path (runtime/host/directsound.h): its ring from the sound's thread to the main
# thread (every frame, in order) and its steering (a card's clock off the PC's learnt)
add_executable(test_directsound host/test_directsound.cpp)
target_include_directories(test_directsound PRIVATE ${CMAKE_SOURCE_DIR}/runtime)
target_link_libraries(test_directsound PRIVATE Threads::Threads)
add_test(NAME host_directsound COMMAND test_directsound)
# Display sync's steering of the sound queue (runtime/host/audiofill.h): silence only where it can't be
# avoided, against a simulated queue (late bursts, a re-synced grid, a device taking buffers)
add_executable(test_audiofill host/test_audiofill.cpp)
target_include_directories(test_audiofill PRIVATE ${CMAKE_SOURCE_DIR}/runtime)
add_test(NAME host_audiofill COMMAND test_audiofill)

add_executable(test_soundwatch host/test_soundwatch.cpp)
target_include_directories(test_soundwatch PRIVATE ${CMAKE_SOURCE_DIR}/runtime)
add_test(NAME host_soundwatch COMMAND test_soundwatch)
if(TARGET hiraku_host AND CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT CMAKE_CROSSCOMPILING)
  add_library(fake_asound SHARED host/fake_asound.c)
  set_target_properties(fake_asound PROPERTIES PREFIX "lib" OUTPUT_NAME "asound" SUFFIX ".so.2"
                        LIBRARY_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/fake-asound)
  if(HK_SANITIZE OR HK_SANITIZE_THREAD)   # (it stands for the system's library, which isn't built with them either: HIRAKU
    target_compile_options(fake_asound PRIVATE -fno-sanitize=all)   # calls it by its own declarations)
  endif()
  add_executable(test_alsa_lost host/test_alsa_lost.cpp)
  target_link_libraries(test_alsa_lost PRIVATE hiraku_host)
  add_dependencies(test_alsa_lost fake_asound)
  add_test(NAME host_alsa_lost COMMAND test_alsa_lost ${CMAKE_CURRENT_BINARY_DIR}/fake-asound/gone ${CMAKE_CURRENT_BINARY_DIR}/fake-asound/stuck)
  set_tests_properties(host_alsa_lost PROPERTIES TIMEOUT 60 ENVIRONMENT
    "LD_LIBRARY_PATH=${CMAKE_CURRENT_BINARY_DIR}/fake-asound;FAKE_ASOUND_GONE=${CMAKE_CURRENT_BINARY_DIR}/fake-asound/gone;FAKE_ASOUND_STUCK=${CMAKE_CURRENT_BINARY_DIR}/fake-asound/stuck")
endif()

# Smooth motion's in-between pictures: the scroll guess (include/hiraku/scroll_guess.h)
add_executable(test_scroll_guess smooth/test_scroll_guess.cpp)
target_include_directories(test_scroll_guess PRIVATE ${CMAKE_SOURCE_DIR}/include)
add_test(NAME scroll_guess COMMAND test_scroll_guess)
# ... and with the line-following fixes of 2026-11-30 switched off: the two cases they were for must fail
add_test(NAME scroll_guess_old COMMAND test_scroll_guess old)
set_tests_properties(scroll_guess_old PROPERTIES ENVIRONMENT "HK_SCROLL_FINITE=0;HK_SCROLL_STILL=0;HK_SCROLL_MOVED=0;HK_SCROLL_CAP=0")
# ... only in songs: a game's [smooth] word (runtime/shell/smoothgate.h, the [[rate]] condition)
add_executable(test_smoothgate smooth/test_smoothgate.cpp)
target_include_directories(test_smoothgate PRIVATE ${CMAKE_SOURCE_DIR}/runtime)
add_test(NAME smoothgate COMMAND test_smoothgate)
# The cores' base volume evened out (runtime/shell/level.h, --even-volume): the families' trims, a
# game.toml's [sound] level_db, and every game in games/ with a family's trim
add_executable(test_level host/test_level.cpp)
target_include_directories(test_level PRIVATE ${CMAKE_SOURCE_DIR}/runtime)
add_test(NAME even_volume COMMAND test_level ${CMAKE_SOURCE_DIR}/games)

# e-AMUSEMENT (docs/EAMUSE3.md). runtime/eamuse/kbin.h: binary XML and its LZ77
add_executable(test_kbin eamuse/test_kbin.cpp ${CMAKE_SOURCE_DIR}/runtime/eamuse/kbin.cpp)
target_include_directories(test_kbin PRIVATE ${CMAKE_SOURCE_DIR}/runtime)
add_test(NAME kbin COMMAND test_kbin)
# hiraku-eamuse's answers, from made-up records: one card for all (pop'n 12-18), pop'n 16-18's records
find_package(Python3 COMPONENTS Interpreter QUIET)
if(Python3_Interpreter_FOUND AND NOT WIN32)
  add_test(NAME eamuse_one_card COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/eamuse/test_onecard.py $<TARGET_FILE:hiraku-eamuse>)
  add_test(NAME eamuse_pc_records COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/eamuse/test_pcrecords.py $<TARGET_FILE:hiraku-eamuse>)
  add_test(NAME eamuse_players_kept COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/eamuse/test_players_kept.py $<TARGET_FILE:hiraku-eamuse>)
  # ... pop'n 12-14's BEST folder: the plays counted, the 20 most played answered
  add_test(NAME eamuse_popn_best COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/eamuse/test_popn_best.py $<TARGET_FILE:hiraku-eamuse>)
  # ... NET TAISEN's lowest room (net_room): pop'n 12-13's room_num, 14-18's records as answered
  add_test(NAME eamuse_net_room COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/eamuse/test_net_room.py $<TARGET_FILE:hiraku-eamuse>)
  # ... several servers on one data folder, and the bounds on what a server keeps
  add_test(NAME eamuse_shared_folder COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/eamuse/test_shared_folder.py $<TARGET_FILE:hiraku-eamuse>)
  add_test(NAME eamuse_felica COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/eamuse/test_felica.py $<TARGET_FILE:hiraku-eamuse>)
  add_test(NAME eamuse_iidx_records COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/eamuse/test_iidxrecords.py $<TARGET_FILE:hiraku-eamuse>)
  # ... the ee'MALL station's shop: tools/eemall_catalogue.py on a made-up table, the folder served, a purchase
  add_test(NAME eamuse_eemall_shop COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/eamuse/test_eemall_shop.py $<TARGET_FILE:hiraku-eamuse>)
  # ... and its state for the launcher (hiraku-eamuse --eemall-status): made-up folders, read only
  add_test(NAME eamuse_eemall_status COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/eamuse/test_eemall_status.py $<TARGET_FILE:hiraku-eamuse>)
  # ... every game family's calls against the answers recorded for them (eamuse/transcripts/), and the
  # data folder's files as they leave it: what work on the server must not change
  add_test(NAME eamuse_transcripts COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/eamuse/test_transcripts.py $<TARGET_FILE:hiraku-eamuse>)
  # ... the same against hiraku-server and its database (the database exported at each file's end), and
  # its backup while it serves, two programs writing it at once
  find_package(SQLite3 QUIET)
  if(SQLite3_FOUND)
    add_test(NAME eamuse_transcripts_sqlite COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/eamuse/test_transcripts.py $<TARGET_FILE:hiraku-server>)
    add_test(NAME eamuse_server_db COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/eamuse/test_server_db.py $<TARGET_FILE:hiraku-server>)
    # ... its accounts, cards, arcades and machines (server/accounts.h)
    add_test(NAME eamuse_accounts COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/eamuse/test_accounts.py $<TARGET_FILE:hiraku-server>)
    # ... the players' plays as hiraku-server's stats show them (runtime/eamuse/readers.cpp)
    add_test(NAME eamuse_readers_server COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/eamuse/test_readers.py $<TARGET_FILE:hiraku-eamuse> $<TARGET_FILE:hiraku-server>)
  endif()
  # ... what it keeps read back (players, names, scores) and the owner's settings changed (--players, --set...)
  add_test(NAME eamuse_readers COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/eamuse/test_readers.py $<TARGET_FILE:hiraku-eamuse>)
  # ... and calls no game would send (it listens on a network): answered or dropped, the server goes on
  add_test(NAME eamuse_malformed COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/eamuse/test_malformed.py $<TARGET_FILE:hiraku-eamuse>)
  # ... told which cabinets to answer (cabinets.txt) and which addresses to take (--allow); the relay's
  # port is the one pc_vsock uses
  add_test(NAME eamuse_access COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/eamuse/test_access.py $<TARGET_FILE:hiraku-eamuse>)
  set_tests_properties(eamuse_access PROPERTIES RESOURCE_LOCK relay_5740 TIMEOUT 120)
endif()
# A server's key (runtime/shell/keyed.h): the standard pieces it is made of against their standards'
# own examples, the connection's hellos and records without a network, then hiraku-eamuse with a key
# and cabinets with it, without it and with another (key_client: a cabinet's side, for that test)
add_executable(test_crypt sys/test_crypt.cpp)
target_link_libraries(test_crypt PRIVATE hiraku_sys)
add_test(NAME sys_crypt COMMAND test_crypt)
add_executable(test_keyed sys/test_keyed.cpp)
target_link_libraries(test_keyed PRIVATE hiraku_sys)
add_test(NAME sys_keyed COMMAND test_keyed)
# ... and the PC games' port on this computer for a server URL with a path (-url http://HOST/prefix),
# with and without the key: the requests a made-up server gets, the answers the client gets
add_executable(test_http_forward sys/test_http_forward.cpp)
target_link_libraries(test_http_forward PRIVATE hiraku_sys Threads::Threads)
add_test(NAME sys_http_forward COMMAND test_http_forward)
set_tests_properties(sys_http_forward PROPERTIES TIMEOUT 60)
# The waits (shell/sys.h): a tenth of a millisecond is waited for, two milliseconds aren't sixteen
add_executable(test_sleep sys/test_sleep.cpp)
target_link_libraries(test_sleep PRIVATE hiraku_sys Threads::Threads)
add_test(NAME sys_sleep COMMAND test_sleep)
set_tests_properties(sys_sleep PROPERTIES RUN_SERIAL TRUE)   # (it measures times)
add_executable(key_client eamuse/key_client.cpp)
target_link_libraries(key_client PRIVATE hiraku_eamuse)
# the server's LZSS packer: the same bytes as the plain search it was, far sooner
add_executable(test_lzss eamuse/test_lzss.cpp)
target_link_libraries(test_lzss PRIVATE hiraku_eamuse)
add_test(NAME eamuse_lzss COMMAND test_lzss)
if(Python3_FOUND AND NOT CMAKE_CROSSCOMPILING)
  add_test(NAME eamuse_key COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/eamuse/test_key.py $<TARGET_FILE:hiraku-eamuse> $<TARGET_FILE:key_client>)
  set_tests_properties(eamuse_key PROPERTIES RESOURCE_LOCK relay_5740 TIMEOUT 180)
endif()
# ... and hiraku-server's key per machine (machine add, machine key): calls and the relay behind it
if(SQLite3_FOUND AND Python3_FOUND AND NOT CMAKE_CROSSCOMPILING)   # (hiraku-server is made with SQLite 3)
  add_test(NAME eamuse_machine_keys COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/eamuse/test_machine_keys.py
           $<TARGET_FILE:hiraku-server> $<TARGET_FILE:key_client> $<TARGET_FILE:hiraku-eamuse>)
  set_tests_properties(eamuse_machine_keys PROPERTIES RESOURCE_LOCK relay_5740 TIMEOUT 180)
  # ... and its JSON API (server/api.h): who calls, each role, cards, stats, keys, settings, limits, no secret out
  add_test(NAME eamuse_api COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/eamuse/test_api.py
           $<TARGET_FILE:hiraku-server> $<TARGET_FILE:key_client>)
  set_tests_properties(eamuse_api PROPERTIES TIMEOUT 180)
  # ... and its description (docs/openapi.yaml, docs/SERVER-API.md): the routes, roles, the JSON twin,
  # every answer of a walk through each operation and of test_api.py against the schemas
  add_test(NAME eamuse_openapi COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/eamuse/test_openapi.py
           $<TARGET_FILE:hiraku-server> $<TARGET_FILE:key_client> ${CMAKE_SOURCE_DIR})
  set_tests_properties(eamuse_openapi PROPERTIES TIMEOUT 300)
  # ... and its web pages (web/) on the API's port: types, security headers, paths refused, the files' text
  add_test(NAME eamuse_web COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/eamuse/test_web.py
           $<TARGET_FILE:hiraku-server> ${CMAKE_SOURCE_DIR}/web)
  set_tests_properties(eamuse_web PROPERTIES TIMEOUT 120)
  # ... and its local mode (docs/SERVER.md "On your own PC", the launcher's e-AMUSEMENT pages): a data
  # folder, the one-time address, Host and other sites refused, settings and a PIN changed, this PC only
  add_test(NAME eamuse_web_local COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/eamuse/test_local.py
           $<TARGET_FILE:hiraku-server> ${CMAKE_SOURCE_DIR}/web $<TARGET_FILE:hiraku-eamuse>)
  set_tests_properties(eamuse_web_local PROPERTIES TIMEOUT 120)
  # ... its song names' packs (server/names.h): made-up packs loaded, read again, refused; the API's calls
  add_test(NAME eamuse_names COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/eamuse/test_names.py $<TARGET_FILE:hiraku-server>)
  set_tests_properties(eamuse_names PROPERTIES TIMEOUT 120)
  # ... and tools/eamuse/names.py's reading and numbering, on tiny made-up tables
  add_test(NAME eamuse_names_tool COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/eamuse/test_names_tool.py)
  # ... and run as a service: health, the log (nothing secret), --log-calls, the config file, backups kept, SIGTERM
  add_test(NAME eamuse_service COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/eamuse/test_service.py
           $<TARGET_FILE:hiraku-server> $<TARGET_FILE:key_client>)
  set_tests_properties(eamuse_service PROPERTIES TIMEOUT 180)
  # ... its limits and choices: connections at once and from one address, --sync, refusals as kinds,
  # a card as the admin sees it and the tries left before its lock
  add_test(NAME eamuse_server_limits COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/eamuse/test_server_limits.py
           $<TARGET_FILE:hiraku-server> ${CMAKE_SOURCE_DIR})
  set_tests_properties(eamuse_server_limits PROPERTIES TIMEOUT 180)
  # ... and under load for 3 seconds (tools/eamuse/load.py: made-up cabinets playing credits, health
  # polled, a backup in the middle; its long runs are docs/SERVER.md's numbers)
  add_test(NAME eamuse_load_smoke COMMAND Python3::Interpreter ${CMAKE_SOURCE_DIR}/tools/eamuse/load.py
           $<TARGET_FILE:hiraku-server> --cabinets 6 --seconds 3 --workers 2 --quiet)
  set_tests_properties(eamuse_load_smoke PROPERTIES TIMEOUT 120)
endif()
# The lists a server on a network keeps (runtime/eamuse/access.h): addresses, cabinets by PCBID
add_executable(test_access_lists eamuse/test_access_lists.cpp)
target_include_directories(test_access_lists PRIVATE ${CMAKE_SOURCE_DIR}/runtime)
add_test(NAME eamuse_access_lists COMMAND test_access_lists)
# One game's e-AMUSEMENT folder moved into the shared one (runtime/eamuse/merge.h): each card keeps its own players
add_executable(test_merge eamuse/test_merge.cpp)
target_include_directories(test_merge PRIVATE ${CMAKE_SOURCE_DIR}/runtime)
target_link_libraries(test_merge PRIVATE hiraku_sys)
add_test(NAME eamuse_folder_merge COMMAND test_merge)
# What the server keeps (runtime/eamuse/store.h, tables.h): every table's file name, keys refused, the file limit
add_executable(test_store eamuse/test_store.cpp)
target_link_libraries(test_store PRIVATE hiraku_eamuse)
add_test(NAME eamuse_store COMMAND test_store)
# ... and the database back end of hiraku-server (runtime/eamuse/store_sqlite.h), with the system's SQLite 3
find_package(SQLite3 QUIET)
if(SQLite3_FOUND)
  target_link_libraries(test_store PRIVATE hiraku_easqlite)
  target_compile_definitions(test_store PRIVATE HK_TEST_SQLITE=1)
endif()
# NET TAISEN's lobby (runtime/eamuse/lobby.h): what it holds is bounded
# NET TAISEN's relay as a shop's LAN (netrelay.h shop_lan; the launcher's rooms): broadcasts between one
# key's cabinets only, a machine's key a shop of its own, a stranger's key no connection, the lobby as before
add_executable(test_relay_shop eamuse/test_relay_shop.cpp)
target_link_libraries(test_relay_shop PRIVATE hiraku_eamuse)
add_test(NAME eamuse_relay_shop COMMAND test_relay_shop)
add_executable(test_lobby eamuse/test_lobby.cpp ${CMAKE_SOURCE_DIR}/runtime/eamuse/lobby.cpp)
target_include_directories(test_lobby PRIVATE ${CMAKE_SOURCE_DIR}/runtime)
add_test(NAME eamuse_lobby_bounds COMMAND test_lobby)
# The PC games' NET TAISEN (runtime/pc/vsock.c) between two processes on one relay, under Wine
find_program(HK_WINE wine)
if(TARGET hiraku-pc-test-vsock AND HK_WINE AND (NOT WIN32 OR CMAKE_CROSSCOMPILING))   # (a Windows build: its own server)
  add_test(NAME pc_vsock COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/pc/test_vsock.sh ${CMAKE_BINARY_DIR})
  set_tests_properties(pc_vsock PROPERTIES RESOURCE_LOCK relay_5740 TIMEOUT 120)
endif()
# The ee'MALL station's network card (runtime/pc/net.c: GetIfTable as its library reads it), under Wine
if(TARGET hiraku-pc-test-netcard AND HK_WINE AND (NOT WIN32 OR CMAKE_CROSSCOMPILING))
  add_test(NAME pc_netcard COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/pc/test_netcard.sh ${CMAKE_BINARY_DIR})
  set_tests_properties(pc_netcard PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300)
endif()
# hiraku-pc with a game of HIRAKU's own and no game's data (tests/pc/selfgame.c): the board's DLL
# hooked into it, its pictures in step, its pad, its sound, its files by drive letters, under
# Wine. Wine draws through X: skipped where there is no display
# The mods' files in a PC game's process (runtime/pc/cabinet.c), under Wine: a program of HIRAKU's
# loads the board's DLL and opens, looks at and lists replaced and added files and folders through
# the DLL's hooks (tests/pc/test_modfiles.c)
if(TARGET hiraku-pc-test-modfiles AND HK_WINE AND (NOT WIN32 OR CMAKE_CROSSCOMPILING))
  add_test(NAME pc_mod_files COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/pc/test_modfiles.sh ${CMAKE_BINARY_DIR})
  set_tests_properties(pc_mod_files PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300)
endif()
# HIRAKU's two DLLs in one PC game's process, HIRAKU's folder on the game's backup drive: the one
# loaded second still finds hiraku-pc's link (tests/pc/test_twodlls.c)
if(TARGET hiraku-pc-test-twodlls AND HK_WINE AND (NOT WIN32 OR CMAKE_CROSSCOMPILING))
  add_test(NAME pc_two_dlls COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/pc/test_twodlls.sh ${CMAKE_BINARY_DIR})
  set_tests_properties(pc_two_dlls PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300)
endif()
# The mods' [[hook]]s in a PC game's process (runtime/pc/hooks.c), under Wine: a program of HIRAKU's
# with made-up functions loads the board's DLL, which hooks them as listed (tests/pc/test_hooks.c)
if(TARGET hiraku-pc-test-hooks AND HK_WINE AND (NOT WIN32 OR CMAKE_CROSSCOMPILING))
  add_test(NAME pc_mod_hooks COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/pc/test_hooks.sh ${CMAKE_BINARY_DIR})
  set_tests_properties(pc_mod_hooks PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 600)
endif()
# ... and a hook mod with a game script the whole way through hiraku-pc, on a made-up game that
# draws nothing (no display needed: tests/pc/hookgame.c)
if(TARGET hiraku-pc-test-hookgame AND TARGET hiraku-pc AND HK_WINE AND NOT WIN32)
  add_test(NAME pc_mod_hooks_run COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/pc/test_hookgame.sh ${CMAKE_BINARY_DIR})
  set_tests_properties(pc_mod_hooks_run PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 900)
endif()
# ... and the mods' game scripts there (runtime/pc/gamescript.c: tests/pc/test_gamescript.c)
if(TARGET hiraku-pc-test-gamescript AND HK_WINE AND (NOT WIN32 OR CMAKE_CROSSCOMPILING))
  add_test(NAME pc_game_scripts COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/pc/test_gamescript.sh ${CMAKE_BINARY_DIR})
  set_tests_properties(pc_game_scripts PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 600)
endif()
# The 64-bit loader under Wine (tests/pc/test_loader_missing.sh): the libraries Windows can't find
# named when a DLL won't load; the save folder's prop/ copied again when the game's changes
if(TARGET hiraku-pc64 AND HK_WINE AND (NOT WIN32 OR CMAKE_CROSSCOMPILING))
  add_test(NAME pc_loader_missing COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/pc/test_loader_missing.sh ${CMAKE_BINARY_DIR})
  set_tests_properties(pc_loader_missing PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300)
  # ... and its I3DL2 reverb stand-in (runtime/pc64/reverb.c) for a Windows without the effect
  add_test(NAME pc_reverb_standin COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/pc/test_reverb.sh ${CMAKE_SOURCE_DIR})
  set_tests_properties(pc_reverb_standin PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300)
  # ... and its readability check (runtime/pc64/readable.c), which never faults
  add_test(NAME pc_readable COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/pc/test_readable.sh ${CMAKE_SOURCE_DIR})
  set_tests_properties(pc_readable PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300)
  # ... and its mods' longer [[text]]s moved (runtime/pc64/texts.c), and the fallback face for the
  # letters a face lacks ([[font]], runtime/pc64/glyphs.c; a made-up face, Wine's Tahoma)
  add_test(NAME pc64_texts_moved COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/pc/test_pc64texts.sh ${CMAKE_SOURCE_DIR})
  set_tests_properties(pc64_texts_moved PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300)
  add_test(NAME pc64_font_fallback COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/pc/test_glyphs.sh ${CMAKE_SOURCE_DIR})
  set_tests_properties(pc64_font_fallback PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300)
  # ... and its mods' hooks and game scripts (runtime/pc64/hooks.c, hiraku-lua64.dll) on a made-up DLL,
  # run twice: the kept store carried from one run to the next
  add_test(NAME pc64_hooks_run COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/pc/test_pc64hooks.sh ${CMAKE_SOURCE_DIR} ${CMAKE_BINARY_DIR})
  set_tests_properties(pc64_hooks_run PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300)
endif()
if(TARGET hiraku-pc-selfgame AND TARGET hiraku-pc AND HK_WINE AND (NOT WIN32 OR CMAKE_CROSSCOMPILING))
  add_test(NAME pc_selfgame COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/pc/test_selfgame.sh ${CMAKE_BINARY_DIR})
  set_tests_properties(pc_selfgame PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 900 RUN_SERIAL TRUE)
endif()

# The names a PC game is given for folders its code page can't write (runtime/pc/gamepath.h under
# Wine; on Windows hk::sys::plain_path, which this checks when run there)
add_executable(test_gamepath pc/test_gamepath.cpp)
target_include_directories(test_gamepath PRIVATE ${CMAKE_SOURCE_DIR}/runtime)
target_link_libraries(test_gamepath PRIVATE hiraku_sys)
add_test(NAME pc_game_paths COMMAND test_gamepath)
# A game's folders and images that aren't where machine.txt names them (runtime/shell/gonepaths.h:
# hiraku-pc and the launcher say so before the game starts)
add_executable(test_gonepaths pc/test_gonepaths.cpp)
target_include_directories(test_gonepaths PRIVATE ${CMAKE_SOURCE_DIR}/runtime)
add_test(NAME pc_gone_paths COMMAND test_gonepaths)
# A whole PC drive's folder (runtime/pc/drivepath.h): a dump without the folders data_as names
# must not put the drive above the dump
add_executable(test_drivepath pc/test_drivepath.cpp)
target_include_directories(test_drivepath PRIVATE ${CMAKE_SOURCE_DIR}/runtime)
add_test(NAME pc_drive_paths COMMAND test_drivepath)

# The PC game's process (runtime/pc/process.h): ended with hiraku-pc however hiraku-pc ends, stopped alone
add_executable(test_game_process pc/test_game_process.cpp ${CMAKE_SOURCE_DIR}/runtime/pc/process.cpp)
target_include_directories(test_game_process PRIVATE ${CMAKE_SOURCE_DIR}/runtime)
add_test(NAME pc_game_process COMMAND test_game_process)
set_tests_properties(pc_game_process PROPERTIES TIMEOUT 120)

# Saves written whole or not at all (runtime/shell/sys.h, write_file): NVRAM, cards, the e-AMUSEMENT
# server's files
add_executable(test_will_need sys/test_will_need.cpp)
target_link_libraries(test_will_need PRIVATE hiraku_sys Threads::Threads)
add_test(NAME sys_will_need COMMAND test_will_need)

add_executable(test_write_file sys/test_write_file.cpp)
target_link_libraries(test_write_file PRIVATE hiraku_sys)
add_test(NAME save_write_file COMMAND test_write_file)
# A machine's saved memories written while a game is played (runtime/shell/saves.h): a set of files is
# the folder's whole or not at all, however the program ends
add_executable(test_saves sys/test_saves.cpp)
target_include_directories(test_saves PRIVATE ${CMAKE_SOURCE_DIR}/runtime)
target_link_libraries(test_saves PRIVATE hiraku_sys)
add_test(NAME save_sets COMMAND test_saves)
set_tests_properties(save_sets PROPERTIES TIMEOUT 120)
# A file one process has until it ends (runtime/shell/sys.h, lock_file): a PC game's save folder
add_executable(test_lock_file sys/test_lock_file.cpp)
target_include_directories(test_lock_file PRIVATE ${CMAKE_SOURCE_DIR}/runtime)
target_link_libraries(test_lock_file PRIVATE hiraku_sys)
add_test(NAME save_folder_lock COMMAND test_lock_file)
# A file held by one holder at a time, each waiting its turn (runtime/shell/sys.h, FileLock): the servers' data folder
add_executable(test_file_lock sys/test_file_lock.cpp)
target_include_directories(test_file_lock PRIVATE ${CMAKE_SOURCE_DIR}/runtime)
target_link_libraries(test_file_lock PRIVATE hiraku_sys)
add_test(NAME folder_file_lock COMMAND test_file_lock)
# An IC card as a player's floppy disk or memory card (runtime/shell/cardmedia.h, --card-media): its
# folder, lock and blank disk; in, out and swap; a change waiting while the game writes; the slots
add_executable(test_card_media sys/test_card_media.cpp)
target_include_directories(test_card_media PRIVATE ${CMAKE_SOURCE_DIR}/runtime)
target_link_libraries(test_card_media PRIVATE hiraku_rt hiraku_sys)
add_test(NAME card_media COMMAND test_card_media)
# Paths with letters outside ASCII through the plain-char file functions, arguments and environment
# (on Windows: what cmake/windows/utf8.manifest is for)
add_executable(test_utf8_paths sys/test_utf8_paths.cpp)
target_include_directories(test_utf8_paths PRIVATE ${CMAKE_SOURCE_DIR}/runtime)
target_link_libraries(test_utf8_paths PRIVATE hiraku_sys)
add_test(NAME utf8_paths COMMAND test_utf8_paths)
# A release's number as shown (runtime/shell/version.h): "1.1.0-beta.2" reads "1.1.0 beta 2"
add_executable(test_version_text sys/test_version_text.cpp)
target_include_directories(test_version_text PRIVATE ${CMAKE_SOURCE_DIR}/runtime)
add_test(NAME update_version_text COMMAND test_version_text)

# The problem report's cleaner (launcher/cleaner.h): names, folders, cards and servers gone from a log
if(Qt6_FOUND)
  add_executable(test_cleaner launcher/test_cleaner.cpp ${CMAKE_SOURCE_DIR}/launcher/cleaner.cpp)
  target_include_directories(test_cleaner PRIVATE ${CMAKE_SOURCE_DIR}/launcher)
  target_link_libraries(test_cleaner PRIVATE Qt6::Core)
  add_test(NAME report_cleaner COMMAND test_cleaner)
  # The run logs kept (launcher/runlogs.h): the newest by when they were written, a PC's clock set back or not
  add_executable(test_runlogs launcher/test_runlogs.cpp)
  target_include_directories(test_runlogs PRIVATE ${CMAKE_SOURCE_DIR}/launcher)
  target_link_libraries(test_runlogs PRIVATE Qt6::Core)
  add_test(NAME launcher_run_logs COMMAND test_runlogs ${CMAKE_CURRENT_BINARY_DIR})
  # the launcher's Python that can't start (launcher/pythonstart.h): Python's own words told from a
  # tool's, an embeddable Python's standard library missing or a folder, the plain words, the short run
  add_executable(test_pythonstart launcher/test_pythonstart.cpp)
  target_include_directories(test_pythonstart PRIVATE ${CMAKE_SOURCE_DIR}/launcher ${CMAKE_SOURCE_DIR}/runtime)
  target_link_libraries(test_pythonstart PRIVATE Qt6::Core)
  add_test(NAME launcher_python_start COMMAND test_pythonstart ${CMAKE_CURRENT_BINARY_DIR})
  # the game menu's list and choice, the launcher's side (launcher/gamemenu.h)
  add_executable(test_gamemenu launcher/test_gamemenu.cpp)
  target_include_directories(test_gamemenu PRIVATE ${CMAKE_SOURCE_DIR}/launcher)
  target_link_libraries(test_gamemenu PRIVATE Qt6::Core)
  add_test(NAME launcher_game_menu COMMAND test_gamemenu ${CMAKE_CURRENT_BINARY_DIR})
  # a mod's settings panel, the launcher's side (launcher/modsettings.h): read by the loader's own
  # reader (runtime/host/modsettings.h), its rows, and the settings file written with its other lines kept
  add_executable(test_mod_settings launcher/test_mod_settings.cpp)
  target_include_directories(test_mod_settings PRIVATE ${CMAKE_SOURCE_DIR}/launcher ${CMAKE_SOURCE_DIR}/runtime)
  target_link_libraries(test_mod_settings PRIVATE Qt6::Core)
  add_test(NAME launcher_mod_settings COMMAND test_mod_settings ${CMAKE_CURRENT_BINARY_DIR}/mod-settings-test)
  # the game menu's text in the launcher's fonts: made by the launcher's side, read by the menu's
  # (launcher/menufont.h, runtime/menu/font.h)
  if(TARGET hiraku_menu AND TARGET Qt6::Gui)
    add_executable(test_menufont launcher/test_menufont.cpp ${CMAKE_SOURCE_DIR}/launcher/menufont.cpp)
    target_include_directories(test_menufont PRIVATE ${CMAKE_SOURCE_DIR}/launcher)
    target_link_libraries(test_menufont PRIVATE Qt6::Gui hiraku_menu)
    add_test(NAME launcher_menu_font COMMAND test_menufont ${CMAKE_CURRENT_BINARY_DIR})
  endif()
  # recording, the launcher's side (launcher/recording.h): Settings' choices as the game's options,
  # the files a conversion takes, the converter's progress
  add_executable(test_recording launcher/test_recording.cpp)
  target_include_directories(test_recording PRIVATE ${CMAKE_SOURCE_DIR}/launcher)
  target_link_libraries(test_recording PRIVATE Qt6::Core)
  add_test(NAME launcher_recording COMMAND test_recording)
  # Windows' power plan while a game runs, the launcher's steps (launcher/powerplan.h)
  add_executable(test_powerplan launcher/test_powerplan.cpp ${CMAKE_SOURCE_DIR}/launcher/powerplan.cpp)
  target_include_directories(test_powerplan PRIVATE ${CMAKE_SOURCE_DIR}/launcher)
  target_link_libraries(test_powerplan PRIVATE Qt6::Core)
  if(WIN32)
    target_link_libraries(test_powerplan PRIVATE powrprof)
  endif()
  add_test(NAME launcher_power_plan COMMAND test_powerplan ${CMAKE_CURRENT_BINARY_DIR})
  # the e-AMUSEMENT pages' program, the launcher's child (launcher/webpages.h): the real hiraku-server
  # started over a made-up data folder, asked again, told a game runs, stopped; never a browser
  if(SQLite3_FOUND AND TARGET Qt6::Widgets AND TARGET Qt6::Network AND NOT CMAKE_CROSSCOMPILING)   # (hiraku-server is made with SQLite 3)
    add_executable(test_webpages launcher/test_webpages.cpp ${CMAKE_SOURCE_DIR}/launcher/webpages.cpp ${CMAKE_SOURCE_DIR}/launcher/webpagesui.cpp
      ${CMAKE_SOURCE_DIR}/launcher/config.cpp ${CMAKE_SOURCE_DIR}/launcher/language.cpp)
    set_target_properties(test_webpages PROPERTIES AUTOMOC ON)
    target_include_directories(test_webpages PRIVATE ${CMAKE_SOURCE_DIR}/launcher)
    target_link_libraries(test_webpages PRIVATE Qt6::Widgets Qt6::Network hiraku_lang)
    add_test(NAME launcher_webpages COMMAND test_webpages $<TARGET_FILE:hiraku-server> ${CMAKE_SOURCE_DIR}/web ${CMAKE_CURRENT_BINARY_DIR}/webpages)
    set_tests_properties(launcher_webpages PROPERTIES TIMEOUT 120)
  endif()
  # NET TAISEN rooms, the launcher's side (launcher/roomcode.h, room.h): the room's code, the server's
  # and the games' arguments, Settings left as saved, the games' net_battle, and the real hiraku-eamuse
  # as the room's child on ports of the test's own (four it finds free below 32768, outside the
  # systems' outgoing ports: none of another test's connections can hold one)
  if(TARGET Qt6::Network AND NOT CMAKE_CROSSCOMPILING)   # (hiraku-eamuse: made later in the top CMakeLists.txt)
    add_executable(test_room launcher/test_room.cpp ${CMAKE_SOURCE_DIR}/launcher/room.cpp ${CMAKE_SOURCE_DIR}/launcher/roomcode.cpp)
    set_target_properties(test_room PROPERTIES AUTOMOC ON)
    target_include_directories(test_room PRIVATE ${CMAKE_SOURCE_DIR}/launcher)
    target_link_libraries(test_room PRIVATE Qt6::Core Qt6::Network)
    add_test(NAME launcher_room COMMAND test_room $<TARGET_FILE:hiraku-eamuse> ${CMAKE_SOURCE_DIR}/games ${CMAKE_CURRENT_BINARY_DIR}/room)
    set_tests_properties(launcher_room PROPERTIES TIMEOUT 120)
  endif()
  # one game's own e-AMUSEMENT server (launcher/room.h: GameServer, serverFor): what is stored, and
  # which server, PCBID and key a game gets (a room's, its own, Settings')
  if(TARGET Qt6::Network)
    add_executable(test_gameserver launcher/test_gameserver.cpp ${CMAKE_SOURCE_DIR}/launcher/room.cpp ${CMAKE_SOURCE_DIR}/launcher/roomcode.cpp)
    set_target_properties(test_gameserver PROPERTIES AUTOMOC ON)
    target_include_directories(test_gameserver PRIVATE ${CMAKE_SOURCE_DIR}/launcher)
    target_link_libraries(test_gameserver PRIVATE Qt6::Core Qt6::Network)
    add_test(NAME launcher_game_server COMMAND test_gameserver ${CMAKE_CURRENT_BINARY_DIR}/gameserver)
    set_tests_properties(launcher_game_server PROPERTIES TIMEOUT 60)   # (under a second; under Wine seconds, its start included: a hang costs little)
  endif()
  # the games as cards (launcher/gamecards.h): their shelves, and a game picked there or in the list
  if(TARGET Qt6::Widgets)
    add_executable(test_gamecards launcher/test_gamecards.cpp ${CMAKE_SOURCE_DIR}/launcher/gamecards.cpp
      ${CMAKE_SOURCE_DIR}/launcher/games.cpp ${CMAKE_SOURCE_DIR}/launcher/config.cpp ${CMAKE_SOURCE_DIR}/launcher/theme.cpp
      ${CMAKE_SOURCE_DIR}/launcher/language.cpp)
    set_target_properties(test_gamecards PROPERTIES AUTOMOC ON)
    target_include_directories(test_gamecards PRIVATE ${CMAKE_SOURCE_DIR}/launcher)
    target_link_libraries(test_gamecards PRIVATE Qt6::Widgets hiraku_lang)
    add_test(NAME launcher_game_cards COMMAND test_gamecards ${CMAKE_CURRENT_BINARY_DIR}/gamecards)
    # the launcher's icons (third_party/mdi) and switches (launcher/theme.h)
    add_executable(test_theme launcher/test_theme.cpp ${CMAKE_SOURCE_DIR}/launcher/theme.cpp ${CMAKE_SOURCE_DIR}/launcher/config.cpp)
    target_include_directories(test_theme PRIVATE ${CMAKE_SOURCE_DIR}/launcher)
    target_link_libraries(test_theme PRIVATE Qt6::Widgets)
    add_test(NAME launcher_theme COMMAND test_theme)
    # the ee'MALL station as the launcher reads it (launcher/eemallstatus.h): hiraku-eamuse's status and
    # settings, and card 0 by the station's own rule (runtime/shell/popn9card.h)
    add_executable(test_eemall launcher/test_eemall.cpp ${CMAKE_SOURCE_DIR}/launcher/eemallstatus.cpp)
    target_include_directories(test_eemall PRIVATE ${CMAKE_SOURCE_DIR}/launcher ${CMAKE_SOURCE_DIR}/runtime)
    target_link_libraries(test_eemall PRIVATE Qt6::Core)
    add_test(NAME launcher_eemall COMMAND test_eemall ${CMAKE_CURRENT_BINARY_DIR}/eemall)
    # the controls sets: the beatmania cabinets' one file, or one each (launcher/config.h)
    add_executable(test_controls_sets launcher/test_controls_sets.cpp ${CMAKE_SOURCE_DIR}/launcher/config.cpp)
    target_include_directories(test_controls_sets PRIVATE ${CMAKE_SOURCE_DIR}/launcher)
    target_link_libraries(test_controls_sets PRIVATE Qt6::Core)
    add_test(NAME launcher_controls_sets COMMAND test_controls_sets ${CMAKE_CURRENT_BINARY_DIR}/controls_sets)
    # a game's default mods (launcher/config.h): on until unticked, a player's folder of the name not,
    # and the game's own saves and --nvram kept, in a portable install and in the system's folders
    add_executable(test_default_mods launcher/test_default_mods.cpp ${CMAKE_SOURCE_DIR}/launcher/config.cpp)
    target_include_directories(test_default_mods PRIVATE ${CMAKE_SOURCE_DIR}/launcher)
    target_link_libraries(test_default_mods PRIVATE Qt6::Core)
    add_test(NAME launcher_default_mods COMMAND test_default_mods ${CMAKE_CURRENT_BINARY_DIR}/default_mods ${CMAKE_SOURCE_DIR} portable)
    add_test(NAME launcher_default_mods_home COMMAND test_default_mods ${CMAKE_CURRENT_BINARY_DIR}/default_mods_home ${CMAKE_SOURCE_DIR} home)
    # the launcher's language (launcher/language.h): its catalogue through Qt's own hook, Qt's
    # standard buttons, plurals, English for a catalogue missing or broken; the binding dialog marked
    add_executable(test_language launcher/test_language.cpp ${CMAKE_SOURCE_DIR}/launcher/language.cpp
      ${CMAKE_SOURCE_DIR}/launcher/capturedialog.cpp ${CMAKE_SOURCE_DIR}/launcher/inputs.cpp)
    set_target_properties(test_language PROPERTIES AUTOMOC ON)
    target_include_directories(test_language PRIVATE ${CMAKE_SOURCE_DIR}/launcher)
    target_link_libraries(test_language PRIVATE Qt6::Widgets SDL3::SDL3 hiraku_lang hiraku_cabinet)
    add_test(NAME launcher_language COMMAND test_language ${CMAKE_CURRENT_BINARY_DIR}/language)
  endif()
endif()

# The interface's catalogues (runtime/lang/lang.h): lookup, fallback, contexts, plurals, argument
# order, broken files, the system's language; and the checkout's lang/*.po each read clean
add_executable(test_lang lang/test_lang.cpp)
target_link_libraries(test_lang PRIVATE hiraku_lang)
add_test(NAME lang_catalogues COMMAND test_lang ${CMAKE_SOURCE_DIR}/lang ${CMAKE_CURRENT_BINARY_DIR}/lang-test)
# ... and lang/ made from the sources as they are: a text marked without tools/lang.py run is noticed
if(Python3_Interpreter_FOUND AND NOT CMAKE_CROSSCOMPILING)
  add_test(NAME lang_extracted COMMAND Python3::Interpreter ${CMAKE_SOURCE_DIR}/tools/lang.py --check)
endif()

# Mods' [[text]]: a string found in memory and its replacement (runtime/host/mods.h)
add_executable(test_find_text mods/test_find_text.cpp)
target_link_libraries(test_find_text PRIVATE hiraku_shell)
add_test(NAME mods_text COMMAND test_find_text)
# ... and their [[patch]]es where two mods change the same bytes: the first in the list wins
add_executable(test_patch_order mods/test_patch_order.cpp)
target_link_libraries(test_patch_order PRIVATE hiraku_shell)
add_test(NAME mods_patch_order COMMAND test_patch_order)
# ... and "??" in a [[patch]]'s original: bytes not carried, not compared, put back as found
add_executable(test_patch_mask mods/test_patch_mask.cpp)
target_link_libraries(test_patch_mask PRIVATE hiraku_shell)
add_test(NAME mods_patch_mask COMMAND test_patch_mask)
# ... and their files over a folder medium (the PC games' data): replaced, added, left out, the
# first mod winning
add_executable(test_mod_files mods/test_mod_files.cpp)
target_link_libraries(test_mod_files PRIVATE hiraku_shell)
add_test(NAME mods_files COMMAND test_mod_files ${CMAKE_CURRENT_BINARY_DIR}/mod-files-test)
# ... and files and patches chosen by a setting (choices, when, [[files]]), with the settings file
# and --mod-setting read before them
add_executable(test_mod_choose mods/test_mod_choose.cpp)
target_link_libraries(test_mod_choose PRIVATE hiraku_shell)
add_test(NAME mods_choose COMMAND test_mod_choose ${CMAKE_CURRENT_BINARY_DIR}/mod-choose-test)
# ... a mod's sound level (mod.toml [sound] level_db), and the games folder's mods that state one
add_executable(test_mod_sound mods/test_mod_sound.cpp)
target_link_libraries(test_mod_sound PRIVATE hiraku_shell)
add_test(NAME mods_sound COMMAND test_mod_sound ${CMAKE_CURRENT_BINARY_DIR}/mod-sound-test ${CMAKE_SOURCE_DIR}/games)
# ... and the mod API's tables (api, requires, program, [[hook]], [[setting]], [[action]]) on a
# made-up machine, with the sample mod under tests/mods/sample-hook
add_executable(test_mod_api mods/test_mod_api.cpp)
target_link_libraries(test_mod_api PRIVATE hiraku_shell)
add_test(NAME mods_api COMMAND test_mod_api ${CMAKE_CURRENT_BINARY_DIR}/mod-api-test ${CMAKE_CURRENT_SOURCE_DIR}/mods/sample-hook)
# ... and the hooks of a machine that runs them in the game's own process (the PC games): x86
# registers, original, the list hiraku-pc hands over (runtime/pc/hooklist.h), counts told back
add_executable(test_mod_pchooks mods/test_mod_pchooks.cpp ${CMAKE_SOURCE_DIR}/runtime/pc/hookplace.c ${CMAKE_SOURCE_DIR}/runtime/pc/x86dec.c)
target_link_libraries(test_mod_pchooks PRIVATE hiraku_shell)
add_test(NAME mods_pc_hooks COMMAND test_mod_pchooks ${CMAKE_CURRENT_BINARY_DIR}/mod-pchooks-test ${CMAKE_CURRENT_SOURCE_DIR}/mods/sample-game-script)
# ... and the 64-bit PC games' (x64 registers, original required, no pop, the store)
add_executable(test_mod_pc64hooks mods/test_mod_pc64hooks.cpp ${CMAKE_SOURCE_DIR}/runtime/pc/hookplace.c ${CMAKE_SOURCE_DIR}/runtime/pc/x86dec.c)
target_link_libraries(test_mod_pc64hooks PRIVATE hiraku_shell)
add_test(NAME mods_pc64_hooks COMMAND test_mod_pc64hooks ${CMAKE_CURRENT_BINARY_DIR}/mod-pc64hooks-test)
# ... and mods' scripts (runtime/host/modscript.h), with the sample under tests/mods/sample-script
# the mods' message feed (Twitch's lines, a made-up chat server on 127.0.0.1), text settings, overlay
# areas, mods for every game, scripts' text in any language (host/messages.h, docs/MODS.md)
add_executable(test_mod_messages mods/test_mod_messages.cpp)
target_link_libraries(test_mod_messages PRIVATE hiraku_shell)
add_test(NAME mods_messages COMMAND test_mod_messages ${CMAKE_CURRENT_BINARY_DIR}/mod-messages-test ${CMAKE_SOURCE_DIR}/games/all/mods/twitch-chat)
# the game's volume for mods (shell/mixlevel.h: hk.volume, hk.level), the words a game shows them
# (shell/gamewords.h), hk.file, and the song-volume mod (docs/MODS.md)
add_executable(test_mod_volume mods/test_mod_volume.cpp)
target_link_libraries(test_mod_volume PRIVATE hiraku_shell)
add_test(NAME mods_volume COMMAND test_mod_volume ${CMAKE_CURRENT_BINARY_DIR}/mod-volume-test ${CMAKE_SOURCE_DIR}/games/all/mods/song-volume)
# ... and the parts of the game's sound (hk.volume(db, "music"/"se"), shell/mixlevel.h set_part), on cores with and without them
add_executable(test_mod_volume_parts mods/test_mod_volume_parts.cpp)
target_link_libraries(test_mod_volume_parts PRIVATE hiraku_shell)
add_test(NAME mods_volume_parts COMMAND test_mod_volume_parts ${CMAKE_CURRENT_BINARY_DIR}/mod-volume-parts-test)
# ... the game's controls pressed by a script (hk.press, hk.controls_read) and the credits-at-start mod
add_executable(test_mod_press mods/test_mod_press.cpp)
target_link_libraries(test_mod_press PRIVATE hiraku_shell)
add_test(NAME mods_press COMMAND test_mod_press ${CMAKE_CURRENT_BINARY_DIR}/mod-press-test ${CMAKE_SOURCE_DIR}/games/all/mods/credits-at-start)
# ... which scripts keep the picture's pixels on the CPU (host/gpupicture.h MODS): those drawing in the game layer only
add_executable(test_mod_pixels mods/test_mod_pixels.cpp)
target_link_libraries(test_mod_pixels PRIVATE hiraku_shell)
add_test(NAME mods_pixels COMMAND test_mod_pixels ${CMAKE_CURRENT_BINARY_DIR}/mod-pixels-test ${CMAKE_SOURCE_DIR}/games/all/mods/credits-at-start)
add_executable(test_mod_script mods/test_mod_script.cpp)
target_link_libraries(test_mod_script PRIVATE hiraku_shell)
add_test(NAME mods_script COMMAND test_mod_script ${CMAKE_CURRENT_BINARY_DIR}/mod-script-test ${CMAKE_CURRENT_SOURCE_DIR}/mods/sample-script)
# ... and a per_picture patch: a frame's time made the rate's picture's while a [[rate]] is on
add_executable(test_per_picture mods/test_per_picture.cpp)
target_link_libraries(test_per_picture PRIVATE hiraku_shell)
add_test(NAME mods_per_picture COMMAND test_per_picture)
# ... and a mod that changes the game's rate goes in whole or not at all (made for another program:
# none of its patches, no rate, no chart_times; a PC game's process tells the patches it saw fitting)
add_executable(test_mod_whole mods/test_mod_whole.cpp)
target_link_libraries(test_mod_whole PRIVATE hiraku_shell)
add_test(NAME mods_whole COMMAND test_mod_whole)
# ... and a [[rate]] stepped down to a whole fraction when the game's pictures take too long
add_executable(test_ratestep host/test_ratestep.cpp)
target_include_directories(test_ratestep PRIVATE ${CMAKE_SOURCE_DIR}/runtime)
add_test(NAME mods_rate_step COMMAND test_ratestep)
# a PC game's picture that comes while it owes frames: made up, or shown when its frame took a period
add_executable(test_owed host/test_owed.cpp)
target_include_directories(test_owed PRIVATE ${CMAKE_SOURCE_DIR}/runtime)
add_test(NAME pc_owed_pictures COMMAND test_owed)

# tools/ingest.py (Python 3.11 or later: tomllib): a Konami Python game waiting for its BIOS and keys,
# finished when they're dropped
if(Python3_Interpreter_FOUND AND Python3_VERSION VERSION_GREATER_EQUAL 3.11)
  add_test(NAME ingest_python_support COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tools/test_ingest_python.py)
  # ... and one given by its MAME set or CHD: added from its .py2/.py1 beside them, or told what it needs
  # (its made-up hard disk CHDs read through the built libchdr_mini and hiraku-chdcat; a cross build's
  # are Windows files this machine's Python can't use, and a sanitizer build's library can't be loaded
  # into a Python built without the sanitizer, so there its cases reading a CHD are left out)
  if(CMAKE_CROSSCOMPILING OR HK_SANITIZE OR HK_SANITIZE_THREAD)
    add_test(NAME ingest_python_set COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tools/test_ingest_python_set.py --no-chd)
  else()
    add_test(NAME ingest_python_set COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tools/test_ingest_python_set.py)
    set_tests_properties(ingest_python_set PROPERTIES
      ENVIRONMENT "HK_LIBCHDR=$<TARGET_FILE:chdr_mini>;HK_CHDCAT=$<TARGET_FILE:hiraku-chdcat>")
  endif()
  # ... and a 64-bit PC game's program folder (contents/): told by its DLL and model
  add_test(NAME ingest_pc64 COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tools/test_ingest_pc64.py)
  # ... and the ee'MALL station's drive (C33/JAx, its data the C33 folder), as its backup holds it
  add_test(NAME ingest_eemall COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tools/test_ingest_eemall.py)
  # ... and the IIDX China games: a title another region holds needs its second string too
  add_test(NAME ingest_china COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tools/test_ingest_china.py)
endif()
# tools/ingest.py --place: a game's folder moved into dumps/ or read where it is
if(Python3_Interpreter_FOUND AND Python3_VERSION VERSION_GREATER_EQUAL 3.11)
  add_test(NAME ingest_place COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tools/test_ingest_place.py)
  # ... and a ROM set given as a folder: its .bin ROMs copied, a disc's .bin not
  add_test(NAME ingest_romdir COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tools/test_ingest_romdir.py)
  # ... and its walk of a dropped folder: links followed, but not up the tree or out through a Wine prefix's drives
  if(NOT WIN32)
    add_test(NAME ingest_walk COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tools/test_ingest_walk.py)
  endif()
endif()
# tools/update.py download: a package the release gives no SHA-256 for, or another's, isn't unpacked
# tools/unlock.py (it edits a game's saved memory) over every games/*/unlocks.toml and saves made
# up; tools/mameset.py (which MAME set a file is) against a MAME made up. No game's data.
if(Python3_Interpreter_FOUND AND Python3_VERSION VERSION_GREATER_EQUAL 3.11 AND NOT CMAKE_CROSSCOMPILING)
  add_test(NAME tools_unlock COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tools/test_unlock.py)
  add_test(NAME tools_mameset COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tools/test_mameset.py)
  add_test(NAME tools_fbexe_disc COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tools/test_fbexe_disc.py)
endif()
# The Python tools read over without being run (tools/lint.py): each compiles, with warnings as
# errors, and reads no name it doesn't define; and the lint's own test
if(Python3_Interpreter_FOUND AND NOT CMAKE_CROSSCOMPILING)
  add_test(NAME tools_lint COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tools/test_lint.py)
endif()
if(Python3_Interpreter_FOUND AND NOT WIN32)
  add_test(NAME update_download COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tools/test_update.py)
  # ... check's channels: versions with betas in order, stable as ever, beta over the releases' list, no going back
  add_test(NAME update_channels COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tools/test_update_channels.py)
  # ... apply and recover: killed at any file, the folder is put right as the old version or the new, never a mix
  add_test(NAME update_apply COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tools/test_update_apply.py $<TARGET_FILE:test_file_lock>)
endif()
# tools/release-fetch.sh: a release's download is used only if it is the file tools/release-sums.txt names
find_program(HK_BASH bash)
find_program(HK_CURL curl)
if(HK_BASH AND HK_CURL AND NOT WIN32)
  add_test(NAME release_fetch COMMAND ${HK_BASH} ${CMAKE_CURRENT_SOURCE_DIR}/tools/test_release_fetch.sh ${CMAKE_SOURCE_DIR})
endif()
# tools/runpath.py: a packaged program's run path keeps only the package's own folders
find_program(HK_READELF readelf)
if(Python3_Interpreter_FOUND AND HK_READELF AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
  add_test(NAME package_run_paths COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tools/test_runpath.py ${CMAKE_C_COMPILER})
endif()
# tools/package-files.sh: a package takes what git tracks in the repo's folders, nothing else in a checkout
find_program(HK_GIT git)
find_program(HK_BASH bash)
if(HK_GIT AND HK_BASH AND NOT WIN32)
  add_test(NAME package_files COMMAND ${HK_BASH} ${CMAKE_CURRENT_SOURCE_DIR}/tools/test_package_files.sh ${CMAKE_SOURCE_DIR})
endif()
# tools/ingest.py: a System 573 game's disks without its MAME set (kept for it), then a disk alone
if(Python3_Interpreter_FOUND AND Python3_VERSION VERSION_GREATER_EQUAL 3.11 AND NOT CMAKE_CROSSCOMPILING)
  add_test(NAME ingest_disks COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tools/test_ingest_disks.py $<TARGET_FILE:hiraku-chdcat>)
  # a clone's split set (its parent's archive beside it, given with it, in the parent game's folder; alone: the
  # error names it), a merged set, a disk shared with the parent; Firebeat: two versions' program CDs in one folder
  add_test(NAME ingest_sets COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tools/test_ingest_sets.py $<TARGET_FILE:hiraku-chdcat>)
endif()

# The XT446's MEG programs made into the host's code at run time (runtime/jit/, PLAN.md section 45)
# against their interpreter, on programs and states drawn at random: no ROM needed
add_executable(test_meg_jit jit/test_meg_jit.cpp)
target_link_libraries(test_meg_jit PRIVATE hiraku_xt446)
add_test(NAME meg_jit COMMAND test_meg_jit)
# the XT446's H8 made into code at run time against MAME's interpreter (made-up programs, no ROM)
add_executable(test_h8_jit jit/test_h8_jit.cpp)
target_link_libraries(test_h8_jit PRIVATE hiraku_xt446)
add_test(NAME h8_jit COMMAND test_h8_jit)
# the XT446's vibrato: the SWP30's LFO block HIRAKU's way (the pitch around the note, the step's
# second range) and MAME's (HK_SWP30_LFO=0), on a block of its own (no ROM)
add_executable(test_swp30_lfo dev/test_swp30_lfo.cpp)
target_link_libraries(test_swp30_lfo PRIVATE hiraku_xt446)
add_test(NAME swp30_lfo COMMAND test_swp30_lfo)
# ... and the PlayStation R3000's blocks made at run time (runtime/sys573/mipsjit.cpp) against MAME's
# interpreter: random programs on two bare CPUs, compared every 1/2000 s. No game needed
add_executable(test_r3000_jit jit/test_r3000_jit.cpp)
target_link_libraries(test_r3000_jit PRIVATE hiraku_sys573 hiraku_sys573_blocks)   # (the blocks no game has: empty tables)
add_test(NAME r3000_jit COMMAND test_r3000_jit)
# ... and Firebeat's PowerPC 403: the executor's functions made at load (runtime/core/exec_jit.cpp)
# against its interpreter of steps, on random made-up programs
add_executable(test_ppc403_jit jit/test_ppc403_jit.cpp ${CMAKE_SOURCE_DIR}/runtime/core/no_table.c)
target_link_libraries(test_ppc403_jit PRIVATE hiraku_rt)
add_test(NAME ppc403_jit COMMAND test_ppc403_jit ${CMAKE_CURRENT_BINARY_DIR}/ppc403-jit-test)

# The GCU's rows (runtime/dev/k057714_rows.h): copied, blended and filled eight pixels at a time,
# against the pixel-by-pixel loops, on runs drawn at random
add_executable(test_gcu_rows gcu/test_gcu_rows.cpp)
target_include_directories(test_gcu_rows PRIVATE ${CMAKE_SOURCE_DIR}/runtime)
add_test(NAME gcu_rows COMMAND test_gcu_rows)

# The GCU's in-between pictures (--smooth-motion): a moving note carried on, translucent strips
# resized from their top edge (beatmania III's lane covers) left as the frame draws them
add_executable(test_gcu_between gcu/test_gcu_between.cpp)
target_include_directories(test_gcu_between PRIVATE ${CMAKE_SOURCE_DIR}/runtime)
target_link_libraries(test_gcu_between PRIVATE hiraku_rt)
add_test(NAME gcu_between COMMAND test_gcu_between)

# The Firebeat executor's recorder (runtime/core/exec_rec.cpp): which registers an instruction
# names and which it only sets, against the semantics with registers changed at random
add_executable(test_exec_names core/test_exec_names.cpp)
target_link_libraries(test_exec_names PRIVATE hiraku_rt)
add_test(NAME exec_names COMMAND test_exec_names)
# A mod's hooks on a made-up program (runtime/core/hooks.h): before their instruction in the
# executor and the interpreter, and never skipped by a remembered run (twice: HK_EXEC_MEMO=check)
add_executable(test_exec_hook core/test_exec_hook.cpp ${CMAKE_SOURCE_DIR}/runtime/core/no_table.c)
target_link_libraries(test_exec_hook PRIVATE hiraku_rt)
add_test(NAME exec_hook COMMAND test_exec_hook ${CMAKE_CURRENT_BINARY_DIR}/exec-hook-test)
add_test(NAME exec_hook_memo_check COMMAND test_exec_hook ${CMAKE_CURRENT_BINARY_DIR}/exec-hook-test-check)
set_tests_properties(exec_hook_memo_check PROPERTIES ENVIRONMENT "HK_EXEC_MEMO=check")
# A mod's code patch and the remembered runs (runtime/core/exec.cpp): a caller's run from before a
# patch is not taken after it, the rest still are (twice: HK_EXEC_MEMO=check)
add_executable(test_exec_patch core/test_exec_patch.cpp ${CMAKE_SOURCE_DIR}/runtime/core/no_table.c)
target_link_libraries(test_exec_patch PRIVATE hiraku_rt)
add_test(NAME exec_patch COMMAND test_exec_patch ${CMAKE_CURRENT_BINARY_DIR}/exec-patch-test)
add_test(NAME exec_patch_memo_check COMMAND test_exec_patch ${CMAKE_CURRENT_BINARY_DIR}/exec-patch-test-check)
set_tests_properties(exec_patch_memo_check PROPERTIES ENVIRONMENT "HK_EXEC_MEMO=check")

# The PlayStation cores' waiting loops (runtime/sys573/idle.cpp): for how many turns a comparison
# keeps its result, against every turn worked out
add_executable(test_idle_model sys573/test_idle_model.cpp)
target_include_directories(test_idle_model PRIVATE ${CMAKE_SOURCE_DIR}/runtime)
add_test(NAME sys573_waiting_loops COMMAND test_idle_model)

# The PlayStation GPU's textured rows (runtime/sys573/psx_spans.h) against the pixel-by-pixel loop
# of MAME's psx.cpp, on rows drawn at random (`test_psx_spans --bench` times the two)
add_executable(test_psx_spans sys573/test_psx_spans.cpp)
target_include_directories(test_psx_spans PRIVATE ${CMAKE_SOURCE_DIR}/runtime)
add_test(NAME psx_spans COMMAND test_psx_spans)

# The MDEC's output time (runtime/sys573/mdec_time.h): MAME's fixed time (--mame-mdec), and a
# transfer's time by its macroblocks or blocks at a rate, every depth
add_executable(test_mdec_time sys573/test_mdec_time.cpp)
target_include_directories(test_mdec_time PRIVATE ${CMAKE_SOURCE_DIR}/runtime)
add_test(NAME sys573_mdec_time COMMAND test_mdec_time)

# The System 573's memory card reader and its PlayStation memory cards (runtime/sys573/memcard.h):
# the card's protocol bit by bit, the reader's JVS commands and the cards' files. No game needed
add_executable(test_memcard sys573/test_memcard.cpp)
target_link_libraries(test_memcard PRIVATE hiraku_sys573 hiraku_sys573_blocks hiraku_sys)
add_test(NAME sys573_memory_cards COMMAND test_memcard ${CMAKE_CURRENT_BINARY_DIR}/memcard-test)

# A waiting loop's turn judged from its bus cycles (runtime/dev/loop_turns.h) ...
add_executable(test_loop_turns dev/test_loop_turns.cpp)
target_include_directories(test_loop_turns PRIVATE ${CMAKE_SOURCE_DIR}/runtime)
add_test(NAME loop_turns COMMAND test_loop_turns)
# ... and MAME's 68000 with such turns counted (runtime/dev/m68000_loops.h) against the same
# processor running every turn: a small program on two bare 68000s. No game needed
add_executable(test_m68000_loops dev/test_m68000_loops.cpp)
target_link_libraries(test_m68000_loops PRIVATE hiraku_twinkle hiraku_twinkle_blocks)   # (the blocks no game has: empty tables)
target_compile_options(test_m68000_loops PRIVATE -Wno-unused-parameter)   # (the shim's stand-ins)
add_test(NAME m68000_loops COMMAND test_m68000_loops)
# A byte or half stored on a 32-bit bus as its devices see it (the shim's write_dword with a mask),
# as MAME has it: beatmania IIDX's 2P key lamps on Twinkle hang on it. No game needed
add_executable(test_bus_lanes dev/test_bus_lanes.cpp)
target_link_libraries(test_bus_lanes PRIVATE hiraku_twinkle hiraku_twinkle_blocks)
target_compile_options(test_bus_lanes PRIVATE -Wno-unused-parameter)   # (the shim's stand-ins)
add_test(NAME bus_lanes COMMAND test_bus_lanes)

# Windows: the tests' programs take paths as UTF-8, as HIRAKU's own do (the manifest the root file
# gives to its programs: utf8_paths is about it), and SDL3.dll is beside those that load it
if(WIN32 AND NOT MSVC)
  get_property(HK_TEST_TARGETS DIRECTORY PROPERTY BUILDSYSTEM_TARGETS)
  foreach(t ${HK_TEST_TARGETS})
    get_target_property(HK_TARGET_TYPE ${t} TYPE)
    if(HK_TARGET_TYPE STREQUAL "EXECUTABLE")
      target_sources(${t} PRIVATE $<TARGET_OBJECTS:hiraku_utf8>)
    endif()
  endforeach()
  if(TARGET hiraku_host)
    add_custom_target(hiraku_tests_sdl3_dll ALL
      COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:SDL3::SDL3-shared> ${CMAKE_CURRENT_BINARY_DIR})
  endif()
  if(HK_FFMPEG_DLLS)   # ... and FFmpeg's DLLs (CMakeLists.txt, tools/ffmpeg-min.sh)
    add_custom_target(hiraku_tests_ffmpeg_dlls ALL COMMAND ${CMAKE_COMMAND} -E copy_if_different ${HK_FFMPEG_DLLS} ${CMAKE_CURRENT_BINARY_DIR})
    add_dependencies(hiraku_record hiraku_tests_ffmpeg_dlls)
  endif()
endif()

# HK_TESTS_REQUIRED: tests that must be there (a list of names). A test whose tool is missing is
# otherwise left out without a word, and a build machine that lost the tool goes on passing: the
# workflow names what each of its jobs is to run.
foreach(t ${HK_TESTS_REQUIRED})
  if(NOT TEST ${t})
    message(FATAL_ERROR "tests: ${t} is asked for (HK_TESTS_REQUIRED) and can't be set up here: see tests/CMakeLists.txt for what it needs")
  endif()
endforeach()

# The fuzz targets (HK_FUZZ; tools/fuzz.sh builds and runs them): the parsers that read what
# HIRAKU didn't write
if(HK_FUZZ)
  add_executable(fuzz_kbin fuzz/fuzz_kbin.cpp)
  target_link_libraries(fuzz_kbin PRIVATE hiraku_eamuse)
  add_executable(fuzz_ea fuzz/fuzz_ea.cpp)
  target_link_libraries(fuzz_ea PRIVATE hiraku_eamuse)
  foreach(t fuzz_kbin fuzz_ea)
    target_link_options(${t} PRIVATE -fsanitize=fuzzer)
  endforeach()
  if(TARGET hiraku_menu)
    add_executable(fuzz_menu fuzz/fuzz_menu.cpp)
    target_link_libraries(fuzz_menu PRIVATE hiraku_menu)
    target_link_options(fuzz_menu PRIVATE -fsanitize=fuzzer)
  endif()
  add_executable(fuzz_seeds fuzz/seeds.cpp)
  target_link_libraries(fuzz_seeds PRIVATE hiraku_eamuse)
endif()
