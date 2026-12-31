/*
 * Commandos 3: Destination Berlin - static recompilation host for Windows.
 * Derived from the Commandos 2 host; the picture comes from Direct3D 8 (d3d8hook.c).
 *
 * A 32-bit host on pcrecomp's runtime/native32 (the native bridge, callbacks and
 * machine lock; see its header). One guest module, lifted: Commandos3.exe (Pyro Studios,
 * GOG 1.42 hotfix2 (25143), linked 2003-11-24, Visual C++ 6 with a static CRT), at its
 * linked base 0x00400000. binkw32.dll, ogg.dll and vorbis.dll are the game's own, as they are.
 *
 * What this file stands in for:
 *   - HKLM\SOFTWARE\Pyro\Comm3\3.0: DirIns, DirCd, Type and Version, served from
 *     commandos3.reg beside the host, never the real registry;
 *   - the pointer, which the game reads in screen pixels of a full-screen window.
 *
 * Two ways to run:
 *   - installed: this program IS the game's Commandos3.exe. It finds Commandos3.recomp.img
 *     (the rebased image) beside itself, takes its own folder as the game's, and
 *     passes every argument it does not know to the game.
 *   - development: build\commandos3.exe --run [--game game] [--rebased work\rebased]
 *
 * It is linked for the Windows subsystem. Its log goes to the standard handles when
 * they were redirected or a console is there to attach to, otherwise to
 * commandos3_recomp.log beside it; a crash report to commandos3_crash.log.
 *
 * Linked at /BASE:0x60000000 (CMakeLists.txt) so 0x00400000 is free.
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <io.h>
#include <fcntl.h>
#include <stdarg.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <dbghelp.h>
#include <mmsystem.h>
#include <dsound.h>
#include <share.h>
#pragma comment(lib, "winmm.lib")

#include "native32.h"
#include "recomp_trace.h"
#include "present/present.h"
#include "d3d8hook.h"

/* ---- the guest module: same base as tools/rebase.py ---------------------- */
#define EXE_NAME "Commandos3.exe"
#define EXE_BASE 0x00400000u
#define IMAGE_NAME "Commandos3.recomp.img"  /* the installed image, beside the host */

static char g_game_dir[MAX_PATH];
static char g_host_dir[MAX_PATH];
static char g_image[MAX_PATH];
static char g_guest_cmdline[4096];
static DWORD g_watchdog_s;
static int g_installed;
static int g_classic;                 /* --classic: the game's own blits, no presenter */
/* Bisecting a lift bug (pcrecomp docs/HYBRID.md): --native runs the original
 * exe's own machine code, --lift-range LO HI runs the lifted body of every
 * function in [LO, HI) inside it (more than one range allowed). */
static int g_native;
static uint32_t g_lift_lo[16], g_lift_hi[16];
static int g_lift_n;

#define ARG(n) MEM32(g_esp + 4 + 4 * (n))

static IMAGE_NT_HEADERS32* nt_of(uint32_t base) {
    uint8_t* b = (uint8_t*)(uintptr_t)base;
    return (IMAGE_NT_HEADERS32*)(b + ((IMAGE_DOS_HEADER*)b)->e_lfanew);
}

static int is_exe_name(const char* path) {
    const char* p = path;
    for (const char* s = path; *s; s++)
        if (*s == '\\' || *s == '/' || *s == ':') p = s + 1;
    return !_stricmp(p, EXE_NAME);
}

static int file_exists(const char* p) {
    DWORD a = GetFileAttributesA(p);
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

/* ---- the loader's shims (stdcall, arguments from g_esp) ----------------- */

static void shim_GetModuleHandleA(void) {
    const char* name = (const char*)(uintptr_t)ARG(0);
    g_eax = (!name || is_exe_name(name)) ? EXE_BASE : (uint32_t)(uintptr_t)GetModuleHandleA(name);
    g_esp += 4 + 1 * 4;
}

static void shim_GetModuleFileNameA(void) {
    char* out = (char*)(uintptr_t)ARG(1);
    uint32_t size = ARG(2);
    if (!ARG(0) || ARG(0) == EXE_BASE) {
        char path[MAX_PATH];
        _snprintf(path, sizeof path - 1, "%s\\%s", g_game_dir, EXE_NAME);
        path[MAX_PATH - 1] = 0;
        uint32_t len = (uint32_t)strlen(path);
        if (size) {
            uint32_t k = len < size ? len : size - 1;
            memcpy(out, path, k);
            out[k] = 0;
            len = k;
        }
        g_eax = len;
    } else {
        g_eax = GetModuleFileNameA((HMODULE)(uintptr_t)ARG(0), out, size);
    }
    g_esp += 4 + 3 * 4;
}

/* A message box is logged as well as shown: the game's errors (no sound device,
 * an old DirectX) are what a test run needs to see. Nobody could answer one on
 * the hidden desktop of --headless. */
static int g_headless;                /* --headless */
static void shim_MessageBoxA(void) {
    fprintf(stderr, "[messagebox] %s: %s\n", (char*)(uintptr_t)ARG(2), (char*)(uintptr_t)ARG(1));
    if (g_headless) g_eax = IDOK;
    else {
        int n = mach_release();          /* it pumps messages, for the game's window too */
        int r = MessageBoxA((HWND)(uintptr_t)ARG(0), (char*)(uintptr_t)ARG(1), (char*)(uintptr_t)ARG(2), ARG(3));
        mach_reacquire(n);
        g_eax = (uint32_t)r;
    }
    g_esp += 4 + 4 * 4;
}

/* The game's own exit: logged with where it came from, then the real call. */
static void shim_ExitProcess(void) {
    fprintf(stderr, "[exit] ExitProcess(%u) in sub_%08X, last native call %s\n", ARG(0), g_cur_func, g_cur_import);
    fflush(stderr);
    fflush(stdout);
    ExitProcess(ARG(0));
}

/* The guest CRT installs its own unhandled-exception filter: a lifted
 * address native code cannot call, and it would replace the host's report. */
static void shim_SetUnhandledExceptionFilter(void) { g_eax = 0; g_esp += 4 + 4; }

/* The log names every file opened for writing (the saves, the settings) and every
 * open that fails. */
static void shim_CreateFileA(void) {
    const char* p = (const char*)(uintptr_t)ARG(0);
    g_eax = (uint32_t)(uintptr_t)CreateFileA(p, ARG(1), ARG(2), (LPSECURITY_ATTRIBUTES)(uintptr_t)ARG(3), ARG(4),
                                             ARG(5), (HANDLE)(uintptr_t)ARG(6));
    DWORD err = GetLastError();
    if ((ARG(1) & GENERIC_WRITE) || g_eax == (uint32_t)-1)
        fprintf(stderr, "[file] %s %s (disposition %u): %s %lu\n", (ARG(1) & GENERIC_WRITE) ? "write" : "read", p, ARG(4),
                g_eax == (uint32_t)-1 ? "failed, error" : "ok", g_eax == (uint32_t)-1 ? err : 0ul);
    SetLastError(err);
    g_esp += 4 + 7 * 4;
}

/* ---- the interface of a wide mission --------------------------------------
 * A few numbers in the game's archives are right for 800x600 only. In a wide picture they are corrected as the
 * game reads them; the files stay as they are.
 * - The bar at the bottom: TERMINAL.GRL gives its right half, "Interfaz2", a width of 1677 where its picture has 288.
 *   At 800x600 the screen's edge hides it, any wider picture shows the bar's texture over and over. Now the part before
 *   the painted backpack (163): the backpack itself is a button, which the game puts at the right edge.
 * - INTERFAZ.MSB (text, one byte in 16 scrambled: tools/msb.py): the portraits' y = height - 150, and the first line of
 *   the lists of weapons and of things, y = height - 73. The icons in the bar's hexagons: the weapon in hand and the thing
 *   in hand (MOCH0, MOCH1) have y = 544, and the third action, an eye for most (BAJO2), counts its x from the right
 *   edge, though the bar is at the left. A negative number counts from the right or lower edge: right for every size. */
static int g_size_w, g_size_h;
#define MSB_AT 16384u                    /* INTERFAZ.MSB in Data3.pck */
static struct { DWORD file, at, n; BYTE was[12], now[12]; const char* what; } g_fix[8];
static int g_fixes = -1;
static BYTE msb_key(uint32_t n) { uint32_t v = (n + 2) % 14; return (BYTE)((n & 15) << 4 | (v < 7 ? v : v + 1)); }
static void fix_text(uint32_t at, const char* was, const char* now, const char* what) {
    DWORD n = (DWORD)strlen(was);
    if (n != strlen(now) || n > sizeof g_fix[0].was) return;
    g_fix[g_fixes].file = 825344, g_fix[g_fixes].at = MSB_AT + at, g_fix[g_fixes].n = n, g_fix[g_fixes].what = what;
    for (DWORD i = 0; i < n; i++) {
        BYTE k = (at + i) % 16 ? 0 : msb_key((at + i) / 16);
        g_fix[g_fixes].was[i] = (BYTE)(was[i] ^ k), g_fix[g_fixes].now[i] = (BYTE)(now[i] ^ k);
    }
    g_fixes++;
}
static void fixes_start(void) {
    static const uint32_t wrong = 1677, right = 163;
    char t[16];
    g_fixes = 0;
    if (!g_size_w) return;
    g_fix[0].file = 519475200, g_fix[0].at = 66338816u + 0xD58, g_fix[0].n = 4, g_fix[0].what = "the bar's right half";
    memcpy(g_fix[0].was, &wrong, 4), memcpy(g_fix[0].now, &right, 4);
    g_fixes = 1;
    _snprintf(t, sizeof t, "( 0,%4d ) ]", g_size_h - 150);
    fix_text(34359, "( 0, 450 ) ]", t, "the portraits' place");
    _snprintf(t, sizeof t, ".Y %-4d]", g_size_h - 73);
    fix_text(43675, ".Y 527 ]", t, "the weapons' list");
    fix_text(50017, ".Y 527 ]", t, "the things' list");
    fix_text(5375 + 8, "544", "-56", "the weapon in hand");
    fix_text(5414 + 8, "544", "-56", "the thing in hand");
    fix_text(5531 + 7, " 483", "-117", "the ninth of the many");
    fix_text(6194 + 1, "-390", " 410", "the third action");
}
static void shim_ReadFile(void) {
    HANDLE f = (HANDLE)(uintptr_t)ARG(0);
    BYTE* to = (BYTE*)(uintptr_t)ARG(1);
    DWORD* got = (DWORD*)(uintptr_t)ARG(3);
    g_eax = (uint32_t)ReadFile(f, to, ARG(2), got, (LPOVERLAPPED)(uintptr_t)ARG(4));
    DWORD err = GetLastError();
    if (g_fixes < 0) fixes_start();
    if (g_eax && g_fixes && !ARG(4) && got && *got) {
        DWORD end = SetFilePointer(f, 0, NULL, FILE_CURRENT), start = end - *got;
        for (int k = 0; k < g_fixes && end != INVALID_SET_FILE_POINTER; k++) {
            DWORD a = max(start, g_fix[k].at), z = min(end, g_fix[k].at + g_fix[k].n);
            if (a >= z || GetFileSize(f, NULL) != g_fix[k].file) continue;
            if (memcmp(to + (a - start), g_fix[k].was + (a - g_fix[k].at), z - a)) continue;
            memcpy(to + (a - start), g_fix[k].now + (a - g_fix[k].at), z - a);
            fprintf(stderr, "[host] wide picture: %s\n", g_fix[k].what);
        }
    }
    SetLastError(err);
    g_esp += 4 + 5 * 4;
}

/* ---- the registry --------------------------------------------------------
 * HKLM\SOFTWARE\Pyro\Comm3\3.0 with the values GOG's installer writes: DirIns, the
 * game's folder, DirCd, Type and Version. Served from commandos3.reg beside the host. */
static int registry_setup(void) {
    /* DirIns is ".\\", not the folder's name: the game runs in its folder, so the file is the same wherever
     * the folder is moved to. */
    static const char text[] = "REGEDIT4\n\n[HKEY_LOCAL_MACHINE\\SOFTWARE\\Pyro\\Comm3\\3.0]\n"
        "\"DirCd\"=\".\\\\\"\n\"DirIns\"=\".\\\\\"\n\"Type\"=dword:00000004\n\"Version\"=\"142\"\n\n";
    char file[MAX_PATH], have[sizeof text + 8] = "";
    _snprintf(file, sizeof file - 1, "%s\\commandos3.reg", g_host_dir);
    file[sizeof file - 1] = 0;
    FILE* f = fopen(file, "r");
    if (f) { have[fread(have, 1, sizeof have - 1, f)] = 0; fclose(f); }
    if (strcmp(have, text)) {
        f = fopen(file, "w");
        if (!f) { fprintf(stderr, "cannot write %s\n", file); return 0; }
        fputs(text, f);
        fclose(f);
        printf("  made %s\n", file);
    }
    return native32_registry(file);
}

/* ---- the picture: pcrecomp's presenter ----------------------------------- */
static void size_menu(void* m);
static void size_command(int id);
present_hooks present_title = {
    .menu = size_menu, .command = size_command,
    .name = "Commandos 3: Destination Berlin", .ini = "commandos3_recomp.ini", .section = "display",
    .shape_w = 4, .shape_h = 3,
    .scale = PRESENT_FSR,      /* painted art, as in Robin Hood; Ctrl+F10 or Ctrl+F12 for the others */
    .game_keys = PRESENT_KEY_CTRL,   /* the game has F1 to F7, F9 (map) and F11 (camera): ours are Ctrl+F9 to Ctrl+F12 */
};

static uint32_t* g_frame;            /* the last picture, 0x00RRGGBB */
static int g_frame_w, g_frame_h;
static HWND g_game_hwnd;
static unsigned g_frames;

/* Not a window of no size: Windows 11 puts one of its own into a program for touch
 * input (UAC_InputIndicatorOverlayWnd), visible and 0x0. On the hidden desktop it
 * came first, and the tests' keys and clicks went to it. */
static BOOL CALLBACK find_game_window(HWND w, LPARAM out) {
    DWORD pid;
    RECT r;
    GetWindowThreadProcessId(w, &pid);
    if (pid == GetCurrentProcessId() && IsWindowVisible(w) && !GetParent(w) &&
        GetWindowRect(w, &r) && !IsRectEmpty(&r)) { *(HWND*)out = w; return FALSE; }
    return TRUE;
}

/* Always active. The game stops while WM_ACTIVATEAPP says it is not the
 * active application (its window object's +0x380, sub_005B5100) and, on the
 * next activation, releases and remakes every surface: right for an exclusive
 * full-screen game, wrong for one in a window beside others (and a window
 * that started behind another never ran at all). So between the presenter's
 * procedure and the game's, a deactivation is not passed on, and the game is
 * told once that it is active. */
static WNDPROC g_active_proc;
static int g_told_active;
/* The mouse wheel zooms. The game itself uses the wheel in its 3D rooms alone, to turn them (DirectInput's);
 * to zoom it has only its keys numpad + and - (ZOOM_IN, ZOOM_OUT in
 * its MAPEADOINPUT.MSB), so each notch is one press of them. Pressed and let go on a timer: a press
 * has to last over one of the game's 40 ms steps, and quick notches come one after the other.
 * The game asks GetKeyState for these two (shim_GetKeyState). Not DirectInput, GetAsyncKeyState or
 * messages, each tried alone; so nothing types a "+" into a save's name either. */
#define WHEEL_TIMER 0x5743
static int g_wheel, g_wheel_todo;      /* rest of a notch; presses still to make, + in, - out */
static UINT g_wheel_key;               /* the one that is down */
static void wheel_step(HWND h) {
    if (g_wheel_key)
        g_wheel_key = 0;
    else if (g_wheel_todo) {
        g_wheel_key = g_wheel_todo > 0 ? VK_ADD : VK_SUBTRACT;
        g_wheel_todo += g_wheel_todo > 0 ? -1 : 1;
    } else
        KillTimer(h, WHEEL_TIMER);
}
static void wheel_turn(HWND h, int delta) {
    int n;
    if (present_menu_open) return;
    if ((delta > 0) != (g_wheel_todo > 0)) g_wheel_todo = 0;      /* turned back: forget the rest */
    if ((delta > 0) != (g_wheel > 0)) g_wheel = 0;
    g_wheel += delta;
    n = g_wheel / WHEEL_DELTA;
    g_wheel -= n * WHEEL_DELTA;
    if (!n) return;
    g_wheel_todo += n;
    if (g_wheel_todo > 4) g_wheel_todo = 4;
    if (g_wheel_todo < -4) g_wheel_todo = -4;
    if (!g_wheel_key) wheel_step(h);
    SetTimer(h, WHEEL_TIMER, 60, NULL);
}
static LRESULT CALLBACK active_proc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    if (m == WM_ACTIVATEAPP) {
        /* and each later activation neither: in Commandos 2 it made every surface again, so each click
         * back into the window was a hitch */
        if (!wp || g_told_active) return 0;
        g_told_active = 1;
    }
    /* The window's size and place are the presenter's (F11, a drag): the
     * game, which holds its full-screen window at 640x480, does not see them
     * asked for (F11 moved the window to the corner and left it small). */
    if (m == WM_WINDOWPOSCHANGING || m == WM_GETMINMAXINFO || m == WM_SIZING || m == WM_NCCALCSIZE)
        return DefWindowProcA(h, m, wp, lp);
    if (m == WM_MOUSEWHEEL) { wheel_turn(h, GET_WHEEL_DELTA_WPARAM(wp)); return 0; }
    if (m == WM_TIMER && wp == WHEEL_TIMER) { wheel_step(h); return 0; }
    return CallWindowProcA(g_active_proc, h, m, wp, lp);
}
static void keep_active(HWND w) {
    g_active_proc = (WNDPROC)SetWindowLongPtrA(w, GWLP_WNDPROC, (LONG_PTR)active_proc);
    PostMessageA(w, WM_ACTIVATEAPP, TRUE, 0);   /* through the game's loop, on its thread */
}

