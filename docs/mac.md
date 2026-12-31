# Commandos 3 on a Mac: the plan

Written on 2026-12-31 on the PC, for the session that starts on the Mac. **Nothing of it is made yet.** Read `docs/plan.md` first, then
this, then `pcrecomp/docs/MACOS.md` and "The Mac port" in Commandos 2's `docs/plan.md` (C2 below): the engine is the same, and most of what
was hard there is solved in the toolkit here. What is new is **Direct3D 8**; second comes Ogg Vorbis.

Aim: missions at 1920x1080 on Apple silicon, and network games with the Windows build, either of them as the host.

## Before the first step

On the Mac:

- this repository, and beside it C2 and Dungeon Siege (DS), for the parts named below, from GitHub;
- the user's own GOG installer (1.42 hotfix2 (25143)) in `cd/`, for `innoextract`; the exe must have the sha256 in `docs/plan.md`;
- for tests the eleven saves (`P000*.SAV` and `PERFILES.DAT`) in `commandos3-recomp/work/saves/Output/`. Copies only, never the user's own;
- Homebrew's `sdl2`, `ffmpeg`, `innoextract`, `cmake`, `ninja`; Python with `pefile` and `capstone` 5 (C2's `build-mac.sh` checks all this);
- for step 9: Wine or CrossOver, and a `commandos3.exe` built on the PC, carried over by the user. Never through the repository.

`work/`, `game`, `src/recomp/gen` and `build` are not in the repository: they are made again.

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

## How to make it

**A new `pcrecomp/runtime/win32hle/d3d8.c` on DS's Metal renderer.** The guest sees interfaces of our own in its memory, as in `ddraw.c`; what
it draws becomes `rstate_t` and `gvert_t` for the renderer's `draw()`.

- Take from DS: `d3d_metal.m` and `d3d_gpu.h` (ours are older and have no `draw()`), with what they need of DS's `ddraw.c` and `d3d.c`. Merge by hand: our
  `ddraw.c` has C2's later fixes. `d3d7.c` is the pattern for transforms and for mapping pixels half a pixel over; do not copy it whole.
- DS's renderer already has all the stage operations above and all the blend factors. **Missing in it: `BLENDOP`.** Add a field to `rstate_t`,
  set `rgbBlendOperation` in `make_pipe_vs`, and put it into the pipeline's key.
- Target 32 bits (BGRA8), as on Windows, whatever the game asks for; the lock with 16 bits as in `hook_lock`.
- `d3d_raster.c` (software) stays as the second renderer: hidden tests with it tell a wrong state from a wrong shader.
- `Present` gives the picture to `screen.c`, so FSR, full screen and the menu stay as they are.
- D3DX 8 is linked into the game and lifted with it: nothing to make.

**Vorbis: lift `ogg.dll` and `vorbis.dll` with the game.** The structures of both are in the game's memory and are for 32 bits, so Homebrew's library cannot
stand in. Both are Visual C++ 6 with relocations, both linked at 0x10000000: move one in `rebase.py`. `vorbis.dll` wants 15 functions of MSVCRT
(`_CIpow`, `_ftol`, `floor`, `ceil`, `frexp`, `ldexp`, `qsort`, `toupper`, memory, `_initterm`, `_adjust_fdiv`): TLJ's `crt.c` has them. DS and TLJ lift several modules.

**Imports.** Compared by name only; the census (`macport.py`) on the Mac decides. Missing in `win32hle`: `OutputDebugStringW`, `CheckRadioButton`,
`MessageBoxW`, COMCTL32 #17, `GetSaveFileNameA`, `ChooseFontA`, `Direct3DCreate8`, `_BinkSetFrameRate@8`, `_BinkDX8SurfaceType@4`. DSOUND #1 and
DPLAYX #4 are there for C2.

## From `src/runtime/host.c` to `mac/port.c`

`mac/port.c` does not exist yet; `CMakeLists.txt` already names it. Start from C2's. The lift makes the names in `HOST_WRAPS` and `HOST_BODIES`
of `run_lift.py` the host's, so **the Mac does not link until each of them is there**:

| Functions | What |
|---|---|
| 0x00565900, 0x00565950, 0x005659A0, 0x005659E0, 0x00565A40 | the size of a mission's picture (`size_set`) |
| 0x006C87C0, 0x00485570, 0x0067E3B0 | zoom held so that the map fills the picture (`map_fill`), between two levels too |
| 0x004A7DB0 (calls 0x004A7C30, 0x0041BE40, 0x004A4F30) | the moving train's landscape |
| 0x004EBCC0, 0x004EC180, 0x0041DEB0 | a mission's title in the middle, and the black at its end |
| 0x005FAC00, 0x005FB810, 0x005FBAE0, 0x0045C250, 0x00975180 | hints, manual, "HELP" and "CLOSE" |
| 0x00410940 | marks the 16-bit writer for the lock |
| 0x00410660 | printf of the video code, which the release build drops |
| 0x009934A0 | the wait: the rest of each picture's 40 ms. The game's own keeps a core busy; C2's `sub_00415140` in its `port.c` is the pattern |
| 0x004D6C80, 0x00965AC0 | the sums of `--check` |

