# Commandos 3: Destination Berlin: findings, state, next step

## State (2026-12-31)

All checked by script, hidden and silent (`tools/one.sh`), by looking at the pictures. **The user has played by hand on
2026-12-31 (tutorial, Stalingrad 1, Central Europe 1, 1920x1080, full screen) and found the last round all good.** That is the Windows
version. The Mac's was made the same day and checked by script only: `docs/mac.md`.

| What | State |
|---|---|
| Lift | 48,216 functions, 0 errors |
| Start movies, menus | work, same pictures as the original code in our host (`--native`) |
| Tutorial, Stalingrad 1, Central Europe 1 | start and run; a man was sent by right click in the tutorial. None played to its end |
| Quicksave, quickload | Stalingrad 1, at 800x600 and 1920x1080, also after a new start |
| Leaving a mission, Exit | work, exit code 0 |
| Wide picture | Stalingrad 1 at 1280x720, 1600x900, 1920x1080, 3440x1440; tutorial at 1920x1080 and 3440x1440. Central Europe 1 at 2560x1440, Normandy 1 at 3440x1440; no black beside these maps (scripts, pictures looked at). **1920x1080 is the main target**, larger is marked experimental in the menu (Ctrl+F10) |
| The user's saves (eleven) at 1920x1080 | all load and draw, before and after scrolling, no fault in the log (script, pictures looked at). At 2560x1440 BER2, ST2, TV, TC, DSP and PT load and draw too |
| Sound | by the user, by hand: good |
| A visible window, full screen, mouse by hand | by the user: good |
| Keys | the game has F1 to F7, F9 (map) and F11 (camera) itself, so ours are Ctrl+F9 (colour), Ctrl+F10 (menu), Ctrl+F11 or Alt+Enter (full screen), Ctrl+F12 (scaling) since 2026-12-31. By script in four missions (`tools/keys.sh`): with Ctrl nothing comes to the game, F9 alone opens and closes the map. **Our own side of them not pressed yet** in a real window |
| Network game | two games on one PC, deathmatch in Stalingrad, by script: "Multiplayer" below. Also with the Mac, both ways (`docs/mac.md`). Not tried: two computers |
| `build.ps1` | not run |
| Mac | made; all of the above by script, nothing by hand yet: `docs/mac.md` |

Way through the menus by script: Esc twice (two movies), Single Player 400 290, Select Campaign 400 290, then Down for each campaign,
Enter, Enter, briefing, Enter. A click on the campaign list always takes the first line, in the original code too.

## Next steps

1. **The Mac by hand**: the list at the end of `docs/mac.md`. Then a network game between the Mac and a PC, either of them as the host.
2. The PC: build once with the Mac's changes, "For the PC" below.
3. Longer matches, the other kinds of match and maps, three and more players.
4. `build.ps1`: check, build, install, restore.
5. Wide picture, left over: portraits and the lists of weapons and things not seen open; the yellow lines in TV (below).

## Multiplayer (2026-12-31)

- Menu: Multiplayer, the PC's address, CREATE or JOIN, "Configure game", START, teams, START. DirectPlay 4 as in Commandos 2, the same ports.
- **The connection menu takes over four seconds to open.** JOIN does nothing until the line of the game has been clicked, when the
  game came into the list late (the menu does not call `Open`). Whether the original does the same is not checked.
- With two network adapters both players have to choose the same network's address (here the PC also has 172.29.48.1).
- Lockstep, one turn a picture. A turn's messages travel packed (kind 0x31, zlib); `--net` shows them as they go out, and `Open` and `EnumSessions`.
- The game's own check of the missions is there as in Commandos 2, and here it is on: `USAR_COMPROBACION_CRC`, the byte at `[0x00C250D0]+0xA0`,
  is 1 in the `COMM3.CFG` a first start writes, and in the user's.
  Sum of a turn: 0x004D8640 (lists `[0x00E47AB0]+0x54C` and `+0x1EC`: where everybody is), sent by 0x004D6C80 as `SEND_CRC` (0x24: turn +1,
  sum +5, 0 at +9), compared at 0x004D42B7. `--check` makes sure of it for the time of a turn and says in the log how many turns were the same.