/* --pace: how evenly the pictures come. Each one that is more than 55 ms after the last is named
 * in the log with the work the game did for it (from the end of its last wait to the start of this
 * one); every 250 pictures a summary. */
static int g_pace;
static LONGLONG g_pace_woke;                    /* the end of the game's last wait */
static double g_pace_work, g_pace_over;         /* the last picture's work; the longest wait beyond the one asked for */
static double pace_ms(LONGLONG ticks) {
    static LARGE_INTEGER f;
    if (!f.QuadPart) QueryPerformanceFrequency(&f);
    return (double)ticks * 1000.0 / (double)f.QuadPart;
}
static int pace_cmp(const void* a, const void* b) { double x = *(const double*)a, y = *(const double*)b; return (x > y) - (x < y); }
static void pace_picture(void) {
    static LARGE_INTEGER last; static double gap[250], work[250]; static int n; static unsigned late;
    LARGE_INTEGER t; QueryPerformanceCounter(&t);
    if (last.QuadPart) {
        gap[n] = pace_ms(t.QuadPart - last.QuadPart);
        work[n] = g_pace_work;
        if (gap[n] > 55.0) {
            late++;
            fprintf(stderr, "[pace] frame %u: %.1f ms after the last; work before the wait %.1f, since it %.1f\n", g_frames, gap[n],
                    g_pace_work, g_pace_woke ? pace_ms(t.QuadPart - g_pace_woke) : 0.0);
        }
        if (++n == 250) {
            qsort(gap, 250, sizeof *gap, pace_cmp); qsort(work, 250, sizeof *work, pace_cmp);
            fprintf(stderr, "[pace] 250 pictures: gap median %.1f, 5%% %.1f, 95%% %.1f, longest %.1f ms; %u late; work median %.1f, 95%% %.1f, longest %.1f; wait over by at most %.2f\n",
                    gap[125], gap[12], gap[237], gap[249], late, work[125], work[237], work[249], g_pace_over);
            n = 0, late = 0, g_pace_over = 0;
        }
    }
    last = t;
}
/* The same for the pictures on the display: when each was handed to it, and how long that took. */
static void pace_shown(LONGLONG t0) {
    static LONGLONG last; static double gap[250], took[250]; static int n;
    LARGE_INTEGER t; QueryPerformanceCounter(&t);
    if (last) {
        gap[n] = pace_ms(t.QuadPart - last), took[n] = pace_ms(t.QuadPart - t0);
        if (gap[n] > 70.0) fprintf(stderr, "[pace] shown: %.1f ms after the last, showing it took %.1f\n", gap[n], took[n]);
        if (++n == 250) {
            qsort(gap, 250, sizeof *gap, pace_cmp); qsort(took, 250, sizeof *took, pace_cmp);
            fprintf(stderr, "[pace] 250 shown: gap median %.1f, 5%% %.1f, 95%% %.1f, longest %.1f ms; showing median %.1f, longest %.1f\n",
                    gap[125], gap[12], gap[237], gap[249], took[125], took[249]);
            n = 0;
        }
    }
    last = t.QuadPart;
}

/* The presenter's thread. Showing a frame (Direct3D's Present) waits for the
 * display when frames come faster than it takes them, and on the game's
 * thread that held the game to the display's rate or worse. So the game's
 * thread only copies the frame (g_frame, under g_pcs) and wakes this thread,
 * which shows the newest. */
static CRITICAL_SECTION g_pcs;
static HANDLE g_pev, g_pthread;
static DWORD WINAPI presenter_thread(void* arg) {
    (void)arg;
    uint32_t* buf = NULL;
    int bw = 0, bh = 0;
    for (;;) {
        WaitForSingleObject(g_pev, INFINITE);
        EnterCriticalSection(&g_pcs);
        HWND hw = g_game_hwnd;
        int w = g_frame_w, h = g_frame_h;
        if (w != bw || h != bh) { free(buf); buf = (uint32_t*)malloc((size_t)w * h * 4); bw = w, bh = h; }
        if (buf && g_frame) memcpy(buf, g_frame, (size_t)w * h * 4);
        LeaveCriticalSection(&g_pcs);
        if (!hw || !buf) continue;
        present_frame f = { buf, w, h, 32, w * 4, NULL, 0, 0 };
        LARGE_INTEGER t0; QueryPerformanceCounter(&t0);
        present_show(hw, &f);
        if (g_pace) pace_shown(t0.QuadPart);
    }
    return 0;
}

/* A finished picture of the game's Direct3D 8 device (d3d8hook.c): copied, and shown by the presenter. */
void d3d8_window(HWND w, int width, int height) {
    if (g_classic || !w) return;
    if (g_game_hwnd != w) {
        fprintf(stderr, "[host] the game's window: %p, %dx%d\n", (void*)w, width, height);
        g_game_hwnd = w, g_active_proc = NULL, g_told_active = 0;
    }
}
void frame_put(const void* bits, int w, int h, int pitch) {
    if (g_pace) pace_picture();
    if (g_frames++ == 0) fprintf(stderr, "[present] %dx%d pitch %d\n", w, h, pitch);
    if (!g_pev) { InitializeCriticalSection(&g_pcs); g_pev = CreateEventA(NULL, FALSE, FALSE, NULL); }
    EnterCriticalSection(&g_pcs);
    if (w != g_frame_w || h != g_frame_h) {
        free(g_frame);
        g_frame = (uint32_t*)calloc((size_t)w * h, 4);
        g_frame_w = w, g_frame_h = h;
    }
    for (int y = 0; y < h; y++) {
        const uint32_t* s = (const uint32_t*)((const uint8_t*)bits + (size_t)y * pitch);
        uint32_t* o = g_frame + (size_t)y * w;
        for (int x = 0; x < w; x++) o[x] = s[x] & 0xFFFFFFu;
    }
    LeaveCriticalSection(&g_pcs);
    if (g_game_hwnd && !IsWindow(g_game_hwnd)) g_game_hwnd = NULL, g_active_proc = NULL, g_told_active = 0;
    if (!g_game_hwnd) EnumWindows(find_game_window, (LPARAM)&g_game_hwnd);
    if (!g_game_hwnd) return;
    if (!g_active_proc) keep_active(g_game_hwnd);
    if (g_headless) return;              /* the pictures are for the tests (shot) */
    if (!g_pthread) {
        /* The first frame here: the presenter takes the window over on the
         * window's own thread; from then on its thread shows the frames. */
        present_frame f = { g_frame, w, h, 32, w * 4, NULL, 0, 0 };   /* square pixels */
        present_show(g_game_hwnd, &f);
        g_pthread = CreateThread(NULL, 0, presenter_thread, NULL, 0, NULL);
    } else
        SetEvent(g_pev);
}

static int input_blocked(void) { return present_menu_open; }

/* The window. Commandos is an exclusive full-screen game: it takes its window
 * to be the whole 640x480 screen at (0, 0), reads the pointer in screen
 * pixels, and sizes its window to the screen. Kept in a window
 * (native32_dd_windowed) and scaled by the presenter, it is told just that:
 * the pointer in frame pixels, the screen and its window the frame's size,
 * and its own moves of the window ignored. Before the presenter has the
 * window (and with --classic) every call is the real one. */
static int ours(HWND w) {
    if (g_classic || !(g_present_owns_window || g_headless) || !g_game_hwnd) return 0;
    return !w || w == g_game_hwnd;
}
static int frame_w(void) { return g_frame_w ? g_frame_w : 640; }
static int frame_h(void) { return g_frame_h ? g_frame_h : 480; }

/* A frame drawn since the last present goes out once per pass of the game's loop. */
static volatile LONG g_peeks;
static void check_off(void);
static void shim_PeekMessageA(void) {
    check_off();
    InterlockedIncrement(&g_peeks);
    void* msg = (void*)(uintptr_t)ARG(0);
    void* w = (void*)(uintptr_t)ARG(1);
    unsigned lo = ARG(2), hi = ARG(3), rm = ARG(4);
    g_eax = (uint32_t)native32_peek_message(msg, w, lo, hi, rm);   /* other guest threads may run meanwhile */
    g_esp += 4 + 5 * 4;
}
static volatile LONG g_test_pointer, g_test_x, g_test_y;
/* A test's key (--key): posted, so Windows' own key state does not have it, and
 * the games ask for that to skip a video. */
static volatile LONG g_test_key;
/* On the hidden desktop (--headless) no window gets the focus, and the games
 * take keys and the pointer only with it: there it is always theirs. */
static HWND test_focus(HWND real) { return !real && g_headless && g_game_hwnd ? g_game_hwnd : real; }
static void shim_GetFocus(void) { g_eax = (uint32_t)(uintptr_t)test_focus(GetFocus()); g_esp += 4; }
static void shim_GetKeyState(void) {
    g_eax = (g_test_key && (LONG)ARG(0) == g_test_key) || (g_wheel_key && ARG(0) == g_wheel_key) ? 0xFFFF8000u : (uint32_t)(int32_t)GetKeyState((int)ARG(0));
    g_esp += 4 + 1 * 4;
}
static void shim_GetCursorPos(void) {
    POINT* p = (POINT*)(uintptr_t)ARG(0);
    if (g_test_pointer) {                /* --click: the test's pointer, in frame pixels */
        p->x = g_test_x, p->y = g_test_y;
        g_eax = 1;
        g_esp += 4 + 1 * 4;
        return;
    }
    g_eax = GetCursorPos(p);
    if (g_eax && ours(NULL)) {
        int x, y;
        ScreenToClient(g_game_hwnd, p);
        x = p->x, y = p->y;
        if (present_client_to_frame(g_game_hwnd, &x, &y)) p->x = x, p->y = y;
    }
    g_esp += 4 + 1 * 4;
}
/* Frame pixels to the screen: present_client_to_frame is a scale and an
 * offset, measured from two client points inside the picture. */
