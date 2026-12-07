# Vay: Easy on the Eyes

An unofficial **native Linux** version of **Vay** (Sega CD, Working Designs 1994), made with
static recompilation: the game's own 68000 code is translated to native code, so there is no
emulator interpreting it. On top of that it adds **240 Hz smooth scrolling**, a **60 Hz
mode for plasma and CRT TVs**, **PlayStation 3 controller** support, a few **Easy on the
Eyes** options and **save states**.

**New in 0.3.0:** Gentle start (the map eases in when you start walking), Screen: TV 60 Hz
for plasma/CRT televisions, PlayStation 3 controllers (the controller you press a button
on plays; the PS button opens the menu).

**Two ways to get it:** download the AppImage from
[Releases](https://github.com/gabbycat4/VayRecomp-EasyOnTheEyes/releases), or build it
yourself (below). Linux x86_64 only; there is no Windows version.

**Bring your own game:** you need your own **Vay (USA)** disc rip (cue/bin) and your own
**Sega CD (USA) Model 1 BIOS v1.10**. Nothing from the game or the BIOS is included.

## Features

| | |
|---|---|
| **240 Hz map screens** | World map, towns and caves glide at your display's refresh rate (e.g. 4 pictures per game frame at 240 Hz): the map moves a quarter pixel at a time instead of jumping, people glide with it. Battles, movies and menus show the game's own pictures. |
| **Save states** | 9 slots in the in-game menu: Save State / Load State, any time (also in battles, movies and cutscenes). Picture, music and voices continue exactly where they were. Loading a state never changes your in-game saves. States belong to one version of the game; your in-game saves are what carries over to a newer release. |
| **Gentle start** | When you start walking, the map speeds up over a sixth of a second instead of jumping to full speed, so your eyes can lock on before busy floors (the Magmal cave) start to slide. Your party stays exactly where the game puts it; the side panel never moves. Built on **Steady camera** (the map follows at an even speed and comes to a soft stop). Both on by default (ported from the Lunar: Eternal Blue project). |
| **Screen: TV 60 Hz** | For plasma and CRT televisions (F1 > Video > Screen, applies at the next start). Exactly one new picture on every refresh of a 60 Hz TV, sharp whole-number pixels; "TV 60 Hz, fill" uses the whole screen. Monitor (240 Hz) stays the default. |
| **PlayStation 3 controllers** | USB or Bluetooth, also clones SDL doesn't know. With two controllers plugged in, the one you press a button on plays. PS button = menu. |
| **Smooth fine patterns** | Fine checker patterns (fences, shading) are shown as their average colour so they don't flash while scrolling. |
| **Soften busy floors** | Off, Light (default) or Strong. Floors made of tiny high-contrast dots (caves like Magmal, sand) are softened a little so they don't twinkle when you start walking. Backgrounds only: characters, text and the side panel stay sharp. Applies in battles too, so nothing switches on the way in or out. |
| **Pixel-perfect size** | Every game pixel gets the same whole number of screen pixels (black borders where the screen isn't a multiple). Off by default. |
| **Calmer dash** | Dashing moves 2 pixels per frame instead of 4: still twice walking speed, much easier to follow. Stays on the game's 16-pixel grid. |
| **Random encounters** | Normal, Half, Quarter or Eighth. Takes effect from your next step. |
| **Battle speed** | Normal, 2x, 3x or 4x: battles run faster (with sped-up sound); everything else at normal speed. |
| **Native** | Boot, movies, title, world map, towns, dungeons and battles run as native code. |

Every option is in the in-game menu (**F1** or **Esc**, or the controller's **PS** /
Home or Back/Share button; d-pad or left stick to move, Cross to choose, Circle to go back)
and is saved. Normal settings leave the game exactly as it was; in-game saves are
never touched by any option or by loading a state.

**Save states:** F1 > **Save states**: pick the **State slot** (1-9), then **Save State**
or **Load State** (greyed out while the slot is empty). A load closes the menu and the game
continues at once. A state made by another version is refused with a message.

## Playing

1. Download `Vay-EasyOnTheEyes-<version>-x86_64.AppImage` from Releases, put it in its own
   folder and make it executable (`chmod +x`).
2. Start it. The first time it asks for your **Sega CD BIOS** and your **Vay disc's `.cue`
   file**, checks the BIOS, and converts the disc once (it is remembered).
3. Your settings, saves (`vay.brm`), save states (`states/`), the converted disc and a log
   live in `userdata/` next to the AppImage. To update, replace the AppImage and keep
   `userdata/` (older save states are refused by a newer version; in-game saves carry over).

Needs on your system: **SDL2**, **python3**, and **Zenity or KDialog** (the file picker).
Keyboard: arrows, Z/X/C = A/B/C, Enter = Start. Controllers work (PlayStation: Square = A,
Cross = B, Circle = C). Hold A (Square) while walking to dash.

## Monitor or TV? One switch

| Your screen | F1 > Video > Screen | What you get |
|---|---|---|
| Computer monitor, 120-240 Hz | **Monitor** (default) | The map glides at the monitor's rate (4 pictures per game frame at 240 Hz). |
| Plasma or CRT TV, 60 Hz | **TV 60 Hz** | One new picture on every refresh, the TV is the clock, sharp whole-number pixels. |
| Same, but you want it bigger | **TV 60 Hz, fill** | The same, scaled to fill the screen (some rows one pixel taller). |

**Why a plasma wants 60, not 240:** a plasma or CRT flashes each picture briefly, so motion
already looks sharp, and its HDMI input only takes 60 pictures a second. What matters is that
no picture is ever shown twice. In TV mode VSync is on and the TV paces the game (no second
clock to drift against it), and each picture is handed to the graphics card a few ms before
the refresh, so a power-saving card never misses one. Gentle start, Soften busy floors and
Smooth fine patterns stay on. Measured on a 60 Hz display: 0 repeated pictures in 4,718,
no sound gaps.

**PC/TV setup:** set the PC's output to 60 Hz for the TV. On XFCE turn the compositor off
(Window Manager Tweaks > Compositor > untick "Enable display compositing"): a compositor
that syncs a second time makes pictures late; the game notices, switches its TV clock off
and says so in `userdata/logs/Vay.log` (look for lines starting with `[tv]`). For a quick
test without the menu: `VAY_SCREEN=tv ./Vay-EasyOnTheEyes-0.3.0-x86_64.AppImage`.

## PlayStation 3 controller

Over USB it works as soon as it is plugged in. For **Bluetooth**, pair it first: plug it in
by USB once, then in the desktop's Bluetooth settings (or `bluetoothctl`) trust/connect it
and press the PS button. With a PS3 and a PS4 (or any two) controllers connected, whichever
you press a button on plays. Every controller found is listed in `userdata/logs/Vay.log`
(lines starting with `[VAY-PAD]`). An unusual clone that still doesn't work: put a matching
line from SDL's `gamecontrollerdb.txt` into `userdata/gamecontrollerdb.txt`.

## How the 240 Hz works

The Sega CD draws 60 pictures a second; on the map the camera moves 1 pixel per picture
(4 when dashing). After each game frame the VDP state is copied and the picture is rebuilt
as layers in the VDP's own priority order (map, side panel, sprites; low and high
priority). The graphics card then draws 3 in-between pictures with the map shifted by a
quarter, half and three quarters of that frame's camera step, and each sprite slides from
its previous screen position to its new one (the party stays put, people glide with the
map). Every frame the layers are checked against the real picture; any frame that doesn't
match (screen effects, battles, movies) is shown as the game drew it. The game runs on its
own thread, and the layers are built there too, so the pictures keep an even rhythm
(measured at 240 Hz: 0 of 27,245 pictures dropped). Same method as
[Warriors of the Eternal Sun](https://github.com/gabbycat4/WarriorsOfTheEternalSunRecomp)
and [Final Fantasy I Origins](https://github.com/gabbycat4/FinalFantasy1OriginsEasyOnTheEyes).

## Tested

Played natively from boot through the opening, New Game prologue, the world map, towns,
caves, the spider boss and up to the third party member; many battles at every battle
speed; all options switched while playing. Save states: an automatic test saves, loads and
replays the game at the BIOS screen, the opening movie, the title, loading from disc, the
world map and a battle, and checks every frame (picture, both 68000s, Z80, VDP, CD drive,
PCM, FM/PSG and the finished sound) is identical; also across a restart. Played: loading at
the BIOS screen, world map, towns, caves, cutscenes, doors and battles at 4x. 0.3.0: PS3 and
PS4 controllers together (USB), TV 60 Hz on a 60 Hz display and on a plasma, 240 Hz with
Gentle start. **Not tested yet:** the rest of the game and the
ending. This is a strict recompiler: if the game reaches code that wasn't recompiled, it
stops with a message instead of guessing. If that happens, please open an issue with the
last lines of `userdata/logs/Vay.log` (and keep your save).

Linux x86_64 only. Windows: unsupported, untested.

## Building from source

```sh
git clone --recursive https://github.com/gabbycat4/VayRecomp-EasyOnTheEyes
cd VayRecomp-EasyOnTheEyes
bash tools/vay_engine_patches.sh            # engine patches (save states, capture probe)
# your BIOS as "Sega CD (U) - Model 1 v1.10 (1992).bin" and your disc as work/vay.sgcd
# (external/segacdrecomp/tools/segacd/disc_image.py your.cue work/vay.sgcd)
python3 tools/vay_generate.py capture    # runs the game interpreted to find its code
python3 tools/vay_generate.py generate   # native code from your own disc + BIOS
python3 tools/vay_generate.py build
bash tools/vay_state_test.sh             # optional: save-state self-test (save/load/replay)
bash tools/release/make_appimage.sh
```
The engine patches in `patches/` are applied in `external/segacdrecomp`'s working tree,
never committed there. Note: some capture profiles currently start from a
formatted backup-RAM save with a game file in it (work/bram/, not included); a fully
scripted capture is planned. `notes.txt` is the full development diary.

## Credits

- **Matthew Stanley (mstan)**: [segacdrecomp](https://github.com/mstan/segacdrecomp) and
  [segagenesisrecomp](https://github.com/mstan/segagenesisrecomp) (the recompiler and
  runtime this is built on) and SonicCDRecomp (the front end and launcher this started from).
- **insane**: the [Vay: Battle rate reduction](https://www.romhacking.net/hacks/6814/) hack,
  which pointed to the encounter counter used by the Random encounters option.
- The ares team (parts of the Sega CD hardware model), libchdr, SDL2.
- Built by gabbycat4 with Claude (Anthropic).

Vay © 1993 SIMS / 1994 Working Designs. This project is not affiliated with them or with Sega.

## Licenses

VayRecomp is licensed under the **PolyForm Noncommercial License 1.0.0** (`LICENSE`): free
to use, share and change for noncommercial purposes. The engine (segacdrecomp,
segagenesisrecomp) is under its own PolyForm Noncommercial terms; recomp-ui is MIT; the
ares-derived parts are ISC; libchdr is BSD. The AppImage carries all of these texts in
`usr/share/doc/vay/licenses/`.