- A number key selects a man, a **left** click sends him. A test's right click does not.
- The bar with the points at the top ends at 800 pixels in a wide picture. Only looks.

Two hidden games on one PC, deathmatch in Stalingrad, about half a minute of play, orders from both players (`work/pair.sh`, `--check`).
Our side at 1920x1080, the original code (`--native`, Microsoft's DirectPlay) at 800x600:

| Host | Player | Result |
|---|---|---|
| ours, Microsoft's DirectPlay | the same | 577 to 728 turns, all the same |
| ours, our DirectPlay | the same | 579 and 479 turns, all the same |
| ours, our DirectPlay | original | 578 and 478 turns, all the same |
| original | ours, our DirectPlay | 579 turns, and 474 to 478 three times, all the same |
| ours, our DirectPlay | original, last bit of one position changed (`poke 1 E47AB0 1F0 8 B8`) | found by our host in that turn, after 548 the same |

- **Commandos 3 uses `IDirectPlay4`, with 16-bit names, not `IDirectPlay4A` as Commandos 2.** Our DirectPlay gave it 8-bit ones: names were "D"
  or "T" in the lobby, and the game read past the end of the session's name. Fixed in the toolkit: `dp4_wide` in `dp4.c`, `dp4com.c`, and
  `dp4hle.c` for the Mac. To take to the other projects.
- Before that fix one of two matches with the original as host broke at START: the player said "Server finished the game".
  Not seen since: eight matches since, all started. That the names were the reason is likely, not proven.
- **The `[check]` line of one log alone proves little.** A host hears each of its own sums twice, a player once, and both count them: after the other
  game had crashed, a host went on to "500 turns the same". Whoever wants to know compares the `[sum] own` lines of both logs (with `--net`), or, for
  the original code, counts only turns with more sums than the own ones; `tools/mac_drive.py --pair` does both. In the matches with
  the original code above the sums did come from both sides: the changed bit was found.
- The settings in the test saves (`COMM3.CFG`) have the game's check on.
- With the Mac: the tables in `docs/mac.md`. Not tried: two computers, by hand, a whole match, other maps and kinds, three and more players, chat,
  a player leaving.

## What already exists

Looked for on 2026-12-31 by web search: no decompilation, recompilation or new engine for this game found. There is a
commercial HD remaster. The Widescreen Gaming Forum has a mod, see "Wide picture".

## The program

`Commandos3.exe` from `setup_commandos_3_-_destination_berlin_1.42_hotfix2_(25143).exe` (GOG id 1207662223):
9,076,792 bytes, sha1 `0b7e2ef55e47aa921a58d524a4a334a983083563`,
sha256 `2694272aba34c8b3aeca4d6ed6f716a975950cf04b557cd5c185502cdb686801`.

- Linked 2003-11-24, linker 6.0 (Visual C++ 6), static CRT. Base 0x00400000, entry 0x009A01C3, SizeOfImage 0xADA000,
  relocations present. No packer (`.text` entropy 5.96), no sign of copy protection.
- Imports: KERNEL32, USER32, COMCTL32 (#17), ole32, **d3d8** (`Direct3DCreate8`), WINMM (`timeGetTime`), GDI32, comdlg32,
  ADVAPI32 (registry, read only), DSOUND (#1), DPLAYX (#4), DINPUT (`DirectInputCreateEx`), IMM32, WS2_32 (`gethostname`,
  `gethostbyname`), ogg (10), vorbis (13), binkw32 (11, with `BinkDX8SurfaceType`). D3DX 8 is linked in.
- `d3d8.dll` in the game's folder is GOG's: linked 2018, it imports `Direct3DCreate9`. We use Windows' own.
- The other `.exe` in `cd\`, a patch from hotfix1 to hotfix2, is not needed: the installer has hotfix2.
- `DATA.PCK`, `Data2.PCK`, `Data3.pck`: 48-byte entries as in Commandos 2 (`tools/pck.py`). Texts in them (`.MSB`, `.DAT`) are
  lightly packed; not worked out yet.

| Address | What | In Commandos 2 |
|---|---|---|
| 0x00565900, 0x00565950 | width and height of a video mode (0 to 3: 640x480, 800x600, 1024x768, 1280x1024) | 0x004ECF30, 0x004ECF80 |
| 0x005659A0, 0x005659E0, 0x00565A40 | the same for the mode in the settings object (+0x48; there +0x54) | 0x004ECFD0, 0x004ED010, 0x004ED070 |
| 0x00565A20, 0x00565A30 | the size of the menus: 800x600 (there 640x480) | 0x004ED050, 0x004ED060 |
| 0x009934A0 | wait(float ms), keeps a core busy; called from 0x004BA093, 0x004BA261 | 0x00415140 |
| 0x00410660 | printf of the video code, its line dropped | 0x004212E0 |
| 0x005649xx | settings read; +0xA0 is `USAR_COMPROBACION_CRC`, the check that two players' missions are the same | +0xAC |

Found by their machine code with the addresses left open; the first seven and the wait are bodies of the host (`HOST_BODIES`, `run_lift.py`).

## Toolkit

`pcrecomp/` is Settlers 3's copy (taken 2026-12-31): Commandos 2's with a larger DirectPlay 4 and changes in `native32` and the
presenter, compared by folder.

**Local fixes**, to take to the other projects and upstream. All but the first are for the Mac only and change nothing on Windows:

- `runtime/dplay4`: 16-bit names, `IDirectPlay4` ("Multiplayer" above).
- `win32hle/d3d8.c`, new: Direct3D 8 for a game without shaders. `d3d_metal.m` and `d3d_gpu.h` are Dungeon Siege's, with `BLENDOP`, 16-bit depth, A8
  textures, and big textures sent ahead of the picture; `d3d_raster.c` knows A8 and `BLENDOP`; `ddraw.c`: `hle_dd_show`, `hle_dd_set_mode`.
- `win32hle/pe_loader.c`: a section's last page is loaded whole, as Windows does. **Every Mac port needs it.**
- `win32hle/apphost.c`: `.modules`, the game's own DLLs lifted with it; `msvcrt.c`, new, has the 15 functions of MSVCRT that Vorbis wants.
- `win32hle/apphost.c`, `screen.c`: `.game_keys`, plain F9 to F12 for the game. A window driven by `--control` leaves the real mouse alone, neither
  held nor moved nor listened to (`hle_screen_tested`; `hle_screen_pointer` then answers 0 until the first `point`); `mhold`, `mdrop`.
- `win32hle/bink.c`: `BinkSetFrameRate`, with the sound at the forced rate as in the original; `BinkDX8SurfaceType`; after the last picture `BinkNextFrame` goes
  on with the first; a negative pitch.
- `win32hle/kernel32.c`, `user32.c`, `wsock32.c`: `OutputDebugStringW`, `DisableThreadLibraryCalls`, `MessageBoxW`, WS2_32 by number.
- `tools/macport/census.py`: imports by number, MSVCRT's variables; `cmake/pcrecomp_hle.cmake`: `d3d_metal.m`; `docs/MACOS.md`.

### Found while lifting (2026-12-31)

- **Functions named only by one pointer in the data.** The catalog took pointers for functions only in tables; a lone
  one was dropped. The virtual method 0x00498B80 was missing for that reason: `ICALL: unresolved VA 0x00498B80 from
  0x0047D960`, the stack pointer was lost and the game crashed later, in 0x004C2370, while loading its fonts.
  `tools/pointers.py`, `lone`, finds 30 such functions. They are lifted last, so the files before them stay the same.
  (First guess, wrong: a buffer too short for this folder's long name.)
- **The compiler hangs on 0x00559480** (4600 gotos): more than 13 minutes at /O2. `slow_body` in `run_lift.py` puts
  `#pragma optimize("", off)` around functions with more than 2500 labels.
- 3118 instructions are not implemented, nearly all 3DNow! in the D3DX library, which asks CPUID first.
- `--native` runs the original machine code in our host: to learn whether a fault is the host's or the lift's.
  `tools/bisect.sh` lifts only ranges, but ranges that cut the C runtime in two fail by themselves.

## The picture: Direct3D 8

`src/runtime/d3d8hook.c`: `CreateDevice` and `Reset` are made windowed with a 32-bit back buffer; at `Present` the back buffer is copied
into ordinary memory and given to the presenter, so its keys, scaling and the hidden tests work as in the other projects.

Windows gives no Direct3D 8 or 9 device to a program on a hidden desktop (0x8876086A, seen with a small test program too).
Hidden tests therefore use a window on the normal desktop that is never shown and never takes the focus or the mouse.

## Wide picture, and the user's widescreen mod

`cd/Widescreen_C3.rar` (2009, unpacked to look at, nothing of it run or used). It is a text that tells to change the 800x600 in
0x005659A0.. and 0x00565A40.. with a hex editor, and seven `INTERFAZ.MSB` files. So it changes the same functions as our `--size`.

- Its seven layouts differ in **three numbers only**, all from the picture's height: `GestorCaras` `.COORDS` y = height - 150, and `.Y` =
  height - 73 of the two lists `ARMAS` and `OBJETOS`. We can work them out for any size, no file needed.
- Its author reports a "somewhat minor graphical glitch on the exterior of the moving train level". To look at.
- It also has a blacked out `GENERALINTENDENCIAHARD.GRL` (background of the title). Not needed so far.

### What a wide picture ran into

| Where | Was | Seen as | Now |
|---|---|---|---|
| 0x0041174C, places in the pool of textures (object at [0x00C257BC] + 0xF4) | 2048 | crash in 0x0043AB50 at 1920x1080 and above in every map mission (not in the tutorial's rooms) | 16384, `PATCHES` in `tools/rebase.py` |
| `Interfaz2` in `TERMINAL.GRL`, width of the bar's right half | 1677, its picture has 288 | the bar repeated across the screen, also at the game's own 1024x768 | 163, up to the painted backpack; `shim_ReadFile` in `host.c`, as it is read |
| 0x005602D4, ring of tiles asked of the loader thread (0x009D30B0; put in by 0x009D3A30, which never looks whether it is full) | 1000 | a loaded mission stayed black for ever, not every time: requests lost, and 0x005C32F0 shows no picture until all tiles are there. Five of six runs of save TV at 1920x1080 | 16384, `PATCHES`; TV three of three, DSP and TC at 2560x1440 one each |
| 0x0043E5D0, the mask that says where water is ([0x00BD1760]), laid over the screen from its corner | 1024x1024 | right of x = 1024 it began again: sea over the land, black pieces, in the harbour (save PT) at 1280x1024 and above | 4096x4096, and 20 operands that count in 1/1024: `MASK_USERS` in `tools/rebase.py` |
| 0x00410940 writes 16-bit pixels into the locked back buffer | our back buffer has 32 bits | pink train level of half the width, torn band in a mission's menu, also with `--native` (the fault was our host's, not the game's) | a 16-bit copy while that function runs: `hook_lock` in `d3d8hook.c`, `sub_00410940` in `host.c` |
| the three numbers of `INTERFAZ.MSB` above | for 600 lines | not seen yet | the same way |

The map: 64-pixel tiles, a store of 1.5 times the view each way (0x0043EA00), two textures a place (0x0043FCA0). 1600x900 needs about
1900, 1920x1080 about 2500. The bitmap table of a `.GRL`: 76 bytes an entry from 0x18, type at +44, width +48, height +52.

`.MSB` and `.CFG` files are plain text with one byte in 16 XORed; `tools/msb.py` turns them both ways.

**Black beside the map** (31 December 2026). Maps are small: Stalingrad 1 is 2151x1616, Central Europe 1 1891x1781, Normandy 1
2221x1466. Every new position and zoom of a view goes through 0x006C87C0 (C2's 0x00634330); the host wraps it (`HOST_WRAPS` in
`run_lift.py`, `map_fill` in `host.c`) and holds the zoom so that the map fills the view, and the view on the map. The first
view of a mission comes before its map is known, and a loaded game sets no view at all, so the drawing of a view (0x00485570)
looks again; it finds the view as the game does, `[0x00E3EF5C]+0x1C` -> owner `+0xB0`. Remembering the last view set was not
enough: black after a quickload until the first scroll. Zooms: 1.599 / 1.354 / 1.549 for the three maps at 3440x1440, 2560x1440,
3440x1440. The highest zoom seen for the player is 1.4, so at such a size the wheel changes nothing. Never above 2 (`MAP_ZOOM`): smaller
maps keep some black. Rooms in 3D (scene `+0xDC` = 1, the tutorial) are left alone: a small room in the middle of black.
800x600 is untouched, 1920x1080 zooms as before. Not tried: a network game with it (the view should be each player's own).

**Mission title, zoom, end of a mission, from the user's first try by hand, 31 December 2026.**

- Title (0x004EBCC0; its layers 0x004EC180): the red bar was drawn around x = 400 and 800 wide, the words in the middle of the real picture: an
  empty bar at the left, words beside it. The host moves the bar to the middle and carries it on to both sides with its own first 200
  columns (`sub_004EC180`). Its height stays y = 300.
- Zoom out jumped back to 1.4. The levels are 4, 2.8, 2, 1.4, 1, 0.7, 0.5, 0.35, 0.25, 0.17 (0x00BEA6C0). After each step 0x005C4C8E asks 0x0067E3B0 whether
  the view stands on one of them, and if not sets the next higher. In a wide picture the map ends before 1.0 is reached (Saint Avold: 1891x1781,
  stopped at about 1.08). Below 1.4 the host now says yes. Saying yes at every zoom was wrong: a mission opens with a close view (4.7 asked for)
  and the same jump ends it.
- The view's limit (view + 0x24, set by 0x006C9060): 1 the map's rectangle, 2 a polygon. 2560x1440 does not fit into Saint Avold's polygon at any zoom, and
  the game zoomed in without end; `map_fill` gives such a map the rectangle. Giving it to every map was tried: black corners in TV and TC, and in
  TV the mapmakers' yellow line, which is also what crossed two corners there at 2560x1440.
- The black after "mission accomplished" (0x004EC82E, drawn by 0x0041DEB0) covered 800x600 of the picture; the host gives it the whole size. Not seen in a test: no save ends a mission.
- Icons in the bar's hexagons (`INTERFAZ.MSB`, `.POSELEM`; a negative number counts from the right or lower edge): the weapon and the thing in hand
  (MOCH0, MOCH1) had y = 544 and hung in the map, the third action, the eye (BAJO2), had x = -390 and stood near the right edge. Now -56 and
  410, corrected as the file is read (`fixes_start`); MULT8 (y = 483) the same way, not seen in use. Hidden runs at 1920x1080 with four
  characters: icons as at 800x600, the eye and the weapon answer the mouse there.
- "HELP" and "CLOSE" of the hint window (0x005FAC00; `.TIPS` of a mission) and of the manual (F1, 0x005FB810) were written, but around x = 400: beside
  the window. The hint's button lay there too, and the manual's scroll bars counted y from 145 (0x005FBAE0). `HOST_WRAPS` and `sub_005FAC00` ff. in `host.c`.
  By hidden runs: words in place, both windows close by their button, the manual's list scrolls.
- The message box 0x0098AA10 is also placed for 800x600 (0x00565A20, 0x00565A30). Not seen in a mission yet; look at it in a network game.
- For now only 1920x1080 is worked on (the user, 31 December 2026).
- Saves "missing": they belong to the profile Tagman, the game starts with DEFAULT. Load Profile first. Train: "Get to the engine"; harbour: "Destroy the warships".
- Menu, map window and the buttons at the top left are right at 1920x1080 (the menu goes back to 800x600).
- `check_msvc_code.py` names 0x009975B0 and 0x00997930 (recomp_0112): read against the C code, false alarm, both paths into the store have the right index in ecx.

**Train level (save TM), fixed 31 December 2026.** The landscape (`FondoTren0..3` in `FASETREN.GRL`, one for each side the camera looks
from; 0x004A7DB0) and the leaves before it (`FondoHojas0..3`, 0x004A7F80) are strips of 1024 pixels, each 380 higher or 1140 lower than
the one before. Two faults of the wide picture:

- After each strip the place of the next was *set* to 1024, not raised by it: the third lay on the second. `PATCHES`, 0x004A7F1E and
  0x004A8123: `mov` to `add`, moved in front of the test whose flags the next jump reads (changed in place, `add` would spoil them).
- The strips are 1384 to 2675 lines high, made for a picture of 600: their upper end showed as a plain patch, their lower end as smears. The host fills
  these parts (`sub_004A7DB0` in `host.c`): above with the top 350 or 400 rows once more, below with the last 200. More rows brought a second track
  into the wood (it starts at about row 600). Drawing the whole landscape twice was tried first: patches left on the steep sides.

Seen from all four sides and scrolled, at 1920x1080. At 2560x1440 (one side seen) no smears, but
below the strip of grass at the lower right leaves begin again. On close look the filled wood repeats itself on the two steep sides. Time: about 35 of
the 40 ms a picture has (the railway crossing, TV: 25), none late but while loading; a slower PC may not keep up. Turning the camera is
Alt and Left or Right; `MAPEADOINPUT.MSB` in `Output` is plain text here, not scrambled.

In TV at 2560x1440 thin yellow lines cross two corners of the picture. Not looked into.

The menus stay 800x600 and are scaled. The orders box and the counter keep their place for 800.

`draws` in `--control` writes one picture's Direct3D calls to the log.

## The user's DirectInput patch

`cd/com3dinput10390.zip` holds one `dinput.dll` (2020), by its debug path `dinputto8`: it turns DirectInput 1 to 7 into DirectInput 8. Not
run. Not needed so far: `native32/dinput32.c` stands between the game and Windows' DirectInput. If the mouse fails, this is a hint where.

## The game's files (found on the Mac, 2026-12-31)

- **Films** are `Data/Wofip/*.bik`. The player: 0x009D0380 and 0x009D0390 open, 0x009D04D0 one step, 0x009D0520 one picture. It always calls
  `BinkSetFrameRate(25, 1)`: `Pyro.bik`, made for 30 a second, runs 8 s and not 6.67, its sound slower and deeper, in the original too (binkw32.dll
  1.5s, 0x30012DC3 to 0x30012E27).
- `Main_Release.bik` is the film after the last mission (0x004C6BC6), over `M_FondoMenu.bik`. The scenes that open a campaign are the game's own engine.
- The film player takes the DirectSound object from `[0x00C25100]+4` without asking (0x009D03FA): **with no sound device at all the original crashes at the
  first film.**
- **Music and voices, `.OGC`**: 28 bytes (`-CGO`, size unpacked, 8 zeros, 0x1E, 44100), then plain Ogg Vorbis, one byte in 16 XORed as in `tools/msb.py`, the key
  moved by a number that differs from file to file. The game unpacks a second of it at once.
- **At its start it makes DirectShow's filter graph** (0x004B3860), for music from files that no release has, and leaves without a word if it cannot.
- `tools/pck.py` left out what came after a subfolder; now it lists all 3218 entries.

## The Mac

`docs/mac.md`: how it is made, what was checked, what was in the way, the tests.

## For the PC

The Mac session could not compile the Windows program and left `src/runtime/` alone, but for two comments in `host.c` (above `--check` and the wheel). Changed in files that Windows uses too: `CMakeLists.txt` (its Mac branch),
`tools/rebase.py` (`ogg.dll` and `vorbis.dll` only where `sys.platform` is not `win32`; `build.ps1` will make the C once more, the same), `tools/pck.py`.
In `pcrecomp/` only what Windows does not compile. So: build once, run a mission and a match by script, nothing should differ. To look at there:

- `--dplay ours` still takes the address object (DPLAYX #4, `DirectPlayLobbyCreateA`) from Windows' `dplayx.dll`. Does it work on a PC without the DirectPlay
  feature? The toolkit has one of our own (`dp4_com_lobby`).
- `[check]` should not count a game's own sums ("Multiplayer" above).
- `mac/wide.c` repeats what `host.c` does for the wide picture. One file for both would be safer.

## Keys

The game's own list is `Output/MAPEADOINPUT.MSB`. It takes F9 and F11 only from window messages, not from DirectInput or `GetKeyState` (each tried
alone, 2026-12-31), so it is enough that the presenter keeps the message (`PRESENT_KEY_CTRL`). `ckey VK` in `--control` is such a key.
F10 and F12 do nothing in a mission (Mac, 2026-12-31).

**The wheel turns the view in the 3D rooms, by the game itself** (DirectInput's; the tutorial's first lesson), one step a notch; Alt with the arrow keys does the
same (Mac, by script, 2026-12-31). Out in a mission our hosts make it zoom, with the keys numpad + and -.