static void shim_SetCursorPos(void) {
    int fx = (int)ARG(0), fy = (int)ARG(1);
    if (g_headless || g_test_pointer || (g_game_hwnd && GetForegroundWindow() != g_game_hwnd)) {
        /* a test, or another program in front: Windows' pointer is the user's */
        if (g_headless || g_test_pointer) g_test_x = fx, g_test_y = fy, g_test_pointer = 1;
        g_eax = 1;
        g_esp += 4 + 2 * 4;
        return;
    }
    if (ours(NULL)) {
        RECT rc;
        GetClientRect(g_game_hwnd, &rc);
        int cx = rc.right / 2, cy = rc.bottom / 2, d = 64;
        int ax = cx, ay = cy, bx = cx + d, by = cy + d;
        present_client_to_frame(g_game_hwnd, &ax, &ay);
        present_client_to_frame(g_game_hwnd, &bx, &by);
        if (bx != ax && by != ay) {
            POINT p = { cx + (fx - ax) * d / (bx - ax), cy + (fy - ay) * d / (by - ay) };
            ClientToScreen(g_game_hwnd, &p);
            fx = p.x, fy = p.y;
        }
    }
    g_eax = SetCursorPos(fx, fy);
    g_esp += 4 + 2 * 4;
}
static void shim_WindowFromPoint(void) {
    POINT p = { (LONG)ARG(0), (LONG)ARG(1) };
    g_eax = ours(NULL) ? (uint32_t)(uintptr_t)g_game_hwnd : (uint32_t)(uintptr_t)WindowFromPoint(p);
    g_esp += 4 + 2 * 4;
}
static void shim_ClientToScreen(void) {
    HWND w = (HWND)(uintptr_t)ARG(0);
    g_eax = ours(w) && w ? 1 : ClientToScreen(w, (POINT*)(uintptr_t)ARG(1));   /* the window is at (0, 0) */
    g_esp += 4 + 2 * 4;
}
/* To the game its window is the whole screen at (0, 0),
 * and the pointer (shim_GetCursorPos) is already in frame pixels, so both
 * are the identity for the game's window. */
static void shim_ScreenToClient(void) {
    HWND w = (HWND)(uintptr_t)ARG(0);
    g_eax = ours(w) && w ? 1 : ScreenToClient(w, (POINT*)(uintptr_t)ARG(1));
    g_esp += 4 + 2 * 4;
}
static void shim_MapWindowPoints(void) {
    HWND from = (HWND)(uintptr_t)ARG(0), to = (HWND)(uintptr_t)ARG(1);
    if (ours(NULL) && (from == g_game_hwnd || to == g_game_hwnd) && (!from || !to || from == to)) g_eax = 0;
    else g_eax = (uint32_t)MapWindowPoints(from, to, (POINT*)(uintptr_t)ARG(2), ARG(3));
    g_esp += 4 + 4 * 4;
}
static void shim_GetClientRect(void) {
    HWND w = (HWND)(uintptr_t)ARG(0);
    RECT* r = (RECT*)(uintptr_t)ARG(1);
    if (w && ours(w)) { SetRect(r, 0, 0, frame_w(), frame_h()); g_eax = 1; }
    else g_eax = GetClientRect(w, r);
    g_esp += 4 + 2 * 4;
}
static void shim_GetWindowRect(void) {
    HWND w = (HWND)(uintptr_t)ARG(0);
    RECT* r = (RECT*)(uintptr_t)ARG(1);
    if (w && ours(w)) { SetRect(r, 0, 0, frame_w(), frame_h()); g_eax = 1; }
    else g_eax = GetWindowRect(w, r);
    g_esp += 4 + 2 * 4;
}
static void shim_SetWindowPos(void) {
    HWND w = (HWND)(uintptr_t)ARG(0);
    g_eax = w && ours(w) ? 1 : SetWindowPos(w, (HWND)(uintptr_t)ARG(1), (int)ARG(2), (int)ARG(3), (int)ARG(4),
                                             (int)ARG(5), g_headless ? (ARG(6) & ~SWP_SHOWWINDOW) | SWP_NOACTIVATE : ARG(6));
    g_esp += 4 + 7 * 4;
}
/* Its style: the game makes its window a borderless popup for each mode it
 * sets (after the intro, for the menu), which took the presenter's frame,
 * title bar and F11 away. The style is the presenter's once it has the
 * window. */
static void shim_SetWindowLongA(void) {
    HWND w = (HWND)(uintptr_t)ARG(0);
    int idx = (int)ARG(1);
    if (w && ours(w) && (idx == GWL_STYLE || idx == GWL_EXSTYLE)) g_eax = (uint32_t)GetWindowLongA(w, idx);
    else g_eax = (uint32_t)SetWindowLongA(w, idx, (LONG)(g_headless && idx == GWL_STYLE ? ARG(2) & ~WS_VISIBLE : ARG(2)));
    g_esp += 4 + 3 * 4;
}
static void shim_MoveWindow(void) {
    HWND w = (HWND)(uintptr_t)ARG(0);
    g_eax = w && ours(w) ? 1 : MoveWindow(w, (int)ARG(1), (int)ARG(2), (int)ARG(3), (int)ARG(4), (BOOL)ARG(5));
    g_esp += 4 + 6 * 4;
}

/* A hidden test: the window exists and is never shown, and never takes anything from the user's own. */
static void shim_ShowWindow(void) {
    HWND w = (HWND)(uintptr_t)ARG(0); int how = (int)ARG(1);
    if (g_headless) g_eax = 1;
    else { int n = mach_release(); BOOL r = ShowWindow(w, how); mach_reacquire(n); g_eax = (uint32_t)r; }
    g_esp += 4 + 2 * 4;
}
static void shim_CreateWindowExA(void) {
    uint32_t a[12]; int i, n;
    HWND w;
    for (i = 0; i < 12; i++) a[i] = ARG(i);
    if (g_headless) a[3] &= ~WS_VISIBLE;
    n = mach_release();
    w = CreateWindowExA(a[0], (LPCSTR)(uintptr_t)a[1], (LPCSTR)(uintptr_t)a[2], a[3], (int)a[4], (int)a[5], (int)a[6], (int)a[7],
                        (HWND)(uintptr_t)a[8], (HMENU)(uintptr_t)a[9], (HINSTANCE)(uintptr_t)a[10], (LPVOID)(uintptr_t)a[11]);
    mach_reacquire(n);
    g_eax = (uint32_t)(uintptr_t)w;
    g_esp += 4 + 12 * 4;
}
#define SHIM_TAKES(name, type) \
    static void shim_##name(void) { \
        HWND w = (HWND)(uintptr_t)ARG(0); \
        if (g_headless) g_eax = 1; \
        else { int n = mach_release(); type r = name(w); mach_reacquire(n); g_eax = (uint32_t)(uintptr_t)r; } \
        g_esp += 4 + 4; \
    }
SHIM_TAKES(SetForegroundWindow, BOOL)
SHIM_TAKES(BringWindowToTop, BOOL)
SHIM_TAKES(SetActiveWindow, HWND)
SHIM_TAKES(SetFocus, HWND)
SHIM_TAKES(SetCapture, HWND)

/* The window's X, or Alt+F4: to the game, which was full screen, only a destroyed window. */
static void shim_DefWindowProcA(void) {
    HWND h = (HWND)(uintptr_t)ARG(0);
    UINT m = ARG(1);
    WPARAM w = ARG(2);
    LPARAM l = (LPARAM)ARG(3);
    if (m == WM_CLOSE && h == g_game_hwnd) {
        fprintf(stderr, "[exit] the window was closed\n");
        fflush(stderr), fflush(stdout);
        TerminateProcess(GetCurrentProcess(), 0);
    }
    int n = mach_release();
    LRESULT res = DefWindowProcA(h, m, w, l);
    mach_reacquire(n);
    g_eax = (uint32_t)res;
    g_esp += 4 + 4 * 4;
}

/* printf(format, ...) of the video code (cdecl): the release build puts the line together and
 * drops it. Written here, not lifted (HOST_BODIES in run_lift.py). */
void sub_00410660(void) {
    char t[600];
    _vsnprintf(t, sizeof t - 1, (const char*)(uintptr_t)ARG(0), (va_list)(uintptr_t)(g_esp + 8));
    t[sizeof t - 1] = 0;
    fprintf(stderr, "[video] %s\n", t);
    g_esp += 4;
}
/* --size WxH: the mission's picture in any size, for the last of the game's video modes and the wide
 * ones it never had. The game asks these five small functions for the size of a mode
 * (+0x48 of the settings object) everywhere; its menus ask two others
 * (0x00565A20, 0x00565A30: always 800x600) and stay as they are. */
static const int k_mode_w[4] = { 640, 800, 1024, 1280 }, k_mode_h[4] = { 480, 600, 768, 1024 };
static int g_size_next = -1;          /* chosen in the menu, for the next start: k_sizes' row; -1: nothing */
static const struct { int w, h; } k_sizes[] = {
    { 0, 0 }, { 1280, 720 }, { 1600, 900 }, { 1920, 1080 }, { 2560, 1440 },
    { 3440, 1440 },                   /* above 1920x1080 is experimental: small maps are zoomed in a good deal, few missions looked at */
};
#define SIZES ((int)(sizeof k_sizes / sizeof k_sizes[0]))
#define ID_SIZE 100
/* From the start only: a mission's views and the figures' buffers are made for the size it began in. */
static void size_set(const char* text) {
    int w, h;
    if (sscanf(text, "%dx%d", &w, &h) != 2) { g_size_w = g_size_h = 0; return; }
    if (w < 640 || h < 480 || w > 3840 || h > 2048 || (w & 7)) { fprintf(stderr, "size %s: not used\n", text); return; }
    g_size_w = w, g_size_h = h;
}
static void size_menu(void* m) {
    HMENU sub = CreatePopupMenu();
    char t[64];
    for (int i = 0; i < SIZES; i++) {
        int on = g_size_next >= 0 ? g_size_next == i : k_sizes[i].w == g_size_w && k_sizes[i].h == g_size_h;
        if (i) _snprintf(t, sizeof t, "%d x %d%s", k_sizes[i].w, k_sizes[i].h, k_sizes[i].w > 1920 ? " (experimental)" : "");
        else strcpy_s(t, sizeof t, "As in the game's video options");
        AppendMenuA(sub, MF_STRING | (on ? MF_CHECKED : 0), ID_SIZE + i, t);
    }
    AppendMenuA((HMENU)m, MF_POPUP, (UINT_PTR)sub, "Mission picture (from the next start)");
}
static void size_command(int id) {
    char t[32] = "game";
    if (id < ID_SIZE || id >= ID_SIZE + SIZES) return;
    g_size_next = id - ID_SIZE;
    if (g_size_next) _snprintf(t, sizeof t, "%dx%d", k_sizes[g_size_next].w, k_sizes[g_size_next].h);
    present_ini_set("display", "mission", t);
}
static uint32_t mode_w(uint32_t m) { return g_size_w ? g_size_w : k_mode_w[m > 3 ? 0 : m]; }
static uint32_t mode_h(uint32_t m) { return g_size_w ? g_size_h : k_mode_h[m > 3 ? 0 : m]; }
void sub_00565900(void) { g_eax = mode_w(*(uint32_t*)(uintptr_t)(g_esp + 4)); g_esp += 4 + 4; }
void sub_00565950(void) { g_eax = mode_h(*(uint32_t*)(uintptr_t)(g_esp + 4)); g_esp += 4 + 4; }
void sub_005659A0(void) { g_eax = mode_w(*(uint32_t*)(uintptr_t)(g_ecx + 0x48)); g_esp += 4; }
void sub_005659E0(void) { g_eax = mode_h(*(uint32_t*)(uintptr_t)(g_ecx + 0x48)); g_esp += 4; }
void sub_00565A40(void) {
    uint32_t* out = *(uint32_t**)(uintptr_t)(g_esp + 4); uint32_t m = *(uint32_t*)(uintptr_t)(g_ecx + 0x48);
    out[0] = mode_w(m), out[1] = mode_h(m);
    g_eax = (uint32_t)(uintptr_t)out;
    g_esp += 4 + 4;
}
/* The only function that writes 16-bit pixels into the back buffer: d3d8hook.c, hook_lock. */
void game_00410940(void);
void sub_00410940(void) { g_d3d8_16 = 1; game_00410940(); g_d3d8_16 = 0; }
/* The moving train's landscape (0x004A7DB0): strips of 1024 pixels side by side, each a step higher or lower than the
 * one before (tools/rebase.py has the fix for a third one). A strip is made for 600 lines: a higher picture shows its
 * upper and lower end, a plain patch above and what was there before below, coming and going as it moves. The host
 * fills just these parts first: above a strip with its uppermost rows once more (wood), below with its lowest (grass).
 * Arguments: edges' number, edges, place, their number, side seen from (0 to 3), picture (+ 4 its part to draw in: x, y,
 * width, height). 0x00BD2088: the first strip's height for each side. A drawing: + 0x14 its height, + 0x1C, + 0x20 its
 * own corner. 0x004A7C30: where the first strip is; 0x0041BE40: a drawing by name; 0x004A4F30: draws it, its place
 * counted from the part's corner. */
