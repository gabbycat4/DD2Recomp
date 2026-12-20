**Double Dragon II on the NES, the smoothest it has ever looked on a modern
monitor.** This version went through the game's motion piece by piece, with
recordings, frame logs and phone video, and fixed what still felt wrong.
Only the picture changes: the game underneath still plays exactly as on a NES.

## What's new in v1.2.0

### Easy on the eyes
- **Still softening** (new, on by default). On an LED/LCD monitor, scrolling
  pixel art looks slightly soft and snaps to razor sharp the instant it stops:
  a flash at every start and stop. Now the still picture is softened very
  slightly and the softening fades as the camera moves, so the sharpness never
  jumps. The score bar stays sharp. Menu Picture -> Still softening: Off /
  Light / Medium (default) / Strong. Needs 120-240 pictures a second.
- **Soft camera** (new). The scenery speeds up and slows down gently and
  scrolls evenly in between.

### Motion fixes
- **Winning a fight no longer jerks the screen.** The game itself jumps its
  camera 8 pixels in a single frame when the way forward opens. That jump is
  now spread out, even if you are already running.
- **Jumps are one even movement.** A jump used to start with a hop and a short
  stop, and the feet bounced off the floor on landing. Both are gone.
- **New enemies arrive smoothly.** When one enemy stood above another, on a
  ladder for example, both fell back to 30 steps a second, which looked like a
  frame rate drop. They now glide separately.
- **Feet stay in one piece** at the bottom edge of the street. The toes used to
  move in steps under a gliding foot.
- **Ladders are much steadier.** Climbers glide in their own rhythm instead of
  stopping between rungs, which could look like a double image.

### Performance
- **No more lasting stutter.** At 120-240 pictures a second, one late frame
  could make every other frame late for many seconds. It now recovers at once.
  Measured over 13 minutes of play at 240: 6 late frames out of 48,201.
- **Starts at 240.** A new install opens at 240 pictures a second with VSync
  off. On a 60 Hz monitor, set Pictures per second to 60 and turn VSync on.
- **Modern Linux build.** Built on CachyOS with SDL3 inside: native Wayland.
- Newer engine, with a working layout for PS3 pads and other controllers SDL
  doesn't know.

Since v1.1.0 this also includes steadier running enemies and weapons that lie
still on the floor while the screen scrolls.

## Download and play (Linux)

You need your own dump of **Double Dragon II - The Revenge (USA) (Rev 1)**.
This download contains no game data; the game asks for your ROM the first
time it starts and checks that it is the right one.

1. Download **DD2Recomp-x86_64.AppImage** into a folder of its own (the game
   keeps its settings next to it).
2. Make it executable: right-click, *Properties*, *Permissions*, tick
   *Allow executing as program* (or `chmod +x DD2Recomp-x86_64.AppImage`).
3. Double-click it and pick your ROM when asked.

**Updating from v1.1.0?** Put the new file in the same folder as the old one
and your settings stay, including your picture rate. Set Pictures per second to
120 or more in the menu to get everything above.

The AppImage needs a current Linux (CachyOS, Arch, the latest Fedora). On older
systems (Ubuntu 22.04/24.04, Mint), build it yourself: see the README.

**No Windows build** for this version, because it could not be tested. v1.1.0's
Windows zip stays available.

### Controls
Escape (or the right shoulder button) opens the menu. F11 fullscreen,
F7 save states, F8 rewind (off by default), Tab fast forward.

Something looks off? Open an issue, ideally with a short video. That is how
most of these fixes started.
