# Commandos 3: Destination Berlin — static recompilation

A project to **statically recompile to C** Commandos 3: Destination Berlin (Pyro Studios, 2003; v1.42, the one GOG sells), so it
runs as native code on Windows 11 and, later, on Macs with Apple silicon.

**Early: it runs and has been played by hand for a short time only; no mission has been played to its end yet.** Its sister project,
[Commandos 2](https://github.com/Norther85/Commandos-2---Men-of-Courage-recompile-win11-mac), is further on.

> **No game files are included, and none are downloaded for you.** You need your own copy.
> The recompiled C is generated on your machine from your copy and stays there: it is
> gitignored, like the game itself.

## What works (Windows)

Played by hand at 1920x1080, full screen: the tutorial and first missions, mouse and sound. Checked by script:

- movies, menus, the tutorial and the first missions of Stalingrad, Central Europe and Normandy start and run
- quicksave, quickload, leaving the game
- wide pictures: 1920x1080 is the main target (eleven saved games from different missions load and draw);
  2560x1440 and 3440x1440 are experimental. Where a map is smaller than the screen it is zoomed in to fill it
  (rooms in 3D and very small maps keep black around them)

- a network game: two copies on one PC, a deathmatch in Stalingrad for half a minute, also with the original code as either player.
  Both sides compute the same match

Not tried yet: a mission to its end, a network game between two PCs, the installer script.

## Planned

- the whole game on Windows 11, in a window or full screen, scaled to the display
- network games between two PCs, and between Windows and a Mac, either of them as the host
- a version for Macs with Apple silicon

What is known and what comes next: [docs/plan.md](docs/plan.md). The Mac: [docs/mac.md](docs/mac.md).

## Keys

The game uses F1 to F7, F9 (map) and F11 (camera) itself. The keys for the window are Ctrl+F9 (more colour), Ctrl+F10 (settings),
Ctrl+F11 or Alt+Enter (full screen) and Ctrl+F12 (scaling).

## Which version of the game

The **GOG release**, `setup_commandos_3_-_destination_berlin_1.42_hotfix2_(25143).exe`. `Commandos3.exe` is 9,076,792 bytes, sha256
`2694272aba34c8b3aeca4d6ed6f716a975950cf04b557cd5c185502cdb686801`.

## Credits

- [pcrecomp](https://github.com/sp00nznet/pcrecomp), the recompilation toolkit; a changed copy is in `pcrecomp/`, with its own licences.
- Commandos 3 is by Pyro Studios. This project is not connected with them or with the game's owners.