void game_004A7DB0(void);
void sub_004A7C30(void);
void sub_0041BE40(void);
void sub_004A4F30(void);
static uint32_t guest_call(void (*fn)(void), uint32_t self, int n, const uint32_t* arg) {
    uint32_t esp = g_esp;
    g_esp = esp - 4 * (n + 1);
    MEM32(g_esp) = 0;
    memcpy((void*)(uintptr_t)(g_esp + 4), arg, 4 * n);
    g_ecx = self;
    fn();
    g_esp = esp;
    return g_eax;
}
static void train_part(uint32_t pic, uint32_t draw, int x, int w, int y0, int y1, int at, const int* all) {
    int* part = (int*)(uintptr_t)(pic + 4);
    if (y0 < 0) y0 = 0;
    if (y1 > all[3]) y1 = all[3];
    if (y0 >= y1 || w <= 0) return;
    part[0] = all[0] + (x > 0 ? x : 0), part[1] = all[1] + y0, part[2] = w, part[3] = y1 - y0;
    {
        uint32_t a[11] = { (uint32_t)(x < 0 ? x : 0), (uint32_t)(at - y0), draw, 0, 0, 1, 0x20, 0, 0, 0, 0x3F800000 };
        guest_call(sub_004A4F30, pic, 11, a);
    }
}
void sub_004A7DB0(void) {
    static char name[4][12] = { "FondoTren0", "FondoTren1", "FondoTren2", "FondoTren3" };
    uint32_t self = g_ecx, side = MEM32(g_esp + 0x14), pic = MEM32(g_esp + 0x18);
    if (g_size_w && side < 4) {
        static int at[2];
        uint32_t find[4] = { MEM32(g_esp + 0xC), side, (uint32_t)(uintptr_t)at, 0x3F800000 }, n = (uint32_t)(uintptr_t)name[side];
        uint32_t draw = guest_call(sub_0041BE40, MEM32(MEM32(MEM32(0x00E3EF5C) + 0x448) + 0x24), 1, &n);
        int all[4], step = side & 1 ? 0x474 : -0x17C, up = side & 1 ? 350 : 400, down = 200;   /* from 600 on: the track */
        memcpy(all, (const void*)(uintptr_t)(pic + 4), 16);
        guest_call(sub_004A7C30, self, 4, find);
        if (draw) {
            int x = at[0], y = at[1] + (int)MEM32(0x00BD2088 + 4 * side), own = (int)MEM32(draw + 0x20), high = (int)MEM32(draw + 0x14);
            for (; x < all[2]; x += 1024, y += step) {
                int l = x > 0 ? x : 0, w = min(x + 1024, all[2]) - l, top = y - own, end = top + high;
                for (int t = top; t > 0; t -= up) train_part(pic, draw, x, w, t - up, t, y + t - up - top, all);
                for (int t = end; t < all[3]; t += down) train_part(pic, draw, x, w, t, t + down, y + t + down - end, all);
            }
        }
        memcpy((void*)(uintptr_t)(pic + 4), all, 16);
        g_ecx = self;
    }
    game_004A7DB0();
}
/* No black beside the map. A wide picture can be larger than a whole map (Stalingrad's first is 2151x1616), and the
 * game then shows black around it. Every new position and zoom of a view goes through 0x006C87C0: there the zoom is
 * held so that the map fills the view, and the position so that the view stays on the map. A mission's first view
 * comes before its map is known, so the drawing of a view (0x00485570) looks again; so does a loaded game. Not above MAP_ZOOM: the smallest
 * maps would be coarse and show too little, and keep some black instead. The rooms in 3D have no such map.
 * The view's object: + 8, + 0xC, + 0x10 its left, top and zoom, + 0x20 its owner; there + 0xC8 the camera, + 0x110 the
 * scene (+ 0xDC: 1 a room). The camera: + 0x48, + 0x4C the size in pixels, + 0xD4 the map's drawer; there + 0x14, + 0x18
 * the size of the map's picture and + 0x30 how many map pixels one of its pixels stands for (0x0043EE30). */
#define MAP_ZOOM 2.0f
void game_006C87C0(void);
void game_00485570(void);
static float f32(uint32_t a) { float f; memcpy(&f, (const void*)(uintptr_t)a, 4); return f; }
/* 1: x, y, zoom had to change */
static int map_fill(uint32_t view, float* x, float* y, float* zoom) {
    uint32_t owner = MEM32(view + 0x20), cam = owner ? MEM32(owner + 0xC8) : 0, map = cam ? MEM32(cam + 0xD4) : 0;
    uint32_t scene = owner ? MEM32(owner + 0x110) : 0;
    float w, h, vw, vh, least, z = *zoom, nx = *x, ny = *y;
    if (!g_size_w || !map || !scene || MEM32(scene + 0xDC) == 1 || MEM32(cam + 0x48) <= 800 || !MEM32(map + 0x34) || !(z > 0)) return 0;
    w = (float)MEM32(map + 0x14) * f32(map + 0x30), h = (float)MEM32(map + 0x18) * f32(map + 0x30);
    vw = (float)MEM32(cam + 0x48), vh = (float)MEM32(cam + 0x4C);
    if (!(w > 1 && h > 1)) return 0;
    /* Some maps hold the view in a polygon (+ 0x24: 2) and not in the map's rectangle (1; + 0x28, + 0x2C its size). It hides
     * corners that were never painted, so it stays. But 2560 pixels do not fit into Saint Avold's: the game then zooms in
     * without end, and only such a map gets the rectangle. Once is not enough to tell: 1920x1080 asks for 4.7 one time. */
    {
        static uint32_t loose; static float loose_w, loose_h;
        if (MEM32(view + 0x24) == 2 && z > 4.1f && f32(view + 0x10) > 4.1f) loose = map, loose_w = w, loose_h = h;
        if (MEM32(view + 0x24) == 2 && map == loose && w == loose_w && h == loose_h)
            MEM32(view + 0x28) = (uint32_t)w, MEM32(view + 0x2C) = (uint32_t)h, MEM32(view + 0x24) = 1;
    }
    least = max(vw / w, vh / h);
    if (least > MAP_ZOOM) least = MAP_ZOOM;
    if (z < least) nx += vw / 2 / z - vw / 2 / least, ny += vh / 2 / z - vh / 2 / least, z = least;   /* the middle stays */
    vw /= z, vh /= z;
    nx = vw >= w ? (w - vw) / 2 : nx < 0 ? 0 : nx > w - vw ? w - vw : nx;
    ny = vh >= h ? (h - vh) / 2 : ny < 0 ? 0 : ny > h - vh ? h - vh : ny;
    if (z == *zoom && fabsf(nx - *x) < 1 && fabsf(ny - *y) < 1) return 0;
    {   /* the log says it once for each map */
        static float was_w, was_h;
        if (w != was_w || h != was_h)
            fprintf(stderr, "[zoom] map %.0fx%.0f in %ux%u: %.0f,%.0f zoom %.3f -> %.0f,%.0f zoom %.3f\n", w, h, MEM32(cam + 0x48),
                    MEM32(cam + 0x4C), *x, *y, *zoom, nx, ny, z);
        was_w = w, was_h = h;
    }
    *x = nx, *y = ny, *zoom = z;
    return 1;
}
void sub_006C87C0(void) {
    float* at = (float*)(uintptr_t)(MEM32(g_esp + 4) + 0x10);
    map_fill(g_ecx, &at[0], &at[1], &at[2]);
    game_006C87C0();
}
/* The view a camera belongs to, from the game's own list, as 0x00485570 goes through it: six owners and the one in
 * front. A saved game makes new cameras without setting a view, so the last view that was set is not enough. */
static uint32_t view_of(uint32_t cam) {
    uint32_t game = MEM32(0x00E3EF5C), list = game ? MEM32(game + 0x1C) : 0, owner, view; int i;
    for (i = 0; list && i < 8; i++)
        if (i != 6 && (owner = MEM32(list + 8 + 4 * i)) != 0 && MEM32(owner + 0xC8) == cam)
            return (view = MEM32(owner + 0xB0)) != 0 && MEM32(view + 0x20) == owner ? view : 0;
    return 0;
}
void sub_00485570(void) {
    uint32_t cam = g_ecx, view = g_size_w && cam ? view_of(cam) : 0;
    if (view) {
        float at[3] = { f32(view + 8), f32(view + 0xC), f32(view + 0x10) };
        if (map_fill(view, &at[0], &at[1], &at[2])) {
            uint32_t keep = g_esp, set;
            set = g_esp -= 0x1C;                 /* the seven words 0x006C87C0 is given: no place in 3D, then x, y, zoom */
            memset((void*)(uintptr_t)set, 0, 0x10);
            memcpy((void*)(uintptr_t)(set + 0x10), at, 12);
            g_esp -= 8;
            MEM32(g_esp + 4) = set, MEM32(g_esp) = 0;
            g_ecx = view;
            game_006C87C0();
            g_esp = keep, g_ecx = cam;
        }
    }
    game_00485570();
}
/* A mission's title ("INFILTRATE THE STATION", also at its end) is a red bar with the words on it. The words are put in
 * the middle of the picture, the bar's three layers around x = 400 and 800 wide: in a wide picture they lay at the left
 * and the words beside them. 0x004EBCC0(picture) draws the whole, 0x004EC180(layer, x, y, scale, alpha, centred, part)
 * one layer; there + 8, + 0xC its size, + 0x10, + 0x14 its offset. The middle moves, and a layer as wide as the old
 * picture is carried on to both sides with its own first 200 columns: made wider, its frame for the words would be too. */
void game_004EBCC0(void);
void game_004EC180(void);
static uint32_t g_title_w, g_title_h;
static float title_layer(uint32_t layer, float x, const uint32_t* arg) {
    uint32_t a[7]; int i;
    memcpy(a, arg, sizeof a);
    a[0] = layer, memcpy(&a[1], &x, 4);
    for (i = 6; i >= 0; i--) g_esp -= 4, MEM32(g_esp) = a[i];
    g_esp -= 4, MEM32(g_esp) = 0;
    game_004EC180();
    g_esp += 28;
    return x;
}
void sub_004EBCC0(void) {
    uint32_t pic = MEM32(g_esp + 4);
    g_title_w = g_size_w && pic ? MEM32(pic + 0xC) : 0, g_title_h = g_title_w ? MEM32(pic + 0x10) : 0;
    game_004EBCC0();
    g_title_w = 0;
}
void sub_004EC180(void) {
    uint32_t arg[7], keep = g_esp;
    memcpy(arg, (const void*)(uintptr_t)(g_esp + 4), sizeof arg);
    if (g_title_w > 800) {
        static int part[6];
        float x, scale, left, right, w; int own, n;
        memcpy(&x, &arg[1], 4), memcpy(&scale, &arg[3], 4);
        x += (float)((int)g_title_w - 800) / 2;
        memcpy(part, (const void*)(uintptr_t)arg[0], sizeof part);
        own = part[2];
        if (own >= 780 && (arg[5] & 0xFF) && scale > 0.05f) {
            /* Its first column has an edge of its own: each piece covers that of the one to its right by a pixel. */
            left = x + part[4] - own * scale / 2, right = left + own * scale - 1;
            part[2] = 200, part[4] = 0, w = 200 * scale - 1;
            for (n = (int)(((float)g_title_w - right) / w); n >= 0; n--)
                title_layer((uint32_t)(uintptr_t)part, right + n * w + 100 * scale, arg);
            title_layer(arg[0], x, arg);
            for (left += 1; left > 0; left -= w) title_layer((uint32_t)(uintptr_t)part, left - 100 * scale, arg);
        } else title_layer(arg[0], x, arg);
        g_esp = keep + 4;                       /* as its own ret; the caller takes the arguments off */
        return;
    }
    game_004EC180();
}
/* The black that covers the picture when a mission has ended (0x004EC82E, at the end of the title "mission accomplished"),
 * 800x600 too: 0x0041DEB0(rectangle, size, colours, place, ...), the first in whole numbers, the second in floats. */
void game_0041DEB0(void);
void sub_0041DEB0(void) {
    if (g_title_w > 800) {
        uint32_t rect = MEM32(g_esp + 4), size = MEM32(g_esp + 8); float w = (float)g_title_w, h = (float)g_title_h;
        if (MEM32(rect + 8) == 800 && MEM32(rect + 12) == 600) {
            MEM32(rect + 8) = g_title_w, MEM32(rect + 12) = g_title_h;
            memcpy((void*)(uintptr_t)size, &w, 4), memcpy((void*)(uintptr_t)(size + 4), &h, 4);
        }
    }
    game_0041DEB0();
}
/* The zoom has levels (4, 2.8, 2, 1.4, 1, 0.7 ...). After each step the game asks here whether the view stands on one,
 * and if not, goes back up to the next (0x005C4C8E, the only caller). In a wide picture the map's edge can stop the zoom
 * between two: every zoom out ended with a jump back to 1.4. There it may stay where it is; the steps in and out
 * (0x005CC7F0, 0x005CC550) start from any zoom. Not above 1.4, the player's nearest: the close view at the start of a
 * mission ends by this very jump. */
void game_0067E3B0(void);
void sub_0067E3B0(void) {
    game_0067E3B0();
    if (g_size_w && g_eax == 0xFFFFFFFF && f32(g_esp) < 1.4f) g_eax = 0;      /* + 0: its argument, now that it has returned */
}
/* The two help windows of a mission stand in the middle of the picture, but their words "HELP" and "CLOSE", and what the
 * mouse may do there, have places counted for 800x600: in a wide picture the words stood beside the window.
 * - The hint (VentanaTips), drawn by 0x005FAC00 into the picture it is given: two words, and the place of the button.
 * - The manual (F1), drawn by 0x005FB810, its middle at + 0x58, + 0x5C: two words; 0x005FBAE0 is its mouse: while a scroll
 *   bar is held (+ 0x68, + 0x69), the pointer's y counts from 145. Its buttons are right.
 * 0x0045C250 writes a line around a point, 0x00975180 sets a button's place; only the places named here are moved. */
static int g_help, g_help_x, g_help_y;          /* 1 the hint, 2 the manual is being drawn; how far to move */
void game_005FAC00(void);
void game_005FB810(void);
void game_005FBAE0(void);
void game_0045C250(void);
void game_00975180(void);
void sub_005FAC00(void) {
    uint32_t pic = MEM32(g_esp + 4);
    if (g_size_w && pic) g_help = 1, g_help_x = (int)MEM32(pic + 0xC) / 2 - 400, g_help_y = (int)MEM32(pic + 0x10) / 2 - 300;
    game_005FAC00();
    g_help = 0;
}
void sub_005FB810(void) {
    if (g_size_w) g_help = 2, g_help_x = (int)MEM32(g_ecx + 0x58) - 400, g_help_y = (int)MEM32(g_ecx + 0x5C) - 300;
    game_005FB810();
    g_help = 0;
}
void sub_005FBAE0(void) {
    uint32_t win = g_ecx, event = MEM32(g_esp + 4), y;
    if (!g_size_w || MEM32(event) != 0x201 /* the mouse moved */ || !(MEM8(win + 0x68) | MEM8(win + 0x69))) { game_005FBAE0(); return; }
    y = MEM32(event + 8);
    MEM32(event + 8) = y - (MEM32(win + 0x5C) - 300);
    game_005FBAE0();
    MEM32(event + 8) = y;
}
static void help_move(uint32_t at) { MEM32(at) += (uint32_t)g_help_x, MEM32(at + 4) += (uint32_t)g_help_y; }
void sub_0045C250(void) {
    uint32_t x = MEM32(g_esp + 8), y = MEM32(g_esp + 12);
    if ((g_help == 1 && x == 400 && y == 218) || (g_help == 2 && ((x == 402 && y == 97) || (x == 482 && y == 493)))) help_move(g_esp + 8);
    game_0045C250();
}
void sub_00975180(void) {
    if (g_help == 1 && MEM32(g_esp + 4) == 400 && MEM32(g_esp + 8) == 383) help_move(g_esp + 4);
    game_00975180();
}

