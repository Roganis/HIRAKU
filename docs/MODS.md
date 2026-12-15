# Mods

A mod changes a game without changing its data: HIRAKU lays it over the game as the game runs.
Mods are off unless chosen (but for a fix a game comes with, "Mods on by default" below), a game with mods keeps its saves apart from the clean game's, and the
regression cases always run without them (PLAN.md section 20).

What a mod can do is the same on every board, because it works on the parts HIRAKU emulates:

| layer | what | how |
|---|---|---|
| **memory** (`[[patch]]`) | code and data in the game's RAM | bytes at an address, put there whenever the bytes the mod expects are there (so a patch waits for code loaded later, and comes back if it's loaded again) |
| **media** (`[[bytes]]`, `[[file]]`) | anything the game reads from its discs or disks | the bytes it reads at an offset, or a whole file (by its path on an ISO 9660 disc, or on a Konami Python 1 disk), served from the mod's own files |
| **instructions** (`[[hook]]`, the mod API) | a register or word of RAM just before an instruction runs | a fixed change (by a number or a setting the player moves with a key), or a count; Firebeat and the 32-bit PC games for now (below) |

What it changes is the game's business: which file holds the song list, which function draws the
notes. A mod for one game carries that knowledge; the layers don't need any.

A mod ships only what it adds: new text, songs, pictures, code. Never the game's own data: a
mod's files are the mod author's, and its patches name the bytes they replace so they only apply
to the game they were made for.

## Where mods live

`<saves>/mods/<game>/<mod>/` (the saves' folder: `user/data` in a portable package, else
`~/.local/share/hiraku`, `%LOCALAPPDATA%\hiraku` on Windows), one folder per mod: its `mod.toml`
and the files it names, or the game's files at their own paths (below), or both. Mods that come
with HIRAKU are in `games/<game>/mods/<mod>/` (pop'n music 9-14's `smooth-notes`); a folder of the
player's with the same name wins. The launcher lists both under a game's **Mods…** (right-click
the game), in order, and **Settings…** there opens the chosen mod's settings (below); the command
line takes `--mod FOLDER`, several in order. Where two mods
change the same thing, the first one wins, as with ifs_layeredfs (whose mods are listed by name). That
holds for memory patches too: of two `[[patch]]`es that expect the same bytes, the first mod's goes
in (the log warns of the two); one with no `original` (written every frame) is left out where a
mod before it patches, and so is one over another mod's patch tied to a `[[rate]]` (put in and
taken out each picture, the two would undo each other), and the log says so.

### Mods on by default (`default_mods` in game.toml)

A fix a game comes with can be on unless the player turns it off: the game's own
`games/<id>/game.toml` names it at its top (above the first `[table]`),
`default_mods = ["song-start-wait"]`. Only mods of the game's own folder (`games/<id>/mods/<mod>/`
with its `mod.toml`) count, and only while the player has no folder of that name: a folder of the
player's is theirs, off until ticked, as any mod (a mod can't switch itself on). The launcher ticks
a default mod in **Mods…** and passes it as any mod on (`--mod FOLDER`: the command line itself
stays explicit, so a game started on its own, the regression cases and MAME's runs are without it);
unticked, it stays off (`modsOff/<game>` in the launcher's settings) until ticked again. A default
mod keeps the game's own saves, on or off, as a mod for every game does: it is not in the
`<game>+<mod>` folder's name, and on its own it passes no `--nvram`.

### Mods for every game

A mod that draws over any game and changes nothing of it (a chat box, a clock, a panel of the
controls pressed) isn't copied into each game's folder: its `mod.toml` says `game = "*"`, and it
lives in the folder `all` where a game's id would be: `games/all/mods/<mod>/` for those that come
with HIRAKU, `<saves>/mods/all/<mod>/` for the player's (a folder of a game's own with the same
name wins for that game). The launcher lists them under every game's **Mods…** ("every game"),
off until ticked, game by game; `--mod FOLDER` takes them as any.

Such a mod can't know any game's addresses or files, so it has `[[setting]]`s, `[[action]]`s and
`[[messages]]` only (named values, `choices`, are fine: `choose` with nothing to choose), and its
`requires` none of `hook`, `memory`, `game-script`, `game-memory`, `game-call` or `find`, and no
`program`: anything else refuses it at start ("a mod for
every game (game = "*") has [[setting]]s, [[action]]s and [[messages]] only"). Its folder's other
files are never laid over the game's. Because it changes nothing, **the game keeps its own saves**
with it on (the launcher doesn't start a separate `<game>+<mod>` folder for it, as it does for a
game's own mods), and its settings are kept once for all games:
`<saves>/mod-settings/all/<mod folder>.txt`.

## Codes a mod types (`macros.txt`)

A mod's folder can hold a `macros.txt`, the same format as a game's own
(`games/<game>/macros.txt`, described in `runtime/host/macro.h`): button codes typed for the
player. With the mod on, its macros come after the game's, the mods' in their order, both in the
game (Ctrl+1 to Ctrl+9 type the first nine) and on the launcher's **Unlocks…** page, where a
macro with an `at` line can be ticked to be typed at every start. A mod made of codes alone needs
no `mod.toml`.

## The game's files at their own paths (as ifs_layeredfs)

The PC-based BEMANI games are modded with [ifs_layeredfs](https://github.com/mon/ifs_layeredfs):
a mod is a folder of the game's files at the paths the game has them, laid over its data, and a
picture inside one of the game's archives can be a plain PNG named after it, which ifs_layeredfs
converts. HIRAKU's mods do the same on the arcade boards' discs and disks:
- a file in a mod's folder at the path of one of the game's files is that file: on a Konami
  Python disk (pop'n music 14's `image/256_title/system.idx`), or on an ISO 9660 disc
  (`DATA/TITLE.BIN`, case doesn't count). No mod.toml is needed: a folder of files is a mod,
  named after the folder;
- a PNG at a picture's path with `.png` for its own extension is that picture
  (`image/kc/kc_001.png` for `image/kc/kc_001.gzz`): converted as the mod loads, to the game's
  picture of the same size and kind (pop'n music 14's 16-bit pictures as they are, its 8-bit
  ones to the nearest colours of their folder's palette, which stays the game's). The PNG must
  be the picture's size; any PNG that isn't interlaced will do;
- the mod's `mod.toml`, the files its tables name, and hidden files and folders (a dot first)
  are left out, and so is anything that matches none of the game's files (the log says how
  many, and the first).

Getting the files out to start from: `tools/popnfs.py IMAGE pngs [FOLDER...] OUT` writes the
pictures (all, or a folder's: `image/256_title`) as PNGs at their paths in OUT; copy the ones
edited into a mod's folder at the same paths. `tools/popnfs.py IMAGE extract NAME... OUT` writes
other files as the game uses them. What ifs_layeredfs has that isn't here: `.merged.xml` (the
arcade games' data isn't XML), the `_ifs` folders (their archives aren't IFS), and the allow and
block lists (the launcher's ticks do that).

## Text

The simplest way is `[[text]]`: the string as the game shows it and its replacement, as popnhax's
translation dictionaries have them for the later pop'n music games. HIRAKU finds it as a whole
string (a zero byte before and after it, so a longer string holding the same words isn't
changed) and puts the replacement there, the rest zeros. Its room is the string, its zero and the
zeros after it, up to the next string; a replacement that doesn't fit is refused (the log says
how much room there is), and one string must keep a zero at its end. Where it's looked for:
- on the PC games, in the program as Windows loads it, once at the start (`from` and `to`, at the
  program's addresses, narrow it); every program date of a game finds its own place, so one mod
  serves all of them;
- on the emulated machines, in the range `from`..`to` of the main CPU's memory (required), once a
  second until it's there (a program loaded later is found when it comes), then kept in place as
  a `[[patch]]` with what was found as its `original`.

A text found in several places is refused unless `every = true` (or a narrower range): the same
words can be a menu's and a file name's. The log says each one found (`mods: ... patch at ...`).

`encoding = "utf-16"` is for a game whose text is wide strings (the 64-bit PC games' messages):
the mod's UTF-8 is written as UTF-16 (little-endian), and a place is a whole string of 2-byte
units at an even address, a zero unit before and after it. The 64-bit PC games also move a text
longer than its room instead of refusing it ("The PC games", below).

`[[patch]]` at an address does the same for one place, and any bytes. `tools/modtext.py`
writes them: `tools/modtext.py strings DUMP [LO HI] > text.tsv` lists the strings in a RAM dump
(the Python core's `HK_PY_EE_DUMP=FRAME:FILE`; any core's memory saved from address 0) with their
room (the string, its zero and the zeros after it), Japanese or ASCII with a space unless `--all`;
give the lines to translate a fourth column, and `tools/modtext.py mod GAME text.tsv > mod.toml`
makes the patches, in the game's Shift-JIS, padded with zeros. A translation that doesn't fit its
room is refused. The screen's font must have the characters: pop'n music 14's boot checks
(`PCB CHECK` at 0x01904cc0) are drawn in an ASCII-only font, its game screens in a Japanese one.
Much of what a player reads on pop'n music 14 is pictures (the menus' lettering), changed as
above.

Which pop'n music game has the most text to translate this way (surveyed 2026-10-21, RAM dumps at
each game's song select, screens compared with the strings): **pop'n music 11**, then 10 and 9.
Their song selects draw the genre comment, the line under the song list, from the program's
text. pop'n music 12 to 14 show pictures there (banners, cards), and the Firebeat games (4 to 8)
have little text beyond test mode; Animelo 2 carries its songs' lyrics. What was learned on
pop'n music 11:
- the song table is 0x38-byte records from 0x3283fc (451: POPS, then `S_BANA_000`... in order), each
  pointing to its banner name (+0x00), its genre (+0x24) and its comment (+0x28); the strings sit
  in a pool around 0x32e000-0x350000, padded with zeros to 8 bytes, so a translation may take the
  string's room (`modtext.py` measures it);
- the comment line takes plain ASCII, but every character gets a full-width cell (about 32 to
  the line); it types itself out, then scrolls as a ticker, so a comment may be as long as its
  room: twice as many letters as the Japanese it replaces;
- the genre list beside it, the song titles and the title bar during play are pictures; the
  table's genre names aren't what the list shows;
- OSUSUME mode's quiz is text too: 359 records of 0x1ec bytes from 0x2e3138 (the last two,
  from 0x30df58, are its closing questions), each a question in 0x80 bytes, a u32 answer count
  and five answers of 0x40 bytes followed by 8 bytes of data; then a pool of 149 answers 0x42
  bytes apart from 0x30e330 (one question draws from it; its own text is at 0x2cbaf0). The
  question is one line of wide cells, about 27 letters, with no wrapping or scrolling (a
  newline is dropped); the answers use a narrow font, about 12 letters to a box, and a longer
  one spills past its edges, readable. The button select's two captions are text as well
  (0x2e2ed8, 0x2e2ef0);
- its pictures aren't in pop'n music 14's file system (`tools/popnfs.py` finds no directory on
  its disk) but in packs: the textures (u32 size and LZSS, as pop'n 14's, unencrypted, of the
  same "GC" pictures), then an index: u32 size, u16 1, u16 the textures' count, u32 0x1a0, their
  names from 0x20 (32 bytes each: `/MS/0.GCZ`), then at 0x1a0 the sprites' names and, 8-aligned
  after them, a rectangle each (four u16s: x, y, w, h, the textures stacked 512 rows apart).
  `HK_PY_DISK_LOG` shows which packs a screen reads. The mode select's lettering is in `/CMN`
  (from 0x6378c00: STAGE, SELECT, DESIDE, SKIP_T, the courses' names CN_*) and `/MS` (0xd50b600:
  the cards; 0xd533200: caption strips that pop'n 11 doesn't seem to show). A changed picture
  goes back as `[[bytes]]` at its texture's place, packed no longer than the original: an
  optimal-parse LZSS packs Konami's own textures about 2 % smaller, room enough for new
  lettering. The lettering matches best in the game's own font, which the game draws its live
  text with: `/256_FONT1/0.GCZ` (pack index at 0x220c800, 8-bit, palette at the index's end),
  16x16 cells in Shift-JIS order (0x8140 at row 2; digits row 9, A-Z rows 10-11, a-z rows
  12-13), palette 0 clear, 193-207 the black outline, 210-255 the yellow body by coverage;
  trimmed to each glyph's ink it sets English proportionally. Few edge levels (four) pack
  smaller than smooth ones, which matters when a texture's room is tight;
- the song select's genre list is pictures: `/256_S_BANA1` (index 0x25bd600, six 8-bit
  textures from 0x2558e00, one strip of 104x26 cells cut every 512 rows, so some cells span two
  textures). Cell S_BANA_n is the n-th record of the song table (POPS, the one before
  S_BANA_000's, is 0). Each cell keeps its own colours (a body colour, a fringe at the strokes'
  left and right ends), and the game recolours them as it draws, so redrawn lettering takes the
  cell's own colours, every pixel the nearest of those the cell already uses;
- OSUSUME's pictures (instructions board, station sign, answer strips L01-L05, the difficulty
  arrow, "this one!", the curry levels) are `/OS` (index 0xf53e800, five 16-bit textures from
  0xf4ad000);
- found by a marker mod: every Japanese string tagged `#n` and the game played through. Tag
  only what lies in the data (4-byte aligned, three or more Japanese characters, from
  0x200000): a few code bytes read as Japanese, and changing those hangs the boot.

pop'n music 10 and 9 work the same way (the same comment line and the same OSUSUME quiz records
and answer pool, many of the texts pop'n music 11's own, so its translations carry over by text):
- pop'n music 10's song table is 0x48-byte records around 0x34fc70 (390, 349 comments), each
  pointing to its genre, banner name and comment, then 0x10 further its `S_BANA_n`; its comment
  line is pop'n music 11's (full-width cells, then a ticker);
- pop'n music 9's is 0x60-byte records from 0x2351b0 (324, the last a stub), each starting with
  a word, then `0x01fe0000 | index`, with the genre at +0x38, the banner name at +0x3c and the
  comment at +0x40. Its newest songs' strings sit right after the table, away from the older
  ones. Its comment line uses a narrower font: more letters fit;
- both games' menus, captions and genre lists are pictures, in pop'n music 11's packs (the
  same index and LZSS textures; pop'n music 9 names them its own way: `/CMN`, `/FONT`,
  `/BANA_S`; pop'n music 10 `/256_CMN`, `/256_FONT`, `/256_S_BANA1`), so the same picture work
  applies;
- pop'n music 10's pictures, done for its English mod: the genre labels (`/256_S_BANA1` and 2,
  122x40 pills, black lettering over the song's logo, faded and dithered; the song table holds
  Konami's own English name for every genre), the interface's lettering (`/256_CMN` at the mode
  select and `/256_CMN2` from boot: the scroll's instructions, the course names, the bottom bar's
  captions), the caption strips (`/MS`, `/BS`: pop'n music 11's `/MS/1` strips, shown here) and
  OSUSUME's (`/OS`). Some sprites are drawn with another palette than the pack's own (the bottom
  bar's captions are): redrawn, a sprite keeps to the palette entries it already uses. The
  palettes have no partly clear colours, so a lettering's outer edge is hard; anti-aliasing goes
  between the ink, its edge and its outline. `HK_PY_DISK_LOG` finds a screen's textures: the run
  of reads that ends at a pack's index;
- pop'n music 9's packs index differently: u32 size, u16 version (0x200 and up), u16 the
  textures' count, then four offsets; texture names from 0x18 and no sprite names: the sprites
  are the numbered rectangles (four u16s each) after the first offset's u32 count. Its menus
  (`/MS`, `/CMN`), genre labels (`/BANA_S`, 122x34 cells, cell 0 POPS, cell i+1 the song table's
  record i) and OSUSUME (`/OS`, the question heading put together from big single characters)
  are all 16-bit pictures.

A translation mod's patches carry the Japanese they replace (that's how they know their game), so
such a mod is Konami's text too: share it as a mod, never in HIRAKU's own folders.

A game with mods on keeps its saves in a folder of its own, named after the mods
(`<game>+<mod>+<mod>`), started as a copy of the clean game's saves the first time. A mod's
settings don't change which: the same mods with another timing or another set of files chosen
(below) keep the same saves.

## mod.toml

```toml
name = "Sample"                 # shown in the launcher
version = "1.0"
game = "popn14"                 # the game it's for: games/<id>
author = "..."
description = "What it does, in a line or two."

[[patch]]                       # bytes in the game's memory
address = 0x0191cdb8            # where, as the core's mem() takes it (the main CPU's address)
# module = "popn.dll"           # the PC games: address is an offset in this module of the game's
original = "46524545 20504c41 59"   # hex: what must be there (spaces are ignored); ?? a byte not carried (below)
replace  = "4d4f4444 45442120 21"   # hex: what goes there (as long as original)
# once = true                   # apply the first time only (default: whenever original is there again)
# while_rate = true             # in place only while a [[rate]] is on, original back otherwise
# between_ticks = true          # ... and then only on the vsyncs between the cabinet's ticks (below)
# per_picture = true            # a float of one cabinet frame's time (no replace): the rate's picture's while it's on
# Without `original`, replace is written every frame, whatever is there (a cheat: MAME's and
# PCSX2's write their values so); with once = true, only the first frame. Careful with that: from
# the very first frame means while the game is still loading or unpacking its code there too,
# and pop'n music 14's unpacker copies earlier bytes forward, spreading a write made too early
# into its neighbours. With `original`, a patch waits for the bytes it was made for. Bytes are in the
# machine's own order: big-endian on DJ Main (68000) and Firebeat (PowerPC), little-endian on
# System 573, Twinkle and Konami Python (MIPS).

[[text]]                        # a string of the game's, replaced wherever it is (no address)
find = "CREDITS"                # the game's text, written here as UTF-8 (the game's is Shift-JIS)
replace = "COINS"               # what goes in its place: no longer than its room (below)
# from = 0x00100000             # where to look (the emulated machines need it: their program's
# to   = 0x00400000             #   text, so a copy in a loading buffer isn't taken for it)
# every = true                  # each place it's found (default: it must be in one place only)
# encoding = "utf-16"           # the game's text is UTF-16 (wide strings); default "shift-jis"
# module = "game.dll"           # (the 64-bit PC games) the module it's in (default: the game's DLL)
# refs = [0x34a1f2, 0x34a2c0]   # (the 64-bit PC games) the code using it by a rip-relative operand,
                                #   for one longer than its room (below, "The PC games")

[[font]]                        # (the 64-bit PC games) letters the game's own faces lack, from another
fallback = "Noto Sans"          # the face to take them from: an installed family, or the one in `file`
# file = "fonts/NotoSans-Bold.ttf"   # a font file in the mod's folder, registered for the game only
# for = "GameFaceName"          # only the game's fonts of this face (default: every face it uses)
# weight = 800                  # 100-900 (default: the game font's own)
# scale = 1.0                   # its em against the game font's (0.5-2)
# rise = 0.0                    # moved up by this part of the em (-0.5-0.5)
# chars = "àâçéèêëîïôûùüœ«»"    # only these letters (default: any the face lacks)

[[rate]]                        # the machine's vsync at another rate while the game is somewhere
hz = "display"                  # the display's refresh rate (no window: 119.88), a number (30-1000),
                                # or "x2" to "x8": that many times the machine's own rate
while_changing = 0x018ff668     # ... while this word of its memory changes from frame to frame
# while_equal = 0x00f898d8      # ... and (optional) while this word (4 bytes) holds `value`
# value = 4
# chart_times = 2               # PC IIDX 9th style to GOLD: the chart files' times read this many times (= hz's "x")

[[bytes]]                       # bytes the game reads from one of its media
medium = "hdd"                  # the medium's key in dumps/<game>/machine.txt
offset = 0x1234000              # where in it (as the image reads: chdman's extracted bytes)
from = "data/blob.bin"          # the mod's file (its length is how much is replaced)

[[file]]                        # a whole file on an ISO 9660 disc (CDs and DVDs)
medium = "cd_master"
path = "DATA/TITLE.BIN"
from = "files/title.bin"        # as long as the original, or shorter (the rest is zeros)

[[file]]                        # or on a Konami Python 1 disk (pop'n music 14 and its family)
medium = "hdd"
path = "image/256_title/0.gzz"  # the game's name for it (tools/popnfs.py list), or #hash
from = "files/0.gzz"            # the file as the game uses it (tools/popnfs.py extract): any length

[sound]                         # (once) how loud the game is with the mod: below, "The game's sound level"
level_db = 1                    # dB, -20 to 20: in place of game.toml's [sound] level_db while the mod is on
```

Numbers are decimal or `0x` hex. A mod is checked when it's loaded: an unknown key, a `game` other
than the one being started, a patch whose `original` and `replace` differ in length, or a
missing `from` file stops the game with a message saying which.

### Bytes a patch doesn't carry (`??` in `original`)

A patch's `original` is as long as its `replace`, so a long patch (a function of the game's
rewritten) would carry as many of the game's bytes as it writes. It needn't: `original` only has to
recognise the place, and in `original` a `??` stands for a byte that **isn't carried and isn't
compared**. The patch is there to be made when every byte it carries is there (the `??` ones may
be anything); already made when its `replace` is there, as before:

```toml
[[patch]]
module = "game.dll"
address = 0x123450
original = "e8 ?? ?? ?? ?? 84 c0 ?? ?? ?? ?? ?? ?? ?? ?? ?? 48 8d 0d ?? ?? ?? ??"   # 23 bytes, 8 carried
replace  = "b0 01 90 90 90 84 c0 ..."                                            # still 23 bytes
```

- `original` and `replace` stay as long as each other; `replace` has no `??` (every byte it
  writes is the mod's).
- Where the original is put back (a `while_rate` or `between_ticks` patch as its [[rate]] goes off;
  the emulated cores and the 32-bit PC games), the bytes at the `??` are the ones read from the
  game's memory as the patch went in (kept with the patch), never the pattern's. A patch HIRAKU
  didn't put in itself (its `replace` found there already) isn't taken out.
- With a `??`, at least **4** bytes are carried, or the mod is refused ("carries 3 of its bytes: ...
  at least 4"). A patch with no `original` (a cheat) is unchanged. A `value` or `per_picture`
  patch's `original` is its value: no `??` there. A [[hook]]'s `original` keeps every byte (its code
  is moved and run elsewhere: no `??`, refused with a message); [[find]] already has its own `??`.
- Which bytes to carry: the ones most particular to the program's build. A call's or jump's
  4-byte displacement (`e8 xx xx xx xx`) and a rip-relative operand's (`48 8d 0d xx xx xx xx`)
  change with almost every build, so 8 to 12 of them, spread over the region, rarely match
  another version of the program at the same address; a function's prologue (`48 89 5c 24 08`),
  padding (`cc cc`) or a `ret` match nearly anywhere. Check on each version you have that the
  pattern matches the one it's for and not the others (the full bytes guaranteed that by length).
- Everywhere patches are put in: the emulated cores, the 32-bit PC games' DLL (with a DLL moved
  away from its base, a relocated field partly under a `??` is compared as the loader relocated
  it) and the 64-bit loader (a `module` patch there is never taken out).
- HIRAKU 0.17.0 and before refuse such a mod ("'original' isn't hex").

## Hooks, settings and actions (the mod API)

A patch changes the game's code; a hook leaves it as it is and does one small thing just before an
instruction runs, every time it runs: a register or a word of RAM set, raised or lowered, by a
number or by a setting the player moves with a key while playing, or a count kept. That's enough
for a timing mod (the times the game judges presses by, shifted by a setting in milliseconds),
without a HIRAKU of one's own.

```toml
name = "Judging shift"
game = "bm3final"
api = 1                                  # the mod API this mod is written for (it's 1)
requires = ["hook", "settings", "actions"]   # what it uses: checked against what this HIRAKU has
program = "1b5bd916011107a82f5324558f60c1cbb144c0e3"   # (optional) the program it was made for

[[setting]]                     # a number the player sets, kept from one game to the next
name = "shift"                  # letters, digits, _ and -
label = "Judging (ms)"          # shown when it changes
min = -100
max = 100
default = 0
step = 1                        # what an action moves it by (default 1)

[[action]]                      # a key or button of the player's that moves a setting
name = "later"
binding = "key:Keypad 8"        # a bindings file's spelling: key:..., joy0:button3, joy[NAME]:hat0 up...
setting = "shift"
do = "up"                       # "up" or "down" by its step (held: again and again), "toggle"
                                # (from min to max and back), or "hold" (its max while the key is
                                # held, its min let go)
# call = "on_leave"             # (the PC games) in place of setting and do: the game script's
                                # on_leave(down), at the game's next picture (needs "game-script")
# notify = false                # (optional) no box over the game when it moves the setting: for a
                                # mod that shows its own values (needs "quiet" in requires)

[[hook]]                        # before the instruction at `at` runs:
at = 0x80012340                 # the program's own address (as a disassembler shows it)
sub = "r3"                      # set = / add = / sub = a register by the machine's own name,
                                # or memory: an address, with size = 1, 2 or 4 (bytes, default 4)
value = "setting:shift"         # a whole number, or a setting's value
# scale = 0.06                  # the value times this, rounded (milliseconds to 60ths of a second)

[[hook]]
at = 0x80012400
count = "best"                  # or: a counter (said in the log at the end)
when = "r3"                     # (optional) only while this register (or memory: an address and
min = 10                        # when_size) is from min to max, signed; either may be left out
max = 10
# original = "8b 45 08 89 c1"   # (the PC games) the bytes the hook expects at `at`: without them
                                # there, it waits (below, "The PC games")
# skip_to = 0x10012460          # (the PC games) after the step, the game goes on there instead
# return = true                 # ... or returns from the function, eax as the step left it,
# pop = 8                       #     taking `pop` bytes of arguments off (a stdcall's ret 8)
# base = "eax"                  # ... memory at a register plus the address (set = 2: [eax+2]);
                                #     when_base likewise for a `when` of memory
```

The rules, which stay as they are for every HIRAKU with mod API 1 (a later one only adds keys,
tables and capabilities; one that changes a rule is API 2, and a HIRAKU says which it has):

- **A hook runs before its instruction**, each time that instruction runs, whichever way the code
  runs: translated ahead of time or interpreted (a function a `[[patch]]` changed, code the
  analysis didn't find, `--interp-only`). The instruction then runs on what the hook left. Hooks
  at one address run in the mods' order (the first mod's first), then in their order in the file.
  A hook's change to a register or to RAM is the game's from then on; a hook doesn't change code
  (a patch does).
- **Registers by the machine's own names**: Firebeat (PowerPC 403) `r0`-`r31`, `cr`, `xer`,
  `lr`, `ctr`; the 32-bit PC games (x86) `eax` `ecx` `edx` `ebx` `esp` `ebp` `esi` `edi` `eflags`
  (`esp` read only, in a `when`; of `eflags` a hook changes the status flags CF, PF, AF, ZF, SF
  and OF, the others stay). Values are 32 bits; `add`/`sub` wrap; `when` compares signed (a
  memory word by its size).
- **Memory in the machine's own order**: big-endian on Firebeat, little-endian on the PC games,
  as `[[patch]]`'s bytes. An address is the program's (Firebeat's 0x80000000 and up; a PC game's
  as a disassembler shows it, below).
- **Text settings** (`kind = "text"`): a line the player types, not a number: a channel's name,
  a word to show. `default` (a text, "" if none), `max_length` (characters, 1-256, default 64) and,
  where the mod wants only some characters, `chars` (ASCII ranges and single characters:
  `chars = "a-zA-Z0-9_"`). The launcher's mod Settings shows it as a text field and refuses what
  the setting doesn't take; it's kept in the settings file as `name=text` and read once at start
  (a kept text the setting no longer takes: its default, said in the log); `--mod-setting
  NAME=TEXT` sets it for a run. A script reads it with `hk.setting(name)` (a string); nothing
  changes it while the game runs (`hk.set_setting` on it is an error), and an `[[action]]`, a
  hook's or patch's value and a `when` take numbers only. No control characters, ever.

  ```toml
  [[setting]]
  name = "channel"
  label = "Channel"
  kind = "text"
  max_length = 25
  chars = "a-zA-Z0-9_"
  ```
- **Settings live in the saves' folder**: `<saves>/mod-settings/<game>/<mod folder>.txt` (see
  *Where mods live*), lines of `name=value`, and each action's binding as
  `action.<name>=key:...`, which the player may change there while the game isn't running (the
  file is written when a setting changes, as saves are). A value outside min..max is taken as the
  nearest end. A changed setting shows for two seconds in a box over the game (its mod, its label
  and value) and in the log. An action with `notify = false` (a mod that draws its values itself;
  `requires` lists `quiet`) moves, keeps and logs its setting the same way, with no box; only a
  setting a `when` names still says, once it changed, that its files and patches change from the
  game's next start, which no mod can show. `notify = true` is the default, and needs nothing. `--mod-setting NAME=VALUE` (`MOD/NAME=VALUE`, MOD the mod's folder's
  name, where two mods have the name) sets one for a run without keeping it: scripts and tests.
