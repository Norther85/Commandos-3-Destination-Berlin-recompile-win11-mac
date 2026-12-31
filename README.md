# Commandos 3: Destination Berlin — static recompilation

A project to **statically recompile to C** Commandos 3: Destination Berlin (Pyro Studios, 2003; v1.42, the one GOG sells), so it
runs as native code on Windows 11 and on Macs with Apple silicon.

**Early. The Windows version has been played by hand for a short time, the Mac version was checked by scripts only. No mission has been
played to its end yet.** Its sister project,
[Commandos 2](https://github.com/Norther85/Commandos-2---Men-of-Courage-recompile-win11-mac), is further on.

> **No game files are included, and none are downloaded for you.** You need your own copy.
> The recompiled C is generated on your machine from your copy and stays there: it is
> gitignored, like the game itself.

![The harbour in 1920x1080, on a Mac](docs/screenshots/harbour.jpg)

<img src="docs/screenshots/network-stalingrad.jpg" width="49%" alt="A network match in Stalingrad in 1920x1080, on a Mac"> <img src="docs/screenshots/railway-crossing.jpg" width="49%" alt="The railway crossing in 1920x1080, on a Mac">

*The Mac version on an M4, in 1920x1080: the harbour, a network match in Stalingrad and the railway crossing, taken during the test runs.*

## What works

"By script" is a hidden test run, its pictures looked at and its sound measured.

| | Windows 11 | Mac (M4, macOS 26) |
|---|---|---|
| Movies, menus | by hand | by script |
| Sound, music, voices | by hand | by script: measured, not listened to |
| The tutorial and the first missions of Stalingrad, Central Europe and Normandy start and run | by hand, for a short time | by script |
| Missions in 1920x1080, the main target: eleven saved games from different missions load and draw | by script | by script, the pictures like those on Windows |
| 2560x1440 and 3440x1440 | experimental, by script | experimental, by script in one mission |
| Mouse, scrolling at the edges, full screen | by hand | by script |
| Quicksave, quickload | by script | by script |
| Network game, two copies on one computer, a deathmatch in Stalingrad for half a minute | by script, also with the original code as either player | by script: two Mac versions, and the Mac with the Windows version, either of them as the host (the Windows one under Wine). Both sides compute the same match |

Where a map is smaller than the screen it is zoomed in to fill it (rooms in 3D and very small maps keep black around them).

Not tried yet: a mission to its end, a network game between two computers, the installer script for Windows.

## Build and play on a Mac

You need a Mac with Apple silicon, about 7 GB of free space, and your own GOG copy of the game: the offline installer for
Windows, `setup_commandos_3_….exe`. It can stay in Downloads.

1. Download this project (the green **Code** button, **Download ZIP**) and unpack it.
2. Open **Terminal**, type `bash` and a space, drag `build-mac.sh` from the project's folder into the window, then the GOG
   installer, and press Return.

   The script makes an app from the two. It says what is missing: [Homebrew](https://brew.sh) you install yourself, the rest it
   offers to get with it. It took 13 minutes on an M4 the first time; later runs redo only what has changed.
3. **Play**: in Finder, double-click **Commandos 3 - Destination Berlin** in the project's folder, in `commandos3-recomp/build-mac/`.
   The game is inside the app, so you can move it where you like, to Applications for example. It uses Homebrew's SDL2 and
   ffmpeg: keep those installed.
4. **For a mission in 1920x1080**: **Cmd+comma**, "Mission picture", 1920 x 1080. It counts from the next start. The menus stay 800x600
   and are scaled. The mouse stays in the picture, since the view scrolls at its edges: **Ctrl+Cmd** lets go of it, a click takes it back.

The same with commands:

```bash
git clone https://github.com/Norther85/Commandos-3-Destination-Berlin-recompile-win11-mac.git
```

```bash
cd Commandos-3-Destination-Berlin-recompile-win11-mac
```

```bash
./build-mac.sh ~/Downloads/setup_commandos_3_*.exe
```

```bash
open "commandos3-recomp/build-mac/Commandos 3 - Destination Berlin.app"
```

| | |
|---|---|
| `bash build-mac.sh --check` | the requirements and the game, nothing else |
| `bash build-mac.sh GAME` | your game: GOG's installer, or a folder with `Commandos3.exe`. Without it: an installer in the folder `cd`, or what was unpacked before |
| `bash build-mac.sh --help` | the other options |

Saves, settings and the log of the last run (`commandos3.log`) are in `~/Library/Application Support/Commandos 3 - Destination Berlin`;
the saves in its folder `Output` are like those in the game's `Output` on Windows, and eleven of a PC's were loaded on the Mac.

For a network game macOS may ask whether the app may look for devices on the local network: allow it. Both players have to choose the
address of the same network; the first is usually right.

The app holds your whole game: it is for you, not for sharing.

## Keys

The game uses F1 to F7, F9 (map) and F11 (camera) itself, so the keys of the window are others:

| | Windows | Mac |
|---|---|---|
| Settings: scaling, colour, full screen, the size of the mission's picture | Ctrl+F10 | Cmd+comma, or **Picture** in the top bar |
| Full screen | Ctrl+F11 or Alt+Enter | Ctrl+Cmd+F |
| More colour, scaling | Ctrl+F9, Ctrl+F12 | in the settings |
| Zoom; in rooms, turn the view | the mouse wheel | the mouse wheel |

On most Mac keyboards the F keys are with **fn**. macOS keeps F11 for "Show Desktop": for the game's camera switch that off in System
Settings, Keyboard, Keyboard Shortcuts, Mission Control.

## Which version of the game

The **GOG release**, `setup_commandos_3_-_destination_berlin_1.42_hotfix2_(25143).exe`. `Commandos3.exe` is 9,076,792 bytes, sha256
`2694272aba34c8b3aeca4d6ed6f716a975950cf04b557cd5c185502cdb686801`.

## Planned

- missions played to their end, by hand, on both
- network games between two computers, Windows and Mac in any combination
- an installer script for Windows that has been tried

What is known and what comes next: [docs/plan.md](docs/plan.md). The Mac: [docs/mac.md](docs/mac.md).

## Credits

- [pcrecomp](https://github.com/sp00nznet/pcrecomp), the recompilation toolkit; a changed copy is in `pcrecomp/`, with its own licences.
- Commandos 3 is by Pyro Studios. This project is not connected with them or with the game's owners.