/* Sleep(1) as 1 ms. Windows 11 ignores timeBeginPeriod for a program it takes for one in the
 * background (its window covered or minimized), and a sleep is 15 ms then; this asks it not to. */
static void steady_timers(void) {
    struct { ULONG version, control, state; } off = { 1, 0x4 /* IGNORE_TIMER_RESOLUTION */ | 0x1 /* EXECUTION_SPEED */, 0 };
    BOOL (WINAPI *set)(HANDLE, int, void*, DWORD) = (void*)GetProcAddress(GetModuleHandleA("kernel32.dll"), "SetProcessInformation");
    if (set) set(GetCurrentProcess(), 4 /* ProcessPowerThrottling */, &off, sizeof off);
    timeBeginPeriod(1);
}
/* wait(float ms), cdecl: the rest of each picture's time (0x004BA093, 0x004BA261). The game's own asks
 * QueryPerformanceCounter until it has passed, which kept a whole core busy. This one sleeps until
 * 2 ms before the end and asks only then, so the pictures still come on time. */
void sub_009934A0(void) {
    static LARGE_INTEGER freq;
    LARGE_INTEGER t0, t; float ms;
    memcpy(&ms, (const void*)(uintptr_t)(g_esp + 4), 4);
    QueryPerformanceCounter(&t0);
    if (!freq.QuadPart) { QueryPerformanceFrequency(&freq); steady_timers(); }
    if (g_pace_woke) g_pace_work = pace_ms(t0.QuadPart - g_pace_woke);
    if (ms > 2.0f) {
        int n = mach_release();
        do {
            Sleep(1);
            QueryPerformanceCounter(&t);
        } while ((double)(t.QuadPart - t0.QuadPart) * 1000.0 / (double)freq.QuadPart < (double)ms - 2.0);
        mach_reacquire(n);
    }
    do QueryPerformanceCounter(&t);
    while ((double)(t.QuadPart - t0.QuadPart) * 1000.0 / (double)freq.QuadPart < (double)ms);
    g_pace_woke = t.QuadPart;
    if (pace_ms(t.QuadPart - t0.QuadPart) - ms > g_pace_over) g_pace_over = pace_ms(t.QuadPart - t0.QuadPart) - ms;
    g_esp += 4;
}
/* The game's own messages for its programmers. */
static void shim_OutputDebugStringA(void) {
    const char* t = (const char*)(uintptr_t)ARG(0);
    if (t) fprintf(stderr, "[game] %s%s", t, *t && t[strlen(t) - 1] == '\n' ? "" : "\n");
    g_esp += 4 + 4;
}
/* The game starts once only: it leaves when its mutex exists already. Hidden tests get a name of
 * their own, so that several run beside each other and beside the user's game. */
/* --net: what the players' games send each other, through DirectPlay 4 (as Commandos 2's).
 * The first number of a message is its kind; from player 0 it is DirectPlay's own (3 a new player, 5 one gone, 0x31 the host is gone). */
static int g_net;
typedef HRESULT (WINAPI *dp_sendex_t)(void*, DWORD, DWORD, DWORD, void*, DWORD, DWORD, DWORD, void*, DWORD*);
typedef HRESULT (WINAPI *dp_receive_t)(void*, DWORD*, DWORD*, DWORD, void*, DWORD*);
static dp_sendex_t g_dp_sendex;
static dp_receive_t g_dp_receive;
static void net_line(const char* what, DWORD from, DWORD to, const void* data, DWORD n, HRESULT hr) {
    const uint8_t* b = (const uint8_t*)data;
    char hex[3 * 32 + 1] = "";
    for (DWORD i = 0; b && i < n && i < 32; i++) sprintf(hex + 3 * i, "%02X ", b[i]);
    fprintf(stderr, "[net] %lu frame %u %s %lX to %lX: %lu bytes, %lX: %s\n", GetTickCount(), g_frames, what, from, to, n, hr, hex);
}
/* --check: are the players' missions still the same? The game can tell by itself, as Commandos 2, unless that is switched off
 * (USAR_COMPROBACION_CRC in COMM3.CFG, the byte at [0x00C250D0]+0xA0; 1 from the first start on): each turn it sums up where everybody is (0x004D8640),
 * sends that as SEND_CRC (0x24: turn +1, sum +5, 0 at +9; 0x004D6C80) and compares what comes (0x004D42B7). The byte is on only
 * while the game works on a turn, or it would be saved with the settings: net_receive sets it, the message loop puts it back.
 * The messages of a turn travel packed together (0x31, zlib), so the sums are taken inside the game and not from DirectPlay.
 * Compared here once more, to say how many turns were the same and which was the first that was not. */
static int g_check, g_check_held; static uint8_t g_check_was;
static struct { uint32_t turn, sum, other; int own, got, bad; } g_sums[1024];
static void check_on(void) {
    uint8_t* o = *(uint8_t**)(uintptr_t)0x00C250D0;
    if (g_check && o && !g_check_held) { g_check_was = o[0xA0]; o[0xA0] = 1; g_check_held = 1; }
}
static void check_off(void) {
    uint8_t* o = *(uint8_t**)(uintptr_t)0x00C250D0;
    if (g_check_held && o) o[0xA0] = g_check_was;
    g_check_held = 0;
}
static void check_sum(int own, uint32_t turn, uint32_t sum) {
    static unsigned same, differ;
    int i = (int)(turn & 1023), bad = 0;
    if (g_sums[i].turn != turn || (own && g_sums[i].own)) memset(&g_sums[i], 0, sizeof g_sums[i]), g_sums[i].turn = turn;
    if (g_net) fprintf(stderr, "[sum] %s turn %u %08X\n", own ? "own" : "got", turn, sum);
    if (own) {
        g_sums[i].sum = sum, g_sums[i].own = 1;
        bad = g_sums[i].got && g_sums[i].other != sum;
    } else {
        if (g_sums[i].own ? g_sums[i].sum != sum : g_sums[i].got && g_sums[i].other != sum) bad = 1;
        g_sums[i].other = sum, g_sums[i].got++;
    }
    if (bad && !g_sums[i].bad) {
        g_sums[i].bad = 1;
        if (++differ <= 5) fprintf(stderr, "[check] turn %u is NOT the same: %08X here, %08X there (%u the same before)\n", turn, g_sums[i].sum, g_sums[i].other, same);
    } else if (!bad && g_sums[i].own && (own ? g_sums[i].got > 0 : g_sums[i].got == 1) && (++same == 1 || same % 250 == 0))
        fprintf(stderr, "[check] turn %u: %u turns the same, %u not\n", turn, same, differ);
}
void game_004D6C80(void);
void game_00965AC0(void);
void sub_004D6C80(void) {                /* our sum goes out: turn, type, sum */
    if (g_check && !MEM32(g_esp + 8)) check_sum(1, MEM32(g_esp + 4), MEM32(g_esp + 12));
    game_004D6C80();
}
void sub_00965AC0(void) {                /* one that came: the game asks for its type first */
    uint32_t m = MEM32(g_ecx + 4);
    if (g_check && !MEM32(m + 9)) check_sum(0, MEM32(m + 1), MEM32(m + 5));
    game_00965AC0();
}
static HRESULT WINAPI net_sendex(void* self, DWORD from, DWORD to, DWORD flags, void* data, DWORD n, DWORD pri, DWORD ms, void* ctx, DWORD* id) {
    HRESULT hr = g_dp_sendex(self, from, to, flags, data, n, pri, ms, ctx, id);
    if (g_net) net_line("send", from, to, data, n, hr);
    return hr;
}
static HRESULT WINAPI net_receive(void* self, DWORD* from, DWORD* to, DWORD flags, void* data, DWORD* n) {
    HRESULT hr = g_dp_receive(self, from, to, flags, data, n);
    if (g_check) check_on();
    if (hr == 0 && g_net) net_line("got", *from, *to, data, *n, hr);
    return hr;
}
/* Looking for games and joining one, for the log. */
typedef HRESULT (WINAPI *dp_enum_t)(void*, void*, DWORD, void*, void*, DWORD);
typedef HRESULT (WINAPI *dp_open_t)(void*, void*, DWORD);
static dp_enum_t g_dp_enum;
static dp_open_t g_dp_open;
static HRESULT WINAPI net_enum(void* self, void* desc, DWORD ms, void* call, void* ctx, DWORD flags) {
    DWORD t = GetTickCount();
    HRESULT hr = g_dp_enum(self, desc, ms, call, ctx, flags);
    if (g_net) fprintf(stderr, "[net] %lu frame %u EnumSessions(%lu ms, flags %lX): %lX after %lu ms\n", GetTickCount(), g_frames, ms, flags, hr, GetTickCount() - t);
    return hr;
}
static HRESULT WINAPI net_open(void* self, void* desc, DWORD flags) {
    DWORD t = GetTickCount();
    HRESULT hr = g_dp_open(self, desc, flags);
    if (g_net) fprintf(stderr, "[net] %lu frame %u Open(flags %lX): %lX after %lu ms\n", GetTickCount(), g_frames, flags, hr, GetTickCount() - t);
    return hr;
}
/* --dplay ours|ms: whose DirectPlay. Ours (pcrecomp/runtime/dplay4) talks to Microsoft's over the network. Without
 * the option Microsoft's, and ours where Windows does not have it: it is an optional feature, off by default. */
int dp4_com_class(const GUID* what, const GUID* iid, void** out, HRESULT* hr);
static int g_dplay;                      /* 0 as said, 1 ours, 2 Microsoft's */
static void shim_CoCreateInstance(void) {
    static const GUID dplay = { 0xd1eb6d20, 0x8923, 0x11d0, { 0x9d, 0x97, 0x00, 0xa0, 0xc9, 0x0a, 0x43, 0xcb } };
    const GUID* what = (const GUID*)(uintptr_t)ARG(0);
    void** out = (void**)(uintptr_t)ARG(4);
    HRESULT hr = REGDB_E_CLASSNOTREG;
    if (g_dplay != 1) hr = CoCreateInstance(what, (IUnknown*)(uintptr_t)ARG(1), ARG(2), (const IID*)(uintptr_t)ARG(3), out);
    if (hr < 0 && g_dplay != 2) {
        HRESULT own;
        if (dp4_com_class(what, (const GUID*)(uintptr_t)ARG(3), out, &own)) { hr = own; g_dplay = 1; fprintf(stderr, "[net] our own DirectPlay\n"); }   /* and the other class, too: they belong together */
        else if (g_dplay == 1) hr = CoCreateInstance(what, (IUnknown*)(uintptr_t)ARG(1), ARG(2), (const IID*)(uintptr_t)ARG(3), out);
    }
    if ((g_net || g_check) && hr >= 0 && !memcmp(what, &dplay, sizeof dplay)) {
        void** vt = *(void***)*out;
        DWORD old;
        if (vt[25] != (void*)net_receive && VirtualProtect(vt, 53 * sizeof *vt, PAGE_READWRITE, &old)) {
            g_dp_enum = (dp_enum_t)vt[13], vt[13] = (void*)net_enum;
            g_dp_open = (dp_open_t)vt[24], vt[24] = (void*)net_open;
            g_dp_receive = (dp_receive_t)vt[25], vt[25] = (void*)net_receive;
            g_dp_sendex = (dp_sendex_t)vt[49], vt[49] = (void*)net_sendex;
            VirtualProtect(vt, 53 * sizeof *vt, old, &old);
        }
    }
    g_eax = (uint32_t)hr;
    g_esp += 4 + 5 * 4;
}
static void shim_CreateMutexA(void) {
    char own[MAX_PATH]; const char* name = (const char*)(uintptr_t)ARG(2);
    if (g_headless && name) { snprintf(own, sizeof own, "%s.%lu", name, GetCurrentProcessId()); name = own; }
    g_eax = (uint32_t)(uintptr_t)CreateMutexA((SECURITY_ATTRIBUTES*)(uintptr_t)ARG(0), (BOOL)ARG(1), name);
    g_esp += 4 + 3 * 4;
}
static void shim_GetAsyncKeyState(void) {
    g_eax = g_test_key && (LONG)ARG(0) == g_test_key ? 0xFFFF8001u : g_headless ? 0 : (uint32_t)(int32_t)GetAsyncKeyState((int)ARG(0));
    g_esp += 4 + 1 * 4;
}

/* DirectSound silences a buffer while the window given to it is not in front, unless the buffer was
 * made with DSBCAPS_GLOBALFOCUS. The game's window never is (the presenter's is, and in a hidden test
 * none is): the movies had sound, the menu and the missions none. So every buffer but the primary gets
 * the flag. From The Longest Journey. */
