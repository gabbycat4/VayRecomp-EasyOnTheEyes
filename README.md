# Vay: Easy on the Eyes

An unofficial **native Linux** version of **Vay** (Sega CD, Working Designs 1994), made with
static recompilation: the game's own 68000 code is translated to native code, so there is no
emulator interpreting it. On top of that it adds **240 Hz smooth scrolling** and a few
**Easy on the Eyes** options.

**Bring your own game:** you need your own **Vay (USA)** disc rip (cue/bin) and your own
**Sega CD (USA) Model 1 BIOS v1.10**. Nothing from the game or the BIOS is included.

## Features

| | |
|---|---|
| **240 Hz map screens** | World map, towns and caves glide at your display's refresh rate (e.g. 4 pictures per game frame at 240 Hz): the map moves a quarter pixel at a time instead of jumping, people glide with it. Battles, movies and menus show the game's own pictures. |
| **Smooth fine patterns** | Fine checker patterns (fences, shading) are shown as their average colour so they don't flash while scrolling. |
| **Calmer dash** | Dashing moves 2 pixels per frame instead of 4: still twice walking speed, much easier to follow. Stays on the game's 16-pixel grid. |
| **Random encounters** | Normal, Half, Quarter or Eighth. Takes effect from your next step. |
| **Battle speed** | Normal, 2x, 3x or 4x: battles run faster (with sped-up sound); everything else at normal speed. |
| **Native** | Boot, movies, title, world map, towns, dungeons and battles run as native code. |

Every option is in the in-game menu (**F1** or **Esc**, or the controller's Back/Share
button) and is saved. Normal settings leave the game exactly as it was; in-game saves are
never touched by any option.

## Playing

1. Download `Vay-EasyOnTheEyes-<version>-x86_64.AppImage` from Releases, put it in its own
   folder and make it executable (`chmod +x`).
2. Start it. The first time it asks for your **Sega CD BIOS** and your **Vay disc's `.cue`
   file**, checks the BIOS, and converts the disc once (it is remembered).
3. Your settings, saves (`vay.brm`), the converted disc and a log live in `userdata/` next
   to the AppImage.

Needs on your system: **SDL2**, **python3**, and **Zenity or KDialog** (the file picker).
Keyboard: arrows, Z/X/C = A/B/C, Enter = Start. Controllers work (PlayStation: Square = A,
Cross = B, Circle = C). Hold A (Square) while walking to dash.

## How the 240 Hz works

The Sega CD draws 60 pictures a second; on the map the camera moves 1 pixel per picture
(4 when dashing). After each game frame the VDP state is copied and the picture is rebuilt
as layers in the VDP's own priority order (map, side panel, sprites; low and high
priority). The graphics card then draws 3 in-between pictures with the map shifted by a
quarter, half and three quarters of that frame's camera step, and each sprite slides from
its previous screen position to its new one (the party stays put, people glide with the
map). Every frame the layers are checked against the real picture; any frame that doesn't
match (screen effects, battles, movies) is shown as the game drew it. The game runs on its
own thread so the pictures keep an even rhythm. Same method as
[Warriors of the Eternal Sun](https://github.com/gabbycat4/WarriorsOfTheEternalSunRecomp)
and [Final Fantasy I Origins](https://github.com/gabbycat4/FinalFantasy1OriginsEasyOnTheEyes).

## Tested

Played natively from boot through the opening, New Game prologue, the world map, towns,
caves, the spider boss and up to the third party member; many battles at every battle
speed; all options switched while playing. **Not tested yet:** the rest of the game and the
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
