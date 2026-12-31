# Commandos 3 on a Mac

How the Mac version is made, what was checked and how, what is left. It began as a plan written on the PC and was made on the Mac on
2026-12-31 (M4, 16 GB, macOS 26.5). Read `docs/plan.md` first; how the toolkit's Mac side works in general is in `pcrecomp/docs/MACOS.md`.

**All of it was checked by script only: hidden and silent runs, pictures looked at, sound measured. Nobody has played it by hand yet.**

## State

| What | State | Checked by |
|---|---|---|
| Lift | 48,216 functions, 0 errors, the C the same as the PC's; `ogg.dll` (298) and `vorbis.dll` (349) with it | compared with the PC's files |
| Imports | all 285 answered | `--dry --strict`, `macport.py census --strict` |
| Start movies, menus | work | pictures beside the PC's |
| Missions at 1920x1080 | all eleven saves load and draw, zoomed two steps and scrolled: snow, the harbour's water, the enemy's green view, shadows, the train | pictures beside the PC's |
| 2560x1440 and 3440x1440 | Stalingrad 1 loads, draws and scrolls; 36 to 38% of one core. Nothing else tried in these sizes | pictures |
| Missions started from the menu | Stalingrad 1 (800x600 and 1920x1080), Central Europe 1, Normandy 1: briefing, opening scene with subtitles, first picture. None played to its end | pictures |
| The tutorial's 3D rooms | 800x600 and 1920x1080, pause menu too | compared with the PC's pictures point by point: 91 to 98% exactly the same, the rest off by a shade |
| Even pictures | 25 a second. The longest gap after loading 41.7 ms (Stalingrad 1, 1920x1080), 40.8 ms scrolling over the harbour; about 30 to 37% of one core. A test's `shot` makes a gap of its own. A build with `--quick` is late once with every second of music, 84 to 108 ms | `--pace` |
| Sound | effects, voices, music and films are in what goes to the loudspeaker, without gaps or jumps. **Not listened to** | recorded with `SOUND=raw`; all 55 music files and 917 WAV unpacked |
| Mouse | scrolls at all four edges, in a window and in full screen; 10 points outside the window still count as its edge, 60 do not. The wheel zooms, and in the 3D rooms it turns the view (the game's own) | the window's own code, on SDL's screen without a screen |
| Keys | F9 opens and closes the map, F11 changes the camera's pointer; quicksave and quickload (Ctrl+S, Ctrl+L). F10 and F12 reach the game and do nothing there. Cmd+comma, Ctrl+Cmd+F and the top bar are the window's | the app's real window, driven by a script (39 s, 3440x1440 display); quicksave and quickload hidden |
| Network, Mac with Mac | 705 turns of a deathmatch, both at 1920x1080, all the same | `tools/mac_drive.py --pair` |
| Network, Mac with Windows | either as the host, our DirectPlay or Microsoft's, recompiled or original code: 540 to 605 turns each, all the same | the PC's build under Wine, table below |
| `build-mac.sh` | from GOG's installer to the app and its test run in 13 minutes on an M4 with two files at a time (the C 340 s, the build 393 s); the folder has 6.5 GB then, the installer with it | run in a clean copy of the project; the app then started as Finder does it (`open`), hidden |

## How it is made

| Part | Where |
|---|---|
| The host: wait, wheel, mouse, the mission's size, `--check`, registry | `commandos3-recomp/mac/port.c` |
| What the wide picture changes in the game (the functions `run_lift.py` leaves to the host) | `commandos3-recomp/mac/wide.c` |
| Direct3D 8 | `pcrecomp/runtime/win32hle/d3d8.c`, new; it draws with Dungeon Siege's Metal renderer (`d3d_metal.m`, `d3d_gpu.h`) |
| Music and voices | the game's own `ogg.dll` and `vorbis.dll`, lifted with it; `msvcrt.c`, new, has the 15 functions they want |
| Films | `bink.c` (ffmpeg) |
| Network | `pcrecomp/runtime/dplay4`, `dp4hle.c`: DirectPlay 4 of our own, the same as on Windows |
| One-step build | `build-mac.sh`; its test run is described in `commandos3-recomp/mac/macport.json` |

`mac/wide.c` does the same as those parts of `src/runtime/host.c`, written a second time: the Windows host could not be compiled on the Mac, so it
was left alone. **A change in one belongs in the other, or two players' games part.** Best would be one file for both.

### Direct3D 8 (`d3d8.c`)

- The interfaces are ours, in the game's memory. A draw becomes the state and the vertices of `d3d_gpu.h`'s `draw()`, which Metal draws, or
  `d3d_raster.c` in software (`HLE_D3DSOFT=1`): that tells a wrong state from a wrong shader.
- Vertices are copied at each draw, so a lock gives the buffer as it is and never waits.
- The back buffer always has 32 bits. While 0x00410940 runs (snow, rain) a lock hands out a copy with 16, as `hook_lock` does on Windows.
- The device's state is an array of numbers, so a state block is a list of places and values.
- `Present` gives the picture to `screen.c`, where scaling, colour, full screen and the menu are. It must not be announced there as a flip of DirectDraw's:
  the presenter then holds pictures back to a display's rhythm (deduced from its code, not tried).
- Added to Dungeon Siege's renderer: `BLENDOP`, 16-bit depth, A8 textures. Textures with more than 65,536 pixels are sent to the graphics chip in pieces
  **before** the picture that needs them, unless something drawn earlier in it reads the same place. Sent within the picture, each of the 36 pieces of
  the water's mask cut the drawing in two, and scrolling over the harbour was slow.
- `HLE_D3D8TRACE=1`: what was drawn, every 5 s; a number above 1 lists the draws of that picture. `HLE_METALTRACE=1`: the graphics chip's side.
  What the game asks for and `d3d8.c` does not have is said once: `[d3d8] not here:`. In no run so far.

### What was in the way

- **The game leaves at its start without a word** when DirectShow's filter graph cannot be made (0x004B3860): it wants to play music from files no release has.
  `port.c` has a stand-in that plays nothing.
- **Water over the land in the harbour**, on the Mac only: two numbers that `tools/rebase.py` puts behind the end of `.rdata` (0x00BCA4C0) were zero. Windows
  loads whole pages of a section, our loader stopped at its size. `pe_loader.c`.
- **One picture of 80 ms with every second of music.** The game unpacks a second of it at once; that took 41 ms. The x87 stack as a pointer, with registers for
  what a function pushes itself (`RECOMP_X87_RING`, `RECOMP_X87_LOCAL` in `CMakeLists.txt`), gives the same numbers sooner: a match between a
  program with the old stack and one with the new had 704 turns, all the same.
- **The sound of `Pyro.bik` stuttered at its end.** The game shows every film at 25 pictures a second (`BinkSetFrameRate`); this one was made for 30. The original
  (binkw32.dll 1.5s, 0x30012DC3) plays its sound slower too, and deeper. So does `bink.c` now.
- The mouse is held in the picture while the window has the focus, since the game scrolls only while the pointer is on the outermost pixel.

## Network games, Mac and Windows

Two hidden games on this Mac, a deathmatch in Stalingrad, about half a minute of play, orders from both players, every turn's sum of where everybody is
compared from both logs. The Windows side is the build made on the PC on 2026-12-31, under Wine 11 at 800x600; the Mac side is at 1920x1080.
"Original" is the game's own machine code (`--native`).

| Host | Player | DirectPlay on the Windows side | Turns compared |
|---|---|---|---|
| Mac | Mac | | 705, all the same |
| Mac | recompiled | ours | 588, again 553 and 601, all the same |
| recompiled | Mac | ours | 579, all the same |
| Mac | recompiled | Microsoft's | 605, all the same |
| recompiled | Mac | Microsoft's | 578, all the same |
| Mac | original | Microsoft's | 540, all the same |
| original | Mac | Microsoft's | 547, all the same |

- **Not shown by it:** a real PC's processor, a real network between two computers, more than half a minute.
- With several networks (Wi-Fi and a VPN) both players have to choose the address of the same one; the first is chosen already.
- DirectPlay alone: `tests/dp4posix.c`, also with every tenth packet lost (`DP4_LOSS=10`): nothing wrong.

## Tests

From `commandos3-recomp/`, with the program built. No window, nothing to hear; each run ends itself. Pictures and logs go to `work/runs/NAME`.
With a window (`--control` without `--headless`) the real mouse is left alone too.

```bash
python3 -I tools/mac_drive.py first -s work/saves/Output/P0001001.SAV load shot "hold right 2" shot -- --size 1920x1080 --pace
```

```bash
python3 -I tools/mac_drive.py --pair two -s work/saves/Output/P0001001.SAV
```

`--host` or `--join` with a PC's `commandos3.exe` makes that side the Windows build, under Wine. What that took, all in `wine_ready` there:

- No screen driver (`Graphics` = `null`) and wined3d's Vulkan renderer; with the usual one the game says "You need DirectX version 8.1".
- A silent `dsound.dll` of our own (`tools/silent_dsound.c`): without any sound device the game crashes at its first film ("The game's files" in `docs/plan.md`).
- Microsoft's `dplayx.dll`, also for `--dplay ours`: the host takes the address object (DPLAYX #4) from the system's DLL, and Wine's own refuses its 16-bit names
  ("Error in connection").
- 800x600 for that side: in 1920x1080 Wine's Vulkan part crashes at a mission's start, in single player too.

Others: `macport.py smoke` (`mac/macport.json`), `pcrecomp/runtime/win32hle/build_selftests.sh`, `pcrecomp/runtime/dplay4/tests/dp4posix.c`.

## What the game asks of Direct3D 8

Counted on Windows with `--d3d8-census` (`src/runtime/d3d8census.c`; `tools/d3d8_census.py LOG` sums it up): six of the saves loaded, zoomed and
scrolled at 1920x1080, and the tutorial's rooms. Not counted: a network match, the briefings, a mission's end. 55 of the 171 methods of the
six interfaces, and **no vertex or pixel shaders**. It uses **state blocks** all the time: about 47 recorded for each device, 44 applied a picture.

| What | Which |
|---|---|
| Device | create (HAL, behaviour 0x24, D16 depth, lockable back buffer), `Reset` (800x600 for menus, the mission's size for missions), `Present`, `GetBackBuffer`, `CreateTexture`, `CreateVertexBuffer`, `CreateIndexBuffer`, `CreateDepthStencilSurface` (512x512 D16), `CopyRects`, `SetRenderTarget`, `GetDepthStencilSurface`, `BeginScene`, `EndScene`, `Clear`, `SetTransform`, `SetViewport`, `SetRenderState`, `SetTexture`, `SetTextureStageState`, `BeginStateBlock`, `EndStateBlock`, `CreateStateBlock`, `ApplyStateBlock`, `DeleteStateBlock`, `DrawPrimitive`, `DrawIndexedPrimitive`, `SetVertexShader` (FVF numbers only), `SetStreamSource`, `SetIndices` |
| Seldom | `GetAdapterDisplayMode`, `CheckDepthStencilMatch`, `TestCooperativeLevel`, `ResourceManagerDiscardBytes`, `SetPaletteEntries`, `ValidateDevice`, slot 80 of the device (once for each state block). `CheckDeviceFormat` once for each texture. `GetDeviceCaps` never |
| Other interfaces | texture: `GetSurfaceLevel`, `LockRect`, `UnlockRect`; surface: `GetDesc`, `LockRect`, `UnlockRect`; buffers: `Lock`, `Unlock` |
| A picture of a map, on average | 424 draws, each with its own `SetVertexShader`, `SetStreamSource` and lock; 690 `SetTexture`; 81 `SetRenderState`; 30 textures locked; 37 `CopyRects`; 9 scenes |
| Vertices, maps | FVF 0x044, 0x104, 0x144, 0x244: **already in pixels** (XYZRHW), so no transform at all, but the viewport changes 38 times a picture |
| Vertices, 3D rooms | also 0x042, 0x102, 0x142: need world, view, projection; only the view changes from picture to picture. Lighting is off (state 137 = 0), so no lights |
| Primitives | triangle lists (4) and strips (5) almost only; a few line lists (2) |
| Buffers | eight of vertices, one of indices, dynamic; locked with 0x1000 (NOOVERWRITE) and 0x2000 (DISCARD), one small lock per draw: a lock must cost nothing and must not wait for the GPU |
| Texture formats | R5G6B5 (23), A1R5G5B5 (25), A8 (28), A8R8G8B8 (21); one level each. 64x64 tiles by the thousand; one A8 of 4096x4096 (the water mask, larger by our patch); a render target of 512x512 A8R8G8B8 |
| `CopyRects` | A8 64x64 into that 4096x4096, about 36 a picture, one rectangle |
| Texture stages | two; the third is always off. Colour ops 1 to 4, 6, 7, 14, 16; alpha ops 1 to 4, 6, 10; filters point and linear; wrap and clamp |
| Blending | source 1, 2, 5; destination 2, 3, 4, 6; **`BLENDOP` (171) 1 and 3, reverse subtract** |
| Depth, alpha test | Z on and off, `ZFUNC` 2, 4, 8; alpha function 7 with reference 1 and 0x74 |
| Culling, fog | cull 1 to 3; no fog, no stencil |
| Back buffer, locked | 0x00410940 (snow, rain) writes 16-bit pixels: `hook_lock` in `d3d8hook.c` hands it a 565 copy and puts back what it changed |

## The functions the lift leaves to the host

The names in `HOST_WRAPS` and `HOST_BODIES` of `run_lift.py`. The Mac does not link until each is there.

| Functions | What | Where |
|---|---|---|
| 0x00565900, 0x00565950, 0x005659A0, 0x005659E0, 0x00565A40 | the size of a mission's picture | `wide.c` |
| 0x006C87C0, 0x00485570, 0x0067E3B0 | zoom held so that the map fills the picture, between two levels too | `wide.c` |
| 0x004A7DB0 (calls 0x004A7C30, 0x0041BE40, 0x004A4F30) | the moving train's landscape | `wide.c` |
| 0x004EBCC0, 0x004EC180, 0x0041DEB0 | a mission's title in the middle, and the black at its end | `wide.c` |
| 0x005FAC00, 0x005FB810, 0x005FBAE0, 0x0045C250, 0x00975180 | hints, manual, "HELP" and "CLOSE" | `wide.c` |
| 0x00410940 | marks the 16-bit writer for the lock | `port.c` |
| 0x00410660 | printf of the video code, which the release build drops | `port.c` |
| 0x009934A0 | the wait: the rest of each picture's 40 ms, slept | `port.c` |
| 0x004D6C80, 0x00965AC0 | the sums of `--check` | `port.c` |

## Known traps

From Commandos 2, solved in our copy of the toolkit; do not take them out:

- `fp_st0_to_i64`: numbers too big for an integer come out differently on Apple silicon.
- `-ffp-contract=off` and `RECOMP_X87_MATH` (`x87math.c`): without them two players' games part. Both are in `CMakeLists.txt`, the second on Windows too.
- `hle_set_full_window`: without it the mouse is lost outside the window's first size. The full screen comes from Direct3D 8 here, so `d3d8.c` calls it at
  creation and at every `Reset`.

This game's own:

- **The x87 control word.** `CreateDevice` without FPU_PRESERVE sets 24 bits (0x027F becomes 0x007F), but the original code is back at 0x027F by the first
  `Present`. So 53 bits, plain doubles, are right: do not imitate the 24.
- One turn of the network game is one picture of 40 ms: a Mac that cannot keep that slows both.
- For a network game the Windows build must be made from the same source as the Mac's: a change in `rebase.py` or in the wraps on one side only can part the two.
- The menus are 800x600 and stay so.
- **Building with several files at a time fills a small disk**: each takes gigabytes of memory, and macOS lends itself more from its own disk. With less than 4 GB
  free there `build-mac.sh` builds two at a time.

## To try by hand

1. Start the app, watch the two films, listen: music, voices, shots, the sound of the films.
2. Cmd+comma, Mission picture, 1920 x 1080, start the app again, play Stalingrad 1 for some minutes. Mouse at all four edges, the wheel, right and left button.
3. F9 (map) and F11 (camera; macOS keeps F11 for "Show Desktop" unless that is switched off). Ctrl+Cmd+F, Ctrl+Cmd, the top bar.
4. Quicksave, quit, start, quickload. A save made on the PC, copied to `~/Library/Application Support/Commandos 3 - Destination Berlin/Output`.
5. A mission to its end.
6. A network game with a PC, each as the host once. Both start with `--check` if something seems to part.
