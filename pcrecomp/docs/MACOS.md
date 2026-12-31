# macOS: a lifted Win32 game as a native Mac app

A pcrecomp lift is C. On Windows, `runtime/native32` hosts it by handing its
imports to the real Win32. On a Mac the same C is compiled for Apple silicon
(or Intel) and `runtime/win32hle` answers the imports itself, on POSIX, SDL2
and ffmpeg. There is no Windows, Wine or emulator in between. A port is one small
file, `mac/port.c`; `tools/macport/macport.py` does the rest, one command a
step:

| Step | Command (from the project folder) | What it makes |
|---|---|---|
| 1 | `macport.py doctor [--fix]` | checks Xcode's tools, Homebrew (cmake ninja pkgconf sdl2 sdl2_ttf ffmpeg) and `pcrecomp/.venv` (pefile and capstone, as `requirements.txt` pins them) |
| 2 | `macport.py disc GAME.cue --out ../cd/disc` | the CD as a folder the game sees as drive D: |
| 3 | `macport.py census game/GAME.EXE` | every import, COM class and middleware the game wants, and which ones win32hle lacks |
| 4 | `macport.py init . --title "..." --exe GAME.EXE` | `mac/port.c`, a Mac branch in `CMakeLists.txt`, `mac/macport.json` |
| 5 | `macport.py build .` | `build-mac/<target>`, a native arm64 program |
| 6 | `macport.py smoke .` | a timed headless run: pictures, sound, and what failed (`build-mac/smoke/report.md`) |
| 7 | `macport.py run .` | the game, in a window |
| 8 | `macport.py app .` | `build-mac/<Title>.app`, opened with a double click |

`macport.py all .` runs census, build, smoke and app. Run it as
`python3 -I ../pcrecomp/tools/macport/macport.py ...`: it reads game files,
which are untrusted data. The lift itself (`tools/rebase.py`, `catalog.py`,
`run_lift.py`) is the project's own, the same as on Windows; the Mac steps begin
where `src/recomp/gen/` and `work/rebased/<exe>` exist.

Commandos: Behind Enemy Lines (`commandos-recomp/`) was the first game through
this pipeline. It plays its intro and mission movies, menus, briefings and
missions, with its music, speech and effects. For it, `build-mac.sh` at the top
of the repository does every step, from GOG's installer to the `.app`
(README.md).

## What the game sees

- **C:\\** is the game's folder (`--game`), and the current directory.
  **D:\\** is the CD (`--cd`, the folder `disc` made). It reports itself as a CD-ROM
  drive with the disc's own label and serial number, and its files are the disc's
  files. A file whose extent reaches past the data track (a copy-protection decoy)
  reads from the image, so a check that reads the decoy gets the bytes it
  expects. The audio tracks play through Miles' redbook calls and
  `hle_cd_*`. **Z:\\** is the Mac's `/`.
- **The registry** starts with what `port.c` lists (what the game's installer
  wrote), then what the game wrote itself in earlier runs.
- **`--data DIR`** takes every write (saves, settings, the registry, crash
  reports) and leaves the game's folder as it was. A `.app` sets it to
  `~/Library/Application Support/<the app's name>`.

## mac/port.c

```c
static const apphost_reg registry[] = {
    { APPHOST_HKLM, "SOFTWARE\\Pyro\\Commandos\\1.0", "DirCd", "$GAME" },
    { 0, NULL, NULL, NULL },
};
static void setup(int argc, char **argv) { hle_mss_waveout_only = 1; }
static const apphost_game game = {
    .title = "Commandos: Behind Enemy Lines", .id = "commandos", .exe = "Comandos.exe",
    .registry = registry, .setup = setup,
};
int main(int argc, char **argv) { return apphost_main(&game, argc, argv); }
```

`init` writes this skeleton and lists the `SOFTWARE\...` keys the exe names. What
else can go in it:

- `.shims`: the port's own answers to imports. They are registered before
  win32hle's, so the port's version wins.