Best is to move those that only touch the game's memory into one file for both hosts (say `src/runtime/game.c`), so that they are written once; then
run the Windows tests again. Also needed: `fixes_start` and `fix_text` (wrong numbers in the archives, corrected in `ReadFile`), the wheel as + and - through
`GetKeyState`, the registry's values, several games at once (`shim_CreateMutexA`), `--check`, `--size`. The byte patches are in
`tools/rebase.py` and come with the lift.

**Keys.** The game uses F1 to F7, F9 (map) and F11 (camera) itself. On Windows ours are now Ctrl+F9 to Ctrl+F12 (`PRESENT_KEY_CTRL`). `win32hle` takes the
plain F9 to F12 (`picture_key` in `apphost.c`; F11 and F12 in `screen.c`): **give all four to the game**, with a switch the port sets, and take their
names out of the menu. Ours have Mac keys already: Cmd+comma (settings), Ctrl+Cmd+F (full screen), and the top bar has scaling and colour. macOS itself keeps F11 for
"Show Desktop" unless the user changes that in System Settings; say so in the README.

## Steps, each with its check

1. **Lift.** `rebase.py`, `catalog.py`, `run_lift.py`. 48,216 functions, 0 errors, C the same as the PC's but for line ends.
2. **Link.** `mac/port.c`, `mac/macport.json`, `build-mac.sh` from C2; `d3d8.c` with only what the start needs. Also the first compile of the changed
   `dplay4/dp4hle.c` (16-bit names, `IDirectPlay4`): never compiled so far. Check: census empty, dry run without an unresolved import.
3. **Two movies and the main menu**, hidden. Check: picture beside one of Windows (`--native`).
4. **A mission**, Stalingrad 1 at 800x600, then 1920x1080; then the eleven saves. Check: no fault; pictures beside the PC's: snow, water in a harbour, the
   green view of an enemy, shadows, the train.
5. **The tutorial's rooms**: transforms, depth, culling.
6. **Sound**: effects, then voices and music (Vorbis), movies. Check: `audio_meter`, then the user's ear.
7. **Mouse and keys**: all four edges in a window and in full screen, the wheel, F9 and F11 in the game, Ctrl+S and Ctrl+L. By script, then by the user.
8. **Mac with Mac.** DirectPlay alone (`dp4posix`), then a match with `--check`: 0 turns different in at least 500.
9. **Mac with Windows, both ways**: under Wine or CrossOver first, C2's `tools/mac_drive.py`. Then the user's PC, in both roles. Our
   Windows build and the original code (`--native`), DirectPlay ours and Microsoft's.
10. **The app**: `build-mac.sh --smoke`, played by hand by the user. Then README, `.recomp.json`, the table in `CLAUDE.md`.

Before each step measure, afterwards write down what was found here, and only what was seen.

Tests to take along: `tools/one.sh` (one hidden run), `keys.sh`, `net1.sh` and `pair.sh` (a match with orders and sums compared) hold the places to click in the
menus. They are for Git Bash; what matters is the lines for `--control`, which the Mac's `apphost.c` understands for the most part (`ckey` and
`hold` to be looked at).

## Known traps

From C2, solved in our copy of the toolkit; do not take them out:

- `fp_st0_to_i64`: numbers too big for an integer come out differently on Apple silicon.
- `-ffp-contract=off` and `RECOMP_X87_MATH` (`x87math.c`): without them two players' games part. Both are in `CMakeLists.txt`, the second on Windows too.
- `hle_set_full_window`: without it the mouse is lost outside the window's first size. Here the full screen comes from Direct3D 8, so
  **`d3d8.c` must call it** at creation and at every `Reset`.
- `hle_screen_at_once` was for a pointer drawn on the primary. Here the pointer is part of the picture: probably not needed.

This game's own:

- **The x87 control word.** `CreateDevice` without FPU_PRESERVE sets 24 bits (0x027F becomes 0x007F), but the original code is back at 0x027F by the first
  `Present`. So 53 bits, plain doubles, are right: do not imitate the 24.
- One turn of the network game is one picture of 40 ms: a Mac that cannot keep that slows both. The moving train took 35 of the 40 ms on the PC.
- The Windows build must be of the same day as the Mac's for step 9: a change in `rebase.py` or in the wraps on one side only can part the two.
- The menus are 800x600 and stay so.

## First words for the session on the Mac

> Read CLAUDE.md, docs/plan.md and docs/mac.md, and start with step 1 of docs/mac.md.