- **An action never takes one of the game's controls**: where the game has the same key or button,
  the game keeps it and the log says so once.
- **An input script fires an action by its name** (2026-12-01): `press "Mod action NAME"` (or
  `"Mod action FOLDER/NAME"`, FOLDER the mod's folder's name, where two mods have an action of that
  name) in a `.his` script (`--script`) does what the action's key does, pressed and let go: for
  tests, where the window doesn't get keys (a nested session) and the key's binding is the
  player's. The setting moves and is kept as with the key, said in the log, with no box over the
  game; a name no mod has is said in the log and changes nothing. Mods' scripts don't see it in
  `on_input` (it isn't one of the game's controls).
- **Checked at start, refused with a message**: `api` above this HIRAKU's ("this mod is for mod
  API 2, this HIRAKU's is 1"); a capability in `requires` that this core or build hasn't ("this
  mod needs hook; this core/build has none (it has: settings, actions)"); a `[[hook]]`,
  `[[setting]]`, `[[action]]`, `[[files]]`, `choices` or a table's `when` in a mod without
  `api = 1`, or not listed in its `requires` (`hook`, `settings`, `actions`, `choose`, and `quiet`
  for an action's `notify = false`); an action's `notify` other than true or false; a program other than `program`'s ("this mod is for the program
  whose SHA-1 is ...; this run's (...) is ..."); a register the machine hasn't; and a hook at an
  address in none of the program's functions (it would never run).
- `program` is the SHA-1 of the whole program image the run loads (`dumps/<game>/program.bin` on
  Firebeat, or `--image`; a PC game's EXE, or for the loaders' games the DLL with the game's code:
  `popn22.dll`, the 64-bit pop'n's `popn.dll`, in the game's folder's `modules`), the same as
  `games/<game>/game.toml`'s `[program] sha1` and `sha1sum`'s.

`--mod-api` (any game's program) prints the API version, the capabilities, the registers, the
byte order and the program's SHA-1, and exits:

```
$ hiraku-firebeat --game bm3final --mod-api
mod API 1
capabilities: hook volume-parts settings script input choose messages files press memory actions quiet draw fonts volume
registers: r0 r1 ... r31 cr xer lr ctr
memory: big-endian
program: 1b5bd916011107a82f5324558f60c1cbb144c0e3 (.../dumps/bm3final/program.bin)
```

Which programs have what: `settings`, `script`, `input`, `choose` and `messages` every one; `fonts`
with `draw`; `memory` every one whose
machine is emulated (not the PC games, whose memory is their own process's); `actions` (and
`quiet` with it) and `draw` every one with a window (all of a release's); `hook` `hiraku-firebeat`, the executor
(PLAN.md section 27), which builds the program's functions at start and puts a hook's step in
before its instruction, and `hiraku-pc` for the 32-bit PC games (pop'n music 15 on, the PC IIDX
games, the ee'MALL station, the last 32-bit PC pop'n), whose hooks go into the game's own process
(below, "The PC games"), and for the 64-bit PC games (2026-12-07: below, "Hooks and game scripts on the
64-bit PC games"). `game-script`, `game-memory`, `game-call`, `find` and `store` (below, "Game scripts",
"The kept store") `hiraku-pc` for the same PC games, 32-bit and 64-bit. A Firebeat game's
own binary (`hiraku-bm3final`, built from source with the game's code compiled in) has no hooks:
given a mod that needs them, it starts `hiraku-firebeat` from its own folder in its place, with
`--game` and the same options (on Windows, where a release has only `hiraku-firebeat` anyway, it
says which program to start). A game whose run passes a hook runs as it would without it, frame
for frame, when the hook changes nothing (a setting at 0): no cycle moves; the executor only stops
remembering the runs of an exception's handler that pass one (each run runs its hooks). With no
mod nothing is added: no step, no check on the way.

### Scripts

What a fixed hook can't do, a script can: a Lua 5.4 file in the mod's folder, with functions the
game calls on its frames, on the controls it's given, on hooked instructions, and to draw over its
picture or beside it. A timing mod's counters, a cover over part of the playfield, panels in the
bars beside a 4:3 picture: all in a `mod.toml` and a `mod.lua`, on a release's program. The
sample in `tests/mods/sample-script` (made-up addresses) has each.

```toml
name = "Timing panel"
game = "bm3final"
api = 1
requires = ["hook", "script", "input", "draw", "memory", "settings"]
script = "mod.lua"                       # a file in the mod's folder
# ... [[setting]]s "shift" and "cover" as above

[[hook]]
at = 0x80012340
call = "on_judge"                        # a function of the script's, in place of set/add/sub/count
```

```lua
local early, late = 0, 0

function on_judge(regs, at)              -- before the instruction at `at`
  regs.r3 = regs.r3 - hk.setting("shift")
  local off = hk.read32(0x80123450, true)   -- (made up) signed
  if off < 0 then early = early + 1 else late = late + 1 end
end

function on_input(name, down, time)      -- "P1 Button 3", true/false, the machine's seconds
end

function on_frame()                      -- once a game frame
end

function draw_game(g)                    -- in the game picture's pixels
  g:rect(100, 0, 200, hk.setting("cover"), 0x404040)
end

function draw_window(w)                  -- in the window's pixels, after the picture mode
  if w.picture_x > 0 then
    w:rect(0, 0, w.picture_x, w.height, hk.rgb(16, 20, 28))
    w:text(8 * w.unit, 8 * w.unit, "EARLY " .. early, 0xff6060, 2 * w.unit)
  end
end
```

**Capabilities** (`requires`): `script` for `script =`, and for a hook's `call` with `hook`;
`input` for `on_input`; `draw` for `draw_game` and `draw_window`; `memory` for `hk.read*` and
`hk.write*`; `volume` for `hk.volume` and `hk.level` (below, "The game's volume"; `volume-parts`,
the core's, for `hk.volume(db, part)`: a mod may list it, or ask `hk.has("volume-parts")`); `files` for
`hk.file`; `messages` for `[[messages]]` and `on_message` (below, "Messages"); `fonts` for the
launcher to hand the game the scripts' font (`:font_text` works without it, in the fonts the game
has: below, "Text in any language"). A script that defines a callback its `requires` doesn't allow
is refused at start.

**The callbacks** (each optional, global functions):

- `on_frame()`: once a game frame, after the frame's controls and the frame's input script or
  macro steps.
- `on_input(name, down, time)`: each button the game is given, pressed (`down` true) or let go,
  by its name in the game's control table (as a bindings file names it: "P1 Button 3", "1 Player Start";
  `runtime/shell/cabinet.cpp` has each cabinet's), after the player's bindings: from a key or a controller, an input script (`--script`) or a macro. `time` is
  the machine's time in seconds (as `hk.time()`) when the game was given it. They come before the
  frame's `on_frame`, in order; only changes (a button given again as it was isn't one); analog
  controls (a turntable's or a slider's position) aren't given.
- `function(regs, at)` named by a `[[hook]]`'s `call`: before the instruction at `at`, as the
  hook rules above. `regs.r3` reads a register by the machine's own name (a 32-bit value, 0 and
  up), `regs.r3 = v` writes it (taken as 32 bits: -1 is 0xffffffff); a name the machine hasn't is
  an error. `regs` is only good during that call. `when`, `min` and `max` still apply.
- `on_message(m)`: a message from a source the mod's `[[messages]]` asks for (below,
  "Messages"), before the frame's `on_input` and `on_frame`: `m.source` ("twitch" or "local"), `m.channel`,
  `m.author`, `m.text` (plain text: below), `m.colour` (0xRRGGBB, the author's colour where the
  source gives one, else nil), `m.action` (true for Twitch's `/me`), `m.service` (the local
  source's: the service its sending program names, else nil), `m.time` (the machine's
  seconds when it was given, as `hk.time()`). Up to 16 messages a frame (the rest the next
  frames); each its own call and budget.
- `draw_game(g)`: once a game frame, where the game has a window. `g.width`, `g.height`: the
  game's picture (Firebeat 640 x 480). What it draws is laid over the window's copy of the picture,
  before the picture mode (a CRT shader takes it with the picture), and over smooth motion's
  in-between pictures (`--smooth-motion`) too.
- `draw_window(w)`: likewise, in the window's own pixels, after the picture mode, under HIRAKU's
  own boxes. `w.width`, `w.height`: the window; `w.picture_x`, `w.picture_y`, `w.picture_w`,
  `w.picture_h`: where the picture is in it (the bars beside a 4:3 picture on a wide screen are
  `0 .. picture_x` and `picture_x + picture_w .. width`; the picture keeps the cabinet monitor's
  shape, not its pixels': the PC IIDX games' 640x480 is shown 16:9, as on their cabinet, so a 16:9
  window has no bars beside it, only a wider one; `HK_WINDOW_WIDTH=N` opens the window N pixels
  wide for trying a panel); `w.unit`: whole times a 360-line screen
  (2 at 720 lines, 3 at 1080), for sizes that follow the window. `w.areas` (and `g.areas` in the
  game's pixels): where an overlay may sit (below, "Where an overlay may sit"), a list of
  `{name, x, y, w, h, bar}`: the game's declared areas first, in the window's pixels, then the bars
  beside the picture the window has (`bar = true`: "left bar", "right bar", "top bar", "bottom
  bar"). `w.fonts`: true where `:font_text` has real fonts (false: the 8x8 font stands in). Only in HIRAKU's OpenGL
  window (every program with a window, unless it fell back to SDL's renderer: then the game layer
  shows and this one doesn't).

**Drawing** (methods of `g` and `w`; x, y in pixels from the top left, numbers taken down to whole
ones; a colour is `0xRRGGBB` (opaque), `0xAARRGGBB`, or `hk.rgb(r, g, b [, a])`, alpha 0-255):

- `:rect(x, y, width, height, colour)`: a filled rectangle.
- `:box(x, y, width, height, colour [, thickness])`: its outline (1 pixel by default).
- `:line(x1, y1, x2, y2, colour [, thickness])`: a line, both ends in it.
- `:text(x, y, text, colour [, scale])`: the 8x8 font of HIRAKU's own panels (ASCII; anything else
  shows as `?`), `scale` whole times (1-16); its width in pixels back. `:text_width(text [, scale])`
  without drawing. At most 256 characters.
- `:font_text(x, y, text, colour [, height [, max_width]])`: text in any language (UTF-8) at any
  height in pixels (6-128, default 16; `y` its line's top), in real fonts (below, "Text in any
  language"); cut with an ellipsis to `max_width` when given; its width back.
  `:font_width(text [, height])` without drawing. `:font_wrap(text, height, width [, max_lines])`:
  the text's lines, each `width` wide at most, broken after a space where the line has one, else
  between characters (Japanese has no spaces), the last of `max_lines` (1-64) ending with an
  ellipsis when the text is longer. At most 512 characters a text.
- Later drawing goes over earlier, each mod's over the mods' after it in the list. Up to 4096
  drawings a layer a frame. Drawing functions draw nothing else: `hk.write*` and `hk.set_setting`
  are errors there.

**hk** (the one table a script is given):

| | |
|---|---|
| `hk.read8(a)`, `hk.read16(a)`, `hk.read32(a)` | the machine's memory at `a`, in its own byte order, 0 and up; `hk.read16(a, true)` signed; nil where `a` isn't plain memory (as `[[patch]]`'s addresses) |
| `hk.write8(a, v)`, `hk.write16(a, v)`, `hk.write32(a, v)` | written (taken as that many bits); false where it isn't plain memory. The machine's code there is translated again, as for a patch; don't write code from a hook's call |
| `hk.setting(name)` | a `[[setting]]` of this mod's, now |
| `hk.set_setting(name, v)` | set (clamped to its ends) and kept, as an action does; its value back (one a `when` names: its files and patches from the next start) |
| `hk.counter(name)` | a `[[hook]]` `count`'s count (0: none of that name) |
| `hk.frame()` | the game frame's number |
| `hk.time()` | the machine's time, seconds since power-on (never the PC's clock) |
| `hk.log(text)` | a line in the log (`print` too) |
| `hk.notice(text)` | a line on the window for three seconds, under the mod's name (and the log) |
| `hk.rgb(r, g, b [, a])` | a colour |
| `hk.api` | the mod API's version, 1 |
| `hk.volume([db])` | (requires `volume`) this mod's adjustment of the game's output level, -24 to +6 dB, summed with the other mods' (below, "The game's volume"); the adjustment back |
| `hk.volume(db, part)`, `hk.volume(nil, part)` | (requires `volume`; a core with `volume-parts`) the same for a part of the game's sound, `"music"` or `"se"`, set or read apart from the whole and from each other (below, "The game's volume"); the part's adjustment back. Another part is an error naming the two; on a core without parts an error naming `hk.has("volume-parts")` |
| `hk.level()` | (requires `volume`) the game's own mix since the last call, before any volume: its peak and mean level in dBFS, the seconds it covers, the samples held at full scale after the volumes; nil the first time and when nothing came |
| `hk.word(name)` | a word the game shows its mods (its game.toml's `[[word]]`s: "song", "cursor_song"...), now; nil where the game has none of that name |
| `hk.file(name)` | (requires `files`) a text file of the mod's: the player's, beside its settings, else the mod's own folder's (below, "A mod's files"); nil when neither has it |
| `hk.game` | the game's id ("iidx16"): a mod for every game tells them apart by it |
| `hk.screen()` | the screen the game is on (its game.toml's `[[screen]]`s: below, "Which screen the game is on"), nil when none is known |
| `hk.has(name)` | true where this core and build have that capability (`--mod-api`'s list), else false: what a mod.toml can't ask. Older builds have no `hk.has`: `hk.has and hk.has("quiet")` |
| `hk.press(name [, frames])` | (requires `press`) one of the game's controls pressed for the player, by its name in the cabinet's table ("Coin 1", "1 Player Start"), held `frames` frames (1-600, default 8) and let go (below, "Pressing the game's controls"); true when queued |
| `hk.controls_read()` | how many times the game has read its controls since it started, 0 before its first read; nil where the core can't tell (below) |

**Pressing the game's controls** (`press`, 2026-12-07): `hk.press` gives the game a control as an
input script or a macro does (`runtime/host/macro.h`): down from the next frame, up after its
frames, through the core's own controls as a player's, and seen by the mods' `on_input` as one.
Presses asked one after another run one after another, at least 16 frames apart, after any macro
already going; a name the game hasn't is said in the log and gives nothing. Every build has it
(older ones refuse a mod that `requires` it, with the usual message); never while drawing.
`hk.controls_read()` says when pressing is any use: a PC game's polls of its board (hiraku-pc:
the 32-bit games' DLL and the 64-bit loader count them), 0 until its first. A coin put in before that
first poll is lost, as on a cabinet whose PC is still starting: the game takes the board's coin count
it first reads as its start. The emulated machines read their controls as memory from their first
frame and can't say when their program starts to look: nil there. The "Credits at start" mod below
uses both.

**The sandbox**: Lua 5.4's base library less `dofile`, `loadfile` and `require` (`load` takes text
only; `collectgarbage` only `"count"`; `print` goes to the log), and `string` (less `dump`),
`table`, `math` and `utf8`. Nothing of `io`, `os`, `package`, `debug` or `coroutine`: no files, no
clock, nothing outside the game. `math.random` starts from a fixed seed, and `math.randomseed`
takes one only with a number; a script's string hashes are fixed too, so with the same controls a
run does the same each time (the order `pairs` gives for keys that are tables or functions is
the one thing that isn't: don't let it decide what is written).

**Limits**: a callback may take a million Lua instructions (a hook's call 100,000; the file as it
first runs, ten million), and a script hold 32 MB. Over either, or an error in a callback (a
`pcall` in the script that catches it doesn't stop that), and **the script is stopped**: the log
says why and where ("mods: Timing panel: its script is stopped, the game goes on: over its budget
of 1000000 instructions (in on_frame)"), the window says so, and the game plays on without it
(its hooks with `call` do nothing from then on; the mod's other hooks and patches stay). An error
as the file **first runs** (at start, before the machine: memory isn't there yet, nor the
settings as kept: read them from `on_frame` on) refuses the mod, with the file and line.

**What stays the game's own**: the picture a run's digests, snapshots, input scripts' pictures and
**recordings (`--record`, F6) have no mod drawing in them**: only the window's copy has it. With no
mod nothing changes; with a script, its callbacks run on the machine's thread, between its frames
(and before its hooked instructions), so two runs with the same input script give the same digests.
To see the window's copy without a display (a nested session, a test), `HK_WINDOW_SNAP=FRAME,FILE.ppm`
writes the window as it shows that frame, the mods' window layer and HIRAKU's boxes over the
picture; `HK_WINDOW_SNAP=F1+F2+F3,FILE.ppm` each of those frames, to `FILE-<frame>.ppm`
(2026-12-01: a panel while playing, on the result screen, switched off, in one run).

At exit the log has a line for each script: its calls, the most instructions one took, its memory
at most, and why it stopped if it did. Under it, a line for each kind of callback the script has
(`on_frame`, `on_input`, `draw_game`, `draw_window`) and for each hook function (by its name: two
`[[hook]]`s calling one function are one line), each with its calls, its time in all, the mean,
the 99th percentile (to within a step of about a fifth: "p99 under 4.8 us") and the longest call,
and the memory its Lua asked for; then the collector's line and the script's time a frame:

```
mods: Timing panel: script time: on_frame: 5203 calls, 10.8 ms in all (mean 2.1 us, p99 under 4.8 us, longest 24.3 us), 0 KB asked for
mods: Timing panel: script time: draw_window: 5202 calls, 107.8 ms in all (mean 20.7 us, p99 under 90.5 us, longest 319.4 us), 2.8 MB asked for
mods: Timing panel: script time: hook on_judge (2 [[hook]]s): 310260 calls, 117.0 ms in all (mean 0.4 us, p99 under 1.0 us, longest 49.0 us), 26 KB asked for
mods: Timing panel: script time: the collector ran inside the callbacks as they asked for memory, its time in theirs (3.0 MB asked for in all; HK_MOD_GC=frame times it apart)
mods: Timing panel: script time: 290.5 ms in all, 0.056 ms a frame over 5203 frames
```

A callback that takes 1 ms or more has a line as it happens ("mods: Timing panel: a slow callback:
draw_window took 1.42 ms (frame 5123)"), the first 20 of them, then a count at exit. The times are
the PC's, taken around each call (a few nanoseconds' cost); a script never sees them, and they
change nothing it does.

Lua's collector runs inside the callbacks, as they ask for memory, so its time is in theirs. With
`HK_MOD_GC=frame` (a test switch) each script's collector is stopped and run instead as a step after
each frame's callbacks, as much as their allocations owe, and its time is a line of its own
("the collector (HK_MOD_GC=frame: a step after each frame's callbacks): 10703 steps, 142.3 ms in
all ..."). That moves when finalizers (`__gc`) run (still at the same points every run); a script
over 32 MB is still stopped (Lua's own full collection is tried first).

The window's slow-frame lines say where its time went, and the mods' scripts' part of the machine's
(below, "What a script costs").

**What a script costs.** The callbacks themselves are cheap: a panel of 30 rows and a timing mod's
hooks (some 280 calls a frame) measured 0.05-0.07 ms a frame. What costs is drawing in the window:
each piece of the window layer (a rectangle, a box's side, a text) is a picture of its own on the
graphics card. HIRAKU keeps each one's texture while its pixels stay the same (the same text, colour
and scale as the frame before: its pixels aren't even made again), so a panel drawn the same frame
after frame costs a draw a piece, and only the rows that changed are sent; a script needn't keep its
own list for that. `HK_MOD_KEEP=0` (a test switch) sends every piece each time, as before. The
game layer is laid over a copy of the game's picture on the CPU, once for the frame and once for
each in-between picture (`--smooth-motion`): a few hundredths of a millisecond each for a few texts.
So a script with `draw_game` keeps the game's picture on the CPU: where the picture is otherwise
handed over on the graphics card (the 64-bit PC games' `--gpu-picture`) it is read back every frame
while that mod is on, and the start-up line names the mod. Scripts without `draw_game` (pressing
controls, reading memory, drawing in the window only) never read the picture and cost no read-back.

The window's slow-frame lines name its parts when there's something to say: "; of the window's
work: the picture 0.4 ms (1 drawn), mods' game layer 0.1 ms (2 pictures), mods' window layer 6.1 ms
(74 pieces, 74 sent), HIRAKU's boxes 0.1 ms, the flush 0.2 ms, handed to DXGI 1.0 ms; of the
machine's, mods' scripts 0.1 ms". At exit, "video: the window's work a frame shown, by part" gives
the same parts as means, with the mods' window layer's time a piece. These are the CPU's time issuing
the work: what the graphics card does later shows in the flush, the swaps, the hand-over to DXGI
(Windows: OpenGL's picture copied to Direct3D's) and the GPU's own time ("picture: ...: GPU x ms per
frame"); nothing is made to wait just to time it.

Not there yet (later versions of the API): hooks on the other cores (DJ Main, System 573, Twinkle,
the Konami Python games), pictures and sounds from a mod's files, files chosen
again while the game runs (a change applies from the next start, below).

### Game scripts (the PC games)

On a PC game the mod's `script` runs in hiraku-pc, beside the game: its controls, its frames, its
drawing. What has to happen inside the game, on its own thread at one of its instructions, is a
second file's: `game_script = "game.lua"`, a Lua 5.4 file run **inside the game's own process**
(the 32-bit PC games, 2026-12-01; the 64-bit PC games, 2026-12-07: below, "Hooks and game scripts on
the 64-bit PC games"). A hook's `call` names a function of it, which sees and changes
the game's registers, reads and writes the game's memory, calls the game's functions, and may skip
the game's code or return from its function. The two scripts share nothing but the **shared
store** (`hk.shared`) and the mod's settings; the sample in `tests/mods/sample-game-script`
(made-up addresses) has both.

```toml
api = 1
requires = ["hook", "settings", "script", "game-script", "game-memory", "game-call"]
script = "mod.lua"            # in hiraku-pc: on_frame, on_input, drawing (as above)
game_script = "game.lua"      # in the game's process

[[hook]]
at = 0x10014000
call = "on_result"            # the game script's function
```

```lua
local shown = 0
function on_result(r, at)          -- before the instruction at `at` (as the mod wrote it)
  if r.al == 0 and shown == 0 then r.al, shown = 1, 1 end
  -- nothing returned: the instruction and those after it run; or
  -- return hk.skip(0x10014030)     -- the game goes on there (an address as the mod writes it)
  -- return hk.ret(1 [, 8])         -- return from the function: eax 1, 8 bytes of arguments off
end
function on_load() end             -- once, when the hooks are in (before the game's code runs)
function on_picture()              -- before each of the game's pictures, on its drawing thread
  hk.shared.set("pressed", hk.call(hk.moved(0x10015000), "cdecl", 0x1ef))
end
```

- **Capabilities**: `game-script` for `game_script` and a PC hook's `call`; `game-memory` for
  `hk.read*`, `hk.write*`, `hk.write_code`, `hk.read_string`; `game-call` for `hk.call`; `store` for
  `hk.store_get` and `hk.store_set` (below, "The kept store"). `--mod-api` lists them for the PC
  games, 32-bit and 64-bit. A function of the game script that isn't there refuses its hook (said
  in `pc.log` and hiraku-pc's log); one used without its capability in `requires` is an error.
- **The registers** (`r`, only during its call): `r.eax` .. `r.edi`, `r.eflags` (32 bits, 0 and up;
  `r.eax = -1` is 0xffffffff), their parts `r.al r.ah r.ax` (and of ecx, edx, ebx; `r.sp r.bp r.si
  r.di`), the flags as booleans `r.cf r.pf r.af r.zf r.sf r.of` (and `r.df` to read). `esp` is read
  only (the game's, as at the instruction): a script leaves a function with `hk.ret`, or goes
  elsewhere with `hk.skip`. Of eflags only the status flags change. The first hook at an address
  that skips or returns ends that address's hooks for that run.
- **hk** (the game script's): `hk.read8/16/32(a [, signed])`, `hk.readf(a)`, `hk.readd(a)`,
  `hk.read_bytes(a, n)` (a string), `hk.write8/16/32(a, v)`, `hk.writef`, `hk.writed`,
  `hk.write_bytes(a, s)`: the game's memory, at **this run's** addresses (a pointer the game holds,
  as it is); `hk.moved(a)` turns an address as the mod writes it (the program's, at its preferred
  base) into this run's, `hk.unmoved(a)` back, `hk.program()` gives the program's place, size and
  preferred base. A bad address is nil (a read) or false (a write), never a crash; writing code
  (read-only) is `hk.write_code(a, s)` (the program's own image only, as a patch writes it).
  `hk.call(a, conv, ...)` calls the game's function at `a` (this run's) by its convention, `"cdecl"`,
  `"stdcall"`, `"thiscall"` (the first argument in ecx) or `"fastcall"` (the first two in ecx and
  edx), with up to 16 whole numbers (true, false and nil as 1, 0, 0), on the calling thread; eax and
  edx come back. A fault in the game's function is the game's. `hk.setting(name)` (as hiraku-pc
  has it now: an action's key reaches it the next frame), `hk.counter(name)` (the mod's `count`
  hooks of that name), `hk.shared.get(name)` / `hk.shared.set(name, v)`, `hk.log(text)` (and
  `print`: pc.log and hiraku-pc's log), `hk.time()` (seconds since the script started, the PC's
  clock: the game is a real program here), `hk.has(name)`, `hk.api`, `hk.skip(a)`, `hk.ret(v [, pop])`,
  `hk.found(name)` and `hk.find(pattern [, from, to])` (a `[[find]]`'s place, a pattern's places: as
  the mod writes addresses). An `[[action]]` with `call = "fn"` runs the game script's `fn(down)` at
  the game's next picture, pressed (true) and let go (false).
  The host's `hk.read*`, drawing, `on_input`, `hk.set_setting` and `hk.notice` aren't the game
  script's: they're the host script's.
- **The shared store**: 64 named whole numbers (64-bit) both scripts of a mod read and write, by
  name (`hk.shared.set("found", 3)` in one, `hk.shared.get("found")` in the other; nil before it's
  set). The host script has `hk.shared` on the PC games only. Each mod's names are its own, but
  the 64 places are the game's, shared by all its mods (a name is kept as `<mod folder>/<name>`,
  59 bytes at most: a longer one is cut). Numbers only: a table (a chart of counts) is packed into
  words by the mod (the timing panel below keeps 31 counts in 8). The host script's
  `hk.shared.set` is an error in `draw_game`/`draw_window` (`get` is fine there).
- **Threads**: a hook's function runs on whichever of the game's threads reaches the instruction;
  one thread at a time is in a script (another waits), so a script's own variables need no care.
  A function that calls the game (`hk.call`) through code with another of its hooks runs that hook
  inside, up to 8 deep (beyond: that call is left out, said once).
- **The game's state kept**: around a hook's call the game's x87 and SSE registers are saved and
  given back whole (the script runs with its own: the x87 at full precision, SSE flushing nothing to
  zero), as are
  every general register and flag the script doesn't change.
- **Limits and stops**: as the host's scripts (the same sandbox, a hook's call 100,000 Lua
  instructions, `on_load` and `on_picture` a million, the file's first run ten million, 32 MB).
  Over either, or an error, and the game script is **stopped**: `pc.log` and hiraku-pc's log say
  why ("mods: Bad: its game script is stopped, the game goes on: game.lua:1: ... (in a hook's
  call)"), the window says so, its calls do nothing from then on, and the mod's fixed hooks,
  patches and host script go on. A file that fails as it first runs never starts (said).
- **Costs**: with no game script nothing more is loaded: the game scripts' DLL
  (`bin/pc/hiraku-lua32.dll`) is loaded into the game only when a mod has one. A hook with a call
  costs about 0.2 µs each time its instruction runs with an empty function (measured under Wine:
  the registers, x87 and SSE saved, the script entered); a fixed hook about 0.01 µs.
- **Added 2026-12-07, in both** (the 32-bit games' DLL is built from the same file): `hk.read64(a)`,
  `hk.write64(a, v)` (8 bytes; Lua's integers are 64-bit, the same bits: one above 2^63 reads
  negative), `hk.read_string(a [, max])` (the bytes up to their first zero, 256 by default, 65536 at
  most; nil where the first can't be read), `hk.module(name)` (a module of the game's process by its
  file's name: where it is in this run and its size; nil when it isn't loaded), `hk.bits` (32 or 64),
  `hk.store_get` / `hk.store_set` (below). Fixed then: `hk.ret(v)` without a `pop` was an error that
  stopped the script (its arguments were read after its answer was pushed); it returns v, pop 0.

### Hooks and game scripts on the 64-bit PC games

Since 2026-12-07 the 64-bit loader (`hiraku-pc64.exe`, the games with `[pc] loader = "pc64"`) has
`[[hook]]`, `game_script`, `[[find]]` and `[[action]]` `call`, as the 32-bit PC games have them
(above, and "The PC games" below), with these differences:

- **Addresses are offsets in the game's DLL** (the DLL the loader starts: `machine.txt`'s `exe`), as a
  64-bit `[[patch]]`'s `address` with `module` is: `at`, `skip_to`, a hook's memory (`set = 0x1a2b0`),
  `[[find]]`'s `from` and `to`, all as a disassembler shows the DLL from 0 (the address at its
  preferred base less that base). A hook's `module` isn't there yet: only the game's DLL is hooked.
- **`original` is required** for every hook (the bytes at `at`, hex, as a disassembler shows them): a
  hook without it is refused as the mod is read. A 64-bit DLL's code is all there once it's loaded (no
  unpacking), so a hook whose bytes aren't there is never waited for: it is left out, and `pc.log`
  says so with the bytes ("mods: X: its hook at +1a2b0 isn't the program this mod was made for: left
  out (its original bytes ..., there: ...)"). A `[[patch]]` whose original bytes aren't there once the
  DLL is loaded gets the same line (it is still looked at each frame, in case the game writes them).
- **Registers** (`set`/`add`/`sub`, `when`, `base`, and a game script's `r`): `rax rcx rdx rbx rsp rbp
  rsi rdi r8`-`r15 rflags`, 64 bits. A fixed hook's `value` is a 32-bit number, sign-extended for a
  register (`set = "rax"`, `value = -1` is all ones); memory is 1, 2 or 4 bytes. `base` may be any of
  the 16. `rsp` is read only. In a game script, `r.rax` .. `r.r15`, `r.rflags` read and write the
  whole 64 bits (Lua's integers are 64-bit: a pointer keeps every bit; one above 2^63 reads negative,
  the same bits); `r.eax`, `r.r8d`... the low 32 (written: the upper half cleared, as the CPU does);
  `r.ax`, `r.r8w`... 16; `r.al`, `r.sil`, `r.r8b`... 8; `r.ah`..`r.bh`; the flags `r.cf r.pf r.af
  r.zf r.sf r.of` (and `r.df` to read). `rsp` is read only.
- **Skip and return**: `hk.skip(a)` goes on at `a` (an offset in the game's DLL, or this run's
  address); `hk.skip()` without one goes on after the hooked instruction: at a `call`, the call isn't
  made (set `r.rax` first for its result). An address among the instructions the jump covers (after
  the first) goes on at their moved copy, so skipping one instruction of two works; one inside an
  instruction is said and ignored. `hk.ret(v)` returns from the function with rax v: only where
  `rsp` points at the return address (the function's first instruction, or its `ret`). There is no
  `pop` (x64 functions take no arguments off the stack: refused in mod.toml, an error in `hk.ret`).
- **`hk.call(a, ...)`**: the Windows x64 convention (the first four in rcx, rdx, r8, r9, the rest on
  the stack with the 32 bytes of room under them), up to 16 whole numbers or pointers (true, false,
  nil as 1, 0, 0), rax back (one value). A convention's name may come second, as a 32-bit mod writes
  it (`"cdecl"`, `"stdcall"`, `"thiscall"`, `"fastcall"` or `"win64"`: on x64 they are one). No float
  arguments or results. The call is made from C, so the game's function has a proper caller: an
  exception it throws and catches itself is its own; one that leaves it is the game's.
- **Addresses in the script** are this run's (`hk.read*`, `hk.write*`, `hk.call`, a pointer read
  from memory). `hk.module("game.dll")` gives the DLL's place (and its size), so `base + 0x1a2b0` is
  a function's; `hk.moved(o)` does the same for the game's DLL (an offset in it, or an address at its
  preferred base), `hk.unmoved(a)` gives the offset back; `hk.program()` its place, size and
  preferred base. `hk.found(name)` and `hk.find(...)` give offsets too.
- **The hooked place** (runtime/pc64/hooks.c): a 5-byte `jmp` to HIRAKU's code in a block within 2 GB
  of the DLL. The instructions it covers are moved there whole (runtime/pc/hookplace.h): rip-relative
  operands and relative jumps re-pointed (a short one made long); a `call` among them returns into
  the game's code (its 8-byte return address pushed, then a jump: no register or flag touched), so a
  hook **at a call instruction** ("when the game calls F from here", the commonest) sees the call's
  arguments in rcx, rdx, r8, r9 and the stack, before F runs. Refused, left out (said): an indirect
  call that isn't the last instruction covered, or one through `[rsp]`; an operand more than 2 GB
  from that block; and what the 32-bit hooks refuse (code that ends before 5 bytes, a loop or jecxz,
  a branch or pointer into the covered bytes, a function's start among them from the DLL's exception
  directory, a `[[patch]]` over them). An instruction covered that faults runs in HIRAKU's code, where
  the game's own exception handlers don't see it as theirs.
- **The game's state kept**: every general register and the flags (those the steps don't change),
  and, around a script's call, the whole x87/SSE/AVX state (XSAVE: every vector register the game may
  hold, not only the ABI's volatile ones; FXSAVE where the CPU has no XSAVE); the script runs with
  the x87 and SSE as Lua wants them. A place with fixed steps only saves no vector register (its code
  uses none). Threads, depth, budgets and stops as above.
- **Costs**: with no hook, no game script and no find, nothing is added to the game. The game scripts'
  DLL (`bin/pc/hiraku-lua64.dll`) is loaded only when a mod has one. Measured under Wine on this PC: a
  call through a script's hook (an empty function) about 0.29 µs, a fixed hook's step about 0.014 µs.
- **Not there yet**: a hook in another module than the game's DLL (`module`), a `[[patch]]` at a
  `[[find]]`'s place on the 64-bit games, `[[rate]]`'s word-watching patches (the 64-bit games run at
  their own 120 Hz), float arguments to `hk.call`.

`pc.log` (the save folder's) has the loader's lines (`hiraku-pc64: mods: ...`): each hook in place
with the bytes it moved, each left out and why, the game scripts started and stopped, the kept
stores read; hiraku-pc's log says the same in its words.

**A worked example** (a made-up game and function, made-up offsets and bytes): the game's DLL
`game.dll` calls `choose_track(player, track)` at offset `0x41a2c0`, a 5-byte `call`
(`e8 3b 10 02 00`); the mod remembers each player's last track and offers it at the next start
through another function of the game's, `set_cursor(player, track)` at `0x41b000`.

```toml
name = "Last track"
game = "made-up-game"
api = 1
requires = ["hook", "game-script", "game-memory", "game-call", "store"]
game_script = "game.lua"

[[hook]]
at = 0x41a2c0                    # the call to choose_track (an offset in game.dll)
original = "e8 3b 10 02 00"      # required on the 64-bit games
call = "on_choose"

[[hook]]
at = 0x41a900                    # the menu's start (made up): mov [rsp+8], rbx; sub rsp, 0x20
original = "48 89 5c 24 08"
call = "on_menu"
```

```lua
local base = hk.module("game.dll")
local SET_CURSOR = base + 0x41b000

function on_choose(r, at)              -- before the call: rcx = player, rdx = track
  hk.store_set("player " .. r.rcx, r.rdx)
end

function on_menu(r, at)                -- rcx = the player whose menu opens
  local last = hk.store_get("player " .. r.rcx)
  if last then hk.call(SET_CURSOR, r.rcx, last) end
end
```

### The kept store (`store`)

A game script can keep what it learns from one run of the game to the next: named strings and whole
numbers in a small file of its mod's own, read as the game starts and written when they change.
`requires` lists `store` (2026-12-07: the PC games' game scripts, 32-bit and 64-bit).

- `hk.store_get(key)`: the string or whole number kept under `key` (a string), nil when there's none.
- `hk.store_set(key, value)`: a string or a whole number (a number with a fraction is an error;
  nil lets the key go); true, or false and why when a limit refuses it (nothing changed then).
- **Limits**: 4096 keys, a key 1 to 128 bytes, a string 4096 bytes, 1 MB of keys and strings in all;
  whole numbers are 64-bit. Keys and strings are any bytes (UTF-8 text, or binary).
- **Where**: `<saves>/mod-store/<the mod's folder>.txt`, the game's save folder: the one `--nvram`
  names, or the launcher's for the mod set (a mod set's own saves have their own stores). One file a
  mod, every key of its in it; two mods' stores never meet.
- **When it's written**: by a thread of the game scripts' DLL, at most every 2 seconds while it
  changes (a new file written and flushed to the disk, then renamed over the old: a PC switched off
  at the wall leaves the last whole file, or the one before it, never half of one; a new copy left
  whole by a stop before its rename is taken at the next start), and once more as the game's process
  ends. A change made in the last 2 seconds before the power goes is lost. A store that can't be
  written (a full disk, a read-only folder) is said once in `pc.log` and tried again while the game runs.
- **The file** (UTF-8 text, the keys sorted, so the same store is the same file):
  ```
  # HIRAKU mod store 1
  player 1	i	1042
  player 2	s	a text
  # end 2
  ```
  a tab between key, kind (`i` a whole number, `s` a string) and value; in keys and strings `\\`,
  `\t`, `\n`, `\r` and `\xNN` (other control bytes) stand for themselves. A player may edit it while the
  game isn't running; a file that isn't whole (no end line, a line that isn't an entry, an end line
  that doesn't count its entries) is said in `pc.log` and the entries read before the fault are kept.
- The host script (`script`, in hiraku-pc) has no store: it can pass what it wants kept to the game
  script through `hk.shared`.

### Files and patches chosen by a setting (`choices`, `when`, `[[files]]`)

A mod can carry more than one way of doing something and let the player choose: two sets of
charts, a picture in two styles, a patch on or off. The player chooses with a setting, in the
launcher (**Mods…**, the mod, **Settings…**) or with an action's key; the mod's tables say which
setting value each file and patch goes with.

```toml
name = "Charts in two timings"
game = "iidx16"
api = 1
requires = ["settings", "choose"]

[[setting]]
name = "timing"
label = "Backing track timing"
choices = ["Arcade", "PS2"]     # the values' names: 0 and 1 (min and max are theirs)
default = "Arcade"              # by name or by number (default: the first)

[[files]]                       # a folder of the mod's, laid over the game's files as the mod's own
folder = "alt/ps2-timing"       #   folder is (alt/ps2-timing/sd_data/1234/1234.1 is the game's
when = "timing=PS2"             #   sd_data/1234/1234.1), only while the setting has this value

[[patch]]                       # any table but [[hook]], [[setting]] and [[action]] takes a `when`
address = 0x00401000
original = "75"
replace = "eb"
when = "timing=1"               # a value by number works too
```

- **`choices`** names a `[[setting]]`'s values, 0 to one less than their count; `min` and `max`
  aren't given then, `default` and `--mod-setting`, the settings file and a `when` take a name or
  a number, and the name is what is shown: the box over the game, the log, the launcher. The
  settings file keeps the number. A setting from 0 to 1 without names is a tick box in the
  launcher, any other a number box with its `min`, `max` and `step`.
- **`when = "SETTING=VALUE"`** on `[[patch]]`, `[[text]]`, `[[bytes]]`, `[[file]]`, `[[rate]]`
  and `[[files]]`: the table is read and checked as any (an unknown key, a missing `from` file
  still refuse the mod), and used only while the setting has that value. A `[[hook]]`'s `when` is
  its own (a register or a word of memory, above): a hook follows a setting with
  `value = "setting:NAME"`. A `when` naming a setting the mod hasn't, or a value outside its
  range or not among its `choices`, refuses the mod with the file's line.
- **`[[files]] folder = "..."`**: a folder inside the mod's, laid over the game's media as the
  mod's own folder is (replaced files, new files where the medium takes them, pictures as PNGs on
  pop'n music 14's disk), its files **winning over the mod's own** at the same path. Of two
  `[[files]]` that hold at once, the first in the file wins. The files under a folder that a
  `[[files]]` names, chosen or not, are that folder's only: never laid at their own path in the mod
  (`alt/ps2-timing/...` isn't the game's `alt/...`), and neither are the files a table's `from`
  names, used or not. Without `when`, the folder is laid always.
- **When**: the values are those the run starts with: the settings file, then `--mod-setting`,
  read before any `when` is looked at. The game opens its files whenever it likes, so they aren't
  changed while it runs: a setting that a `when` names, changed while playing (an action's key,
  `hk.set_setting`), is kept and applies from the next start; the box over the game says so
  ("Files and patches: from the game's next start") and the log too.
- **Between mods** nothing changes: the first mod in the list wins, whatever its settings.
- **Saves**: a mod's settings don't make a save folder of their own (the saves are kept per set
  of mods that are on, not per setting).
- **Media**: every one the loader lays files on: Konami Python 1 disks and ISO 9660 discs (the
  emulated boards), the PC games' data folder through hiraku-pc (replaced and, for IIDX 9th style
  to EMPRESS and the ee'MALL station, new files), and the two pop'n whose own loader lays the mods'
  folders (the 64-bit pop'n and the last 32-bit one): they are handed each chosen `[[files]]`
  folder as a mod folder of its own just before its mod's, and leave every `[[files]]` folder out
  of their search for music data (`.xml`); their games never ask for a file at a path such as
  `alt/...`.
- **Older HIRAKUs** (0.13.0 and before) don't know `[[files]]`, `choices` or `when` on these
  tables and refuse a mod that has them ("unknown table", "unknown key"), and one that lists
  `choose` in `requires` with "this mod needs choose": never laid wrong. A mod that uses them
  lists `choose`.

**The launcher's panel** (**Mods…**, a mod, **Settings…**, for a mod that is on or not): a row a
setting, its label and a tick box, a list or a number box, the default marked; the actions' keys
under them, read-only ("Keypad 8: Lift higher (Lift (pixels) up by 10)"); **Defaults**, OK,
Cancel. It reads the mod.toml with the loader's own reader (`runtime/host/modsettings.h`), so a
mod the game would refuse says why there, and writes the same settings file the game keeps,
every other line in it as it was (the actions' bindings, a setting the mod no longer has). The
Mods dialog shows the chosen mod's settings under its description.

## High frame rates (`[[rate]]`)

A game draws one picture per vsync. `[[rate]]` makes the vsync come `hz` times a second of the
machine's own time while a word of the game's memory keeps changing (two frames in a row: on;
two still: back to the machine's rate). `hz = "display"` follows the display's refresh rate, so
the game's frames meet the display's one for one (display pacing then shows each for one
refresh). `hz = "x2"` (to `"x8"`) is a whole multiple of the machine's own rate as it is (a PC
IIDX's monitor check's: 59.935 or 60.035 Hz), for a game whose mod counts in shorter frames itself
(beatmania IIDX EMPRESS, below), where only an exact multiple keeps its music with its notes.
`chart_times = 2` (with `hz = "x2"`) has a PC IIDX of 9th style to GOLD read its chart files with
every time doubled (below). The CPUs keep their clocks, so each frame has less time; a game that keeps up draws
more pictures a second. What it computes from a clock (a song's position, timing windows) stays
right and moves more smoothly; what it counts in frames (animations, effects, menu timers) would
run faster, which is why the rate is tied to a condition, and what `between_ticks` is for.
(The same condition, in a game's own game.toml as `[smooth]`, says when a song is played for smooth
motion in songs only: docs/SMOOTH.md.)

A mod with a `[[rate]]` (or patches tied to one) goes in whole or not at all. It is made for one
program, and half of it is worse than none: a PC IIDX's charts read in half frames by a program its
patches don't fit, left at its own rate, play at half speed. So none of its patches go in, its rate
stays off and its `chart_times` isn't used until each of its patches with an `original` has been
seen fitting (those bytes, or its `replace`, at its address) at least once - a packed program
unpacks, a module loads, later. A mod whose bytes aren't all found once the game has shown a
minute of pictures is said in the log, as made for another program (none fit) or as only partly
found (some); it goes in if they come after all. Its files (`[[file]]`, files at the game's paths)
are laid as usual. A mod without a rate is as before: each patch waits for its own bytes.

A game that moves its animations on by a time each picture, a constant of one cabinet frame,
gets its picture's own time with `per_picture` on that float's patch (`original` its 4 bytes, no
`replace`): while the rate is on it holds the original times the cabinet's rate over the rate's
(half of it at 120 Hz, a quarter at 240), the original again when the rate is off.

The cabinet's ticks: while a rate is on, HIRAKU keeps count of the machine's time, and a vsync
that completes another 1/59.94 s is a tick (every second one at 119.88 Hz, every fourth at 239.76,
5 in 12 at 144). A `[[patch]]` with `between_ticks` is in place on the vsyncs between ticks only:
an increment patched to +0 there advances once per cabinet frame at any rate. Patches are put
in place and taken out between frames (the Python core clears the EE recompiler's blocks over
them each time).

Above 90 Hz the Python core hands over the previous vsync's picture (as `--picture-overlap`), so
the PS2's GS draws while its EE runs on: waiting for each vsync's own picture took 2.4 ms of a
4.2 ms frame at 240 Hz (the owner's PC; frames ran late and the sound broke up), and the frame
of latency it costs is 4 ms there, not 17. At the cabinet's rate it waits again as before.

Display pacing follows the change: its smoothed estimate of the game's rate takes a jump of more
than 5 % at once (smoothed, after 240 -> 60 Hz the sound played at a quarter of its speed for
a while and queued seconds), and a sound queue grown far past its target is cut back at once
rather than steered down over minutes (runtime/host/pacing.cpp, window.cpp).

A PC that can't keep the rate (the PC games so far, whose core measures it): a game whose pictures
take longer than the display's refreshes falls behind without end at the rate (each late frame
drawn at once after, the display showing pictures again: 2026-11-22, 11 ms pictures at 240 Hz,
2,912 of 9,691 frames shown again). Instead, while the rate is on, the time the game takes to a
picture (the 108th of its last 120) is held against the rate's refresh: when it is more than
three quarters of it, the rate steps down to the display's rate divided by 2, 3, 4... (the
smallest that fits; always a whole fraction, so each picture holds the same number of refreshes,
and never under the cabinet's rate), for the rest of the run, with a line in the log and three
seconds of notice on the window ("This PC draws the game at 60 Hz, not 240: its pictures take
11.0 ms"). Not for `hz = "x2"` (its game counts its charts in its frames: only that rate keeps
its music with its notes). runtime/host/ratestep.h, tests/host/test_ratestep.cpp. Before it steps
down, and on a PC just short of the rate, the PC core keeps its frames on a steady grid of the
rate's period: a picture late by less than a refresh used to begin the next period anew, so the
shell's frames, and the game's music with them (a frame's sound each), fell behind its song clock
for good, frame after frame (pop'n 18 at 240 Hz with pictures a little too slow: its music 25 s
behind its notes 54 s into a song in the rig, the owner's "desync" of 2026-11-22); now a frame
the game hasn't drawn by its time is shown again and made up, and the music stays within a few
milliseconds of the notes. The exit report says when pictures at a rate were not made up, and
when the rate stepped down. A game whose every frame takes longer than the rate's period (an `x2`
rate never steps down) has its pictures shown as they come and, while it owes frames, is told to
go on at once, never at the shell's next frame: in 0.15.0 that go waited, and RED with its 120 Hz
mod, its frames a little over 8.3 ms, ran a frame in two of the shell's, its charts at half speed
under music at full speed (2026-11-25; runtime/pc/owed.h, tests/host/test_owed.cpp). Its notes now
fall behind its music only by what the PC can't draw (8.5 ms frames in the rig: 98.5 % of the speed,
50 % before), and the log
says "the game is not keeping its rate". Test switch: `HK_PC_SLOW_PICTURES=@A,B,N` makes each
picture come A ms after its frame's go (Direct3D 8 and 9).

pop'n music 14 (`games/popn14/mods/smooth-notes`, 2026-10-19):
- the play screen computes the song's position from a hardware timer on every frame
  (FUN_01740298, the word at 0x018ff668), draws the notes from it and judges from it: while that
  word changes (from the song's start to its end) the vsync follows the display;
- checked headless at 119.88, 239.76 and 479.52 Hz: a new picture on every vsync (the EE keeps
  up even at 480), the notes where they are at 60 Hz for the same moment of the song, and the
  play case's results identical with its presses at the same moments;
- the animated objects (the characters, the hits' sparks, many effects) go through one update
  (around 0x01736fb4) that adds each object's speed (percent, +0x20) to its frame counter (+8,
  with the remainder at +0xa); reading the speed as 0 between ticks (`between_ticks` on the load
  at 0x01736fbc) holds every object at the cabinet's pace: the characters' counter advances 500
  times in 1,000 vsyncs at 120 Hz, 250 at 240, 125 at 480, and their poses match 60 Hz's at the
  same moments. (Taking the objects' "paused" branch instead skips their drawing: they blink.)
- the rate holds only while the play screen's phase (0x00f898d8, `while_equal`) is 4, the song
  itself: phases 0-3 start it, 5-7 end it (cleared or failed), and the results follow; with the
  clock alone the rate stayed up through a cleared song's ending (2026-10-19, the owner's play:
  the results' animations ran fast and the sound fell behind);
- the HUD's animations (the difficulty name, NORMAL/HYPER/EX...) take their time from the play
  screen's frame counter (0x00f8b63c, +1 at 0x0174ce7c) and others from the vsync routine's
  three counters (0x0172f360): `between_ticks` on each;
- the GREAT/GOOD/BAD text's timer is counted through a pointer (`lw v0, 0(v1); addiu v0, v0, 1;
  slti v1, v0, 21`, at 0x0174dbb8): found with a write watchpoint (PCSX2's memory checks made to
  log without pausing, a change kept out of the tree) on candidates from RAM dumps around a
  judgement. At the cabinet's pace (between_ticks) the text shows 19 vsyncs at 120 Hz against 10
  frames at 60. The same code is in pop'n 9-13 (0x00117850, 0x0011cf80, 0x0011cbf0, 0x0011d248,
  0x0175bdb8), and pop'n 13 and 14 have an effect counter counted the same way (0x01766720,
  0x01758a90). Its timer is a counter in a
  long-lived stack frame (0x01ffea20 in the attract demo), counted through a pointer; not found
  among the increment-and-store sites.

pop'n music 9 to 13 (`games/popn<N>/mods/smooth-notes`, 2026-10-19): the same engine. Their
song clocks were found by the clock function's shape (pop'n 10-13: a pause flag at +0x20, the
timer, a 64-bit subtraction and conversion, the result stored at +0 of the same block; pop'n 9,
an older build, by a RAM search) and checked to move only from a song's start; the objects'
update is the same code in every one (`lh v1, 0x20(sN)` before `addiu a1, zero, 100`), and pop'n
10-13 have the 13-frame effect timer too:

| game | song clock | play phase | objects' speed load | effect timer |
|---|---|---|---|---|
| pop'n 9 | 0x0025a188 | not found | 0x00106ca4 | — |
| pop'n 10 | 0x002fa3e0 | 0x00376090 | 0x001084dc | 0x001163bc |
| pop'n 11 | 0x002ca180 | 0x0034e778 | 0x00108d94 | 0x00116a84 |
| pop'n 12 | 0x002d2488 | 0x0035ad00 | 0x0010847c | 0x00115ccc |
| pop'n 13 | 0x01907fd8 | 0x00fa90e8 | 0x01745a14 | 0x01753350 |
| pop'n 14 | 0x018ff668 | 0x00f898d8 | 0x01736fbc | 0x017448f0 |

The play phase (a halfword the gameplay function switches on: `lh v1, X(gp)` or a `lui` base,
then `sltiu v0, v1, 8`) is 4 while the song plays (checked on each through a play). pop'n 9's
(0x0025a0f8, five states) stays 4 into the results, so its rate follows the clock alone, which
stops with the song (frame 12783 of the play case, its ending and results then at 60).

v0.5 (2026-10-20): the vsync routine's three counters and the HUD's counter in every version:

| game | vsync routine (its +1, +1, -1) | the play screen's counter | its increment |
|---|---|---|---|
| pop'n 9 | 0x00100848 (0x00100854, 0x00100864, 0x00100870) | 0x0025a0f0 (64-bit) | 0x0010bca8 |
| pop'n 10 | 0x00100830 (0x0010083c, 0x0010084c, 0x00100858) | none: the HUD's time is the vsync routine's | — |
| pop'n 11 | 0x00100840 (0x0010084c, 0x0010085c, 0x00100868) | 0x0034e844 | 0x0011bf1c |
| pop'n 12 | 0x00100840 (0x0010084c, 0x0010085c, 0x00100868) | 0x0035add4 | 0x0011c5e8 |
| pop'n 13 | 0x0173dc60 (in v0.4) | 0x00faae1c | 0x0175b0ac |
| pop'n 14 | 0x0172f360 (in v0.4) | 0x00f8b63c | 0x0174ce7c |

Found from two RAM dumps 10 frames apart during a song (`HK_PY_EE_DUMP=8000-8010:FILE`): the
words that grew by exactly 10, then the code that loads, adds 1 to and stores each one (through a
register's `lui`, or gp: 0x0025da70, 0x003776f0, 0x003500f0, 0x0035d0f0 for 9-12, from the
vsync routine's and the phase's accesses). Checked at 119.88 Hz on each: every one of them changes
500 times in 1,000 vsyncs of the song.

Checked on each at 119.88 Hz: the rate on from the song's start, a new picture on every vsync,
the clock at 8.34 ms a vsync; on pop'n 12 an object's frame counter at the cabinet's pace (500
times in 1,000 vsyncs).

pop'n music 15 to 18 on the PC (`games/popn<N>/mods/smooth-notes`, 2026-10-27; each for its newest
program date): the same design as 9-14's, found by the same shapes in all four programs.
- The song's clock is `timeGetTime` from the song's start, divided by a rate (1.0) and kept in
  milliseconds (pop'n 15's 0x43cc50; its main loop takes it `>> 2`, the 4 ms steps it judges in),
  and the play screen's phase is a halfword (the same code in all four) that is the song's while it
  plays: 4 in pop'n 15 and 16, 2 in 17 and 18 (their phases renumbered, stepped with `add`): the rate
  is on while the clock changes and the phase is the song's.
- Held to the cabinet's pace (`between_ticks`, each `+1` made `+0`): every animated object's frame
  (each `add dword [reg(+x)], 1` right after a call of the sprites' draw routine, which draws an
  object at its frame: 11 to 21 places a game, characters, hit effects, the lanes' and judgements'
  animations, on any screen though held only while the rate is on), the play screen's frame
  counter, the frames since the song's start (the RETIRE? wait after the gauge runs out reads it:
  without it a failing guest's stage ended early), the attract demo's length (2000 frames, counted
  down), a counter to 1200 frames, and in pop'n 17 and 18 a set of counters a loop steps by one
  (`add [ebp+esi*4+x], reg`, the register also stepping the loop: the add itself made a 7-byte
  no-op) and a timer to 240 frames beside them, found with a data watchpoint (`HK_PC_WATCH`)
  since they're reached through a pointer.
- How they were found and checked: the game's memory (its globals and heaps: `HK_PC_DUMP`,
  `HK_PC_DUMP_HEAP`; `+N/K`: K pictures in a row from N pictures after the rate comes on) dumped on
  consecutive pictures of a song at 120 Hz: a value held to the cabinet's pace moves on every other
  picture, one still counting the pictures on every one. (A first version compared dumps 10 and 100
  pictures apart, which misses every counter that wraps sooner, an animation's loop: the owner saw
  the characters and effects at 240 Hz's speed.) Checked under Wine at 120 Hz (a 60 Hz display, two
  pictures drawn a frame): pop'n 15 in a credit's song (1,101 values at the cabinet's pace, no game
  counter at the pictures': only times and sound positions move each picture), 16-18 in the attract
  demo's song; the rate on from the song's start to its end; the sound unbroken across the
  switches.

| game | program | song clock | play phase (the song's) | patches |
|---|---|---|---|---|
| pop'n 15 | 2007091800 | 0x00c71008 | 0x00c5bd3c (4) | 25 |
| pop'n 16 | 2008052700 | 0x00d27f78 | 0x00d12c4c (4) | 20 |
| pop'n 17 | 2009022500 | 0x010408f8 | 0x0102b520 (2) | 18 |
| pop'n 18 | 2010040500 | 0x0107c030 | 0x0106699c (2) | 20 |

The last 32-bit PC pop'n (`games/popn28/mods/smooth-notes`, 2026-11-14; the program of 2025092400):
the same song clock as pop'n 15-18 (`timeGetTime` from the song's start over a rate of 1.0, kept in
milliseconds at 0x1099b194 as the play screen reads it), and the play screen's phase a halfword
(0x109927a4) that is 2 while the song plays: the rate is on while both say so, in the attract
demo's song too. Its animations are the AFP library's (`libafp-win32.dll`: every layer the game
draws), moved on each picture by a time the game gives them, a constant of one cabinet frame
(0.016677 s at 0x102abe70, `afp_do_render`'s first argument): `per_picture` makes it the rate's
picture's time. The game's own counters of pictures, held to the cabinet's pace: the play screen's
(0x10de78dc: what blinks on odd pictures, colour cycles), its count from its start (0x1099aebc), the
pictures without a button held (0x10de7950: the stage ends at 1200, 20 s, with a warning at 600), each
player's character's time in its state (0x10999fb0), a 21-picture loop (0x10999f70) and the attract
demo's length (2000 pictures counted down at 0x109ce6f8). Found as pop'n 15-18's were (consecutive
dumps at the rate, the heaps too; data watchpoints for the writers); the animations' time by its
uses: the heaps' words moving each picture at 120 Hz fell from 92 to 38 with it. Checked under Wine
at 80 Hz (what the nested 60 Hz display keeps up with: 80 pictures a second; at 120 the game drew
80): a character's loop 197 frames against 148 at 60 (148 x 80/60 = 197.3), the demo 2,389 frames
against 1,790 at 60.6 Hz (29.9 s and 29.5 s); the notes on the clock; the rate off at the song's
end. Not checked: a real 120 or 240 Hz display (the owner's), judging at the rate.
The "80" was the game's own wait, not the display: before each Present it slept until 2 ms before
16 ms after the last one returned, 10 ms of every frame (runtime/pc/cabinet.c `unlimit_frames`
takes it out since 2026-11-23); since then it draws 120 and 240 pictures a second in the rig, 0.8 ms
each.

beatmania IIDX 16 EMPRESS on the PC (`games/iidx16/mods/high-frame-rate`, 2026-11-09; the program of
2009072200): a game that counts everything in frames, its song's position too, so the clock-following
design above doesn't fit. Its charts are milliseconds converted to frames as a song loads (0x489300,
with the frame the monitor check gives: 16.6528 ms for VGA, 16.6806 for S-VIDEO, kept in 0x2951764),
and the scroll's speed is figured from the same frame (0x4879f0, 0x4892c0). The mod halves both
frames: the charts are counted in half frames, and the game runs at exactly twice its rate
(`hz = "x2"`, 120.07 or 119.87 Hz) while the chart's position (0x029393b0) moves, in a song and in the
attract demo, so its notes move twice as often at the same speed, in step with its music.
- What the chart code counts in its frames, doubled: a note missed 15 frames late (31 half frames:
  16 frames' worth, less one), drawn 4 frames past its time, the lanes' coming notes 21 frames
  ahead, a note let go 60 frames late, the longest chart (18,000 frames), the turntable's move
  (measured over 2 frames, 4 now) and its turning back (4 frames, 8), and a failed stage's end
  (153 frames of the chart's position after the failure: its STAGE FAILED shutter closed in half
  the time without it).
- The judging: every window is the game's own, in its frames (the chart's, PGREAT's distance 0 or
  1, the turntable's frame). HIRAKU's DLL sees the halved frame in the mod's patch
  (runtime/pc/cabinet.c `chart_frame`, `hk_chart_scale`) and, around the game's judging, takes each
  lane's distance back to whole frames (the frame it falls in; runtime/pc/press.c, the same place
  as `--press-time`), so each window is as long in time as on the cabinet. hiraku-pc still hears the
  monitor check's frame (the frame given doubled).
- Held to the cabinet's pace (`between_ticks`): the engine's animated objects (each drawn at its
  frame, then stepped: 0x405642), the effects' objects (judgements, combo), the keys' bombs, beams
  and presses, the turntables' pictures, the play and demo screens' frame counters and fades, a
  lamp's blink, a background effect, and the timers beside them: found by dumps of four pictures
  in a row at 120 Hz in a song and in the demo (`HK_PC_DUMP`, `HK_PC_DUMP_HEAP`) and data
  watchpoints (`HK_PC_WATCH`): the demo ends when its animated object reaches its end (0x46a6ec),
  which had it end in 18 to 21 seconds of its 35.
- Not for a song longer than 4 minutes 32 seconds: the notes' times are 16-bit (32,767 half frames).
- Checked under Wine (a 60 Hz nested display, two pictures a frame), against the same song at 60 Hz
  with the same presses at the same moments: a new picture every frame, the bar lines 1.6 pixels a
  frame where they move 3.2, at the same height at the same moment of the song (2 to 5 pixels: the
  two frames before the rate comes on); the stage failed at the same moment (88.6 s into the
  chart), with the same judgements to within a press or two (GOOD 6/4, BAD 11/11, POOR 75/76:
  windows of half the length would have halved them); the movies in time. Then played by the
  owner on a 240 Hz display (2026-11-09, smooth motion on as well): nothing found wrong.

beatmania IIDX 15 DJ TROOPERS on the PC (`games/iidx15/mods/high-frame-rate`, 2026-11-10; the program
of 2008031100) is EMPRESS's engine, done the same way: its charts are converted as they load at
0x47c750 (the frame in 0x29c53f4), its position is 0x029ad048, and most of its places were found from
EMPRESS's by the code around them, the rest by what they count. The rate is on in a song and in the
attract demo (a HOW TO PLAY lesson that is a chart on autoplay). One counter EMPRESS's notes don't
have: the cabinet's idle timer (0x27adf70, frames without a key or the turntable touched: a song
ends after 40 s of it, a warning at 28 s) is held to the cabinet's pace, or an idle song ended
after 20 s. Checked under Wine against the same song at 60 Hz: the same notes, bar lines, movie
and gauge at the same moment; a song played to its end in 6,766 frames at both rates; an idle song
ended at the same moment (2,555 and 2,557 frames); the judging windows the same in both
(0x298d8e0: ±2, ±7, ±15 frames for the keys); the demo the same length and combos. Then played by
the owner on a 240 Hz display (2026-11-10, the check's 59.95 Hz frame: 119.87 Hz): nothing found wrong.

beatmania IIDX 9th style to GOLD on the PC (`games/iidx9` to `iidx14/mods/high-frame-rate`, 2026-11-14;
the programs 9th style JAH, 10th style JAE, RED JAD, HAPPY SKY JAD, DistorteD JAG, GOLD 2007072301)
count their charts in frames: an event's time in a chart file (`sd_data/NNNN/NNNN.1`) is a frame
number, not milliseconds as from DJ TROOPERS on. Their mods have the charts read with every time
doubled instead of halving a frame: `chart_times = 2` in the `[[rate]]` table has HIRAKU's DLL
give the game, for each chart file it opens, a copy with its events' times doubled (made in the
save folder's `charts-x2` once, about 40 MB for GOLD's 464 songs). Each game's notes move down by a step a frame worked out from the BPM
(its scroll ring's speed): halved, so they move as far a second; what the chart code counts in
frames is doubled (a note looked for 60 frames late, let go 60 after, drawn 4 after; a failed
stage's end; the turntable's samples; the gauge graph's every 32 frames; the longest chart,
10,800 frames, past which the chart code doesn't look for its end); and the screens' counters,
lamps, lanes' beams and the ticker are held to the cabinet's pace. A note's time is kept in 16
bits; the longest chart of the six (8,637 frames) fits doubled, so no song is too long. The
judging goes through HIRAKU's DLL as EMPRESS's does (the lanes' distances taken back to whole
cabinet frames). Where a change needed more bytes than an instruction had (a window's late edge
doubled, a 122-frame end past its byte), the instruction calls a few bytes written in the padding
after a routine. Checked under Wine against the same runs at 60 Hz: GOLD's song left untouched
lasted the same to the frame (18,240 to 25,300) and ended with the same 70 POORs, FAILED, and the
same gauge graph; the attract demos of GOLD, DistorteD and 10th style the same length to the
frame (2,790, 2,070 and 3,390 frames), the next one starting at the same frame; RED's played
song failed at the same point with the same judgements to within a few notes (99 against 103
judged, nearly all POOR); 9th style's played song the same length (7,110 and 7,140
frames, a snapshot apart); the notes, bar lines and movie the same at the same moment in HAPPY SKY,
10th and 9th style. Before the screens' counters were held, the demos ended early (RED's at
1,630 frames of 2,620). Not yet played on a 240 Hz display, nor judged with real presses.

The Firebeat pop'n music (4-8) are another case (checked on pop'n 4, 2026-10-19, with the
Firebeat core's frame period halved by hand): the attract demo's song lasts the same number of
frames at twice the rate (about 2,400 at both), so its play goes by frames, not by a clock, and
so does DJ Main's pop'n music 1. A faster vsync would only make them faster: on those cores the
display's extra refreshes get in-between pictures instead (`--smooth-motion`, docs/SMOOTH.md),
for every game on them, with no mod.

Only the Python, DJ Main and PC (32-bit) cores change their rate so far; elsewhere `[[rate]]` says so in the
log and does nothing.

## Messages from outside the game (`[[messages]]`)

A mod's script can be given messages from a source HIRAKU has built in: **Twitch's chat**, and
**other programs on this PC** (below: anything that can send an HTTP POST to 127.0.0.1, for the
chats HIRAKU can't read itself: TikTok Live's, YouTube's, Discord's...). The mod asks for a source in its `mod.toml`; HIRAKU does the
networking itself, on a thread of its own, only while a loaded mod asks, and hands each message to
the script's `on_message(m)` (above, "Scripts") on the machine's thread. Scripts get no socket and
no way to send anything: the sandbox stays as it is.

```toml
requires = ["script", "messages"]
script = "mod.lua"

[[messages]]
source = "twitch"               # the only source for now
channel = "setting:channel"     # a text setting's value (the player types it), or a name: "somechannel"
```

- **Nothing runs unless a mod asks.** With no `[[messages]]` in the mods loaded, no thread is
  started and no socket opened; the scripts' frame doesn't look at the feed. A source asked by
  two mods is read once, each mod's script gets its messages.
- **A channel that can't be one** (empty, or not a Twitch login name: 1-25 letters, digits and
  `_`) means no messages and one line in the log ("mods: Twitch chat: no twitch messages: no channel
  given (its setting 'channel')"); the game and the mod go on. A name no channel has: Twitch's
  server says nothing back, so after 20 seconds the log says "not joined after 20 s: no such
  channel?", once; the connection stays open, idle.
- **The feed** keeps the newest 64 messages waiting; older ones are dropped (counted). Each frame
  the listening scripts get up to 16. At exit the log has each source's counts (connections, lines,
  chat messages, lines too long, lines not understood) and the feed's.
- **Untrusted text, made plain**: what a script gets is valid UTF-8 (a broken sequence becomes
  U+FFFD), without control characters (tab and line ends become spaces), without the characters
  that turn text's direction or join it unseen (U+200B-U+200F, U+202A-U+202E, U+2060-U+206F,
  U+FEFF), spaces run together, the text cut to 500 characters and the author's name to 40 (with
  an ellipsis). A message is only ever text to draw: nothing in it reaches anything else.
- **Never the game's time**: the reading thread never waits on the game, and the game never waits
  on it (the frame takes what is waiting, under a lock held for a copy). A run with messages isn't
  reproducible from its input script, of course: what comes depends on the chat.

**Twitch**, as HIRAKU reads it: its IRC chat server, `irc.chat.twitch.tv`, on the **plain-text
port 6667**. HIRAKU links no TLS library, so the encrypted port (6697) isn't used: what goes over
the wire is the public chat of a public channel, readable by anyone, and what HIRAKU sends is the
channel's name and an anonymous reader's nickname, no password. It logs in as `justinfan` and a
number (an anonymous, read-only reader: it can't send, and nothing of the player's account is
used), asks for the message tags (the display name and colour), joins `#<channel>`, answers the
server's PINGs, and reads. A line longer than 8 KB is dropped. When the connection breaks, the
server asks (`RECONNECT`) or nothing is heard for six minutes, it connects again after 1 second,
then 2, 4... up to a minute between tries, short again once a connection has held a minute. At
exit it stops at once (a name lookup still running is left to end on its own). Twitch's own
developer documentation now describes only logins with an account's token; the anonymous login
is what read-only chat readers use, and Twitch may change it: the log says what the server
answered when it refuses one.

**Privacy**: with such a mod on, the PC connects to Twitch's chat server while the game runs and
tells it which channel to read; nothing else (no account, no name, nothing typed) is sent, and
nothing is written to the chat. The channel's name is in the run's log. The launcher's **Mods…**
says, under a mod that reads Twitch chat, which channel it reads.

For tests, `HK_TWITCH_SERVER=HOST:PORT` points the source at another server (a made-up one on
this PC: `tests/mods/test_mod_messages.cpp` has one).

### Messages from other programs on this PC (`source = "local"`)

Chats HIRAKU can't read itself (TikTok Live's, YouTube's, a Discord channel's...) can be sent in
by any program on the same PC that can send an HTTP POST: HIRAKU listens on **127.0.0.1 only**
(never another network interface), on a port the mod declares, and hands each message to the same
`on_message` as Twitch's (a mod may have both sources).

```toml
[[messages]]
source = "local"
port = "setting:port"         # a number from 1024 to 65535, or a number setting's
token = "setting:token"       # (optional) a text setting: when the player sets one, a request needs it
when = "local=1"              # (optional, any [[messages]]) read only while a setting has that value at start
```

The request: `POST /messages`, a `Content-Length`, and a JSON body: one message, or a list of up
to 50:

```json
{"author": "Made Up Name", "text": "hello from the stream", "colour": "#1E90FF", "service": "tiktok", "action": false}
```

`author` and `text` are needed (strings); `colour` (or `color`, `#RRGGBB`), `action` (true for a
`/me`-like line) and `service` (a short word, a-z 0-9 _ -, 16 at most; folded to lower case) are
optional. The script gets `m.source = "local"`, `m.channel = ""` and `m.service` (nil when none
was given), and the same plain text as Twitch's (above). For example, with the chat mod's default
port:

```
curl -X POST http://127.0.0.1:47800/messages -H 'Content-Type: application/json' \
     -d '{"author": "Made Up Name", "text": "hello", "service": "tiktok"}'
```

Nothing but a status comes back (`204` taken; `400` not JSON or not a message, `401` a token asked
and not given as `Authorization: Bearer TOKEN`, `403` a web page's request, `404` another path,
`405` another method, `411` no Content-Length, `413` over 16 KB or 50 messages, `429` over 20
requests a second), with no body, and the connection is closed. The rest is refused too:
a request carrying an `Origin` header (a web page open in a browser on this PC: browsers always
send one with a POST, and HIRAKU sends no CORS answer), a `Host` that isn't 127.0.0.1 or localhost
(a web page's name pointed at this PC), a request not whole within 2 seconds (dropped, no
answer). Message text never goes in the URL. A port another program already has: one line in the
log ("messages: local: can't listen on 127.0.0.1:47800 ...") and in the counts at exit; the game
and the mod go on without it. Only one request is read at a time.

## Text in any language (`:font_text`)

The 8x8 font of `:text` has ASCII only. `:font_text`, `:font_width` and `:font_wrap` (above,
"Drawing") draw UTF-8 text in real fonts, as the game menu and the boxes over the game do: a game
has no font engine of its own, so the launcher draws the characters with this PC's fonts and hands
them over as a file (`runtime/menu/font.h`). For scripts it is one size (32 pixels) of
Latin with its accents, Greek, Cyrillic, punctuation, symbols and arrows, Japanese (kana and the
CJK ideographs, which Chinese shares) and Korean, some 35,000 characters, about 31 MB, drawn once
(two seconds or so) into `<saves>/cache/script-font.hkmf` the first time a game is started with a
mod whose `requires` lists `fonts`, and again when the launcher's font changes; a game started
with such a mod is given it (`HK_SCRIPT_FONT`), and one started on its own finds it there.
`hiraku --script-font FILE` draws it into FILE (for a command line run: `HK_SCRIPT_FONT=FILE`).
Each character is scaled from its 32 pixels to the height asked (each pixel the mean of the
area under it; larger, between its four nearest): sharp from about 10 pixels up.

Where a character comes from, in order: the scripts' font; else the boxes' font (HIRAKU's
interface's own, when the launcher started the game: ASCII, the interface language's
characters); else **a hollow box** as wide as a narrow letter: emoji (none is drawn), and a
character this PC's fonts don't have (a CJK character with no CJK font installed draws as a
blank). With **no font at all** (a game started on its own before the launcher ever made the
file, or no window): the 8x8 font stands in, `?` for anything not ASCII, at the whole times of 8
nearest the height; `w.fonts` says which. Texts drawn again as they were cost nothing more (their
pictures are kept, as `:text`'s).

## Where an overlay may sit (`[[overlay_area]]` in game.toml)

A mod that draws over the game while a song plays has to know where that hides nothing the player
needs. Each game declares it once, in its `games/<id>/game.toml`, as fractions of its picture (so
the same at any window size or picture mode), the first the one a mod should prefer:

```toml
[[overlay_area]]
name = "movie"      # (optional) what it is
x = 0.27            # left, top, width and height, 0 to 1 of the game's picture
y = 0.0
w = 0.46
h = 0.66
screen = "song"     # (optional) only on this screen (below), or a list: ["select", "result"]
```

Up to 24 tables, each inside the picture (`x + w` and `y + h` at most 1). The shell reads them at
start; a table it can't use is said in the log ("games/iidx16/game.toml:61: [[overlay_area]] ...")
and the game has none. Scripts get them as `w.areas` (in the window's pixels, after the picture
mode has placed the picture) and `g.areas` (in the game's), with the window's bars beside the
picture after them. To declare one: a picture of the game while a song plays (an input script's
snapshots: `--snap-every` with one of `oracle/scripts/*-play.his`), the rectangle that shows only
the movie or background (between IIDX's lane fields, beside pop'n music's), kept clear of the
judgement, combo, gauge and message boxes; and for a game with two players' sides, the part that
stays free when both play, or a name that says whose side it is.

Declared so far (2026-12-02), each screen's from pictures of it and the screens' words checked
frame by frame through a play script:

| game | screens told apart | in a song | elsewhere |
|---|---|---|---|
| `iidx16` (PC) | song, select, result, mode, entry (a scene word of its globals) | the movie, top two thirds | the select: under the difficulties; the results: between the panels; the play mode: bottom left; else the top right |
| `bmiidx8` (Twinkle) | song, select, result, title (a scene word) | the movie, top two thirds | the results: over the mascot between the counts; the title's options: the left side; else the top right (the select's line of instructions) |
| `bm3` (Firebeat) | song, select, mode (a scene byte) | the movie above the message box | the selects' name picture, top right; else the same place |
| `bm3final` (Firebeat) | song (its two clocks, as [smooth]'s), select, mode (a word of the game's) | none declared yet | none declared yet |
| `bm1stmix` (DJ Main) | song (its clock) only | the movie above the gauge | the top band (the sound select's heading) |
| `ddr2m` (System 573) | song, select, result, mode (a scene halfword) | the right side beside the dancer (player 2's arrows when two play) | the top band (each screen's heading) |
| `popn14` (Konami Python) | song, select (a scene byte) | the characters' panels either side of the lanes | the top band (each screen's heading) |

The other games share these layouts and often these words by family (beatmania's DJ Main and
Firebeat sets, IIDX's Twinkle and PC games, pop'n music 9-14, DDR's mixes...), but each needs its
own look before it gets one: a mix can move its gauge, its movie or its words.

### Which screen the game is on (`[[screen]]` in game.toml)

A place that hides nothing during a song may hide the song list on the music select. So a game can
also say which screen it is on, from a word of its memory, and give each screen its own areas:

```toml
[[screen]]
name = "song"           # letters, digits, _ and -: "song", "select", "result", "title"...
address = 0x80100197    # the word, at the program's own address (as [smooth]'s)
size = 1                # 1, 2 or 4 bytes (default 4), in the machine's own byte order
value = 5               # it holds this; or values = [5, 6]; or min = / max =
# mask = 0x0f           # (optional) only these bits
# changing = true       # in place of a value: it changed within the last 8 frames (a song's clock)

[[screen]]
name = "select"
address = 0x80100197
size = 1
value = 3
```

Up to 16 tables; two of one name are one screen (either holding). Each frame the shell reads the
words (nothing is written, and only while a mod's script is loaded) and the first table that holds
is the screen; a new one counts after it has held for 3 frames running (a word passing through a
value on its way doesn't make the place jump). On the PC games the words are copied out of the
game's process each picture, at the program's own addresses wherever Windows put it (as a
`[[rate]]`'s, up to 8 words with those); a word must be in the program's image, not in memory it
allocates. A table that can't be used, or an area naming a screen no `[[screen]]` declares, is
said in the log, and the game then has neither screens nor areas.

**What a script sees**, in `draw_game`/`draw_window` and from `hk.screen()` (no capability needed,
so a mod for every game has it too):

| the game declares | `w.screen`, `hk.screen()` | `w.areas`, `g.areas` |
|---|---|---|
| no `[[screen]]` | nil | the areas without `screen` (an area with one isn't given) |
| screens, one holds | its name | that screen's areas; when it has none: the areas without `screen` |
| screens, none holds (yet) | nil | the areas without `screen` |

and in the window, the bars beside the picture after them as before. So the areas without a
`screen` are the game's "anywhere else" places: they should be harmless on every screen the
`[[screen]]`s don't tell apart. The areas table changes as the screen does (a script that keeps
something per area sees new `x`/`y`/`w`/`h` then).

To find a screen's word: an input script (`oracle/scripts/*-play.his`) with `from 0 every 240
dump ram FROM TO` dumps the machine's memory through the game; a word that keeps one value through
each screen and a different one on each (a game's own "scene" number, often) is the one; a song can
also be told by its clock (`changing = true`: what `[smooth]`'s while_changing reads). Then check it
frame by frame (`from 0 every 10 dump w ADDR ADDR+4` with the snapshots).

## Twitch chat (`games/all/mods/twitch-chat`)

A mod for every game (above, "Mods for every game"), off until ticked: a Twitch channel's chat
over the game while you play, its newest lines in a dim box, each author's name in the colour
Twitch gives it (lifted towards white where it would be too dark to read on the box; a name with
none gets one of Twitch's own defaults, by the name), the text in white (a `/me` all in the name's
colour), long lines wrapped, the last one cut with an ellipsis when a message has more lines than
there is room for. Japanese, accents and the other alphabets show in the scripts' font (above);
emoji as hollow boxes.

Where: in the bars beside the picture when the window has one wide enough (a 4:3 game on a wide
screen), else in the game's declared area for the screen it is on (`w.areas`: above, "Which
screen the game is on"; the largest of them), at its bottom; it moves when the screen changes (the
song's place in a song, the music select's beside the song list, the heading elsewhere), never
hidden. In a game with no area declared, by the setting below, in a corner or **nowhere** (the
default: the chat shows only where the game says it hides nothing).

Whole messages only: the newest messages that fit in the lines there is room for, each with its
name; an older one that doesn't fit whole is left out, never shown as its tail without its name;
a newest one longer than all the lines shows its first lines, the last ending with an ellipsis.

Messages from other programs (below the Twitch ones, "Messages from other programs on this PC"):
with **Messages from other programs** on, the mod listens on 127.0.0.1 at **Their port** (47800 by
default), with **Their token** if one is set; their lines show as the chat's, the service a
sending program names before the name, dim (`[tiktok] Name: text`). Off by default: then nothing
listens.

| setting | |
|---|---|
| Channel | the channel's name (its login name: letters, digits, `_`) |
| Lines | the newest lines shown, 1-12 (6) |
| Seconds a line stays | 5-300 (30), by the machine's clock |
| Text size | Small, Medium, Large (10, 13, 17 pixels on a 360-line window, larger with the window) |
| Where | bars beside the picture, else the game's area; or the game's area only |
| In a game with no free area declared | Nothing, or a corner |
| Chat shown | F1 shows or hides it while playing |
| Messages from other programs | off (default) or on: listen on 127.0.0.1 for other programs' messages |
| Their port (127.0.0.1) | 1024-65535 (47800) |
| Their token (optional) | letters, digits, `_` and `-`: when set, a request needs `Authorization: Bearer TOKEN` |

What it costs (measured on IIDX EMPRESS in an 853x480 window, a message every 3 seconds, six
lines shown, 25,800 frames): `on_message` 5 us a message; `draw_window` 40 us a frame on average
(99 % under 0.11 ms, the longest 0.7 ms: a new message's lines wrapped and drawn the first time;
then kept, its pictures not even sent again); the window's layer of it 0.0 ms. Without the mod,
or with it and no channel set: nothing (no thread, no socket, the feed never looked at).

What shows where: the chat is drawn in the window's layer (`draw_window`), so it is in the window
(and in a stream that captures the window), **not** in F5's screenshots, F6's recordings or
`--record`'s, which are the game's own picture, nor in a run's snapshots and digests.

## The game's volume (`hk.volume`, `hk.level`)

A script can adjust the game's output level, in dB: `hk.volume(-6)` (with `volume` in `requires`).
Each mod's adjustment is held to -24..+6 dB and the mods' are summed (held to -24..+6 again); a
mod's counts until it sets another, and goes when its script is stopped or the game ends. The
window plays it on the whole of the game's sound, whichever core: it multiplies the sound with the
player's own volume (`--volume`) and the game's level (`--even-volume`), its gain going to a new
adjustment in a straight line over 30 ms, so that a change never clicks. Like the player's volume,
it is **not** in recordings (F6, `--record`), `--wav`, digests or snapshots: those keep the game's
own sound, as they keep its own picture. A run without a window has no volume stage (`hk.volume`
changes nothing there).

Above 0 dB: the sound is held to full scale after the volumes, so a raise can clip a song whose
peaks are already near full scale (several cores' masters are hot: the System 573's, Twinkle's).
`hk.level` counts the samples held so. Keep a table's values at 0 or below where it can be: bring
the loud songs down to the quiet ones rather than the quiet ones up.

`hk.level()` measures the game's own mix as it comes to the window, before any volume: the peak and
the mean level (RMS) in dBFS since the last call, the seconds that covers, and the samples held at
full scale after the volumes. The first call starts the measuring (nil); a call with nothing new
gives nil. It costs a comparison and a multiply-add a sample, only while a script reads it.

For measuring a level by ear or by tool, `HK_WINDOW_WAV=FILE` (a test switch) writes the sound as it
goes to the device, after the volumes and the clamp, into a WAV file (32-bit float stereo).

### The sound's parts: `hk.volume(db, "music")`, `hk.volume(db, "se")`

A core that can tell its sound's parts apart says `volume-parts` (`--mod-api`, `hk.has`). There a
script can set two parts apart: `hk.volume(-12, "music")`, `hk.volume(-6, "se")`;
`hk.volume(nil, "music")` reads a part's, and each call gives the part's adjustment back. The rules
are the whole's: each mod's held to -24..+6 dB, the mods' summed and held again, a mod's counting
until it sets another and going when its script is stopped or the game ends; a change goes in a
straight line over 30 ms. The parts and the whole multiply: `hk.volume(-6)` with
`hk.volume(-6, "music")` is -12 dB on the music.

Today the Firebeat games with the sound board have parts: beatmania III and its later versions,
pop'n music 4 to 8, pop'n music Animelo 1 and 2 and Mickey Tunes (not Keyboardmania or
ParaParaParadise, whose sound is elsewhere):

- `"music"`: what the board plays from its disk as it goes: a song's preview on the sound select, a
  song's backing track. (The board tells them by how the sound program starts their voices, a loop
  longer than the voice: the ring it refills from the disk while it plays.)
- `"se"`: every other voice: the system sounds (cursor, decide, coin), **the keys' sounds**, and the
  menus' own music where it is loaded whole and played (the title, attract and demo music, the mode
  select's and results' loops). Those are "se" here, not "music".

So in a song, `"se"` holds the keys' sounds with the system sounds, and `"music"` the backing track
only: a mod that wants a song's balance kept (keys against backing) uses the whole-output form
during a song, `hk.volume(db)`, and the parts on the selects.

Unlike the whole's, a part's adjustment is made **in the core's own mix**: it is in recordings (F6,
`--record`), `--wav`, digests and what `hk.level` measures, and the game's own spectrum display
(beatmania III) sees it. The core reads the adjustments at its next block of sound, so a script's
call lands at the same machine time in every run: the same mod and input script give the same
sound, with or without a window. With both parts at 0 dB the board's sound is what it is without
them, to the bit.

A mod that should also run on cores without parts lists only `volume` and asks:

```lua
if hk.has("volume-parts") then hk.volume(-12, "music")
else hk.volume(-12) end   -- (no parts here: the whole)
```

Listing `volume-parts` in `requires` instead makes the mod load only where the core has it.
Ask one way or the other before the first two-argument call: HIRAKU 0.17.0 and before have no
parts, their `hk.volume` doesn't look at a second argument and sets the whole (their `hk.has` says
false, and they refuse a mod whose `requires` lists `volume-parts`).

### The game's sound level (`[sound]` in mod.toml)

`--even-volume` (on by default; docs/PLAY.md, "Sound levels") plays each game at about one loudness:
a trim for its machine's family, or the game's own `[sound] level_db` in its game.toml, measured
from its songs. A mod that changes how loud the game makes its sound (a mode of the game's with
another mix: the 64-bit PC IIDX's older cabinet's mode, `games/iidx33/mods/older-cabinet`, is 15 dB
louder than its standard mode, and has `level_db = -1` for the game's +14) says so the same way,
with no script:

```toml
[sound]
level_db = 1     # dB, -20 to 20: the level for the game's songs as it makes them with this mod
```

While the mod is on its level is used in place of the game's (or its family's); the run log says
so and names the mod's file: `audio: level evened out: +1.0 dB with the mod "..." (games/<id>/mods/
<folder>/mod.toml:N [sound] level_db, in place of this game's own +14.0 dB)`. When several mods
have one, the first in the mods' list wins, as its patches do (the list is laid on from its last
mod to its first), and each one left out has a line of its own. `when = "SETTING=VALUE"` chooses it
as any table (below, "Files and patches chosen by a setting"). `[sound]` is the one plain table a
mod.toml has, once at the most, with `level_db` (and `when`) only; a mod for every game (game = "*")
has none. With `--even-volume off` neither the game's level nor a mod's is used. Measure it as the
game's own: the core's sound (`--wav`) of the same song with the mod and without, in LUFS (ffmpeg's
`ebur128` filter), and set it so the mod's songs land where the game's do after its own level.
HIRAKU 0.16.1 and before refuse a mod with `[sound]` ("only [[patch]], ... tables").

### Words a game shows its mods (`[[word]]` in game.toml)

A game can show its mods some words of its memory, read-only and by name, as `hk.word(name)` (no
capability needed: a mod for every game reads them too):

```toml
[[word]]
name = "song"           # letters, digits, _ and -
address = 0x8011bc0e    # as the program has it ([[screen]]'s rule for the PC games)
size = 2                # 1, 2 or 4 bytes (default 4), in the machine's own byte order
# mask = 0x0fff         # (optional) only these bits
# max = 255             # (optional) a value above it isn't one: nil (a word that holds something
                        #   else for a moment, as THE FINAL's as a song is chosen)
```

Two names are **well-known**, the same meaning in every game that declares them:

- `song`: the number of the song being played, the game's own numbering (read it while the
  `[[screen]]` "song" holds: elsewhere it may hold the last song, the cursor's or nothing);
- `cursor_song`: the number of the song under the music select's cursor.

Any other name is the game's own. Up to 16 tables. On the PC games the words are copied out of the
game's process each picture with the `[[screen]]`s' and the `[[rate]]`s' (8 words in all; past them,
the first 8 are copied and the log says so: a game with a screen word and the two song words uses 2,
being one address for both, or 3).

Declared (2026-12-03), each found by moving the select's cursor in a scripted run and checked over
a whole play:

| game | `song` / `cursor_song` |
|---|---|
| `ddr2m` | one halfword for both: the song under the cursor, which stays the song's through its play |
| `iidx16` | none yet: in a run moving the cursor, no word of the program's image held a song's number through the select and the song (what moved with the song is a pointer to its record, in memory the game allocates, which a `[[word]]` can't follow) |
| `popn14` | none yet: one run searched, no word held the song's number through the select and the song |
| `bm3final` | one word for both: the sound select's cursor as its **place in the list** (0 the practice stage, 1 the song under it...), which stays the song's through its play; checked in the kobako mode with the cursor moved one to three places and two songs played. It is a place in the list as that mode shows it, not an index of the game's music table (none was found that holds through the select and the song); the other modes not checked |
| `bm3`, `bm3core`, `bm36th`, `bm37th` | not the same words as THE FINAL's (checked: one run each); not searched further |
| `bm1stmix`, `bmiidx8` | not searched yet |

### A mod's files (`hk.file`)

`hk.file(name)` (with `files` in `requires`) reads a text file of the mod's: first the player's,
in a folder beside the mod's settings (`<saves>/mod-settings/<game>/<mod folder>/`, a mod for every
game's in `<saves>/mod-settings/all/<mod folder>/`), else the mod's own folder's. A plain name only
(letters, digits, `_`, `-` and `.`; no folders), 256 KB at most, text (no zero byte); nil when
neither place has it. Nothing is ever written: a script has no way to write a file.

## Song volume (`games/all/mods/song-volume`)

A mod for every game, off until ticked: each song played at the level a table gives it, during
the song (the game's `[[screen]]` "song" and `[[word]]` "song") and, with **On the music select
too**, on the select for the song under the cursor (`cursor_song`); everywhere else the game's
sound is left as it is (0 dB). Where the game's word reads as none for a moment on those screens
(above its `max`), the adjustment stays as it was rather than dropping to 0. A game needs those words for it (above: `ddr2m` and `bm3final` for
now); in any other the log says so once and nothing changes. The numbers a table uses are the
game's `song` word's: the measuring mode's log lines give them ("measure: song 2: ..."), so a
table is best made by playing each song once with measuring on.

The table: a text file named after the game's id (`iidx16.txt`), in the player's folder for the
mod (`<saves>/mod-settings/all/song-volume/`; the launcher's **Mods… > Open the mods folder**
is the mods' folder, the settings' is beside it), one song a line, its number and its adjustment in
dB (-24 to +6), `#` for comments; a song not listed plays as it is. `example.txt` in the mod's
folder shows the form, with made-up numbers. No table comes with HIRAKU.

To make one, measure: with **Measure each song (to the log)** on, each song played (by the player,
the game's own demo or an input script) gives a line in the run's log as it ends:

```
mods: Song volume: measure: song 16: peak -0.4 dBFS, mean -14.2 dBFS over 95 s (the game's own mix, before any volume)
```

Bring each song to the quietest one's mean (or to a level you choose): the table's value is that
mean less the song's (for example, a song at -11.0 dBFS where the quietest is -15.5: -4.5). Peaks
over -1 dBFS and a positive value clip: prefer lowering. The measure is the game's own mix, the same
whatever volume, so it can be taken with the table in use.

## Credits at start (`games/all/mods/credits-at-start`)

A mod for every game, off until ticked: a cabinet without free play comes up with its credits in,
rather than the operator pressing the coin switch 99 times. Each time the game starts, once it has
read its controls (`hk.controls_read()`) and then **Seconds to wait once the game reads its coin
slot** (default 10), it presses "Coin 1" (`hk.press`) **Credits at start** (0-99, default 99) times
**Coins a credit costs** (1-10, default 1: set it as the game's own test-mode setting is), one coin
every 20 frames (99 coins: about 17 s at 120 frames a second), then nothing more for that run. The
coins come on the start-up screens, minutes before anyone could reach a stage; a game started again
gets them again. Settings are kept once for all games (`<saves>/mod-settings/all/`).

Where the core can't say when the game reads its controls (the emulated machines: see "Pressing the
game's controls") it gives nothing and says so in the log; a game without a "Coin 1" control gets
nothing either (the log's "unknown input"). On the 64-bit PC beatmania IIDX (checked 2026-12-07 in
the test rig, the older cabinet's board): the game counts coins from the board's count as it first
reads it (coins put in before were lost, those during the rest of its start-up kept), shows them as
CREDIT at the bottom right, and holds 99 at most (110 coins showed 99), so the default can't go
over; a coin put in while the mod's are coming adds to them. Its credits don't outlive the game:
started again after ending with 99, it showed 0, so each start's coins can't add up past 99.
The operator's coins-a-credit setting isn't read by the mod: set its own to match.

## beatmania III's turntable (`games/bm3final/mods/iidx-turntable`)

The Final judges a scratch from the turntable's moves over the last 8 frames (issue 15, 2026-11-15:
the function at 0x80042fd8). Each frame's move goes into a ring of 8 (0x80255d40, 32 bytes a
player, its index at 0x80255d80) and the ring is summed. With no scratch going on, a frame's move
of more than 4 counts starts one; during one, the sum turned the other way by more than 16 starts
another; the scratch ends when the sum is 0, 8 frames after the turntable stops. Until then a
second scratch the same way doesn't count, and a quick turn back and forth sums to nothing and only
ends it: fast scratching (VOIDDD's start) falls through. The mod makes the ring 2 frames (its
index `mod 2`, the sum over 2 entries) and the turn back 4 counts, as beatmania IIDX's turntable
feels. Checked in a scripted stage, the scratch state read each frame: three flicks 5 frames apart
were one scratch for 18 frames, now three of 2; a flick, one back and one forward 2 frames apart
were a scratch that ended at the turn back, now three. Not checked on real hardware or by ear.

## beatmania III's floppy disk after every stage (`games/bm3final/mods/save-every-stage`)

THE FINAL (program HIKARU.EXE of GCC01-JC) writes a player's floppy disk once a credit, after the
name entry, under a box (FD WRITING, FD OK) that holds the game until it's done: a credit that
never gets there (a long session, the power cut, a mod that keeps the stages coming) leaves nothing
on the disk. After each stage's result screen the game brings the player's data in memory up to
date; this mod, off until ticked, asks for the save right then too. `[[patch]]`s only: a few calls
of the game's pointed at code of the mod's own (no game code in the mod), for that program only.

- **When:** after the data update of each stage but the last (the game saves after the last one
  itself), in kobako and shikomi and in the third loop with a sound select before each stage (the
  mode select's mode 3, not one of the three it shows at first); only when the credit has a disk,
  its player played the stage and no load or save is under way. The save then runs during the
  sound select (or the CONTINUE screen after a failed stage), with no box. A song chosen before it
  has ended loads once it has: the screen stays dark after the choice (the select's own fade out)
  until then, 30 s at most. The text score sheet's player count is kept at the request: on the way
  to CONTINUE the game clears the players for a moment, and the sheet would be named for 0 players.
- **The scrambling:** the game's file (`BM35.DAT`) is scrambled with the game's one random number
  generator, seeded again before each number drawn. The kernel switches threads at interrupts and
  the floppy thread also gives the processor up every 64 bytes, right after a seed and before the
  next draw, so in the background the game's own threads drew and seeded the generator in between
  and the file came out unreadable (DATA ERROR (3) at the next load). The mod makes each of the
  save's draws one system call of its own, which the kernel runs with interrupts off: the
  generator's state put aside, seeded with the seed the save asked for, the number drawn, the state
  put back. The numbers are the ones the game's own save draws, and the game's random numbers are
  left as they were (the game's save at the end of the credit no longer seeds them from the clock
  either).
- **Memory:** the mod's code at 0x80002bc0-0x80002e13 and its data at 0x80002e20-0x80002f13, which
  the program leaves unused, after iidx-1p-side's code (which ends at 0x80002bb4); iidx-turntable
  patches only its own function.
- **Left out:** tsunagi (its stages follow each other with no sound select between them); event
  mode, which never saves (the game's own way).

Checked (2026-12-08, headless; a test script clears every stage and picks the song as soon as the
sound select opens, or after 12 s on it; `HK_FDC_LOG` and `oracle/fdc.py list`; the disk's files
read with mtools):

- A three-stage kobako credit on a new disk, then a second credit: the drive wrote after stages 1
  and 2 and at the end of the credit; the disk has `BM35.DAT` and `BASIC1P.TXT` only, the sheet with
  the three songs played once each; the second credit loaded it (FD OK). A machine started afresh
  loads the disk too (FD OK, the credit with its disk), as well as one from a run cut right after
  stage 1's save, whose sheet has stage 1's song only. The same in `hiraku-bm3final` and
  `hiraku-firebeat` (the same disk, byte for byte, after stage 1).
- A failed stage with CONTINUE taken: the save ran during the CONTINUE screen; the sheet keeps its
  name (`BASIC1P.TXT`, no `BASIC0P.TXT`).
- The disk taken out (the Floppy control) before stage 1's save: that save ends in WRITE ERROR,
  silently, and the next song doesn't wait for it; put back, stage 2's save and the end-of-credit
  save wrote it and it loads afresh. A different disk put in instead would be written over, as by
  the game's own save at the end.
- With iidx-1p-side ticked as well: every patch of both in place, the same saves, the disk loads.
- Against the same script without the mod, the song chosen after 12 s: the stages start on the same
  frames in both runs, the end-of-credit save is asked for on the same frame, and the songs' sound
  is the same (the third stage's to the sample, the second's within 5 samples); the save ended about
  8 s into the sound select. The pictures differ in single frames here and there (about 1 % of a
  stage's, the first stage's too, before any save: the patched stage loop runs interpreted, which
  moves where interrupts are taken), and on the sound select while the save runs, where its timer
  runs about a second behind.
- The song chosen at once: the song waits for the save, its start about 6.4 s later (dark screen),
  then plays at its full level. The music's place against the stage's own clock depends on the
  moment the song starts, in the game without the mod too (two runs without it, the songs started at
  other moments, differ by up to a frame from 6 s into the third song on), so a song started later
  can sit a frame off the run without the mod; no run here had a song while a save ran.
- Host cost: the frames during a save took no more host work than without the mod (p99 3.6 to 5.8
  ms either way, both programs): the generator stays the game's recorded code; the scrambler's
  patched body and the mod's own code run interpreted, about 5.7 million instructions a save.

Not checked: the third loop's mode (not reached in a script); two players (the second player's
Start wasn't taken in the scripts tried); a stage shorter than a save, so that the end-of-credit
save would be asked for while a background one still runs (its box would then show FD OK when the
first one ends); a disk changed for another player's mid-credit; real disks; by ear.

## beatmania's 1P side as IIDX's (`games/<id>/mods/iidx-1p-side`)

beatmania on DJ Main draws both players' fields with the turntable lane on the right of the five
keys; beatmania IIDX has it on the left for 1P. The mod draws player 1's field the IIDX way: the
scratch lane at x 32..63 and the keys at 64..111, the same 80 pixels as before; player 2's field is
as it was. Only the pictures move: the controls are bound as before, and the game judges and plays
the same notes. One mod for each program on hand (seventeen):

| game | id | program |
|---|---|---|
| beatmania | `bm1stmix` | 753JAB01/02 (JA-B) |
| 2nd MIX | `bm2ndmix`, `bm2ndmixa` | 853JAB01/02 (JA-B), 853JAA01/02 (JA-A): the same patches (the programs differ in 46 bytes away from them) |
| 3rd MIX | `bm3rdmix`, `bm3rdmixe` | 825_B01/02 (JA-B), 825EAA01/02 (EA-A): two builds, the same patches found by their bytes |
| complete MIX | `bmcompmxb`, `hmcompmx` | 858JAB01/02 (JA-B), hiphopmania 858UAB01/02 (UA-B) |
| 4th MIX | `bm4thmix` | 847JAA01/02 (JA-A) |
| 5th MIX | `bm5thmix` | 981JAA01/02 (JA-A) |
| Club MIX | `bmclubmx` | 993JAA01/02 (JA-A) |
| complete MIX 2 | `bmcompm2`, `hmcompm2` | 988JAA01/02 (JA-A), hiphopmania 988UAA01/02 (UA-A) |
| featuring DREAMS COME TRUE | `bmdct` | 995JAA01/02 (JA-A) |
| 6th MIX | `bm6thmix` | A21JAA01/02 (JA-A) |
| CORE REMIX | `bmcorerm` | A05JAA01/02 (JA-A) |
| 7th MIX | `bm7thmix` | B07JAB01/02 (JA-B) |
| THE FINAL | `bmfinal` | C01JAA01/02 (JA-A) |

No dumps here: 3rd MIX JA-A (`bm3rdmixa`), complete MIX `bmcompmx` and `bmcmxaac`, beatstage
complete MIX (`bscompmx`).

What draws the field, and what the mod changes (all in the program ROM, which DJ Main patches can
change like RAM; 1st MIX's addresses, 2nd MIX's after them):

- **The lanes** are tiles of the K056832's layer 0, put there in 32x32 blocks from a list (48 bytes
  a block: 16 tile codes, then 16 attribute bytes; from 0x3400c, and in 2nd MIX around 0x385bc). Each lane is painted in
  pens of its own (palette 0x0b: keys 1 to 5 in pens 2+3, 3+4, 4+5, 5+6, 6+7, the scratch in 8, the
  lines 1, the judgement bar 9), and the game lights a lane by changing its pens' colours, so the
  lanes' lights go where their tiles go. Seven of player 1's blocks are rewritten: the key tiles
  move 32 pixels right as they were, the scratch lane takes the left 32. 1st MIX ends the scratch
  lane with a line from its tile 0xbf07 turned over (x 63); 2nd MIX's tile ROM has no such tile
  (0xbf07 is another picture there), so its line is on key 1's side, tile 0x1fa8 turned over (x
  64), and stops above the judgement bar. Player 2's blocks are others (palette 0x0c). The same
  blocks draw the field in the attract's play demo and the practice.
- **The notes**: a table of (animation, x) words, player 1's and 2's in turn (0x1e11a; 0x2390e,
  whose key notes are animations 0 and 1, the scratch's 2 and 3): player 1's keys +32 and the
  scratch's two kinds of note -48. The measure line, drawn the field's whole width, stays.
- **The flash where a note is hit**: 1st MIX shows it on objects made with the keyboard, x from a
  table (0x1e178): keys +32, scratch -48. 2nd MIX still makes those objects (0x2396c, moved the same)
  but they draw nothing: its flash (animation 14) is an object made at each hit by the function at
  0x15584, at an (x, y) from 0x23cd4, which is moved the same way.
- **The keyboard and turntable pictures** under the field and their PUSH / SCRATCH labels: seven
  sprites a player, made by one function (0xdabe; 0xf4b8), all at the player's x (32 or 400), each
  picture placed by its animation's offsets (1st MIX's animations 6 9 7 10 8 11 and 0x50; 2nd MIX's
  5 8 6 9 7 10 and 11), and the animations are player 2's too. Two instructions there (x and y)
  become a call to a routine in the ROM's unused end (0xec000; 0xff000), which adds player 1's
  offsets (keys +32, turntable -48) and gives the labels a new animation: the zero word after the
  animation list (animation 318 at 0x21ab4; 282 at 0x27ae6) points to it. It draws the labels'
  pictures as ten 16-pixel sprites, SCRATCH's two columns on the left and PUSH's three on the right
  (the game's animation draws them as four sprites, the two boxes meeting inside one).
- **The practice's arrows**, placed by the practice's script: 1st MIX's over keys 1 and 3 and the
  scratch (x at 0x22370 on); and in both, the one at the turntable, beside the field's right edge
  pointing left (0x224ec; 0x28868), which goes left of the field, turned over (the script's flip
  for it), pointing right at the turntable.
- **3rd MIX** draws its field another way and has its own of most of these (JA-B's addresses):
  each 8-pixel column of player 1's field is in a palette of its own (0x11-0x17; key 1 0x11-0x12,
  key 3 0x13-0x14, key 5 0x15-0x16, the scratch 0x17, so the lights go with the tiles), each row of
  a block one tile drawn plain or with its lane's line on the left, and the field comes in several
  looks (seven sets of three blocks, 25 blocks, around 0x366f0-0x37a70). Every block is rewritten
  the same way: the scratch's plain tile at x 32..63, the keys' tiles and palettes at 64..111, key
  1's first tile the lined one (the line between the scratch and the keys at x 64, through the bar
  too: no compromise left there). The notes' table (0x21c80) and the per-hit flash's (0x21fe6;
  the scratch's at x 88) move as in 2nd MIX; the keyboard (0xbe90) is made in another loop
  (registers D0 the player, D1 the item times 2), so its routine (0xfd000) is its own. Under the
  keys 3rd MIX draws a grille where 2nd MIX had the labels, as the same object: it is even, so it
  stays as it is. The practice has no arrows over the keys; its arrow at the turntable (0x2711a)
  moves as in 2nd MIX.
- **complete MIX** has 3rd MIX's field (the same 25 blocks), notes' and flashes' tables and arrow, at
  addresses of its own (JA-B: blocks from 0x381e4, notes 0x22fc6, flashes 0x23324, arrow 0x29326);
  its keyboard loop keeps the player in D2 and the x pointer in A2 (call at 0xd802, routine at
  0xe9000), and the ROM's end from 0xe9000 is free.
- **4th and 5th MIX** have the same field (blocks of the same kind, 22 and 28 of them, from
  0x30a40 and 0x4fee4; one more right-hand block with the frame's corner, palettes 0x17 0x17 and the
  frame's, which the rewrite takes too), notes' tables (0x1fe54; 0x24e86) and per-hit flashes as
  (x, y) at the lane's middle (0x202fa; 0x2549e: x 40 to 72, the scratch 96). The keyboard under
  the field is one 128-pixel picture, keys and turntable together, the turntable's edge in the
  middle of a 16-pixel column, with a picture laid over it for each pressed key and the turntable:
  seven objects a player made by one loop (calls at 0xa58a; 0xa724). It can't be cut where the
  turntable starts, so for player 1 a routine after each is made (0xbb000; 0xfa000) turns its
  picture over and puts it at the field's mirror image (x -> 143 - x): the turntable on the left,
  the keys on the right; turned over, the keys' order turns round, so key 1's object shows key 5's
  pressed picture and so on. The white keys look the same either way; the mixer's faders under the
  turntable and the tonearm are turned over too.
- **Club MIX** has the same field (8 blocks from 0x424dc) and flashes (0x276f6); its notes' table is
  written by code (`move.w #x`, from 0xa640), so the mod changes those numbers. Its keyboard
  picture (128 pixels again) has the keys in its first three 16-pixel columns and the turntable in
  the next two, so it is cut there instead: the routine (0xe9000, after the call at 0xaa30) moves
  the pressed pictures (keys +32, turntable -48) and gives player 1's keyboard picture animation 231
  (the zero word after the animation list, 0x2e552), the same picture as twenty 16-pixel sprites,
  the turntable's columns first. Its practice's arrow at the turntable (0x2fefc) becomes the
  right-pointing one (animation 76) at x 31.
- **complete MIX 2** (both programs, the same patches found by their bytes) is the engine 6th MIX
  grew from: the same map of blocks, but each 8-pixel column in a palette of its own (keys
  0x11-0x16, the scratch 0x17), a plain tile or one with a line (turned over: on its left). It has a
  centre layout of its own with player 1's turntable on the left (keys from x 256, the scratch at
  216), reached by a flag of its own. Moved as in 6th MIX (below), each tile with its palette; the
  judgement bar's row and the keyboard's tiles under its pictures the same way (the frame's bottom
  row stays). The notes' x are written by instructions (`move.w #x`), one set per layout: player 1's
  become the centre's less 184 (keys +32, the scratch's two kinds 80 -> 32). The flashes: an (x, y)
  table as in 6th MIX. The keyboard: seven objects a player, their animations from a byte table with
  a row of seven per layout; the instruction that reads it calls a routine in the ROM's unused end,
  which gives player 1 in the standard layout the centre's row (its keyboard with the turntable on
  the left). The old picture reached 2 pixels left of the field (x 30..31); the new one doesn't.
- **6th MIX, CORE REMIX, 7th MIX and THE FINAL** share one engine, which has a field of its own with
  the turntable on the left: CENTER PLAY, an option of event mode (DIP switch SW3:1, `--dip
  DSW3=0xdf`; EFFECT held and button 1 at the sound select), draws player 1's field in the middle of
  the screen that way, with its own note places, flash places and keyboard picture. The mods draw
  the usual field at x 32..111 the same way, from those:
  - The lanes: the same map of 32x32 blocks, each 8-pixel column of the field a tile of its own
    (keys: six tiles, x 32..79; the scratch: a tile with its line on the left at x 80, then three
    plain ones), lit by the tiles' pens. Now the scratch's three plain tiles at x 32..55, its lined
    tile turned over (the line at x 63, as CENTER PLAY has it), the keys' six at x 64..111; the
    judgement bar's row the same way. The field's frame and the score panel beside it stay (those
    blocks' last two columns).
  - The keyboard and turntable: tiles under the field (in 6th MIX and CORE REMIX down to the
    caption) with one object a player laid over them at the field's left edge, its animation from a
    table by layout (standard, the 2P side's centre, CENTER PLAY; a byte in 6th MIX and CORE REMIX, a
    word in 7th MIX and THE FINAL). CENTER PLAY's animation is the keyboard with the turntable on its
    left. The instruction that reads the animation now reads a table of the mod's, by layout and
    player (in the ROM's unused end), which gives player 1 CENTER PLAY's animation in the standard
    layout; the tiles under it swap the turntable's four columns and the keyboard's six. CORE
    REMIX's caption, 5KEY/SCRATCH in one row of tiles, becomes SCRATCH5KEY/ (SCRATCH under the
    turntable; no tile has a gap).
  - The notes: (animation, x) per lane and player, the x from a table per layout; player 1's
    standard places become CENTER PLAY's less 184 (its field starts at x 216): keys +32, the
    scratch's notes 80 -> 30 (and 32 for 7th MIX's and THE FINAL's second kind of scratch note, as
    CENTER PLAY has them).
  - The flash where a note is hit: an (x, y) table, player 1's six lanes first: keys +32, the
    scratch's 96 -> 48.
  - 7th MIX and THE FINAL have a second frame type, SEPARATE (wider lanes apart, chosen at the mode
    select: the black keys held in 7th MIX, a screen of its own in THE FINAL), with its own layouts,
    tiles and keyboard; its lanes don't fall on 8-pixel columns (a key 12 or 16 pixels, the scratch
    28), so tiles can't move them, and the mods leave SEPARATE as it was (pictures identical).
    Event mode's CENTER PLAY stays as the game draws it, and so does the centre layout for a
    player on the 2P side (pictures identical).
- **The ROM test**: at power-on the game sums each program chip's bytes (16 bits, the even bytes
  and the odd ones) and stops with PRG ROM 0/1 ERROR if they aren't the sums it keeps (0x1d6c2 in
  1st MIX). The last patch, some 430 bytes in the unused end, brings both sums back: each chip's sum
  of (replace - original) over the other patches, taken from 65536, is what those bytes take off
  (0xff - n each, n up to 255). Changing any other patch means working these out again.

What isn't the same as the IIDX: in 1st MIX the judgement bar's red has a one-pixel step under the
scratch lane's line (no tile in the ROM has that line with the bar's four red rows: 0x08a1 has
three); in 2nd MIX that line stops above the bar instead; from 3rd MIX on it goes through. In 1st and
2nd MIX the keys' right edge has a line of its own, next to the frame (the key tiles kept as they
were). A hit flash wider than its lane now overhangs the frame on the right (key 5's) where key 1's
overhung it on the left. The judgement word ("GREAT", "POOR") and the combo stay at the middle of the
field, as the game puts them. The tutorials' pictures of the controller in the middle of the screen
(attract and practice) are pictures, not the field, and still show the turntable on the right. In
4th and 5th MIX the keyboard picture is turned over (the tonearm and the mixer's faders with it), and
in featuring DREAMS COME TRUE too, for now (below).
7th MIX's and THE FINAL's SEPARATE frame isn't moved.

featuring DREAMS COME TRUE (`bmdct`) has complete MIX 2's field, notes and flashes but no centre
layout to copy a keyboard from, and its keyboard and turntable are one picture (sprite 0x80, 128
pixels wide, with the turntable's turning disc and the caption "++PUSH++ SCRATCH") in player 1's own
animation 0x1a, whose 16-pixel cells don't break at the turntable's edge: rebuilt from its cells the
frame's edges and the caption are cut. For now its mod shows that picture mirrored, as 4th and 5th
MIX's do, so its caption reads backwards:

- **The lanes**: the blocks as in complete MIX 2 (a palette per column, the lined tile turned back
  for the line at x 63), the judgement bar's row (0101/0100) the same way; under the bar the screen
  has no tiles of the field. The bottom row of blocks is written after the stage screen's first
  rows, so it was taken from the program, not from a captured screen.
- **The notes**: `move.w #x` instructions (keys +32, the scratch's two kinds 80 -> 32). **The
  flashes**: both (x, y) tables, player 1's six lanes (keys +32, the scratch 96 -> 48).
- **The keyboard**: every object that shows the picture in play (the keyboard loop's, and the ones
  three screens make again for player 1) is turned over (attribute 0x400), moved 32 left and given a
  copy of 0x1a (animation 302, the animation list's first free slot) with the disc on the other side
  of the picture: each sprite turns over in place, so the parts' places are mirrored in the copy.
  The result is the original mirrored about the field (x -> 143 - x) exactly, pixel for pixel,
  inside x 32..111. In play the game draws no pressed-key pictures (a pressed key shows by its
  lane's light, which moves with the tiles). The attract's HOW TO PLAY keyboard in the middle of the
  screen keeps 0x1a and is drawn as it was.
- Options: EFFECT pressed at the title shows them on a keyboard; then key 2 is DOUBLE, 1 BATTLE
  (with both start buttons), 3 MIRROR, 4 HI-SPEED, 5 HIDDEN (twice: SUDDEN).
- Checked (2026-11-28), each with and without the mod: NORMAL, the mode select's next mode, DOUBLE
  (the left field the IIDX way, the right as it was), BATTLE, two players, HIDDEN, SUDDEN, MIRROR,
  both attract demos, a black key, white keys 1 and 5 and the scratch pressed. The pictures differ
  only in x 31..112 (the picture's edge pixel: it reached x 31, its mirror image 112) and where a
  moved hit flash overhangs the frame; player 2's side and the scores are the same, and the stage's
  frame counter starts on the same frame in every run (no stage started late). In one run (SUDDEN)
  the stage's background picture and player 2's sound meter, which follow the sound, differ in
  places too. Not checked: real hardware, test mode, HI-SPEED.

The routines and extra sprites take some cycles, and on this machine, emulated to the cycle, that
moves other things a little: when the sound chips are written (by a few samples), and sometimes when
a loading screen ends. With the tables and tiles alone a run stays the game's own to the bit, sound
included. So the sound digest differs (loudness in every 50 ms window within 0.2 dB of the game's
own where measured), and in 2nd MIX's practice and in Club MIX (the stage clock at 0x407d7c; the
keyboard picture's twenty sprites are what moves it) the stage starts one frame later, so an input
script's presses, fixed to frames, land a frame differently: with them moved by that frame only x
32..111 differs and the score is the same. In the other games no stage started late (the play
reports, the pictures after each stage, the same); after complete MIX's EXPERT course's GAME OVER
the attract that follows ran one frame later.

DOUBLE, HIDDEN and BATTLE: in 3rd MIX, complete MIX, 4th and 5th MIX a player's button held as the
player starts chooses them (with the credits for two for DOUBLE and BATTLE; the game's own table of
buttons at 0x22056 / 0x23394, the flags set by the screen after start): 3rd MIX button 2 DOUBLE
(button 1 EXPERT); complete, 4th and 5th MIX button 3 DOUBLE, button 5 HIDDEN, button 1 with 2P
start BATTLE. In 6th MIX on, HIDDEN and SUDDEN are game options (EFFECT held at the sound select,
button 5 once or twice), and DOUBLE is two credits with both start buttons held as the song is
chosen. In DOUBLE the mod draws the left field the IIDX 1P way and leaves the right one: the
turntables on the outside, as IIDX's DOUBLE has them; in 4th and 5th MIX a scratch on the left
field lights its lane on the left.

Checked (2026-11-27/28), each game with and without the mod, the same input script, the differing
columns found over every snapshot pair:
- 1st MIX: the scripted stage (`oracle/scripts/bm1stmix-play.his`, the regress case bm1stmix-play),
  the attract's play demo, the practice (its arrows), a two-player game; the work RAM at the stage's
  end the same but for the sprites' x and one byte of the hard disk's sound streaming.
- 2nd MIX: a stage of the EXPERT course, a NORMAL stage, the practice (tutorial and stage), a
  two-player game, the attract's play demo; the play report (the judgement counts) the same.
- 3rd MIX (both builds): the practice (tutorial, arrow, stage), NORMAL, EXPERT, a two-player game,
  the attract's play demo, DOUBLE; the scratch's flash and notes, the keys' flashes and every lane's
  light among the pictures.
- complete MIX (JA-B; UA-B on EASY, practice and DOUBLE): EASY, HARD, an EXPERT course, the practice
  (its arrow), DOUBLE (a scratch hit on the left field), HIDDEN, BATTLE, a two-player game, the
  attract's play demo.
- 4th and 5th MIX: BASIC, HARD and the EXPERT course (the turntable at the mode select), DOUBLE (a
  scratch on the left field; in 4th MIX also a black key's pressed picture on the turned-over
  keyboard), HIDDEN, BATTLE, a two-player game, the attract's play demo.
- Club MIX: NORMAL and EXPERT at its play style select, a two-player game, the attract's play demo;
  with the presses moved a frame (above). Its practice's arrow is patched but wasn't seen in a run.
- complete MIX 2 (both programs): NORMAL, DOUBLE, a two-player game, the attract's play demo, a
  stage in event mode (complete MIX 2's other modes looked the same; its centre layout itself was not
  reached).
- 6th MIX: NORMAL, EXPERT (its judgement counters on screen), FREE, DOUBLE, a two-player game,
  HIDDEN, SUDDEN, the attract's play demo, event mode's CENTER PLAY and DOUBLE.
- CORE REMIX: NORMAL and the mode select's two other modes, DOUBLE, a two-player game, the
  attract's play demo, CENTER PLAY.
- 7th MIX: NORMAL, EXPERT, FREE, DOUBLE, a two-player game, HIDDEN, SUDDEN, SEPARATE, two attract
  demos, CENTER PLAY.
- THE FINAL: NORMAL, DOUBLE, a two-player game, SEPARATE, the attract's play demo (its HOW TO PLAY),
  CENTER PLAY, and HIDDEN and SUDDEN as far as the keys go (whether the option took wasn't seen).

Everything differs only in x 32..111 (x 30..111 where the old picture reached left of the field;
where a moved flash overhangs the frame, x 24..119; where a moved practice arrow was or is now,
x 0..143), player 2's side the same to the pixel, the scores and the stages' ends the same. SEPARATE
and CENTER PLAY: pictures identical with and without the mod. Not checked: real hardware, test mode,
1st MIX's EXPERT course, 3rd MIX's HIDDEN and BATTLE, complete MIX's and later games' "free zone"
notes (no song tried had one), Club MIX's DOUBLE, HIDDEN and BATTLE (they are game options of event
mode there: `--dip DSW3=0xdf`; the options' prompt is drawn only then, but EFFECT held at the sound
select didn't show them to the script), CORE REMIX's HIDDEN and SUDDEN (no option panel showed), THE
FINAL's FREE and EXPERT (the scripted turntable didn't move its mode select).

## beatmania III's 1P side as IIDX's (`games/<id>/mods/iidx-1p-side`)

beatmania III draws both players' fields with the turntable lane on the right of the keys; beatmania
IIDX has it on the left for 1P. The mod draws player 1's field as player 2's seen in a mirror, the
keys still 1 to 5 from the left: the turntable lane at x 19..56 and the three white-key lanes at 56,
81 and 106, the same 113 pixels as before; with the foot pedal's own lane (a player's FOOT PEDAL set
to a lane) the pedal lane outermost on the left, then the turntable, then the keys. Player 2's field
is as it was, and in DOUBLE the left field is drawn the same way, so the two turntables are on the
outside as in IIDX's DOUBLE (below). Only the pictures move: the controls are bound as before, and
the game judges and plays the same notes. For THE FINAL (`bm3final`, HIKARU.EXE of GCC01-JC), APPEND 7th MIX
(`bm37th`, GCB07-JC), APPEND 6th MIX (`bm36th`, GCA21-JC) APPEND CORE REMIX (`bm3core`,
GCA05-JC) and the first beatmania III (`bm3`, GQ972 JA-B): one engine at other addresses in each,
the patches made for each program by the same rules (the engine's functions and tables found by
their shape).

Why a mirror: the panel under each field is one picture with the key slots, the turntable's box and
the score box painted in, and a patch can't cut a picture apart; but 2P's panel is laid out the other
way round from 1P's (its border on the other side), and the graphics chip can draw any picture
mirrored. So 1P's panel is 2P's picture mirrored, and everything else of 1P's goes where 2P's would
be in the mirror (x -> 639 - x - width + 1), 1P's key k taking 2P's key 6-k's place. A turntable
moved and the pedal lane left on the right ([TT | keys | pedal]) would need that picture cut in three.

What draws the field, and what the mod changes (THE FINAL's addresses):

- **Interfaces.** A play screen is one of 13 "interfaces" (a table of 0x70-byte records from
  0x800e91e8: per interface its start, keyboard, lanes, notes and judgement functions). A song has
  its own (by its version's folder), and the INTERFACE option chooses one (the option's value at
  0x80103684, 1-8, through the table at 0x80040d2c). The mod changes interfaces 0-5 (the option's
  looks; 3 is THE FINAL's own and the attract's play demo's) and 9 (the practice stage's, interface
  2's pictures) and 7 (DOUBLE's two fields in the middle); 6, 8, 10, 11 and 12 (6 a look the
  option doesn't reach here, 8 a DOUBLE one it doesn't reach either, 11/12 CENTER PLAY's one field,
  10 a field without lanes) are as they were. 7th and 6th MIX have the same 13 (tables at
  0x800ea62c, 0x800d7a54); CORE REMIX 10 (0x800bc54c; its practice's is 7, its DOUBLE's 6), where
  the option's value v picks interface (v - 1) % 6.
- **The pictures** are the program's own data: each interface's bank (descriptors from 0x800e1fc8:
  a list of rectangles, a list of 20-byte parts (rectangle, x, y, x scale, y scale, pivot...) and
  the animations' keyframes). Objects (FUN_8000775c) are drawn from their animation's parts at the
  object's place; a negative x scale draws a part mirrored.
- **The lanes**: three white-key lanes (keys 1, 3, 5) of 26-px sprites 25 px apart and a 38-px
  turntable lane; a black key's notes run on the line between two white lanes, and a white lane's
  lit look is chosen from the keys over it (the black key on its left, the white key, the black key
  on its right). Each interface's lanes function draws them every frame at x from tables (THE
  FINAL's own: 0x8005992c and 0x80059964; with the pedal lane 0x80059944 and 0x8005996c): the
  tables get 2P's places mirrored. A lane sprite has its separator line on its right edge, so 1P's
  are drawn mirrored, and a lane lit by "black key on the left" is shown with the look for "on the
  right" and the other way round (mirrored, its halves change sides). That choice is made in code:
  each lane draw of those functions goes through a small routine (one an interface, in memory the
  program leaves unused, from 0x80002400) that mirrors the sprite when its x is under 320.
- **The field's backdrop** (the dark field with the same separator lines painted in, and its fade at
  the bottom, drawn as blended strips when TRANS-LUCENT is on): FUN_80047be4, called with 1P's x
  (19) and 2P's (508). 1P's call goes through a routine that has it drawn mirrored at 2P's place
  mirrored (18; with the pedal lane 8): three of that function's instructions take their draw's
  flags from a word the routine sets (0 for everything else, so other callers draw as before).
- **The notes**: made by each interface's notes function at x from a table in the small-data area,
  9 lanes x (x, y) a player (keys 1-5, turntable, pedal, turntable, measure line): 0x80107a14 for
  interfaces 0-5 and 9, 0x80107a5c with the pedal lane (copies the program makes at start of its
  data 0x1e10c lower; patched in RAM, the patch waiting for the copy). The measure line's place is
  its picture's part (moved with the panel's parts below).
- **The keyboard pictures, the hit flashes and the pedal's marks** (under the field: keys, turntable,
  pedal; the explosion at the judgement line; the pedal's mark over a key it stands for): made once
  a stage by FUN_80048714 from each interface's tables ((animation, x, y) x 8 items a player). An
  item's place is the table's x, or (interfaces 0-2) in its animation's parts: either is moved to
  2P's mirrored item (key 1 to 2P's key 5 mirrored...), part by part where an animation has
  several (interface 5's turntable).
- **The panel under the field and the other pictures of 1P's** (the pedal/effect mark under the
  turntable, the keyboard's frame, a judgement-line glow): parts of the interface's bank whose 2P
  twin is the same picture 489 px (or more) to the right: at the twin's place mirrored, and drawn
  mirrored when 60 px wide or more; a panel that is two pictures (1P's, 2P's) gets 2P's picture,
  mirrored. Interface 0 draws its keyboard frame from its lanes function (x 7 -> 6, mirrored);
  interface 4 makes its turntable's mark at a place from a table (0x80059a24); interface 5 draws the
  whole bottom of the screen as one 640x160 picture from its lanes function: a routine draws, before
  it, the picture's part under 2P's field mirrored over 1P's (same list and priority; the later draw
  of the same priority goes under).
- **The score digits and "INSERT COIN"** under 1P's field: x tables in the small-data area per
  interface (THE FINAL's 0x80107be0, 0x80107bf0...): 2P's mirrored (1 px for most).

- **The first beatmania III** (`bm3`) is the same engine, older (8 interfaces from 0x800add64; the
  INTERFACE option's word 0x80102c42, 1-6 = interfaces 0-5; 6 is DOUBLE's, 7 the practice's),
  with three differences the mod handles in its own way:
  - no backdrop function: each lanes function draws both fields' backdrops itself; 1P's call gets
    its flags word (stored at 60(r1)) 0x20 -> 0x60 (mirrored) and 2P's x mirrored;
  - its picture draw (0x8000b554) clamps a negative x scale to 1 where the later programs draw the
    picture mirrored, so a mirrored part (the panel) came out 1 px wide and the rest of that frame's
    drawing went wrong (two white rectangles over the middle, the panel black): its `li r28, 1`
    becomes a call to a routine that does what the later programs do. That function draws every
    picture, so in this game it runs interpreted throughout (about 5,500 instructions a frame in a
    stage, against about 1,300 in the others);
  - the notes' places are their pictures' parts (one animation a lane and a player, the same ones
    for every interface): 1P's are mirrored part by part, and DOUBLE's interface 6, which adds a place
    of its own to them (a table at 0x80103b20, 1P's +179, 2P's -179), keeps its places: the
    pictures moved, it comes out as 2P's mirrored about the pair's middle. Interface 4's bottom
    picture (an object) is mirrored from the lanes' first draw, there being no backdrop function to call the routine from.
  The pedal layout of this game already has 1P's pedal lane on the left of the keys ([pedal | keys |
  TT]); with the mod it is 2P's mirrored, [TT | keys | pedal]. Its "FOOT" lettering reads mirrored
  (the redraw made for the later games isn't placed here).

What isn't the same as 2P's mirror, or not moved:

- The bottom of the screen drawn as one 640-px picture: interface 5 draws it from its lanes function
  (a routine draws its part under 2P's field mirrored over 1P's first: the later draw of the same
  priority goes under); interface 4 makes it an object (four colours by the gauge), and a routine
  before 1P's backdrop finds that object's current picture and draws the same part mirrored from
  the field's bottom (row 388) down; the rows beside the field above it (x 0-18, 132-139, rows
  362-387) stay the game's. Interface 2's needs nothing (its keys and turntable box are pictures of
  their own).
- Lettering painted into a mirrored picture would read mirrored. Two places, both redrawn not
  mirrored at their mirrored place by the same kind of routine: "FOOT" in the pedal's slot of the
  pedal layout's panel (2P's picture's columns 111-130, rows 392-451), and the small vertical label
  beside the turntable's button in interface 5's bottom picture (columns 617-622, rows 436-470).
  No other lettering was found in the mirrored pictures (panels, keyboard frames, the backdrop,
  the lanes, the measure line) of interfaces 0-5.
- The pictures in the middle of the screen that show the controller (the attract's How to Play,
  the practice's photographs) are pictures, and still show the turntable on the right.
- The judgement word and combo, the lane cover's fade and the BGA stay as they were (field-wide,
  centred).
- **DOUBLE** is IIDX's: the left field's turntable on the left, the right field's on the right
  (the turntables on the outside). DOUBLE is chosen on the screen before Start (1P's key 3, then
  1P Start). Its interface comes from a table of its own by the INTERFACE option's value (THE
  FINAL 0x80040d7c, 7th 0x80047cac, 6th 0x80046468: 7, 7, 0, 1, 2, 3, 3, 4, 5, 8 for values 0-9;
  CORE REMIX and the first: none set -> their interface 6, a value v -> (v - 1) % 6). With no look
  chosen it is the DOUBLE interface (THE FINAL/7th/6th 7, CORE REMIX/first 6): two fields side by
  side in the middle (lanes from x 198 and 329, the pair from 179 to 460), each with its turntable
  on the right. With a look it is that look's interface (0-5): the two fields at the screen's sides,
  as two players, so the left one is already 1P's mirrored one. The DOUBLE interface is new in the
  mod: the left field becomes the right one seen in a mirror about the pair's middle; the pair
  being centred on the screen, that middle is the screen's (x -> 639 - x - width + 1), the same rule
  as 1P's side, applied to that interface's lanes, notes, hit flashes, keyboard pictures and panel,
  key k at key 6-k. The panel is part of a 640-px picture at the bottom: only its keyboards' row
  (rows 360-453) is drawn mirrored from 2P's; the strip under it (SCORE, GROOVE GAGE, the gauge,
  B.P.M.) stays the game's. (The first game's notes: their pictures already moved for the other interfaces,
  its interface 6's own note places come out unchanged.) The right field is not touched. BATTLE
  plays on the normal interfaces, so it gets the 1P side as single play does. CENTER PLAY (THE
  FINAL's 11 and 12, one field in the middle with its turntable already on the left) is as it was.

The code runs interpreted: the lanes function of each changed interface (once a frame) and the
backdrop function (twice a frame), about 1,300 instructions a frame in a stage; the rest of the
program keeps its translated code. A table-only mod (no code, the program wholly native) moves every
place, but leaves 1P's lane separators and the backdrop's painted lines on the keys' right side
(the first build was that: lines at 80/105/130 and the backdrop's at 43/68/93). Interpreted
functions take interrupts at other points, so the sound digest isn't the game's own (as with any
code patch); the picture and the stage's timing are: in the scripted stage every frame's centre of
the screen (gauge, effector, BGA) is the same as without the mod.

Checked (2026-11-27/28), each run with and without the mod, the same frames compared, in each of the
five games: a stage with each INTERFACE look (the option's word set by the script at the sound
select: THE FINAL 0x80103684, 7th 0x80103764, 6th 0x801038fc, CORE REMIX 0x8010329c, first 0x80102c42), the
pedal-lane layout (the player's pedal word set to 6: 0x802535d8, 0x80350bb8, 0x8034f078,
0x8034d810, 0x802b9520), the practice stage, a two-player stage, and a stage played by a script (keys every 11
frames, the turntable every 77) to its end; THE FINAL also its attract How to Play. Everything
differs only in x 0..139 (interface 5: also its spectrum analyser in the middle, which follows the
sound); 2P's field the same to the pixel; the score the same in every frame (its digits a pixel
over) and the screen after the stage the same. In the first game, in two of its six looks
(interfaces 1 and 5) the BGA ran slightly differently in the compared frames, and it shows through
both fields' translucent backdrops, 2P's included; the stage itself (notes, judgements, score) was
the same, and in the scripted stage every compared frame's centre was the same.
DOUBLE (2026-11-28), in each of the five games, reached through the game's own screens (coins, 1P's
key 3, 1P Start, the mode and song select): a stage with the DOUBLE interface, one with each look
(the option's word set at the song select; interface 5 in THE FINAL, 7th and 6th by their DOUBLE
table's first entry set to 5, THE FINAL not keeping the value 8 that leads there), the pedal
layout, and a stage played by a script on both fields to its end. The differences are in the left field's columns (x 179-318, or 0-139
with a look; rows 0-453 with the DOUBLE interface, the strip under the keyboards the same to the
pixel, also with the pedal set); the score, the gauge and the centre the same; the right field the same except, in a
few frames, one or two right-field notes or a key's light one animation step apart, a measure line
one row apart (6th), or interface 5's spectrum analyser, which follows the sound: the mod's
interpreted code moves the game's timing by a fraction of a frame, as noted above, not its pictures.
A normal two-player stage was run again in each game after the change: as before.
Not checked: on real hardware, the pedal layout
reached through the FOOT PEDAL option itself, BATTLE, the tsunagi/shikomi courses.

## beatmania IIDX's keysounds on Twinkle (`games/<id>/mods/quick-keysounds`)

The Twinkle IIDX games read the keys at the start of a frame, but a press's keysound reaches the
sound board only with the next frame's sounds: the board keys it on about 18 ms after the frame
the press was read in, where the PC IIDX games take about 4 ms (2026-11-22). Every style does it the
same way: the game queues its sounds (a queue of 16) and sends them once a frame, early in the main
loop (the sound service: the whole queue to the dual-port RAM and the board's mailbox rung, or with
none queued one of the board's other commands, so one command a frame); the play screen's frame
reads the presses and queues their keysounds later in that frame. The mod (off by default, as every
mod) calls the game's own service again right after the play screen's frame when the queue holds
only the presses' keysounds (it was empty where the keys' part began, so the chart's sounds, such as
the music's start, keep their frame) and the board had no command yet that frame (a second command
in a frame, while the board still works on the first, can lose its keysound). The next frame's
service then sends nothing where it would have sent those keysounds (its "board free" test reads the
mod's flag too), so the board's other commands keep their frames too. Its routines lie in main RAM
the machine leaves at zero and never touches (0x8000d000, in the BIOS's area below the program:
nothing read, wrote or ran there over boot, attract, play, test mode and its reset, in every style),
so the patch carries nothing of the program there; two words of the gap after the queue hold its
flag and what the board last got, and the game's own paths take as many instructions as before up to
each write to the dual-port RAM. The DEMO PLAY's keysounds come the same way (the autoplay presses
the keys), so they move too. Not how the machine behaved: the keysound comes one frame sooner.

Each set has its own program (no two share the bytes), so each has its own mod, made by the same
method from the same instruction shapes, each replaced word checked against the program. The styles
come in three shapes: from 3rd style on the board's mailbox has a
function of its own, through which every command rings, and the mod notes the frame of the last ring
there; in 1st style, Substream and 2nd style the queue's send and the service ring it themselves, so
the mod marks a command in two instruction slots that did nothing (a nop after the send's return and
one after a load where the board's other commands are taken), clearing the mark each frame. The club kits'
driver is older again (the send rings the mailbox itself, the play screen's frame is called from
three places, the main loop keeps no frame number): a word in the gap is set after a ring and cleared
when the play screen's frame ends.

| game | set | program | shape | status |
|---|---|---|---|---|
| beatmania IIDX (1st style) | bmiidx | GQ863 JAB | the send's own ring | done: key-on 17.90 -> 1.85 ms |
| | bmiidxa | GQ863 JAA | the send's own ring | done: 17.90 -> 1.84 ms |
| Substream | bmiidxs | GC983 JAA | the send's own ring | done: 17.90 -> 1.73 ms |
| | bmiidxsa | GC983 JAA (983-AA, Asia) | the send's own ring | done: 17.90 -> 1.73 ms |
| 2nd style | bmiidx2 | GC985 JAA | the send's own ring | done: 17.97 -> 1.78 ms |
| 3rd style | bmiidx3 | GC992 JAC | the mailbox function | done: 17.93 -> 1.76 ms |
| | bmiidx3a | GC992 JAA | the mailbox function | done: 17.93 -> 1.76 ms |
| | bmiidx3b | GC992 JAB | the mailbox function | done: 17.93 -> 1.76 ms |
| 4th style | bmiidx4 | GCA03 JAA | the mailbox function | done: 17.95 -> 1.79 ms |
| 5th style | bmiidx5 | GCA17 JAA | the mailbox function | done: 17.95 -> 1.82 ms |
| 6th style | bmiidx6 | GCB4U JAB | the mailbox function | done (2026-11-22): 17.95 -> 1.83 ms |
| | bmiidx6a | GCB4U JAA | the mailbox function | done: 17.95 -> 1.83 ms |
| 7th style | bmiidx7 | GCB44 JAB | the mailbox function | done: 18.08 -> 1.99 ms |
| | bmiidx7a | GCB44 JAA | the mailbox function | done: 17.95 -> 1.85 ms |
| 8th style | bmiidx8 | GCC44 JAA | the mailbox function | done: 18.06 -> 1.98 ms |
| club kit | bmiidxc | 896 JAB | the club kits' | done: 17.96 -> 1.94 ms |
| | bmiidxca | 896 JAA | the club kits' | done: 17.96 -> 1.94 ms |
| club kit 2 | bmiidxc2 | GE984 | the club kits' | done: 17.94 -> 1.76 ms |

Checked headless (2026-11-22 and -23; `--wav`, the dual-port RAM's writes and the board's key-ons
logged), per style: 1st (bmiidx: full set; bmiidxa: the reduced set), Substream (bmiidxs full, bmiidxsa reduced), 2nd (full),
3rd (bmiidx3 full, bmiidx3a and 3b reduced), 4th (full): 14 to 30 presses in a stage, key-on about
17.9 ms after the press's frame began, now 1.73 to 1.85 (1.69-1.97), and the recorded keysound
(the press run against one without that press) 17.4 ms after it, now 1.3; a press offered later in a
frame waits for the next frame's read, so the worst case is 34.6-34.7 ms, now 18.5. A run without
presses records the same sound and pictures, byte for byte, and the dual-port RAM is written at the
same moments, in all seventeen new sets; with presses, the chart's and the board's other commands go out in the same
frames with the same bytes (a few of them 0.2 to 1.6 µs off, as in 6th style); the same presses give
the same pictures to the result screen, and the same requests and key-ons, also in a song played with
a key group every frame (none lost, the queue never more than 2 deep); the reset from test mode brings
the hooks back with the reloaded program.
5th, 6th (JAA), 7th (both) and 8th style and the three club kits each had the whole set of checks,
with the same results (key-on 1.76 to 1.99 ms). The club kits were also run as a pair with their DDR
cabinet, the mod on the IIDX side: both cabinets' pictures identical in every frame, the keysounds a
frame sooner in the session too (the DDR cabinet plays the IIDX's sound, so its recording changes with it).
When the board already had a command in the frame (a turntable's, the chart's), the keysound waits
for the next frame, as the game's did; with a new keysound in every frame (a key every frame through
a song) that wait carries on to the next frame's keysounds, so in such a run most keysounds keep the
game's timing (none lost). Not checked on a cabinet; nobody has listened.

## pop'n music's keysounds on DJ Main (`games/<id>/mods/quick-keysounds`)

The DJ Main pop'n music games read the buttons at the start of a frame, but a press's keysound is
keyed on only by the next frame's sound work, about 18 to 19 ms after the frame the press was read
in (2026-11-23). The 68EC020 plays the two K054539s itself, with a small kernel taking turns between
its tasks: a sound is a request in a ring of 64, queued by the game's play routine under the ring's
lock; once a frame the sound task runs the ring's service, which takes ONE request and plays it
(and, only in a frame where it took none, the voices' tick: their ages, fades, ends and chained
sounds). The game task runs after it in the frame, and its key handling queues the pressed buttons'
keysounds: they wait for the next frame's service, and a chord's keysounds come one a frame.

The mod (off by default) has the key handling queue a keysound through a routine of
its own, which does the play routine's work as the play routine does it (the same kernel calls, the
caller's own task block, the game's own queueing) and, before giving the lock back, sends the new
keysound at once with the game's own service when every request before it in the ring is one of the
mod's placeholders and the frame's service took none (or a placeholder). It leaves a placeholder in
the keysound's place in the ring (the driver's "pan" request, whose handler writes only a voice's
word that nothing reads), so the next frames' services take the placeholder where they took the
keysound: every other request (the chart's, the system's) is played in its frame, the voices' tick is
skipped in the same frames, and the ring fills as before. The routine runs only when a keysound is
queued, so a game without presses is the same, every write to the sound chips at the same moment.

A setting, **Chords**: "One sound a frame (the machine's)" (the default) sends the first keysound of
a frame at once and leaves the others of a chord to the machine's one-a-frame order; "Together" sends
every key's keysound of the frame at once (a chord's sounds start together, about 0.2 ms apart, where
the machine needs a frame for each). Not how the machine behaved, either way: the keysound comes one
frame sooner, and with Together a chord's keysounds come in its frame.

The program is in ROM, so the routine lies in the ROM's padding after the program (0xFF bytes that
nothing reads or runs but the ROM check). The ROM check (at power-on and in test mode) sums each ROM
chip's bytes, so the mod lowers more of the padding's bytes until both sums are the program's own
(without them the power-on check stops with E121/E122 PRG ROM ERROR); test mode's ROM TEST says OK.
The patches carry 6 bytes of the program each (the key handling's call, one per call: two in pop'n
stage EX), the rest is the padding's 0xFF.

| game | set | program | key-on, ms from the press's frame start | status |
|---|---|---|---|---|
| pop'n music | popn1j | GQ803 JA-A | 18.84 -> 2.45 (1.81-2.99) | done, full set |
| | popn1a | AA-A | 18.00 -> 1.53 (0.88-2.11) | done, reduced set (pop'n 1's program, revised) |
| | popn1k | KA-A | 18.37 -> 1.75 (1.14-2.68) | done, reduced set |
| | popn1 | TA-A | - | not made: its program ROMs are not among the dumps here |
| pop'n music 2 | popn2 | GQ831 JA-A | 18.46 -> 2.18 (1.38-3.28) | done, full set |
| pop'n music 3 | popn3 | GQ980 JA-A | 18.43 -> 2.61 (2.05-3.44) | done, full set |
| pop'n stage EX | popnstex | GQ970 JB-A | 18.63 -> 2.01 (1.70-2.46) | done, full set (keysounds only for a press that hits a note) |

Checked headless (2026-11-23; `--wav`, every write to the sound chips, the ring and the voices'
choice logged): per program 14 to 22 presses with a keysound in a stage: the recorded keysound
(the press run against one without that press) 18.5 to 18.9 ms after the press's frame began, now
2.0 to 2.6; a press offered later in a frame is read in the next frame, so the worst case is 35.7 to
36.1 ms, now 19.2 to 19.9. A run without presses (power-on from a blank NVRAM to a song) records the same sound and
pictures and writes the chips at the same moments, byte for byte. With presses, the chart's and the
system's sounds and the voices' ticks go out in the same frames with the same register values (a few
cycles off in time); the same presses give the same pictures through a stage played a button every
10 frames (to the game over and the ranking), with chords (pop'n 1 and 3, stage EX), and after test
mode. A song played with a button group every frame (chords of 2 to 4 and a 9-button mash, far past
a player: the ring of 64 is full and drops requests on the machine too) gives the same requests, the
same key-ons per voice, the same fill and drops, and the game's own work (its calls of the play
routine, its judgments) the same, in pop'n 1 (JA-A, KA-A), 2 and 3; in such frames the 68EC020 is at
its limit, and the routine's few microseconds a press (and with Together the keysounds' own work,
moved into the press's frame) can move an animation (a character's pose, the gauge's blink, a hit's
spark) by a frame (pop'n 1 in the mash; pop'n 2 in the mash with Together and once in the chords),
and the sound task's work by up to 1.7 ms within its frame; in pop'n 1 AA-A the mash makes the
machine itself miss presses when its frame overruns, and with the mod it missed 6 fewer of 13,758.
The voices: pop'n 1 JA-A's and AA-A's keysounds have voices of their own (the same in every run); in
pop'n 1 KA-A, 2, 3 and stage EX a keysound takes a free voice, and as the earlier keysounds end a frame sooner too, some take another voice than on the
machine (pop'n 3, a stage of 539 presses: 30 another voice, and once a playing voice of the same
priority taken where the machine found a free one: 58 such takes against the machine's 57).
After test mode (a sound played in the sound test, then its EXIT: the game starts again) the mod
works as before. Not checked on a cabinet; nobody has listened.

## pop'n music 3's song start (`games/popn3/mods/song-start-wait`)

Some pop'n music 3 charts race to their end as the song starts (a failed stage), or the machine
resets: 21 of the 64 chart entries, among them table entries 11 and 21 on the normal stage 2 list
and 13, which was on stage 3's in one run (2026-12-03). MAME does the same, frame for frame, and HIRAKU keeps MAME's
68EC020 timing. The game's song start is a race: the chart task's pre-roll (the notes stepped
forward until the screen is full) must end before the main flow, released no sooner than 8 frames
after it asked, sets the frame counter back to 0. On those charts the pre-roll ends sooner at the
emulated CPU's speed, the chart's tick counter is then 2 to 4 ticks ahead of the frame counter, and
the chart's catch-up loop runs until the tick counter wraps round. The real board presumably runs
this code slower and wins the race; at 40 % of the emulated CPU's speed every entry plays. That is measured in
emulation only, not on a board.

The mod (four `[[patch]]`es, for the program GQ980 JA-A):
- the start's call to the frame counter's setter goes to a routine in the program ROM's padding,
  which sets the frames to the ticks when these are 2 or more ahead (the music the chart has already
  started and its notes stay together), else to 0 as the program does;
- the catch-up loop's `beq` becomes `ble`: it also stops while the ticks are ahead, and carries on
  once the frames have caught up;
- the padding after the routine is lowered so both ROM chips' sums are the program's own (the boot's
  and test mode's ROM check pass).

Songs whose pre-roll ends in time start as before. It is on by default (pop'n music 3's
`default_mods`, above): untick it in **Mods…** to play the program as it is. It works beside
`quick-keysounds` (a different part of the padding). Checked headless: all 64 entries play
(DIP All Song Mode), and table entry 11 on stage 2 plays to its result screen. Not checked on a
cabinet.

## pop'n music 9-14's long songs (`games/<id>/mods/long-songs`)

pop'n music 9 to 14 (the Konami Python games) have LONG versions of songs, marked by one bit of a
song's flags in the program's song table. On the cabinet a long song takes two stages of the credit,
and it isn't offered on the last stage. The mod (off by default) makes a long song cost
one stage, like any other song, and offers it on any stage, the last one included.

The six programs do it the same way (2026-12-02). Each stage of the credit has a record (0x68 bytes
in pop'n 9, 0x78 in 10-14) and the program keeps the number of the stage being played. As the music
select ends, it sets the record's word +0x30 when the song chosen is a long one and the mode has
more than one stage. That word makes the stage count twice wherever the stages are counted: one
function answers "this stage and the ones before it reach the mode's number" (the last stage), another
"the stages before it reach it" (an extra stage, and the credit's end). The long songs' offer (the
function the music select's lists ask for each long song) answers no in two of the modes (battle among
them), yes where the mode has a single stage, and otherwise no when it's the last stage or an extra
stage.

Two settings, both on by default; either can be turned off to keep that rule of the cabinet's:

- **A long song costs one stage** (`one_stage`): the music select's end sets the word to 0 instead of
  1 (one instruction).
- **Long songs on the last stage** (`last_stage`): the offer no longer asks "is this the last stage?"
  (the extra stage's check after it stays, so an extra stage offers what it always did), and the music
  select's end sets the word only when the stage isn't the last one (it asks the same function in
  place of the mode's number of stages), so a long song chosen on the last stage, with the first
  setting off, doesn't count past the credit's end.

Three patches a game, each with the program's own bytes as `original` (8 to 12 bytes). The music
select's own mark on a long song (pop'n 9's "this is two stages" bubble, the "x2" and "2" marks of
10-14) is left as it is.

| game | set | select's end (one stage) | offer (last stage) | select's end (last stage) |
|---|---|---|---|---|
| pop'n music 9 | popn9 | 0x0014fbcc | 0x00166988 | 0x0014fb88 |
| pop'n music 10 | popn10 | 0x001576f8 | 0x00161230 | 0x001576bc |
| pop'n music 11 | popn11 | 0x0014a304 | 0x001be528 | 0x0014a2c8 |
| pop'n music 12 Iroha | popn12 | 0x00149754 | 0x001b4310 | 0x0014971c |
| pop'n music 13 Carnival | popn13 | 0x01790700 | 0x01811990 | 0x017906c8 |
| pop'n music 14 FEVER! | popn14 | 0x017835e8 | 0x01801fc8 | 0x017835b0 |

Where the rule applies: the modes with the full music select. pop'n music 9 to 11's NORMAL, 12 to 14's
CHALLENGE (pop'n 10's NORMAL shows a short list of 14 songs on its first stage by default; the test
chose its long song on the second stage, where the category break offers every song). pop'n music 12's ENJOY offers a fixed list of 13 songs a stage,
none of them long, and its music select doesn't set the word; 13's and 14's ENJOY don't use the full
select's lists either (not looked at further). The expert courses keep their own songs and are left
as they are.

Checked headless (2026-12-02, `--autoplay`, a test aid putting the music select's cursor on a long
song where its list has one): in each of the six, the same input script with and without the mod. A
long song chosen on the first stage (pop'n 10: the second) is followed by STAGE 2 (10: FINAL STAGE,
the third) with the mod, by FINAL STAGE (10: the credit's end) without it; with the mod, a long song
is in the last stage's list, chosen, played and cleared, and the credit ends as usual (the results
of every stage, the ending, the attract); without it (or with only `one_stage` on), the last stage's
lists have no long song. With `one_stage` off and `last_stage` on (pop'n 11), a long song costs two
stages and a long song on the last stage leaves the word at 0; the credit ends as usual. A credit
with an e-AMUSEMENT card in pop'n 13 and 14, long songs in it (14: on all three stages, and the
extra stage that its points then opened): the credit's save (playerdata set) sent and answered
status 0, the scores kept. The code in memory with the mod differs from the program's in the
patches' words only (no unpacker spreading them, pop'n 13 and 14 included). The mod loads beside
smooth-notes in all six (no patch left out). Not checked: a cabinet, a window, 5-button play, the
modes besides NORMAL/CHALLENGE (BATTLE, EXPERT, NET TAISEN), a long song as an extra stage's song.

## The 64-bit PC beatmania IIDX's older cabinet (`games/iidx33/mods/older-cabinet`)

The game picks its cabinet's mode once as it starts (0xa59d90): the newer cabinet's (two screens, a
touch panel, its I/O board through libaio, 120 Hz) unless the cabinet's model file says otherwise,
and this data's table has the newer cabinet's two models only. The older cabinet's mode is still in
the program: one screen, no touch panel, its board a BIO2 running BI2A firmware on a serial port
(the game drives it itself: docs/BIO2-BI2A.md), the e-AMUSEMENT readers with their 10-keys through
libacio (the PIN typed on the reader's keys), and 60 Hz. The mod's five patches: the default mode 3 ->
2 (0xa59e24); the modes' table's 60 Hz for modes 1 and 2 -> 120 (0xa59b61, 0xa59b7e); the game's
frames-a-second getter no longer a fixed 60 in mode 2 (0xa59d6e); and the judge windows, counted
in frames, turned into milliseconds by 60ths of a second as the newer mode does, not by the
measured rate (0x81fdb8). Each patch has its bytes before, so another program version is refused.

HIRAKU answers that cabinet's hardware for any 64-bit PC IIDX that asks for it (`runtime/pc64`):
`bi2a.c` is the BIO2 behind the serial port the game looks for (its Ports device, the port, the
ACIO packets: HIRAKU's keys, turntables, buttons, coins and sliders in, the lamps out), and
`acio.c` the two readers and their 10-keys (the cards held to them, the keypad controls of both
players; Keypad Clear is the reader's correction key). Without the mod the game asks for neither and
runs as before. Only 120 Hz is offered: HIRAKU's pacing and its answer to the game's monitor check
are made for 120. Checked in the rig: the boot past the check (120 stored), a credit without a card
to a song's result (the chart on the 120 Hz grid, the song ending at the same game frame as in the
newer mode), no touch and no second screen used. Not checked on a cabinet with a real BIO2.

The mode's mix is louder: the same attract music and demonstration song measured 15.0 dB louder
than in the standard mode (the core's sound), so the mod's `[sound] level_db = -1` takes the place
of the game's +14 dB while it's on (above, "The game's sound level").

## The 64-bit PC beatmania IIDX's straight start (`games/iidx33/mods/premium-start`)

STANDARD goes straight to the music select, as in free play, with the two paid choices a player
makes after it taken for him: Premium Start paid by PASELI without the payment window, and the DJ
VIP PASS BLACK used without the pass screen. Two settings, both on by default:

| setting | |
|---|---|
| Premium start | PASELI usable for the card, STANDARD chosen (the payment window's mode 0) and one player in: the window doesn't open, the game's own PASELI consume for Premium Start is sent at once and its "PASELI used" box shows. Every other case is the game's own: its window in the other modes or with two players, the credit payment when PASELI isn't usable |
| DJ VIP PASS BLACK | in STANDARD with one player in (a player with data): the pass set to BLACK and marked used, then the music select. Neither pass screen shows (the BLACK one, nor GOLD / PLATINUM after a PASELI start), whatever the player's V-discs |

Three patches in the game's own code (the payment window's opening state, the STANDARD flow's
choice of the screen after the mode select, and the mode select's "does a pass screen follow?" for
its music fade), made for the program of data version 2026081900. Each recognises its place by a
few of the game's bytes there (0.2: the two long ones carry 12 of theirs, mostly calls' and
rip-relative operands' displacements, the rest `??`: "Bytes a patch doesn't carry" above): on
another program they aren't there, the patch never goes in (the run log lacks its `patch at ... in
place` line) and the game is as it is. The rewritten function keeps its own
prologue and stack frame, as its unwind entries describe it.

What the player sees: STANDARD, the payment window's frame for a moment as it opens, the "PASELI
used" box, then the music select. With only "Premium start", the DJ VIP PASS screen follows as
without the mod; with only "DJ VIP PASS BLACK", the game's own payment window, then the music select.

Seen on the rig (2026-12-07, HIRAKU's server with its test settings, docs/EAMUSE3.md): the premium
consume sent (paseli-log-LDJ: detail=/eacoin/sp_start_1p payment=130); three stages, all failed,
the same song on each (BLACK's same song again), the pass card in the music select's corner; pc
save's V-discs with `vip_pass_black` on: 0 -> 7 (earned 7), 250 -> 150; a refused payment (the test
setting paseli 2): the game's "insufficient balance", the entry cancelled, the next start working;
STEP UP, CLASS and PREMIUM FREE with their own windows; PASELI off (credit start), and beside the
French translation and "Credits at start", straight to the music select. Not seen: two players in.

Cautions:
- BLACK is used whatever the player's V-discs. With the network's `<vip_pass_black/>` the game
  takes the pass's 100 off the count it sends back (pc save's orb_data rest_orb, never below 0)
  and says the pass was used (use_vip_pass): a network may refuse that, or count it otherwise, for
  a player with fewer than 100.
- In free play (or the event mode) the game opens no payment window: the premium part never runs
  there (the BLACK part does).
- The premium part spends the player's PASELI at each credit (130 in the cabinet's own price table
  against 100 for a standard start).

## The 64-bit PC beatmania IIDX's song list position (`games/iidx33/mods/keep-song-position`)

Without the mod, the first music select of a credit opens on the newest version folder's bar. With
it (0.3), a player's first music select of a credit opens on the last song **that player** chose, in
its folder, the cursor on it, at the difficulty it was played on (BEGINNER to LEGGENDARIA): chosen in
the credit before, in any earlier credit, or before the game was restarted. Each player is known by the IIDX ID of the card that logged in; two players in one
credit get the song of the one who chose last, each at the difficulty of their own last pick. A kept
difficulty is given only when the game's own check says the player can choose it on that song now
(the chart is there and open to the player: on the test rig ANOTHER and HYPER of a new song were
open only with the premium start); otherwise the song comes back at the difficulty the game opens a
credit on, since the music select looks for the song at the difficulty it is given and would stay
on the song's folder. It goes with the straight start
(`premium-start`) and with `credits-at-start`.

- **Later stages** of a credit are the game's own: it opens them on the song just played when it can
  play it again (with DJ VIP PASS BLACK), on the newest folder otherwise. The mod changes nothing there.
- **Who gets the usual opening**: a guest (no card: never another player's song), a player with
  nothing kept yet, a player the game itself opens on its recommendations for beginners (the game's
  navigation on, or a player it still treats as new: a fresh test player kept getting them over
  three credits), a song the game doesn't have.
- **The setting** "Each player's own last song" (the launcher, **Mods…**, the mod, **Settings…**):
  1 (the default) per player; 0, one place for the whole cabinet: whoever chose last, guests
  included, as 0.1 did. "Back at its difficulty too": 1 (the default) the kept difficulty; 0, the
  song only, at the difficulty the game opens a credit on.
- **Where it is kept**: the mod's kept store, `<saves>/mod-store/keep-song-position.txt` in the
  game's save folder (see "The kept store"): one line a player, the player's IIDX ID with the music
  id of the song and its difficulty (0 BEGINNER, 1 NORMAL, 2 HYPER, 3 ANOTHER, 4 LEGGENDARIA; the
  cabinet's own players' IDs, so the file stays in that folder; delete it to forget every player).
  A line kept by 0.2 (no difficulty) still gives the song, at the game's difficulty. The run log
  says how many entries were read and "kept for 1P (A)" / "restored for 1P (A)" (B, N, H, A, L),
  never an ID.

How: two hooks with a game script, each at a `call` of the game's music select: where a song is
chosen (the game's setter of its own "last song", the song's record in rcx: its music id is kept for
each card's player on the credit, by IIDX ID, `/dp` added in DP, with the chart that side has under
the cursor, asked of the music select's own list), and where the music select reads
that "last song" to open on it (at a credit's first stage, when the game has none of its own, the
script gives the player's song instead: the music id turned back into the game's record by the game's
own lookup, and the kept difficulty written first in the word the select opens a given song at,
0x18acd79a8 for each side, which it reads right after that call; the check is the game's
0x180893fa0, the one the music select runs for every bar). What the game then does with the song is its own: find its folder, open it, put the
cursor on it, or open where it always does when the song isn't in the list it shows. Made for the
program of data version 2026081900: each hook carries the game's bytes at its place, so on another
program both are left out ("isn't the program this mod was made for" in `pc.log`) and the game is
as it is. A fault in the script stops it (said in `pc.log` and on the window) and its hooks then do
nothing: the game's own opening, nothing lost but the mod's help.

What isn't changed: the CLASS mode (no song list), the demonstration in the attract, the game's own
saving of the player's options and difficulty.

## The 64-bit PC beatmania IIDX's way back to the attract (`games/iidx33/mods/back-to-attract`)

Holding **1, 5 and 9** together on either 10-key (a player's own, beside the turntable, as the
older-cabinet mode reads it, or HIRAKU's keypad keys) ends the credit being played and brings the game
back to its title, ready for the next coin or card: for a cabinet left with a credit running, or a
player who wants out. It ends the credit only through the game's own ways, so the players' sessions
close as they always do:

- **Inside a play mode** (STANDARD and the others: the music select, a folder open or not, its option
  panels, a song being played, the stage result, the screens between stages): the mode ends as after
  its last stage. The game shows its own card out (the players' information pages, "saved", GAME OVER)
  and sends what it sends at any game over, the same calls in the same order: `pc.visit`, `pc.save`
  (the credit's plays, the player's options and settings), `cardmng.inquire` (its update) for each
  card, then the title. That takes as long as the game's card out (about 40 s on the test rig; START
  doesn't shorten it). A song cut short is never sent (`music.reg` comes only at a stage's result,
  which it doesn't reach) nor counted: the save lists only the stages the credit finished. For a
  guest (no card) the game sends its guest play log, `pc.playend`, as at any guest's game over, and
  no card calls. At a song's start the game takes no TEST: the mod waits for the moment it does, a
  second or so.
- **Before a play mode** (card entry and PIN, name entry, the mode select, the DJ VIP PASS screens,
  the tutorial a new player or a guest is shown): the game's own forced card out, what it does when
  the TEST switch is pressed in a credit: `pc.logout` for the card already read, the cards given
  back, then the game's own PASELI abort step (its scene for a payment left half done). Nothing was
  played, so nothing is saved; a guest's credit sends nothing more (the game's TEST press doesn't
  send its `pc.playend` either). The game would then open its test menu; the mod sends it to the
  title instead (the game's own step after a card out): within a second.
- **Nothing** in the attract, the title, the test menu, the game's start-up checks or a card out
  already running ("no credit being played: nothing done" in the run log); a second hold while the
  credit is ending does nothing more.
- **The setting** "Hold 1 + 5 + 9 this long" (the launcher, **Mods…**, the mod, **Settings…**): in
  milliseconds, 1000 by default; 0 acts as soon as the three are down together. The keys must stay
  down that long together; after acting, they must come up before they count again.
- **The run log** says on which 10-key (1P, 2P) and where ("at the music select"), which way the
  credit ended, and "back at the title" with the seconds it took. The 10-key is read for 1, 5 and 9
  only: no other key, PIN digit or card number is kept or logged.

How: four hooks with a game script. The 10-key is read where the game reads it (after each poll of its
reader unit, the unit's key level: digits 1, 5 and 9 together). Every scene's update asks the game's
own "TEST pressed?" test: once, the script answers yes, when the game itself takes TEST (its own flag
for that), so the game's code for a TEST press in a credit runs. Inside a play mode the script then,
at the top sequence's choice of what follows, takes back the forced card out the TEST asked for, so
the game takes the case it takes after a mode's last stage: its card out, then the title. Before a
play mode the forced card out runs as it is, and after it the top sequence is given the step it takes
after a card out (the title), not its test menu. Nothing of the game's is copied or replaced: four
`call`s or instructions hooked, two of them only read. Made for the program of data version
2026081900: each hook carries the game's bytes at its place, so on another program all are left out
("isn't the program this mod was made for" in `pc.log`) and the game is as it is. It goes with
`older-cabinet`, `premium-start`, `keep-song-position` and `credits-at-start`.

What isn't checked: a real cabinet's 10-key and reader, and a real network server (the test rig's
server answered `logout` and `save`); two players in one credit with two cards (the rig reads one
card).

## beatmania IIDX EMPRESS's timing panel (`games/iidx16/mods/timing-panel`)

The first mod written from this page alone (2026-12-01), for the program of 2009072200 (the
unpacked `bm2dx.exe`, `program` its SHA-1). While a song plays, a panel shows for each player:
FAST and SLOW (presses judged early and late that weren't a PGREAT), the last press's judgement and
its distance from the note in frames and milliseconds, the mean distance in milliseconds, the EX
score against AAA's pace ("AAA -12": EX, PGREAT 2 and GREAT 1, less 8/9 of twice the notes gone by
so far, judged or missed; at the song's end, of every note it reached), how many presses were judged, a chart of every judged press of the song by its distance (-15 to +15 frames)
over the game's own windows (PGREAT gold, GREAT blue, GOOD green, BAD purple; the mean a line), and
each lane's FAST and SLOW (keys 1-7, S the turntable) where the panel is wide enough. The counts
start again as each song starts (not the attract demo's, which plays on autoplay: its presses
aren't counted), and the last song's stay on its result screen and after.

Where it goes. In a 16:9 window (the usual case: the game's 640x480 is shown 16:9, as on its
cabinet, so it fills the window) there are no bars beside the picture, and the panels go over the
middle of it, the movie between the two lane fields (27 % to 73 % of its width), in its top two
thirds: player 1's on the left of the middle, player 2's on the right, side by side, never over a
lane field or the gauges and score boxes under them. Once the song is over (its chart has stopped:
its position word still for three quarters of a second), each player's panel there becomes a
small strip (FAST, SLOW, the mean, the pace, the judged count) in the result screen's empty middle,
between the players' number boxes and above the song's name, player 1's above player 2's, so the
grade and the graphs show; it stays until a chart runs again (the next song's; the attract demo's
brings the full panel back, with the last song's counts). The screens after the result aren't told
apart: the next music select shows the strips too, over its middle. In a window wider than 16:9 (bars of 120
pixels or more beside the picture) each player's panel goes in a bar: player 1's in the left one,
player 2's in the right one, or both in the bar **Panel's side** asks for (that setting is for the
bars only: over the picture each player's panel keeps its place). A player's panel shows once
they have pressed in the song (player 1's until then). Settings: **Panel** (on/off), **Panel's
side** (each player's, left, right), **Timing chart** (on/off); the action **F8** shows or hides the
panel while playing.

How: a game script hook (`game.lua`) where the judging routine (0x4884d0) has judged a pressed lane
(0x488688: the distance in dx, the judgement in si, the lane on the stack), found by its bytes
with the tables it reads (`[[find]]`); one at the chart's start (0x4894bc, its position set to 0);
one where a note goes past its windows, judged or not (0x488c7d: its lane in eax, the note at esi,
whose byte at +0xa says whether it was judged: the misses, for the pace).
It only reads. A press counts as the game counts it: not while the demo's autoplay is on, not when
the lane has no note left (the game shows no judgement then), not a press too early for any window.
A turntable's distance is the game's, one frame less than its keys'. Milliseconds are frames times
the chart's frame (16.65 or 16.68 ms, the monitor check's). Distances are whole frames: the
game judges no finer, so the mean of a player who presses on time is near +0.5 frame (PGREAT is a
distance of 0 or 1).

With HIRAKU's own judging changes: `--press-time` moves the pressed lanes' distances before the
game judges (runtime/pc/press.c, which takes the judging routine's one call): the hook is inside
that routine and sees the distance moved, what the game judges. With the high frame rate mod
(`high-frame-rate`), the charts are in half frames and HIRAKU takes the distances back to the
cabinet's whole frames before the judging: the panel shows cabinet frames, and the chart's frame
it reads (halved by that mod) is doubled back for the milliseconds. Both mods load together (no
byte of the one's is the other's).

The other PC IIDX programs (only their files searched, nothing run): the judging place's pattern is
in none of 10th style to GOLD nor DJ TROOPERS; DJ TROOPERS has the chart start's and the chart
frame's patterns, the others none; 9th style not looked at. A port needs the place found again (and
`game` and `program` are EMPRESS's anyway).

Checked (Wine, a nested session at 60 Hz, scripted stages from a test card, 2026-12-01): on each
stage's result screen the panel's count of judged presses is the game's PGREAT + GREAT + GOOD + BAD,
and its FAST + SLOW those less the PGREATs: 66 (5/1/22/38), 71 (4/3/30/34) plain; 85 (8/5/30/42)
with `--press-time`; 83 (6/5/34/38) with the high frame rate mod (its distances shown in the
cabinet's frames: a BAD 10 frames late, 166.5 ms); 95 (8/4/36/47) for player 2 alone, in the right
bar, player 1's panel not shown; two players at once in a 16:9 window (beginner mode, both
pressing): both panels over the movie, no lane covered, 23 (2/1/6/14) and 21 (0/1/7/13), each
side's as its own side of the result screen. The pace line: EX as the result screen's (2 x PGREAT +
GREAT), and its notes gone by equal to the judged presses and the result screen's POORs in a
normal-mode stage (291 = 94 + 197, a failed stage: the notes it reached, not the chart's 760) and
for player 1 in the two-player stage (98 = 23 + 75); in beginner mode it was over by 2 (player 2)
and by 5 (a stage nobody pressed in: 55 against 50 POORs), not understood (perhaps notes going by
after beginner mode's stage has ended). The chart's whole note count wasn't found, so the line at a
song's end is against the notes it reached. The attract demo and a tutorial's demonstration counted nothing;
the panel kept the song's counts on its result screen and the next stage's music select; the action
(fired by the script's `Mod action panel`) hid and showed it. Not shown: that the game judges the
same with and without the mod in a like-for-like run: the test stage's song (chosen by the music
select's timer) and its start differed from run to run with or without the mod, so no two runs
played the same presses against the same notes. The hooks write nothing (the game script reads
only; the hook's code puts every register and flag back). Two players at once not run. Not checked
on Windows or a cabinet. The script's cost: about 0.05 ms a frame (hiraku-pc's log).

## How the layers work

- **Patches:** every frame, before the game's frame runs, each patch looks at its address: with
  its `replace` bytes already there, nothing to do; with its `original` bytes there, it writes
  `replace` and tells the core (`Core::code_changed`), so a core that runs translated code
  translates that part again; with anything else there (code not loaded yet, another version of
  the game), it waits. `once` patches stop looking once applied. The log says when each patch is
  first applied.
- **Media:** a byte range of an image is replaced as the image is read (`runtime/shell/overlay.h`),
  in the image layer every HIRAKU core reads its media through (`runtime/dev/image.h`), and in
  the Python core's disk reader (PCSX2 Reliquary's, through the `Hiraku::disk_read` hook). Writes
  the game makes there go to the game's own save copy of the disk as before, but reads of a
  replaced range keep returning the mod's bytes.
- **Files on ISO 9660 discs** are found by their path in the disc's directory (data tracks of 2048
  bytes a sector, or 2352 with the sector's 16-byte header and 288-byte trailer around them) and
  replaced as `[[bytes]]` of their sectors.
- **Files on Konami Python 1 disks** (`runtime/host/pythondisk.cpp`; the file system is told in
  `tools/popnfs.py`): the disk's directory (sector 0x4800) gives a file's place by the hash of its
  name. The mod's file is packed the way the game reads that file (LZSS for pictures, with its
  size first; a folder's `system.idx` as it is, with its size first; the IOP modules as they
  are), unencrypted (the game decrypts only files that carry a tag), and laid in the file's own
  sectors when it fits there, else in the unused room after the last file (checked to be zeros).
  The directory, with the file's new place, size and byte sum, is laid over the disk's (its own
  sum made again), so the loader and the disk check find it. A name the disk doesn't have is
  added to the directory. The game's program (`ee/boot/game.bin`) isn't replaced this way: its
  code and text are `[[patch]]`es. A file of the same content can still change the game's
  timing: packed again it is a little longer or shorter, or somewhere else, so it loads a frame
  sooner or later (pop'n music 14's title loop then shows a different animation; the play case
  joins up again once a song starts).

## The PC games

pop'n music 15 and later are Windows programs that HIRAKU runs as they are (PLAN.md section 30),
so their memory and files are the game's own process's, not an emulated machine's:
- **Texts** (`[[text]]`) are looked for in the program file at the start and become patches.
- **Patches** go to HIRAKU's DLL in the game (a list in the save folder, `mods-patches.txt`),
  which looks at each one as the program is loaded (before any of its code runs) and before each
  picture, with the same rules: `original` there (its carried bytes: `??` above), `replace` goes in
  (read-only pages too: code, constant text); `once`; no `original`, written every time (a cheat).
  The log (`mods: ... patch at ... in place`) says when the game's process has put one in. In
  `mods-patches.txt` a byte not carried is `??` in ORIGINAL; a DLL older than this (0.17.0 and
  before) can't read such a line and leaves that patch out ("couldn't be read: left out").
- **`[[rate]]`** (the 32-bit PC games, 2026-10-27): the words it watches are the game's own, which
  HIRAKU's DLL copies out before each picture; while it is on, hiraku-pc lets the game draw `hz`
  pictures a second (its clock, its sound and the window's pacing go on without a jump; on a
  display slower than the rate, the pictures between two shown ones aren't shown), and the DLL
  counts the cabinet's ticks itself, putting `while_rate` and `between_ticks` patches in and out
  before each picture. A frame that only shows the last picture again (the game drew none: a load,
  a hitch) isn't counted as the watched word standing still. Not the 64-bit pop'n (already 120).
- **Files**: the PC games' mods are folders of files at their paths, as
  [ifs_layeredfs](https://github.com/mon/ifs_layeredfs) has them for the later games: a file at
  `<mod>/a/b` is the game's `data/a/b` (any case). The game opens the mod's file instead, whole,
  any length (`mods-files.txt` in the save folder lists them; the save folder's `pc.log` says when
  the game first opens each). `[[file]]` with `medium = "data"` and the file's `path` under it
  does the same from a file elsewhere in the mod. `[[bytes]]` doesn't apply (no disk image).
  The path is matched however the game writes it: `\` or `/`, a doubled one (IIDX EMPRESS opens
  `..\data\sd_data\\...`), `.\`, `x\..`, a separator at the end, any case.
- **New files** (the 32-bit games under hiraku-pc but pop'n 15-18, 2026-11-21: IIDX 9th style to
  EMPRESS, the ee'MALL station): a file the game's data folder lacks is added to it, new folders
  too: the game opens it, looks at it and finds it at `data/a/b` as if it were there, and a
  listing of its folder (`*.*`) shows it, each name once (a replaced file with the mod's file's
  size). Where two mods have the same file, the first in the list wins, as for replaced files; a
  new folder in two mods lists both mods' files. `[[file]]` with `medium = "data"` and a `path`
  the data folder lacks adds that file. Never the game's: `mod.toml`, `macros.txt`, the files a
  table names (`from`), anything hidden (a name starting with `.`, folders and all), and a path
  that would go under one of the game's files or over one of its folders; anything else in the
  folder is, a readme at the top too (`data/readme.txt`, which no game asks for). hiraku-pc says
  how many files were added and the first; the DLL's `pc.log` line counts replaced files, new
  files and new folders. DirectShow opens IIDX's movies itself: a new or replaced
  `movie/NNNN.4` reaches it by the name the game hands it. A `[[files]]` folder whose `when`
  holds (above) is laid as the mod's own folder is, before it: its files replace and add too. pop'n 15-18 keep the old way: a file
  their data lacks is left out (said in the log, with the first), as 15 checks its files by
  their scrambled names against `dat.bin` and 16-18 take no mods' files yet. Other media (disc
  and disk images) take no new files either.
- **The game's check of its data**: pop'n music 15 keeps an MD5 of every data file in its
  program folder's `dat.bin` and checks a twentieth of them at each boot (error 5-1503 when one
  differs). HIRAKU runs the program from a copy in the save folder, and writes that copy's
  `dat.bin` at each start from the program's own, with the mods' files' MD5s for the files they
  replace: the check passes, and a game without mods is checked against Konami's list as it was.
- pop'n music 15's data files have scrambled names (`data/mbyukaomrfknhnko/...`); which file is
  what is the mod's business, as for any game.
- pop'n music 16-18: patches work (checked on 18, 2026-10-22: a boot-screen string). Files not
  yet: their data lists (`dat0.bin`...) are encrypted (AES-256 with the key in the program) and name
  the files by their logical paths, while the disk holds numbered folders libavs maps them from;
  a mod's files need both worked out (PLAN.md section 30, PC-6).

- **The 64-bit PC pop'n** (`[pc] loader = "pc64"`): a mod's folder is laid over the game's data
  folder, new files too, the first mod winning. Its music data (popnhax's XML, any `.xml` in the
  folder: `<music id>` with its texts, characters, `display_bpm` and `<chart idx>` files) brings back
  the songs the game left out, each whose Normal chart's `sd/<folder>/<file>.ifs` is there; a
  picture the game reads from inside one of its packs (a song's banner `kc_NNNN.ifs`, its
  background) can be a whole file in the mod's folder named after the pack, as ifs_layeredfs's
  (`tex/system/kc_diff_ifs/kc_0001.ifs`). Its `[[patch]]`es name the module they're in
  (`module = "popn.dll"`, `address` an offset in it: the 64-bit game's addresses don't fit the
  table), each put in when the game is loaded and checked each frame (`mods: patch at ... in place`
  in `pc.log`); a patch with a module isn't for the 32-bit games (left out, and said). HIRAKU's
  `games/popn29/mods/`: `every-market` (the songs and characters a cabinet's market leaves out,
  listed in every one) and `usa-pictures` (the USA's market on data without its pictures).
  The save folder's `pc.log` lists the songs brought back
  and those left out (PLAN.md section 34; how to install a pack: [SONGS-BACK.md](SONGS-BACK.md)). Songs past the game's
  own (custom songs) work too. HIRAKU's e-AMUSEMENT server keeps their scores, but they haven't been
  seen read back in the game yet. Not yet: PNGs in the `_ifs` folders.

- **The last 32-bit PC pop'n** (`[pc] loader = "pc32"`): a mod's folder is laid over the game's
  data folder (new files too, the first mod winning), and inside the game's packs as ifs_layeredfs
  lays them out: `<mod>/sd/system/system28_ifs/system28.2dx` is the member `system28.2dx` of
  `data/sd/system/system28.ifs`, for any pack the game mounts (a pack inside a pack too). The save
  folder's `pc.log` lists the files and members read from the mods (`mods: ...`). Its music data
  (popnhax's XML, any `.xml` in the folder) brings back the songs the game left out, each whose
  Normal chart's `sd/<folder>/<file>.ifs` and banner are there (`songs: ...` in `pc.log`), songs past
  the game's own too, and charts it adds to the game's own songs. Pictures as PNGs work too
  (`<pack>_ifs/tex/<name>.png`, as translations have them): each is converted for the game the
  first time it's shown in a run (`mods: picture ...` in `pc.log`), its size the game's, or the
  mod's own `tex/texturelist.xml`'s; not yet `dxt5` pictures, nor new pictures without a list of the
  mod's (PLAN.md section 35). A mod's `[[patch]]`es and `[[rate]]` go to the game's DLL as the other
  PC games' do (its addresses as `popn22.dll` lays itself out, from 0x10000000), and `[[text]]` is
  looked for in that DLL.

- **Hooks** (`[[hook]]`, the 32-bit PC games, 2026-12-01): hiraku-pc hands them to HIRAKU's DLL
  in the game (a list in the save folder, `mods-hooks.txt`), which puts each in as the program is
  loaded, before any of its code runs, after the patches: the instruction at `at` and those after
  it, up to 5 bytes, become a jump to code of HIRAKU's that saves the registers and flags, runs the
  hooks at that address in the mods' order, puts the registers back as the hooks left them, runs
  the instructions it took the place of (moved: a jump or call among them made to land where it
  did, a short one long) and goes on after them. The hook runs on whichever of the game's threads
  reaches the instruction, several at once if they do (a count loses none). A hook's memory is the
  program's own (its data, at the program's addresses: written where the program is writable); a
  value from a setting follows it while playing (an action's key moves it at once). A hook's
  `count`s go back to hiraku-pc and are said at the end. `original` (hex) names the bytes the hook
  expects at `at` (one made for another revision of the program never goes in): while they aren't
  there the hook waits, looked at again before each picture (a program that unpacks its code), and
  the log says so. **Refused, left out** (the game plays on without it; `pc.log` says why, with the
  bytes there, and hiraku-pc's log too): an instruction HIRAKU doesn't know among those its jump
  would cover; code that ends (ret, jmp, int3) before 5 bytes; a loop, jecxz, a far jump or a
  16-bit jump among them; anything in the program that jumps or points into those bytes after the
  first (a loop's branch back, a switch's table, a call from elsewhere: found by reading the whole
  program at start, and where the code just before can't be made out, a byte that could be a short
  jump there is enough); a `[[patch]]` over them (the patch goes in, the hook doesn't); the bytes of
  a hook before it in the list (another address; hooks at one address all go in); memory that isn't
  the program's, or is read-only where the hook writes it; `esp` written (refused as the mod is
  read). With no hook nothing is added to the game: no code, no check on the way. A hook costs a
  few nanoseconds each time its instruction runs (about 8 ns more for a count, measured under Wine).
  `skip_to` and `return` (with `pop`) end the instruction's run there, when the hook's `when`
  holds (alone too: a hook that only returns); `base` and `when_base` read and write memory at a
  register plus the address, each time (a bad address: the step does nothing, never a crash). A
  hook's `call` runs a function of the mod's game script (below, "Game scripts"). `when =
  "setting:NAME"` with `min`/`max` gates a hook on a setting's value (an action's `do = "hold"` holds
  one at its max while a key is held). The 64-bit PC games have them too (above, "Hooks and game scripts
  on the 64-bit PC games"). A program Wine moves takes the
  mods' addresses with it: a DLL by its preferred base (below), an EXE marked DYNAMIC_BASE by the base
  in its file (Wine writes the new one into its header in memory; the games' EXEs aren't so marked).
- **Patches whose bytes are a setting's** (2026-12-01): `[[patch]]` with `value = "setting:NAME"`
  (and `size` 1, 2 or 4 bytes, default 4; `scale`) in place of `replace`: its bytes are the setting's
  value times its scale, rounded, little-endian (the machine's order on the emulated cores, which
  have it too), its `original` as long as `size` (required). When the setting moves (an action's
  key, a script), its bytes are written again before the next picture, where its own last ones are
  (another patch's bytes there are left alone).
- **`[[find]]`: an address by the program's bytes** (2026-12-01; the PC games for now): a place in
  the program found by a pattern as it's loaded, in the game's process, before any patch or hook:
  ```toml
  [[find]]
  name = "demo_loop"             # letters, digits, _ and -
  pattern = "53 32 db e8 ?? ?? ?? ??"   # hex, ?? any byte; at least 4 known, the first known
  offset = 3                     # (optional) from the place found
  # nth = 2                      # the n-th place (left out: it must be the only one)
  # read = "call"                # where the call or jump there goes; "u32": the address stored there
  # from = 0x10001000            # (optional) where to look, as the mod writes addresses (default: the
  # to = 0x10200000              #   program's code)
  [[hook]]
  at = "find:demo_loop"          # `at`, `skip_to` and a [[patch]]'s `address` take "find:NAME"
  count = "frames"
  ```
  A find not found, found in more than one place without `nth`, or whose `read` isn't there, is
  said in `pc.log` and hiraku-pc's log ("mods: X: [[find]] demo_loop not found: the tables naming it
  are left out"), and every table naming it is left out: never a guess. `requires` lists `find`. A
  game script reads one by `hk.found("demo_loop")` (nil: not found; with `read`, the address read
  there, at the program's preferred base: `hk.moved` it before `hk.read*`; a word of the game's data
  found this way, by the instruction that uses it, is what a script on another revision needs), or looks itself with
  `hk.find(pattern [, from, to])` (a list of the places, as the mod writes addresses; it reads the
  program as it is then, with the hooks' jumps and the patches in it, where `[[find]]` reads it
  before any of them).
- **Texts on the 64-bit PC games** (2026-12-05): `[[text]]` is looked for in the game's DLL file
  (or `module`'s, in the game's `modules/`) as Windows lays it out, any size, `from` and `to` as
  offsets in the module or addresses at its preferred base. One that fits its room (the string,
  its zero, and the zero padding after it up to the next 8-byte boundary, but never over a place
  something else points at) becomes a patch, put in once. A longer one is **moved**: the loader
  puts it in a block of its own within 2 GB of the module, and points every reference there: the
  8-byte pointers the module's relocation table names (a table of messages), and the code's
  rip-relative operands (`lea rdx, [rip + text]`) at its first letter, found by decoding the
  module's code. It is refused, the log saying why, when its references can't all be made out for
  sure: none found, one into its middle, or code bytes that could address it when decoded from
  another start; then `refs` lists the instructions using it (their addresses, as a disassembler
  shows them), and the engine checks each one addresses it. The loader checks it all again in the
  game's process before it moves anything (the string's bytes, each pointer, each operand) and
  leaves a move out whole when one doesn't hold. hiraku-pc's log has one line a moved text
  (`mods: ...: "..." at +0x... is moved (1 pointer, 2 code references found)`), `pc.log` the
  block (`mods: N texts of game.dll moved to ...`). Code that reaches a string by an offset from
  another (a table walked by index), or a copy the game made while its DLL was starting, still
  sees the old text. There is no limit to the 64-bit games' patches and texts (the 32-bit ones
  take 256).
- **A fallback face for missing letters (`[[font]]`, the 64-bit PC games, 2026-12-05)**: a game
  that draws its text a letter at a time through Windows' GDI (`GetGlyphOutlineW`, or
  `GetGlyphOutlineA` with Shift-JIS codes) gets each letter its face lacks from the face the mod
  names, at the game font's em size, with that face's advance, box and origin (the baseline is
  shared), so the game lays it out as any other. "Lacks" is decided by HIRAKU the same way on Wine
  and Windows (Wine would fill it from a face of its own; Windows draws the face's missing-glyph
  box, or a blank as wide as the em): the face has no glyph for it (or only `.notdef`), or its
  glyph has no ink and the letter isn't a space. A `[[font]]` with `for` is for that face of the
  game's (`HK_PC64_FONT_LOG=1` lists the faces it makes), one without for every face; the first
  mod's wins. `pc.log` says each rule (`fonts: letters ... lacks drawn from "..."`) and the first
  letters taken (`fonts: U+00E9 isn't in "..." (18 px): ...`); a fallback face that isn't on the
  PC is said and left out. Without a `[[font]]`, the game's GDI calls aren't touched. `rise`
  moves the bitmap formats' origin only. Not yet: letters Shift-JIS can't encode on the narrow path.

- **Addresses in a DLL game are the DLL's own, at its preferred base** (2026-11-22): the last
  32-bit PC pop'n's `popn22.dll` (0x10000000) and the 64-bit pop'n's `popn.dll` (0x180000000) don't
  always load there (Wine 11.22 moves every DLL that has a relocation table when the program
  starting it is marked DYNAMIC_BASE, as HIRAKU's loaders are: a new place each run; Windows may
  move one whose place is taken). A `[[patch]]` address, a `[[hook]]`'s and its memory's, a `[[rate]]`'s words, `[[text]]`'s places
  and the debug switches' addresses (`HK_PC_WATCH`, `HK_DBG_REC`) are written as a disassembler
  shows the DLL at its preferred base; the game's side moves each one inside the DLL by where it is
  now, and a patch's `original` and `replace` bytes at the fields the DLL's relocation table names
  (an absolute operand: `add [0x10de78dc], ebx`) are compared and written as relocated (`replace`'s
  only where it still holds an address in the DLL: a nop over the operand stays a nop). `HK_PC_DUMP`
  names its files by the preferred address too. A 64-bit patch with `module` still gives an offset
  in that module. `pc.log` says where the DLL is (`mods: popn22.dll at ..., not its own base ...`).
  The EXE games (pop'n 15-18, the PC IIDX games, the ee'MALL station) are at their own base:
  nothing changes there (`runtime/pc/imagebase.h`).

## Per core

| core | patches | media |
|---|---|---|
| DJ Main | data and code (the 68000 is interpreted) | the hard disk |
| System 573, Twinkle | data and code: pages of code the recompiler's blocks came from are write-protected, so a patch moves their epoch on and the blocks are checked again before they run (a patched block runs interpreted) | CDs (a cue sheet's data file), the hard disk, DVD |
| Firebeat | data and code: the program runs translated ahead of time (recompiled, or the executor's steps), so a function a patch changes runs interpreted from its next call on (the log names it) | CDs, the SPU's disk or DVD |
| Konami Python 1 | data and code (the EE recompiler's blocks over a patch are cleared) | the hard disk, the CF card (PCSX2 Reliquary's reads, through `Hiraku::disk_read`); files by name on pop'n music 14's disk |
| Konami Python 2 | data and code | not yet (its disk is PCSX2's DEV9 ATA) |
| PC (pop'n music 15 on) | data and code, at the program's own addresses (`popn15.exe` from 0x400000, as a disassembler shows it); HIRAKU's DLL puts them in place inside the game's process, as the program loads and before each of its pictures | the game's files, whole: a file in the mod's folder at its path under the game's `data` folder (or `[[file]]` with `medium = "data"`) is read instead of the game's |

Checked (2026-10-19): pop'n music 14, a test-menu string patched once its program had loaded,
and the disk's boot header laid over with its own bytes (the play case's digest unchanged, the
read logged); DDR 2ndMIX, a CD sector range and `PSX.EXE` as a `[[file]]` laid over with their
own bytes (3,000 frames unchanged); the launcher passing the mods and starting the mod set's saves
from a copy.

Checked (2026-10-19): pop'n music 14's `image/256_title/0.gzz` (the attract screens' small
lettering) as a `[[file]]`, unchanged (the play case: the title loop's timing moves, the rest of
the pictures the same) and with its bytes changed (the coin count's digits changed on screen).

Firebeat code patches (checked 2026-10-20 on pop'n music 4, in its own binary and in
`hiraku-firebeat`): a function whose code a patch changes runs in the interpreter from its next
call on, reading the code as it is now; a call already under way finishes in the translated code,
so a loop that never returns (a game's main loop) keeps its old code. The two binaries give the
same run, frame for frame. Two costs: the interpreter takes interrupts between any two
instructions where the translated code takes them at its polls, so even a patch that changes
nothing moves the machine's timing a little (pop'n 4: the picture the same in every frame, the
sound reaching the same total a few frames apart); and it is slower, which shows only in a
function the game calls very often (pop'n 4's message poller, called ~3,000 times a frame: 1.1 →
3.8 ms of host work a frame). In `hiraku-firebeat` the rest of the program keeps its speed: the runs the
executor remembers and replays are forgotten once when a patch first changes a function, and a run
that reaches a changed function is never remembered.

pop'n music 13 and 14 keep their program (`ee/boot/game.bin`) encrypted on the disk, so its text
and code are changed with `[[patch]]` once it's loaded, not on the disk.

## pop'n music 14's disk

`tools/popnfs.py IMAGE list` lists its files (10,165: 10,010 named from the game's own strings and
index files, the rest as `#hash`), `tools/popnfs.py IMAGE extract NAME... OUT` writes them as the
game uses them (decrypted with the keys in the disk's own loader, unpacked). What's there:
`image/<folder>/` holds the pictures (`.gzz`: a `GC` header, then the picture), each folder with
its `system.idx` listing them; `iop/modules/` the IOP's drivers; `ee/boot/game.bin` the program.

A picture, for a mod: export it (`tools/popnfs.py IMAGE pngs image/256_title OUT`), edit the PNG
(same size) and put it in the mod's folder at its path (`image/256_title/1.png`); or convert it
yourself (`tools/popnfs.py IMAGE frompng image/256_title/1.gzz title1.png files/1.gzz`) and name
`files/1.gzz` in a `[[file]]`. 16-bit pictures (song banners `kc/`, backgrounds,
characters) take any colour; the 8-bit ones (the `256_*` folders: the menus' lettering and
parts) share their folder's 256-colour palette, so the PNG's colours become the nearest of it.
The songs are not in these files: each has a 20 MB slot after them, its parts scrambled with
the slot's number. `tools/popnsong.py IMAGE list` lists the 749 songs' slots and
`tools/popnsong.py IMAGE extract SLOT OUT` writes a slot's keysounds, charts, music and preview
(PLAN.md section 20). Mods can't add or change songs yet.

Its menus' pictures are lettered sprites: each folder's `system.idx` names them and gives their
rectangles as pop'n music 11's pack index does (without its leading size word; the rectangles
8-byte aligned), so a translation edits the PNGs at those rectangles. The mode select is
`image/mode_sel` (cards, captions, the blue/red button lines, cut into pieces for their exit
animation, each with a white twin for the flash), the button select `image/button_sel`, the song
select's EASY/HARD board `image/enjoy_ms`, the bottom bar's button guides `image/256_cmn` and the
how-to-play `image/256_tutorial` (each phrase in pieces that animate on their own, most with a
white `_BG` shape behind).
Where the rectangles start after a `system.idx`'s sprite names varies from folder to folder
(2 to 12 bytes on): the start that gives rectangles that fit the textures and don't overlap is
the right one. pop'n music 14 keeps much of its text in the program's memory too (the program
runs from 0x1700000): the song table is 700 records of 0x30 bytes from 0x193d7e8, each with its
genre at +0x10 and its comment at +0x14 (the comment line is the CHALLENGE song select's ticker,
which takes plain ASCII; ENJOY's song select has none); and around it the EXPERT courses'
descriptions, the random-song menus, the norma explanations, the card and network messages, the
characters' quips, names and items, and the story mode's narration (split across strings in the
middle of words: the highest address is read first). Leave alone the name entry's tables and
its list of refused words at the end of that area, which the game compares input with.
pop'n music 13 Carnival is laid out the same way, its program's data a little lower: the song
table is 649 records of 0x38 bytes from 0x1941940 (genre and comment pointers at the start of
each), most of its comments and messages the same text as pop'n music 14's, and its own set of
characters' reactions. Its pictures are the same kind of folders (`modeselect`, `buttonselect`,
`enjoy`, `256_card13`, `norma`, `hariai`, `expert_sel`, `result_e`), drawn in its circus style.

## Cheats

`tools/modimport.py GAME FILE OUTDIR` turns a PCSX2 patch file (`.pnach`) or a MAME cheat file
(`cheat.xml`) into mod folders, one per cheat, in the machine's byte order: copy the ones wanted to
the game's mods folder. Only plain writes come over (no conditions, no parameters); they have no
`original`, so the warning above applies.