- `.option` and `.usage`: options of the game's own.
- `setup()`: win32hle knobs set before the game starts (`hle_mss_waveout_only`).
- `.modules`: the game's own DLLs that were lifted with it (`tools/rebase.py`, `MODULES`), in the order they start in. What the exe
  imports from them is their code; they start with DllMain before it. What they want of MSVCRT is in `msvcrt.c`: only a little.
- `.game_keys = 1`: the game uses plain F9 to F12 itself (below).
- The bodies `run_lift.py` leaves out (`HOST_BODIES`, written by hand in the
  Windows host's `src/runtime/`): the Mac port needs them too, as files beside
  `port.c` added to `SOURCES`. `init` warns when a project has any.

## mac/macport.json

```json
{ "game": "game", "cd": "../cd/disc",
  "smoke": { "seconds": 66, "shots": [6, 30, 62],
             "input": ["--key", "3", "esc", "--click", "7", "316", "160", "--key", "12", "enter"] } }
```

The paths are relative to the project. `input` is the script that gets the
game past its intro and menus: `--key S KEY` (esc, enter, space, a letter, f1...),
`--click S X Y` in the game's own pixels, `--quit S`. `smoke` runs the game
headless for `seconds`, with `--shot` at each of `shots`.

## The smoke test

```
- imports: all answered
- run: ran the whole 66 s (at the end: in lifted sub_005C6850, last import PeekMessageA)
- files it looked for and did not find (2; many are only probes): OUTPUT\QLOAD.SAV, ...
- sound: sound in 61 of 63 s (0-6 s, 7-10 s, 11-63 s), loudest -8 dBFS at 2 s: sound.wav
- picture at 62 s: a picture, 640x480, 748 colours: build-mac/smoke/shot_062s.png
```

It captures what reaches the sound device (SDL's disk driver) as
`smoke/sound.wav`, and calls a screenshot BLANK when it has 4 colours or fewer.
It also lists imports that are unanswered or that the game called anyway (`FATAL`),
COM classes this host lacks (with the class's name when it knows it),
GetProcAddress misses, and the crash, if there was one. The run's log
(`smoke/run.log`) traces every file open (`HLE_FILETRACE=1`).

## The picture's settings

Every port has them, from `apphost.c`: the scaling (`sharp`, `smooth`, `crt`, `nearest`,
`integer`, `fsr`), vivid color and full screen, in the menu the Windows presenter opens
on F10. F9 to F12 work as on Windows, but on a Mac's keyboard F10 is the mute key and F11
shows the desktop, so the menu is on Cmd+comma too (the program's own Settings...) and in
the top bar, under Picture (`menubar.m`); Ctrl+Cmd+F is full screen, as in any Mac
program. They are kept for the next start in `<id>.window`. The mouse is held in the
picture unless the port says `hle_screen_confine(0)`; Ctrl+Cmd lets go of it, a click takes it back.
In full screen the top bar stays away, since a game scrolls at the screen's edge.

A game that uses F9 to F12 itself gets all four with `.game_keys = 1` in `mac/port.c`: the presenter takes none of them, and the menu
does not name them. Cmd+comma, Ctrl+Cmd+F, Alt+Enter and the top bar stay.

A port adds lines of its own below them, in both menus: `.menu` and `.menu_n` in `mac/port.c`
(at most eight, `hle_menu_item_t`, a submenu with ids from `APPHOST_MENU`), and `.menu_chosen`,
called with the id. `apphost_set` keeps what was chosen in the same `<id>.window`,
`apphost_setting` reads it at the next start, and `apphost_note` says it in the window's title for
a moment. Commandos has its wide picture there (`commandos-recomp/src/runtime/mac.c`).

## The program's options

| Option | |
|---|---|
| `--game DIR`, `--cd DIR`, `--data DIR` | the drives and where writes go (above) |
| `--rebased DIR` | where `tools/rebase.py` put the exe (default `work/rebased`) |
| `--fullscreen`, `--scale MODE`, `--look natural\|vivid` | how the window starts: options first, then what the player left (`<id>.window`), then `.scale` in `mac/port.c`. `fsr` (`screen_fsr.m`, AMD's FSR 1 in Metal) draws edges and small letters smooth: for painted or rendered art, not pixel art |
| `--headless` | no window: for tests |
| `--dry` | bind the imports, list what is not answered, stop |
| `--strict` | stop at the bind if anything is not answered (by default a stub names itself when called) |
| `--watchdog S` | after S seconds, say where the game is and stop (exit code 4) |
| `--shot S FILE`, `--key S KEY`, `--click S X Y`, `--quit S` | the test script, at S seconds |
| `--control FILE` | the same while it runs: a line added to FILE is done at once (`click X Y`, `rclick X Y`, `move X Y`, `drag X Y X Y ...`, `wheel N`, `key KEY`, `down KEY`, `up KEY`, `type TEXT`, `shot FILE`, `quit`). `drag` holds the left button along the way (`hold X Y` and `drop X Y` are its two ends, `mhold` and `mdrop` the middle button's). `key` goes straight to the game; `press KEYS` is a key as the window gets it (`F12`, `Cmd+,`), and `bar MENU/ITEM` a click in the top bar (`bar Picture/Scaling/CRT`): the window has to be in front for `press`. `shown FILE` saves the window as it is, scaled, where `shot` saves the game's own frame. `point X Y` is as if the desktop's pointer were there, in the window's points and also outside it, and `tap` its left button. A window driven this way neither holds nor moves the real mouse and does not listen to it (`hle_screen_tested`) |
| `--trace` | every import call |

Variables: `HLE_FILETRACE=1` logs file opens (`2` also logs reads and seeks),
`HLE_MSSTRACE=1` logs Miles, `HLE_FMODTRACE=1` logs FMOD, `HLE_MOVIETRACE=1` logs ActiveMovie,
`HLE_PRESENTTRACE=1` logs the pictures shown a second,
`HLE_D3D8TRACE=1` what Direct3D 8 drew, every 5 s (a number above 1 lists the draws of that picture), `HLE_METALTRACE=1` the graphics
chip's side of it, `HLE_D3DSOFT=1` draws it in software, to tell a wrong state from a wrong shader,
`HLE_MSGTRACE=1` logs the messages a window procedure gets, and
`HLE_PACETRACE=1` logs how a game holds its frames back (below).

## When a game stops

- `[bind] not answered: X` (from `--dry` or the census): an import nothing answers.
  Write it in win32hle, in the module for its DLL (`user32.c`, `kernel32_ext.c`,
  ...), or in the port's own `.shims` if only this game needs it.
- `[win32hle] FATAL: unimplemented import X ... called from guest 0x...`: the
  game called one of those.
- `CoCreateInstance({...}): no such class on this host`: a COM class to write
  (`hle_com_register_class`). A game can report this as something else entirely:
  Commandos shows "insert the CD" when a movie won't open.
- A crash prints the signal, the guest address (`si_addr` minus the memory base),
  the registers, the last import, the last indirect calls and a native backtrace,
  and writes `<id>_crash.log`. A fault at a small guest address is usually a
  game reading a middleware structure the host doesn't fill in.
- `[watchdog] N s: in lifted sub_X, last import Y` says where a game that hangs
  is stuck.
- A crash whose last indirect call went to an address with no lifted function
  (`ICALL: unresolved VA`): the catalog missed a function that is only reached
  through a pointer, such as a C++ virtual method. Such a call returns without
  taking its arguments off the stack, and the game crashes a little later.
  `tools/macport/liftcheck.py <rebased exe> <entries.json> <gen dir>` (with the
  .venv's Python) lists the pointers into the code that no lifted function
  covers. Lift again with the real ones as extra entries. Commandos'
  `run_lift.py` keeps them in `extra-entries.json`, under the sha256 of the exe
  they belong to, and also reads `work/<exe>.extra-entries.json`
  (`{"exe_sha256": "...", "entries": ["0x..."]}`) for a list being tried out.

## When a game runs too fast or too slow

`HLE_PACETRACE=1` prints, every 5 s and for each thread, the Sleeps the game
makes: how many a second, how long it asked for, how late they woke, and how far
apart they came. A game that sleeps out each frame makes one a frame, so that is
its frame rate. It also prints its waits for the vertical blank and how often the
screen changed. Find the game's own target before changing anything: Commandos'
1998 pre-release sleeps each frame out to 40 ms (25 a second), and its 2009
release to 50 ms (20 a second).

Sleep wakes on time: macOS's timer coalescing woke a plain `usleep` 3.6 to
4.8 ms late at any QoS, so the host sleeps on a kqueue timer marked critical
(`hle_sleep_us`, 0.03 ms late). `WaitForVerticalBlank` waits for the next blank
of a 59.94 Hz display.

## The .app

```
Commandos - Behind Enemy Lines.app/Contents/
  MacOS/commandos              the program
  Resources/game/              the game's folder
  Resources/rebased/           the exe, mapped at its own base
  Resources/commandos.icns     the exe's own icon
```

A game played from its CD also has `Resources/disc/`, the CD folder, and
`Resources/game` is then a link to the CD's own folder in it, so the files are
not stored twice.

Started from a `.app`, the program takes these as its defaults. Its writes and
its log go to `~/Library/Application Support/<name>`. On an APFS volume the game's
files are cloned in, so they take no extra space; `--link` links them instead.
`--skip PATH` leaves a file or folder of the game's out, and `--add SRC=DST` puts one in
from elsewhere, both as often as needed: Robin Hood's second language comes in that way, and
its `Game.exe` where the folder holds the PC's build.
The bundle is signed ad hoc. It uses Homebrew's SDL2 and ffmpeg in `/opt/homebrew`,
so it runs on Macs that have them. It holds your copy of the game's files: it's
for you, not for sharing.

## What Commandos needed

The census found 51 imports missing. Once they were written, these four were
what stopped the game:

1. **The registry.** `SOFTWARE\Pyro\Commandos\1.0` `DirCd`/`DirIns`. Without them it
   stops at start-up with "DIRECTX 5 NOT FOUND".
2. **Miles' insides.** Given DirectSound, Commandos reads Miles' SAMPLE and
   driver structures (the sample's DirectSound buffer at +0x8B0) and faults.
   `hle_mss_waveout_only = 1` makes the first `AIL_waveOutOpen` fail, so the game
   asks for waveOut and uses only Miles' API. Its music streams from WARGAME.DIR
   through `AIL_open_stream("\\\\<handle>")`. Miles opens the .wav at that file
   handle's position, as `mss.c` now does.
3. **The CD.** At the start of a mission the game looks for a CD-ROM drive
   holding TBTP.AFP and reads four bytes from four decoy files whose extents
   reach the disc's second data track. `disc.json`'s `partial` list serves those
   reads from the image.
4. **The movies.** Its movies are Cinepak .avi files played through ActiveMovie's
   multimedia streams (`amstream.c`, on ffmpeg). A movie that fails to open
   makes the game show "insert the CD".

It has redbook code, but this version never opens the CD with it: its music is
the WARGAME.DIR streams, as on Windows.

That CD turned out to hold a pre-release build, with saving switched off. The
port now plays the 2009 release (the GOG copy), which needs no CD. Its newer
runtime asked for 9 more imports, among them `SHGetFolderPathA`: it keeps
settings and saves in `My Documents\Pyro Studios\Commandos\OUTPUT`. The host
gives the user's folders a drive of their own, `U:`, in `User/` under the data
folder (`hle_set_profile`). Its shortcut keys (C to lie down, S to stand up)
needed `MapVirtualKeyA(vk, MAPVK_VK_TO_CHAR)` to give a letter as its capital,
as Windows does. Its men run to a place double-clicked: its window class has
`CS_DBLCLKS`, so it waits for `WM_LBUTTONDBLCLK`, which `hle_input_mouse` now
makes as Windows does (the same button again within 500 ms and 4 by 4 pixels).

## What Commandos 2 needed

1. **DirectSound notifications.** Its streams ask a buffer for `IDirectSoundNotify`
   and wait for the events; without it the program crashed as the main menu opened.
   The mixer only marks the places it has read past. The thread that waits signals
   the events, since only the thread that holds the machine may touch them
   (`hle_wait_poll`).
2. **`hle_screen_at_once = 1`.** It draws its own pointer on the primary 1.5 ms after
   each picture. The screen shows at most a change per 15 ms, so the pointer's new
   place came with the next picture, 40 ms late. For a game that keeps its own time
   and draws little on the primary.
3. **A wait of its own, slept.** A game that asks the clock until a picture's time is
   up keeps a core busy. Its wait is one small function, left out of the lift and
   written in `port.c` with `hle_sleep_us` between `hle_block_begin` and
   `hle_block_end`, so that movies and sound go on meanwhile.
4. **Multiplayer in lockstep**, where every player's program computes the whole game and
   all have to agree to the last bit: `-ffp-contract=off` for the lifted code (clang
   joins `a * b + c` into one rounding on Apple silicon), and `RECOMP_X87_MATH`
   (`recomp32/x87math.c`), as Apple's sin, cos and atan2 are often off in the last bit.
   On the PC as well. DirectPlay 4 is `runtime/dplay4` (`dp4hle.c` for win32hle).

5. **The window of the full screen.** It puts its window at 1,0 with 640x480, gives it to
   `SetCooperativeLevel` with DDSCL_FULLSCREEN, and later sets 1920x1080. DirectDraw makes
   that window cover the screen each time; win32hle does now, too (`hle_set_full_window`).
   Before, the game found the mouse only in the top left 640x480: it asks
   `WindowFromPoint` and `GetClientRect`. **If a game loses the pointer in part of the picture,
   look at its window's size first** (`HLE_MSGTRACE=1`, WM_SIZE).
6. **A shared mouse taken to look around**: `hle_dinput_shared_moves = 1`. Its DirectInput
   mouse is not exclusive, and it acquires it only while a man looks through binoculars.

Its Indeo 5 movies played through `amstream.c` as it was.

## What Commandos 3 needed

1. **Direct3D 8** (`d3d8.c`): for a game that draws without shaders. It stands on the renderer made for Direct3D 7 (`d3d_metal.m`,
   `d3d_gpu.h`) and shows its pictures through DirectDraw's primary (`hle_dd_show`), so everything after that is as it was.
2. **DLLs of the game's own, lifted with it** (`.modules`): Ogg Vorbis, whose structures lie in the game's memory and are made for 32 bits.
3. **Whole pages of a section.** Windows maps a section up to the end of its last page, with what the file has there. The loader stopped
   at VirtualSize, and two numbers of a patch behind it were zero (`pe_loader.c`).
4. **A stand-in for DirectShow's filter graph** in `port.c`: the game leaves at its start, without a word, if it cannot make one.
   **If a game ends at once and says nothing, look at the last `CoCreateInstance` in the log.**
5. **Big textures before the picture, not in it.** Each piece copied into a texture within a picture cuts the drawing in two on
   Apple's graphics chips. `d3d_metal.m` sends the pieces of big ones ahead, unless a draw has already read the place.
6. **The x87 stack as a pointer** (`RECOMP_X87_RING RECOMP_X87_LOCAL`): the game unpacks a second of music at once, which took 41 ms of
   a picture's 40. The numbers are the same: programs with either stack played a network match in step.

## Still to do in win32hle

Miles' MIDI/XMIDI sequences and 3D providers, DirectPlay other than version 4
(`runtime/dplay4`), Direct3D before 6, Direct3D 8's shaders, lights, cube and volume textures, DirectMusic, OpenGL, Glide, FMOD's music modules and 3D sound. Run the census on a game
first: it lists which of these that game needs.