typedef HRESULT (WINAPI *ds_buffer_t)(IDirectSound*, LPCDSBUFFERDESC, IDirectSoundBuffer**, IUnknown*);
static ds_buffer_t g_ds_buffer;
static HRESULT WINAPI ds_CreateSoundBuffer(IDirectSound* ds, LPCDSBUFFERDESC d, IDirectSoundBuffer** out, IUnknown* outer) {
    DSBUFFERDESC c; HRESULT hr; static LONG said;
    if (!d) return g_ds_buffer(ds, d, out, outer);
    memset(&c, 0, sizeof c);
    memcpy(&c, d, d->dwSize < sizeof c ? d->dwSize : sizeof c);
    if (!g_classic && !(c.dwFlags & DSBCAPS_PRIMARYBUFFER)) c.dwFlags = (c.dwFlags & ~DSBCAPS_STICKYFOCUS) | DSBCAPS_GLOBALFOCUS;
    hr = g_ds_buffer(ds, &c, out, outer);
    if (InterlockedIncrement(&said) <= 12 || FAILED(hr))
        fprintf(stderr, "[sound] buffer of %lu bytes, flags %lX -> %lX: %08lX\n", d->dwBufferBytes, d->dwFlags, c.dwFlags, hr);
    return hr;
}
static void shim_DirectSoundCreate(void) {
    static HRESULT (WINAPI *create)(const GUID*, IDirectSound**, IUnknown*);
    IDirectSound** out = (IDirectSound**)(uintptr_t)ARG(1);
    if (!create) create = (void*)GetProcAddress(LoadLibraryA("dsound.dll"), "DirectSoundCreate");
    g_eax = create ? (uint32_t)create((const GUID*)(uintptr_t)ARG(0), out, (IUnknown*)(uintptr_t)ARG(2)) : (uint32_t)DSERR_NODRIVER;
    fprintf(stderr, "[sound] DirectSoundCreate: %08X\n", g_eax);
    if (!g_eax && !g_ds_buffer) {
        void** slot = &(*(void***)*out)[3]; DWORD old;
        if (VirtualProtect(slot, 4, PAGE_READWRITE, &old)) {
            g_ds_buffer = (ds_buffer_t)*slot; *slot = (void*)ds_CreateSoundBuffer;
            VirtualProtect(slot, 4, old, &old);
        }
    }
    g_esp += 4 + 3 * 4;
}
static native32_shim_t g_shims[] = {
    { "DSOUND.dll#1", shim_DirectSoundCreate },
    { "DefWindowProcA", shim_DefWindowProcA },
    { "ExitProcess", shim_ExitProcess },
    { "GetModuleHandleA", shim_GetModuleHandleA },
    { "GetModuleFileNameA", shim_GetModuleFileNameA },
    { "MessageBoxA", shim_MessageBoxA },
    { "SetUnhandledExceptionFilter", shim_SetUnhandledExceptionFilter },
    { "CreateFileA", shim_CreateFileA },
    { "ReadFile", shim_ReadFile },
    { "CreateMutexA", shim_CreateMutexA },
    { "CoCreateInstance", shim_CoCreateInstance },
    { "Direct3DCreate8", shim_Direct3DCreate8 },
    { "OutputDebugStringA", shim_OutputDebugStringA },
    { "PeekMessageA", shim_PeekMessageA },
    { "GetCursorPos", shim_GetCursorPos },
    { "SetCursorPos", shim_SetCursorPos },
    { "GetKeyState", shim_GetKeyState },
    { "GetAsyncKeyState", shim_GetAsyncKeyState },
    { "GetFocus", shim_GetFocus },
    { "WindowFromPoint", shim_WindowFromPoint },
    { "ClientToScreen", shim_ClientToScreen },
    { "ScreenToClient", shim_ScreenToClient },
    { "MapWindowPoints", shim_MapWindowPoints },
    { "GetClientRect", shim_GetClientRect },
    { "GetWindowRect", shim_GetWindowRect },
    { "SetWindowPos", shim_SetWindowPos },
    { "MoveWindow", shim_MoveWindow },
    { "SetWindowLongA", shim_SetWindowLongA },
    { "ShowWindow", shim_ShowWindow },
    { "CreateWindowExA", shim_CreateWindowExA },
    { "SetForegroundWindow", shim_SetForegroundWindow },
    { "BringWindowToTop", shim_BringWindowToTop },
    { "SetActiveWindow", shim_SetActiveWindow },
    { "SetFocus", shim_SetFocus },
    { "SetCapture", shim_SetCapture },
};

/* ---- diagnostics ---------------------------------------------------------- */

void recomp_not_lifted(uint32_t va) {
    fprintf(stderr, "\n[not-lifted] sub_%08X  (called from 0x%08X)\n", va, g_cur_func);
    recomp_dump_trace("not-lifted");
    native32_dump_icalls(8);
    fflush(stderr);
    TerminateProcess(GetCurrentProcess(), 2);
}

static const char* module_of(uint32_t va) {
    if (va >= EXE_BASE && native32_in_guest(EXE_BASE) && va < EXE_BASE + nt_of(EXE_BASE)->OptionalHeader.SizeOfImage)
        return EXE_NAME;
    return "";
}

static char g_crash_buf[8192];
static int g_crash_len;
static void crash_emit(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n = _vsnprintf(g_crash_buf + g_crash_len, sizeof g_crash_buf - 1 - g_crash_len, fmt, ap);
    va_end(ap);
    if (n > 0) g_crash_len += n;
}

/* The report and the end of the process: a fault in lifted code (the host
 * image), an execute fault anywhere, or whatever no handler took. */
static LONG crash_report(EXCEPTION_POINTERS* ep) {
    static volatile LONG once;
    EXCEPTION_RECORD* r = ep->ExceptionRecord;
    if (InterlockedExchange(&once, 1)) {
        char buf[160];
        int n = _snprintf(buf, sizeof buf, "\n[crash] SECOND fault 0x%08lX at %p while reporting; terminating\n",
                          r->ExceptionCode, r->ExceptionAddress);
        DWORD w;
        WriteFile(GetStdHandle(STD_ERROR_HANDLE), buf, n > 0 ? (DWORD)n : 0, &w, NULL);
        TerminateProcess(GetCurrentProcess(), 3);
    }
    crash_emit("\n=== fault 0x%08lX at 0x%p, thread %lu, t=%lu ===\n", r->ExceptionCode, r->ExceptionAddress,
               GetCurrentThreadId(), GetTickCount());
    if (r->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && r->NumberParameters >= 2) {
        ULONG_PTR op = r->ExceptionInformation[0];
        uint32_t at = (uint32_t)r->ExceptionInformation[1];
        crash_emit("  %s of 0x%08X %s\n", op == 0 ? "read" : op == 1 ? "write" : "execute", at, module_of(at));
    }
    crash_emit("  in lifted sub_%08X (%s), last native call %s\n", g_cur_func, module_of(g_cur_func),
               g_cur_import);
    if (r->ExceptionCode == EXCEPTION_STACK_OVERFLOW) {
        crash_emit("  stack overflow: esp 0x%p\n", (void*)(uintptr_t)ep->ContextRecord->Esp);
    } else {
        HANDLE proc = GetCurrentProcess(), thr = GetCurrentThread();
        STACKFRAME64 sf;
        CONTEXT ctx = *ep->ContextRecord;
        memset(&sf, 0, sizeof sf);
        sf.AddrPC.Offset = ctx.Eip; sf.AddrPC.Mode = AddrModeFlat;
        sf.AddrFrame.Offset = ctx.Ebp; sf.AddrFrame.Mode = AddrModeFlat;
        sf.AddrStack.Offset = ctx.Esp; sf.AddrStack.Mode = AddrModeFlat;
        SymSetOptions(SymGetOptions() | SYMOPT_LOAD_LINES);
        SymInitialize(proc, NULL, TRUE);
        __try {
            char sym[256] = "";
            DWORD64 disp = 0;
            SYMBOL_INFO* si = (SYMBOL_INFO*)sym;
            si->SizeOfStruct = sizeof(SYMBOL_INFO);
            si->MaxNameLen = sizeof(sym) - sizeof(SYMBOL_INFO);
            if (SymFromAddr(proc, (DWORD64)(uintptr_t)r->ExceptionAddress, &disp, si))
                crash_emit("  faulting instruction in %s+0x%X\n", si->Name, (unsigned)disp);
            IMAGEHLP_LINE64 ln;
            DWORD ld = 0;
            memset(&ln, 0, sizeof ln);
            ln.SizeOfStruct = sizeof ln;
            if (SymGetLineFromAddr64(proc, (DWORD64)(uintptr_t)r->ExceptionAddress, &ld, &ln))
                crash_emit("  at %s:%lu\n", ln.FileName, ln.LineNumber);
            crash_emit("  native stack:\n");
            for (int i = 0; i < 16; i++) {
                if (!StackWalk64(IMAGE_FILE_MACHINE_I386, proc, thr, &sf, &ctx, NULL,
                                 SymFunctionTableAccess64, SymGetModuleBase64, NULL) || !sf.AddrPC.Offset)
                    break;
                char sname[160] = "";
                DWORD64 sd = 0;
                SYMBOL_INFO* si2 = (SYMBOL_INFO*)sname;
                si2->SizeOfStruct = sizeof(SYMBOL_INFO);
                si2->MaxNameLen = sizeof(sname) - sizeof(SYMBOL_INFO);
                if (SymFromAddr(proc, sf.AddrPC.Offset, &sd, si2))
                    crash_emit("    %p  %s+0x%X\n", (void*)(uintptr_t)sf.AddrPC.Offset, si2->Name, (unsigned)sd);
                else
                    crash_emit("    %p\n", (void*)(uintptr_t)sf.AddrPC.Offset);
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            crash_emit("  (native stack walk faulted; the rest of the report stands)\n");
        }
    }
    crash_emit("  eax=%08X ecx=%08X edx=%08X ebx=%08X esp=%08X ebp=%08X esi=%08X edi=%08X\n",
               g_eax, g_ecx, g_edx, g_ebx, g_esp, g_ebp, g_esi, g_edi);
    crash_emit("  native: eax=%08X ecx=%08X edx=%08X ebx=%08X esp=%08X ebp=%08X esi=%08X edi=%08X eip=%08X\n",
               (unsigned)ep->ContextRecord->Eax, (unsigned)ep->ContextRecord->Ecx, (unsigned)ep->ContextRecord->Edx,
               (unsigned)ep->ContextRecord->Ebx, (unsigned)ep->ContextRecord->Esp, (unsigned)ep->ContextRecord->Ebp,
               (unsigned)ep->ContextRecord->Esi, (unsigned)ep->ContextRecord->Edi, (unsigned)ep->ContextRecord->Eip);
    crash_emit("last indirect calls (newest first):\n");
    for (int i = 1; i <= 12 && i <= (int)g_icall_trace_idx; i++) {
        uint32_t k = (g_icall_trace_idx - i) & (ICALL_TRACE_SIZE - 1);
        const char* nm = native32_name(g_icall_trace[k]);
        if (!nm) nm = native32_shim_name_by_va(g_icall_trace[k]);
        crash_emit("  0x%08X  from 0x%08X  %s%s\n", g_icall_trace[k], g_icall_from[k], nm ? nm : "",
                   nm ? "" : module_of(g_icall_trace[k]));
    }
    fputs(g_crash_buf, stderr);
    fflush(stderr);
    char path[MAX_PATH];
    _snprintf(path, sizeof path - 1, "%s\\commandos3_crash.log", g_host_dir);
    path[sizeof path - 1] = 0;
    HANDLE f = CreateFileA(path, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f != INVALID_HANDLE_VALUE) {
        DWORD w;
        WriteFile(f, g_crash_buf, (DWORD)g_crash_len, &w, NULL);
        CloseHandle(f);
    }
    recomp_trace_flush();
    if (g_installed) {
        char msg[MAX_PATH + 200];
        _snprintf(msg, sizeof msg - 1,
                  "The recompiled game stopped with a fault.\n\nThe report is in\n%s", path);
        msg[sizeof msg - 1] = 0;
        MessageBoxA(NULL, msg, "Commandos 3 (recompiled)", MB_OK | MB_ICONERROR);
    }
    TerminateProcess(GetCurrentProcess(), 3);
    return EXCEPTION_CONTINUE_SEARCH;
}

static LONG CALLBACK crash(EXCEPTION_POINTERS* ep) {
    EXCEPTION_RECORD* r = ep->ExceptionRecord;
    if ((r->ExceptionCode & 0xF0000000u) != 0xC0000000u) return EXCEPTION_CONTINUE_SEARCH;
    /* A fault inside a native DLL that is not an execute fault is first-chance:
     * leave it to the DLL's own __try; one nobody handles reaches
     * crash_unhandled. */
    if (!(r->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && r->NumberParameters >= 2 &&
          r->ExceptionInformation[0] == 8)) {
        HMODULE fm = NULL;
        if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                               (LPCSTR)r->ExceptionAddress, &fm) && fm && fm != GetModuleHandleA(NULL))
            return EXCEPTION_CONTINUE_SEARCH;
    }
    return crash_report(ep);
}

static LONG WINAPI crash_unhandled(EXCEPTION_POINTERS* ep) { return crash_report(ep); }

/* ---- --shot S FILE: the presenter's last frame, as a .bmp ---------------- */
static DWORD g_shot_s[8];
static char g_shot_file[8][MAX_PATH];
static int g_shots;

static void shot(const char* file) {
    if (g_pev) EnterCriticalSection(&g_pcs);      /* the game's thread may be drawing the next one */
    int w = g_frame_w, h = g_frame_h;
    if (!g_frame || !w || !h) {
        if (g_pev) LeaveCriticalSection(&g_pcs);
        printf("[shot] no frame yet\n");
        return;
    }
    DWORD stride = (w * 3 + 3) & ~3u, size = stride * h;
    uint8_t* out = (uint8_t*)calloc(1, size);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            uint32_t p = g_frame[(size_t)y * w + x];
            uint8_t* o = out + (size_t)(h - 1 - y) * stride + x * 3;
            o[0] = (uint8_t)p, o[1] = (uint8_t)(p >> 8), o[2] = (uint8_t)(p >> 16);
        }
    LeaveCriticalSection(&g_pcs);
    BITMAPINFOHEADER bh = { sizeof bh, w, h, 1, 24, BI_RGB };
    BITMAPFILEHEADER fh = { 0x4D42, sizeof fh + sizeof bh + size, 0, 0, sizeof fh + sizeof bh };
    FILE* f = fopen(file, "wb");
    if (f) {
        fwrite(&fh, sizeof fh, 1, f);
        fwrite(&bh, sizeof bh, 1, f);
        fwrite(out, size, 1, f);
        fclose(f);
        printf("[shot] frame %dx%d -> %s\n", w, h, file);
    }
    free(out);
}

static DWORD WINAPI shot_thread(LPVOID unused) {
    (void)unused;
    DWORD t0 = GetTickCount();
    for (int i = 0; i < g_shots; i++) {
        DWORD at = t0 + g_shot_s[i] * 1000, now = GetTickCount();
        if (at > now) Sleep(at - now);
        shot(g_shot_file[i]);
    }
    return 0;
}

