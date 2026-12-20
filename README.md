# Double Dragon II Recompiled

A native PC port of **Double Dragon II: The Revenge** (NES, USA Rev 1), built
with [NESRecomp](https://github.com/mstan/nesrecomp). The game's own 6502 code
is recompiled to C and runs natively, cycle-accurate, at the speed of the
real console, with additions the NES could never do:

- **120 / 180 / 240 pictures a second.** In-between pictures for high-refresh
  and FreeSync / G-Sync monitors, drawn at 4x resolution so things can move a
  quarter of a NES pixel at a time.
- **Still softening: easy on the eyes on LED/LCD monitors.** No flash each
  time the screen starts or stops moving ([see below](#still-softening-easy-on-the-eyes)).
- **Soft camera.** The scenery scrolls evenly, speeds up and slows down
  gently, and no longer hops when you win a fight.
- **Character glide.** Billy, Jimmy and every enemy glide between the game's
  30 Hz positions instead of hopping: walking, jumping, knocked through the
  air, or climbing a ladder two at a time.
- **No sprite flicker.** Every sprite is drawn every frame, in one fixed
  order (the NES can only draw 8 per line).
- **Steady HUD line** and an **edge crop** that hides the NES's scrolling
  garbage at the screen edges.
- An in-game **settings menu**, save states and rewind, two players with two
  controllers.

Everything above changes only the picture; the game itself runs exactly as
on a NES. Each feature can be switched off in the menu.

## What's new in 1.2

| Before | Now |
|---|---|
| A jump began with a hop and a stop, and the feet bounced on landing | One even movement from takeoff to landing |
| The picture jerked when the first fight was won, worst while running | The camera glides into the next area |
| New enemies on a ladder looked like a frame rate drop | They glide like everyone else |
| Feet split in two at the bottom edge of the street | Feet stay in one piece |
| Climbing a ladder could look like a double image | Much steadier |
| One late frame could start a long stutter | It recovers at once |
| A flash from soft to razor sharp at every stop | Gone, with still softening |

Measured over 13 minutes of play at 240 pictures a second: 6 late frames out of
48,201. The [release notes](https://github.com/gabbycat4/DD2Recomp/releases/latest)
tell the story behind each fix.

**You need your own ROM.** This repository contains no game data. You must
supply a dump of *Double Dragon II - The Revenge (USA) (Rev 1)*; the program
checks it is the right one before it runs.

## Download

Get the latest version from the
[Releases page](https://github.com/gabbycat4/DD2Recomp/releases/latest):

- **Linux:** `DD2Recomp-x86_64.AppImage`. Mark it executable (right-click,
  Properties, Permissions, or `chmod +x`), then double-click it. It is built
  on CachyOS with a current SDL inside (native Wayland, better controller
  support), so it needs a current system: CachyOS, Arch, the latest Fedora
  and similar. On Ubuntu/Mint, build it yourself (see [Building](#building)).
  The game keeps its settings (`config.ini`) **next to the AppImage file**, so
  give it a folder of its own. Save states are kept in
  `~/.local/share/DD2Recomp`.
- **Windows:** v1.1.0's `DD2Recomp-Windows-x64.zip` stays on the
  [Releases page](https://github.com/gabbycat4/DD2Recomp/releases); newer
  versions are Linux only, because they could not be tested on Windows.

The first time, the game asks for your ROM and checks it. No building needed.

**Updating from 1.1 on Linux?** Put the new AppImage in the same folder as the
old one. Your settings stay, including your picture rate: for everything new,
set **Pictures per second** to 120 or more in the menu.

## Still softening (easy on the eyes)

If starting and stopping on an LED/LCD monitor gives you a flash, a blur or
eye strain, this is for you.

**Why it happens.** A CRT flashes each picture briefly, so it looks equally
sharp moving or still. An LED/LCD *holds* each picture until the next one.
While the screen scrolls your eyes follow the motion, and a held picture
smears slightly: moving pixel art looks a little soft. The moment the camera
stops, the picture snaps to razor sharp. That switch reads as a flash.

**What the game does.** While the camera is still, the playfield gets a very
light softening, close to how it looks while moving. As the camera speeds up
it fades out, and as it slows down it fades back in, so the sharpness never
changes suddenly. The score bar never moves, so it stays sharp.

Menu **Picture -> Still softening**: Off / Light (30%) / **Medium (40%,
default)** / Strong (50%). It changes at once, so you can compare. It needs
120-240 pictures a second.

## Recommended settings

A new install starts with these already on: **240 pictures a second with
VSync off**, for a high-refresh FreeSync/G-Sync monitor. **On a 60 Hz monitor,
set Pictures per second to 60 and turn VSync on.** The game opens in a window
(press **F11** for fullscreen). In game, press **Escape** (or the right
shoulder button) for the menu:

| Menu | Setting | Recommended |
|---|---|---|
| Smooth scrolling | Camera smoothing | **Scenery only** |
| Smooth scrolling | Character glide | **On** |
| Smooth scrolling | Pictures per second | **240** on a 240 Hz FreeSync/G-Sync monitor (180 if you prefer it: walking is perfectly even at 240, running at 180); your monitor's rate or lower otherwise; **60 (off)** on a 60 Hz monitor |
| Smooth scrolling | Second core | **On** (needs a CPU with 2+ cores; only used above 60) |
| Picture | Still softening | **Medium (40%)** on an LED/LCD monitor; try Light or Strong |
| Picture | No sprite flicker | **On** (always on while Character glide is on) |
| Picture | Steady HUD line | **On** |
| Picture | Edge crop | **Standard** |
| Graphics | VSync | **Off** with FreeSync/G-Sync; **On** without |
| Graphics | Integer scaling / Linear filter | **On / Off** |
| Display | Fullscreen | On (**F11** toggles) |

Settings are saved in `config.ini` beside the program (beside the AppImage
file for the AppImage).

## Troubleshooting

- **Stutters at 240:** VSync must be **Off** with FreeSync/G-Sync, and your
  desktop's adaptive sync on (KDE: Display settings, Adaptive sync =
  Always). Check that Second core is On.
- **The game crawls:** VSync is On while the game shows 240 pictures a second.
  Menu Graphics -> VSync Off (with FreeSync/G-Sync), or Pictures per second
  -> 60.
- **The AppImage won't start** on an older Linux: it needs a current system
  (CachyOS, Arch, the latest Fedora); build it yourself on Ubuntu/Mint. If it
  says FUSE is missing, run it with `--appimage-extract-and-run`.
- **Wrong ROM:** the game only accepts the USA Rev 1 release.
- **Buttons feel late:** try Second core Off and a lower picture rate, and
  tell us in an issue.

## Building

Only needed if you want to change the code. You need Git, CMake 3.20+, a C/C++ compiler, Python 3.11+ and SDL2.

**Linux** (Arch/CachyOS: `sudo pacman -S git cmake ninja sdl2 python`;
Debian/Ubuntu: `sudo apt install git cmake ninja-build build-essential libsdl2-dev python3`):

```sh
git clone --recursive https://github.com/gabbycat4/DD2Recomp.git
cd DD2Recomp
cp /path/to/your/rom.nes dd2.nes
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
./build/dd2recomp dd2.nes
```

`--recursive` also downloads the engine and the menu (they are submodules).
If you cloned without it, run `git submodule update --init --recursive`.

The first configure takes a while: it builds the recompiler and translates
the game.

**Optional, for 100% recompiled code:** a little of the game's code is copied
into RAM at run time and runs on the built-in interpreter unless it is
captured. `tools/capture.sh` records it (see the comments in the script);
the game plays correctly either way. (Save states only load in a build made
the same way: the downloads are built without it.)

**Your own AppImage** (CachyOS/Arch): `bash tools/release/make_appimage.sh`.

## Controls

Keyboard and controllers are rebindable in the launcher's Controls page. A
second controller plays as player 2 (pick a 2-player mode on the title
screen).

| | |
|---|---|
| Escape / right shoulder | Menu |
| F7 | Save states |
| F8 | Rewind |
| F11 | Fullscreen |
| Tab | Fast forward |
| F12 | Screenshot |

## Command line

Every menu setting also has an option for one run (it does not change
`config.ini`): `--smooth 0|1|2`, `--char-smooth 0|1`, `--present-rate N`,
`--emu-thread 0|1`, `--still-soft N` (0-100), `--no-sprite-limit 0|1`, `--hud-split-fix 0|1`,
`--overscan T,B,L,R`. Developer logs: `--scroll-log FILE`, `--oam-log FILE`,
and `CYC_PACING_LOG=file` (environment) for when every picture was shown.
`CYC_PACE_5994=0` keeps the console's own 60.10 frames a second at 240.

## How it works

The NESRecomp engine runs the recompiled game cycle by cycle. This project
adds a presentation layer (`src/dd2_extras.c`, `src/dd2_smooth.c`) through
the engine's `HOST_EXTRAS` interface:

- the camera's real per-line scroll is read from the PPU and averaged over
  the game's own 8-frame rhythm, and the playfield is redrawn from the
  background alone at that position. The shown camera trails a little, so rows
  and columns that have just left the NES's screen are remembered;
- DD2 writes its sprite list forwards and backwards on alternate frames (that
  is how it flickers); the list is read in one fixed order, split into
  characters (each is written top row to bottom) and matched frame to frame. Two people the
  list joins are told apart by their movement, planted feet stay on the floor
  when a pose changes, and a climber glides in his own rhythm;
- with a picture rate above 60, the window asks for extra pictures between
  machine frames and they are drawn at 4x resolution, so a step can be a
  quarter of a NES pixel;
- everything those pictures need (the NES picture, background, sprites,
  pattern data, colours) is copied once per frame while the machine is idle,
  so the next frame can run on a second core at the same time.

`notes.txt` has the timing measurements that started it.

## Credits and licences

- [NESRecomp](https://github.com/mstan/nesrecomp) and
  [recomp-ui](https://github.com/mstan/recomp-ui) by Matthew Stanley; their
  own licences apply (see the `nesrecomp` and `recomp-ui` folders). The engine
  submodule points at a fork with window additions (in-between pictures,
  the emulation thread and its core pinning, 59.94 pacing at 240, still
  softening,
  display-sized windows, a VSync menu row).
- This project's code is licensed under the PolyForm Noncommercial License
  1.0.0 (`LICENSE`): free to use, share and change; not to be sold.
- *Double Dragon II: The Revenge* is © Technōs Japan / Arc System Works. This
  project is not affiliated with them and includes none of the game.