/* ---- --control FILE: a test drives the running game by adding lines to it ---
 * "move X Y", "click X Y", "rclick X Y", "dclick X Y", "drag X Y X2 Y2" in the game's pixels, "key VK" (a Windows
 * code: 0x1B Esc, 0x0D Enter), "ckey VK" (with Ctrl), "hold VK MS", "wheel N" (notches, + away from you), "type TEXT", "wait MS", "shot FILE.bmp",
 * "until X Y MS" (until that place of the picture is bright), "frames N" (until N more frames),
 * "jiggle MS" (mouse messages), "draws" (one picture's draw calls into the log), "refocus" (away and back), "mem ADDRESS", "peek ADDRESS OFFSET ...", "poke VALUE ADDRESS OFFSET ...", "profile N", "trace 0|1", "close" (the window's X), "quit".
 * Input goes to native32's stand-in for the DirectInput devices and as messages to the
 * window: the real mouse and keyboard are left alone. */
static char g_control[MAX_PATH];
static DWORD WINAPI prof_thread(LPVOID unused);
static DWORD g_prof_s, g_prof_n;
static LPARAM g_test_at;
static void test_move(int fx, int fy) {
    RECT rc;
    int cx = 0, cy = 0, x, y;
    HWND w = g_game_hwnd;
    if (!w) return;
    /* the presenter takes a mouse message's place for window pixels */
    GetClientRect(w, &rc);
    if (g_headless) cx = fx, cy = fy;      /* no presenter: the window's pixels are the picture's */
    else for (; cx < rc.right; cx++) { x = cx, y = 0; if (!present_client_to_frame(w, &x, &y) || x >= fx) break; }
    if (!g_headless) for (; cy < rc.bottom; cy++) { x = 0, y = cy; if (!present_client_to_frame(w, &x, &y) || y >= fy) break; }
    g_test_at = MAKELPARAM(cx ? cx : fx, cy ? cy : fy);
    native32_input_mouse(fx - g_test_x, fy - g_test_y, 0);
    g_test_x = fx, g_test_y = fy, g_test_pointer = 1;
    PostMessageA(w, WM_MOUSEMOVE, 0, g_test_at);
    Sleep(200);
}
static void test_button(int b) {
    g_test_key = b ? VK_RBUTTON : VK_LBUTTON;
    native32_input_button(b, 1);
    PostMessageA(g_game_hwnd, b ? WM_RBUTTONDOWN : WM_LBUTTONDOWN, b ? MK_RBUTTON : MK_LBUTTON, g_test_at);
    Sleep(120);
    g_test_key = 0;
    native32_input_button(b, 0);
    PostMessageA(g_game_hwnd, b ? WM_RBUTTONUP : WM_LBUTTONUP, 0, g_test_at);
}
static void test_drag(int x, int y, int x2, int y2) {      /* pressed, moved in ten steps, let go */
    test_move(x, y);
    g_test_key = VK_LBUTTON;
    native32_input_button(0, 1);
    PostMessageA(g_game_hwnd, WM_LBUTTONDOWN, MK_LBUTTON, g_test_at);
    for (int i = 1; i <= 10; i++) test_move(x + (x2 - x) * i / 10, y + (y2 - y) * i / 10);
    g_test_key = 0;
    native32_input_button(0, 0);
    PostMessageA(g_game_hwnd, WM_LBUTTONUP, 0, g_test_at);
}
static int g_test_ctrl;                 /* "ckey": the presenter's Ctrl+F9 to Ctrl+F12 */
static void test_key(UINT vk, DWORD ms) {
    UINT sc = MapVirtualKeyA(vk, 0);
    g_test_key = vk;
    native32_input_key((int)sc, 1);
    /* With Ctrl the presenter keeps the message, in a window; the key's way up reaches the game if Ctrl was let go first. */
    if (!g_test_ctrl) PostMessageA(g_game_hwnd, WM_KEYDOWN, vk, 1 | (sc << 16));
    Sleep(ms);
    g_test_key = 0;
    native32_input_key((int)sc, 0);
    PostMessageA(g_game_hwnd, WM_KEYUP, vk, 1 | (sc << 16) | 0xC0000000u);
}
static DWORD WINAPI control_thread(LPVOID unused) {
    (void)unused;
    static char line[1024];
    long pos = 0;
    for (;; Sleep(50)) {
        FILE* f = _fsopen(g_control, "rb", _SH_DENYNO);
        if (!f) continue;
        fseek(f, pos, SEEK_SET);
        while (fgets(line, sizeof line, f) && strchr(line, '\n')) {
            int x, y, x2, y2, ms;
            pos = ftell(f);
            line[strcspn(line, "\r\n")] = 0;
            fprintf(stderr, "[control] %s (frame %u)\n", line, g_frames);
            if (sscanf(line, "move %d %d", &x, &y) == 2) test_move(x, y);
            else if (sscanf(line, "click %d %d", &x, &y) == 2) test_move(x, y), test_button(0);
            else if (sscanf(line, "drag %d %d %d %d", &x, &y, &x2, &y2) == 4) test_drag(x, y, x2, y2);
            else if (sscanf(line, "rclick %d %d", &x, &y) == 2) test_move(x, y), test_button(1);
            else if (sscanf(line, "dclick %d %d", &x, &y) == 2) test_move(x, y), test_button(0), Sleep(60), test_button(0);
            else if (sscanf(line, "wheel %d", &x) == 1) PostMessageA(g_game_hwnd, WM_MOUSEWHEEL, MAKEWPARAM(0, x * WHEEL_DELTA), g_test_at);
            else if (sscanf(line, "hold %i %d", &x, &y) == 2) test_key((UINT)x, (DWORD)y);
            else if (sscanf(line, "key %i", &x) == 1) test_key((UINT)x, 80);
            else if (sscanf(line, "ckey %i", &x) == 1) g_test_ctrl = 1, test_key((UINT)x, 80), g_test_ctrl = 0;
            else if (!strncmp(line, "type ", 5)) {
                for (const char* c = line + 5; *c; c++) {
                    SHORT v = VkKeyScanA(*c);
                    if (v != -1) test_key((UINT)(v & 0xFF), 60), Sleep(60);
                }
            }
            else if (sscanf(line, "until %d %d %d", &x, &y, &ms) == 3) {
                DWORD t0 = GetTickCount();
                int lit = 0;
                while (!lit && GetTickCount() - t0 < (DWORD)ms) {
                    if (g_pev) {
                        EnterCriticalSection(&g_pcs);
                        if (g_frame && x < g_frame_w && y < g_frame_h) {
                            uint32_t p = g_frame[(size_t)y * g_frame_w + x];
                            lit = (p & 0xFF) + (p >> 8 & 0xFF) + (p >> 16 & 0xFF) > 96;
                        }
                        LeaveCriticalSection(&g_pcs);
                    }
                    Sleep(50);
                }
                fprintf(stderr, "[until] %s after %lu ms\n", lit ? "bright" : "NOT bright", GetTickCount() - t0);
            }
            else if (sscanf(line, "frames %d", &x) == 1) { for (unsigned to = g_frames + x; g_frames < to; ) Sleep(20); }
            else if (!strncmp(line, "peek ", 5)) {                /* "peek ADDRESS OFFSET ...": from pointer to pointer */
                char* c = line + 5;
                uint32_t a = strtoul(c, &c, 16), v = 0;
                int ok = ReadProcessMemory(GetCurrentProcess(), (void*)(uintptr_t)a, &v, 4, NULL);
                while (ok && *c == ' ') {
                    a = v + strtoul(c, &c, 16);
                    ok = ReadProcessMemory(GetCurrentProcess(), (void*)(uintptr_t)a, &v, 4, NULL);
                }
                fprintf(stderr, "[peek] %s = %08X at %08X%s\n", line + 5, v, a, ok ? "" : " (not there)");
            }
            else if (!strncmp(line, "poke ", 5)) {                /* "poke VALUE ADDRESS OFFSET ...": the same way, and adds VALUE there */
                char* c = line + 5;
                uint32_t by = strtoul(c, &c, 16), a = strtoul(c, &c, 16);
                while (*c == ' ' && !IsBadReadPtr((void*)(uintptr_t)a, 4)) a = *(uint32_t*)(uintptr_t)a + strtoul(c, &c, 16);
                if (!IsBadWritePtr((void*)(uintptr_t)a, 4)) { fprintf(stderr, "[poke] %08X: %08X + %X\n", a, *(uint32_t*)(uintptr_t)a, by); *(uint32_t*)(uintptr_t)a += by; }
                else fprintf(stderr, "[poke] %08X is not there\n", a);
            }
            else if (sscanf(line, "mem %x", &x) == 1) {
                uint32_t v = 0;
                int ok = ReadProcessMemory(GetCurrentProcess(), (void*)(uintptr_t)(uint32_t)x, &v, 4, NULL);
                fprintf(stderr, "[mem] %08X = %08X%s\n", x, v, ok ? "" : " (not there)");
            }
            else if (sscanf(line, "jiggle %d", &x) == 1) {        /* a real mouse: up to 1000 messages a second */
                for (DWORD t0 = GetTickCount(); GetTickCount() - t0 < (DWORD)x; Sleep(1))
                    PostMessageA(g_game_hwnd, WM_MOUSEMOVE, 0, MAKELPARAM(300 + rand() % 40, 200 + rand() % 40));
            }
            else if (!strcmp(line, "draws")) fprintf(stderr, "[draws] %u pictures asked for, %u shown\n", g_d3d8_presents, g_frames), g_d3d8_draws = 1;        /* the next picture's draw calls */
            else if (!strcmp(line, "refocus")) {                  /* another program, and back */
                PostMessageA(g_game_hwnd, WM_ACTIVATEAPP, FALSE, 0);
                Sleep(200);
                PostMessageA(g_game_hwnd, WM_ACTIVATEAPP, TRUE, 0);
            }
            else if (!strncmp(line, "wait ", 5)) Sleep(strtoul(line + 5, NULL, 0));
            else if (!strncmp(line, "shot ", 5)) shot(line + 5);
            else if (!strncmp(line, "profile ", 8)) g_prof_s = 0, g_prof_n = strtoul(line + 8, NULL, 0), prof_thread(NULL);
            else if (sscanf(line, "trace %d", &x) == 1) native32_trace_native = x;
            else if (!strcmp(line, "close")) PostMessageA(g_game_hwnd, WM_CLOSE, 0, 0);
            else if (!strcmp(line, "quit")) ExitProcess(0);
        }
        fclose(f);
    }
}

/* --headless: nobody sees the game and its sound is off. The other projects use a desktop of its own for
 * that, where Windows gives no Direct3D 8 or 9 device (D3DERR_NOTAVAILABLE, 2026-12-31). So the window is on
 * the user's desktop and never shown (the shims after shim_ShowWindow), and nothing takes the
 * focus, the keyboard or the mouse. The program starts itself again, silenced, and waits; the job ends the game
 * when this process is ended. Returns -1 in the program itself. */
#define STARTED_ENV "COMM3_STARTED"
static int starter(void) {
    char v[8], me[MAX_PATH];
    if (!g_headless || GetEnvironmentVariableA(STARTED_ENV, v, sizeof v)) return -1;
    STARTUPINFOA si = { sizeof si };
    PROCESS_INFORMATION pi;
    DWORD code = 1;
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    si.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
    si.hStdError = GetStdHandle(STD_ERROR_HANDLE);
    HANDLE job = CreateJobObjectA(NULL, NULL);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION lim = { 0 };
    lim.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    SetInformationJobObject(job, JobObjectExtendedLimitInformation, &lim, sizeof lim);
    GetModuleFileNameA(NULL, me, MAX_PATH);
    SetEnvironmentVariableA(STARTED_ENV, "1");
    SetEnvironmentVariableA("PCRECOMP_MUTE", "1");   /* native32_init mutes, and unmutes in the next ordinary run */
    if (!CreateProcessA(me, GetCommandLineA(), NULL, NULL, TRUE, CREATE_SUSPENDED, NULL, NULL, &si, &pi)) {
        fprintf(stderr, "cannot start the game (%lu)\n", GetLastError());
        return 1;
    }
    AssignProcessToJobObject(job, pi.hProcess);
    ResumeThread(pi.hThread);
    WaitForSingleObject(pi.hProcess, INFINITE);
    GetExitCodeProcess(pi.hProcess, &code);
    return (int)code;
}

/* ---- --profile S N: where the game thread is, sampled each ms for N s ----- */
/* what the whole program has used of the processor, in ms */
static double cpu_ms(void) {
    FILETIME c, e, k, u;
    GetProcessTimes(GetCurrentProcess(), &c, &e, &k, &u);
    return (((uint64_t)k.dwHighDateTime << 32 | k.dwLowDateTime) + ((uint64_t)u.dwHighDateTime << 32 | u.dwLowDateTime)) / 1e4;
}
typedef struct { uint32_t key; const char* imp; unsigned n; } prof_t;
static int prof_cmp(const void* a, const void* b) { return (int)((const prof_t*)b)->n - (int)((const prof_t*)a)->n; }
static DWORD WINAPI prof_thread(LPVOID unused) {
    (void)unused;
    enum { N = 4096 };
    static prof_t fn[N], im[256];
    int nf = 0, ni = 0;
    memset(fn, 0, sizeof fn), memset(im, 0, sizeof im);
    unsigned total = 0, frames0;
    LONG peeks0;
    timeBeginPeriod(1);
    Sleep(g_prof_s * 1000);
    frames0 = g_frames;
    peeks0 = g_peeks;
    double cpu0 = cpu_ms();
    DWORD end = GetTickCount() + g_prof_n * 1000;
    while (GetTickCount() < end) {
        uint32_t f = g_cur_func;
        const char* i = g_cur_import;
        int k;
        for (k = 0; k < nf && fn[k].key != f; k++) {}
        if (k == nf && nf < N) fn[nf++].key = f;
        if (k < N) fn[k].n++;
        for (k = 0; k < ni && im[k].imp != i; k++) {}
        if (k == ni && ni < 256) im[ni++].imp = i;
        if (k < 256) im[k].n++;
        total++;
        Sleep(1);
    }
    qsort(fn, nf, sizeof *fn, prof_cmp);
    qsort(im, ni, sizeof *im, prof_cmp);
    fprintf(stderr, "\n[profile] %lu s from %lu s: %u samples, %u frames presented (%.1f/s)\n", g_prof_n, g_prof_s,
            total, g_frames - frames0, (g_frames - frames0) / (double)g_prof_n);
    fprintf(stderr, "  processor: %.1f%% of one core\n", (cpu_ms() - cpu0) / (g_prof_n * 10.0));
    fprintf(stderr, "  PeekMessageA: %.1f/s\n", (g_peeks - peeks0) / (double)g_prof_n);
    for (int k = 0; k < nf && k < 20; k++)
        fprintf(stderr, "  %5.1f%%  sub_%08X\n", 100.0 * fn[k].n / total, fn[k].key);
    fprintf(stderr, "  last native call:\n");
    for (int k = 0; k < ni && k < 12; k++)
        fprintf(stderr, "  %5.1f%%  %s\n", 100.0 * im[k].n / total, im[k].imp ? im[k].imp : "?");
    return 0;
}

static DWORD WINAPI watchdog(LPVOID unused) {
    (void)unused;
    Sleep(g_watchdog_s * 1000);
    d3d8_census_say();
    fprintf(stderr, "\n[watchdog] %lu s: in sub_%08X (%s), last native call %s, %u indirect calls, %u frames\n",
            g_watchdog_s, g_cur_func, module_of(g_cur_func), g_cur_import, g_icall_count, g_frames);
    native32_dump_icalls(8);
    recomp_trace_flush();
    fflush(stderr);
    fflush(stdout);
    TerminateProcess(GetCurrentProcess(), 4);
    return 0;
}

recomp_func_t recomp_lookup_manual(uint32_t va) {
    (void)va;
    return NULL;
}

/* ---- the log ---------------------------------------------------------------
 * A Windows-subsystem program has no console. Started from a terminal with
 * its output redirected it writes there; started from a console it attaches
 * to that one; otherwise (GOG, Explorer) to commandos3_recomp.log. */
static int std_ok(DWORD which) {
    HANDLE h = GetStdHandle(which);
    return h && h != INVALID_HANDLE_VALUE && GetFileType(h) != FILE_TYPE_UNKNOWN;
}
static void log_setup(void) {
    if (std_ok(STD_ERROR_HANDLE) || std_ok(STD_OUTPUT_HANDLE)) {
        /* redirected: the CRT took the handles at start-up */
    } else if (AttachConsole(ATTACH_PARENT_PROCESS)) {
        freopen("CONOUT$", "w", stdout);
        freopen("CONOUT$", "w", stderr);
    } else {
        char path[MAX_PATH];
        _snprintf(path, sizeof path - 1, "%s\\commandos3_recomp.log", g_host_dir);
        path[sizeof path - 1] = 0;
        freopen(path, "w", stdout);
        _dup2(_fileno(stdout), _fileno(stderr));
    }
    setvbuf(stderr, NULL, _IONBF, 0);
    setvbuf(stdout, NULL, _IONBF, 0);
}

/* The guest's command line: its exe, then each argument the host did not
 * take, quoted as it came. */
static void cmdline_add(const char* a) {
    size_t n = strlen(g_guest_cmdline);
    int q = !*a || strpbrk(a, " \t") != NULL;
    _snprintf(g_guest_cmdline + n, sizeof g_guest_cmdline - 1 - n, q ? " \"%s\"" : " %s", a);
}

static void usage(void) {
    printf("usage: commandos3 [--run] [--game DIR] [--rebased DIR] [--watchdog S] [--shot S FILE.bmp]\n"
           "           [--profile S N] [--classic] [--pace] [--dplay ours|ms] [--net] [--check]\n"
           "           [--control FILE] [--headless]\n"
           "           [--native] [--lift-range LO HI]...   (bisecting a lift bug)\n"
           "           [--native-trace] [--callbacks] [-- GAME ARGS...]\n"
           "Installed (game.recomp.img beside it) it runs the game at once; options it does\n"
           "not know go to the game.\n");
    recomp_trace_help();
}

#define GAME_STACK (64u << 20)          /* the game thread's stack reserve */
static int g_run;
static DWORD WINAPI game_thread(LPVOID unused);

int dp4_test(int argc, char** argv);      /* pcrecomp/runtime/dplay4/tests: DirectPlay without the game */
int main(int argc, char** argv) {
    if (argc > 1 && !strcmp(argv[1], "--dptest")) return dp4_test(argc - 2, argv + 2);
    const char* game = NULL;
    const char* rebased = NULL;
    GetModuleFileNameA(NULL, g_host_dir, MAX_PATH);
    { char* s = strrchr(g_host_dir, '\\'); if (s) *s = 0; }
    log_setup();
    present_load_settings();   /* the ini beside the program; the command line wins */
    { char t[32]; present_ini_get("display", "mission", "game", t, sizeof t); size_set(t); }

    /* Installed: the image beside the host, the host's folder is the game's. */
    char beside[MAX_PATH];
    _snprintf(beside, sizeof beside - 1, "%s\\%s", g_host_dir, IMAGE_NAME);
    beside[sizeof beside - 1] = 0;
    g_installed = file_exists(beside);
    g_run = g_installed;

    int passthrough = 0;
    char extra[16][MAX_PATH];
    int nextra = 0;
    for (int i = 1; i < argc; i++) {
        if (passthrough) { if (nextra < 16) strcpy_s(extra[nextra++], MAX_PATH, argv[i]); continue; }
        int n = recomp_trace_arg(argc, argv, i);
        if (n) { i += n - 1; continue; }
        if (present_arg(argc, argv, &i)) continue;   /* --fullscreen, --windowed, --vsync 0|1, ... */
        if (!strcmp(argv[i], "--")) passthrough = 1;
        else if (!strcmp(argv[i], "--run")) g_run = 1;
        else if (!strcmp(argv[i], "--dry-run")) g_run = 0;
        else if (!strcmp(argv[i], "--classic")) g_classic = 1;
        else if (!strcmp(argv[i], "--game") && i + 1 < argc) game = argv[++i];
        else if (!strcmp(argv[i], "--rebased") && i + 1 < argc) rebased = argv[++i];
        else if (!strcmp(argv[i], "--watchdog") && i + 1 < argc) g_watchdog_s = strtoul(argv[++i], NULL, 0);
        else if (!strcmp(argv[i], "--shot") && i + 2 < argc && g_shots < 8) {
            g_shot_s[g_shots] = strtoul(argv[++i], NULL, 0);
            GetFullPathNameA(argv[++i], MAX_PATH, g_shot_file[g_shots++], NULL);
        }
        else if (!strcmp(argv[i], "--pace")) g_pace = 1;
        else if (!strcmp(argv[i], "--d3d8-census")) g_d3d8_census = 1;
        else if (!strcmp(argv[i], "--net")) g_net = 1;
        else if (!strcmp(argv[i], "--check")) g_check = 1;
        else if (!strcmp(argv[i], "--dplay") && i + 1 < argc) g_dplay = !strcmp(argv[++i], "ours") ? 1 : 2;
        else if (!strcmp(argv[i], "--size") && i + 1 < argc) size_set(argv[++i]);
        else if (!strcmp(argv[i], "--profile") && i + 2 < argc) {
            g_prof_s = strtoul(argv[++i], NULL, 0);
            g_prof_n = strtoul(argv[++i], NULL, 0);
        }
        else if (!strcmp(argv[i], "--control") && i + 1 < argc) GetFullPathNameA(argv[++i], MAX_PATH, g_control, NULL);
        else if (!strcmp(argv[i], "--headless")) g_headless = 1;
        else if (!strcmp(argv[i], "--native")) g_native = 1;
        else if (!strcmp(argv[i], "--lift-range") && i + 2 < argc && g_lift_n < 16) {
            g_native = 1;
            g_lift_lo[g_lift_n] = strtoul(argv[++i], NULL, 16);
            g_lift_hi[g_lift_n++] = strtoul(argv[++i], NULL, 16);
        }
        else if (!strcmp(argv[i], "--native-trace")) native32_trace_native = 1;
        else if (!strcmp(argv[i], "--callbacks")) native32_trace_callbacks = 1;
        else if (!strcmp(argv[i], "--help") || !strcmp(argv[i], "-h")) { usage(); return 0; }
        else if (g_installed || argv[i][0] != '-') {
            if (nextra < 16) strcpy_s(extra[nextra++], MAX_PATH, argv[i]);   /* the game's own option */
        }
        else { usage(); return 1; }
    }
    if (g_run) {
        int code = starter();
        if (code >= 0) return code;
    }
    if (g_installed) {
        strcpy_s(g_game_dir, sizeof g_game_dir, g_host_dir);
        strcpy_s(g_image, sizeof g_image, beside);
    } else {
        GetFullPathNameA(game ? game : "game", MAX_PATH, g_game_dir, NULL);
        char p[MAX_PATH];
        _snprintf(p, sizeof p - 1, "%s\\%s", rebased ? rebased : "work\\rebased", EXE_NAME);
        p[sizeof p - 1] = 0;
        GetFullPathNameA(p, MAX_PATH, g_image, NULL);
    }
    if (game && g_installed) GetFullPathNameA(game, MAX_PATH, g_game_dir, NULL);
    _snprintf(g_guest_cmdline, sizeof g_guest_cmdline - 1, "\"%s\\%s\"", g_game_dir, EXE_NAME);
    for (int i = 0; i < nextra; i++) cmdline_add(extra[i]);

    /* The game's span reserved before anything else is placed there. */
    if (!native32_hold_image(g_image, EXE_BASE))
        fprintf(stderr, "warning: could not reserve the game's address range; running without\n");
    /* The lifted code runs on a thread with a large stack (the host links a
     * small /STACK, so that its main stack fits below 0x00400000). */
    HANDLE t = CreateThread(NULL, GAME_STACK, game_thread, NULL, STACK_SIZE_PARAM_IS_A_RESERVATION, NULL);
    if (!t) { fprintf(stderr, "cannot start the game thread (%lu)\n", GetLastError()); return 1; }
    WaitForSingleObject(t, INFINITE);
    DWORD code = 1;
    GetExitCodeThread(t, &code);
    fprintf(stderr, "[host] pid %lu: the game thread ended, %lu\n", GetCurrentProcessId(), code);
    return (int)code;
}

static void fatal(const char* fmt, const char* arg) {
    char msg[1024];
    _snprintf(msg, sizeof msg - 1, fmt, arg);
    msg[sizeof msg - 1] = 0;
    fprintf(stderr, "%s\n", msg);
    if (g_installed) MessageBoxA(NULL, msg, "Commandos 3 (recompiled)", MB_OK | MB_ICONERROR);
}

static DWORD WINAPI game_thread(LPVOID unused) {
    (void)unused;
    present_dpi_aware();
    timeBeginPeriod(1);                  /* the waits of shim_GetTickCount and shim_BinkWait */
    native32_init();
    g_d3d8_native_present = g_classic;
    steady_timers();
    native32_input_blocked(input_blocked);
    if (g_headless || g_control[0]) native32_input_synthetic(1);
    native32_set_command_line(g_guest_cmdline);
    AddVectoredExceptionHandler(0, crash);
    SetUnhandledExceptionFilter(crash_unhandled);
    printf("Commandos 3 recomp host%s\n  lifted functions in dispatch: %u\n"
           "  game %s\n  image %s\n  command line %s\n",
           g_installed ? " (installed)" : "", recomp_dispatch_count, g_game_dir, g_image, g_guest_cmdline);
    {
        /* one at a time: two games started together (a network game on one PC) read what the other was writing */
        HANDLE one = CreateMutexA(NULL, FALSE, "commandos3_recomp registry file");
        if (one) WaitForSingleObject(one, 10000);
        int have = registry_setup();
        if (one) ReleaseMutex(one), CloseHandle(one);
        if (!have) { fprintf(stderr, "no registry file\n"); return 1; }
    }

    SetDllDirectoryA(g_game_dir);

    uint32_t span = native32_map(g_image, EXE_BASE);
    if (!span) { fatal("cannot map the game's image %s", g_image); return 1; }
    printf("  mapped %-14s 0x%08X-0x%08X\n", EXE_NAME, EXE_BASE, EXE_BASE + span);
    int missing = native32_bind(EXE_BASE, g_shims, (int)(sizeof g_shims / sizeof g_shims[0]));
    printf("  imports: %d unresolved\n", missing);
    if (g_native) {
        native32_set_native(EXE_BASE);
        if (g_lift_n) {
            uint32_t* vas = (uint32_t*)malloc(recomp_dispatch_count * sizeof *vas);
            int n = 0;
            for (uint32_t k = 0; k < recomp_dispatch_count; k++)
                for (int r = 0; r < g_lift_n; r++)
                    if (recomp_dispatch_table[k].address >= g_lift_lo[r] && recomp_dispatch_table[k].address < g_lift_hi[r]) {
                        vas[n++] = recomp_dispatch_table[k].address;
                        break;
                    }
            int got = native32_lift_in_native(vas, n);
            printf("  native exe, %d of %d functions in the ranges lifted\n", got, n);
            free(vas);
        } else {
            printf("  native exe: the original machine code runs, nothing lifted\n");
        }
    }
    if (missing && g_installed)
        fatal("%s: some of Windows' DLLs were not found (DirectPlay is an optional feature of Windows)", EXE_NAME);

    uint32_t entry = EXE_BASE + nt_of(EXE_BASE)->OptionalHeader.AddressOfEntryPoint;
    if (!g_run) {
        printf("\n(dry run: mapped and bound; --run enters 0x%08X)\n", entry);
        return missing ? 1 : 0;
    }
    if (!SetCurrentDirectoryA(g_game_dir)) { fatal("cannot enter the game folder %s", g_game_dir); return 1; }
    if (g_watchdog_s) CloseHandle(CreateThread(NULL, 0, watchdog, NULL, 0, NULL));
    if (g_shots) CloseHandle(CreateThread(NULL, 0, shot_thread, NULL, 0, NULL));
    if (g_control[0]) CloseHandle(CreateThread(NULL, 0, control_thread, NULL, 0, NULL));
    if (g_prof_n) CloseHandle(CreateThread(NULL, 0, prof_thread, NULL, 0, NULL));
    printf("  entering 0x%08X\n\n", entry);
    native32_call_guest(entry, 0, NULL);
    printf("\nentry returned eax=%08X\n", g_eax);
    return (DWORD)g_eax;
}
