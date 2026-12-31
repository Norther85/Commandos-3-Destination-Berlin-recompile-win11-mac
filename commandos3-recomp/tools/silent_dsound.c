/* A dsound.dll that is silent, for hidden tests of the Windows build under Wine (tools/mac_drive.py builds it): every buffer has its
 * memory and runs by the clock, nothing is heard, and no sound device is opened. Wine without any sound driver will not do: the game's
 * film player (0x009D0380) reads the DirectSound object without asking whether there is one. 32-bit, without a C library: one file for
 * clang -target i686-pc-windows-msvc and LLVM's linker. The lines that begin with DI are what it takes from kernel32. */
typedef unsigned int u; typedef unsigned char b8; typedef long hr;
#define S __stdcall
#define DI __declspec(dllimport)
DI void* S HeapAlloc(void*, u, u);
DI int S HeapFree(void*, u, void*);
DI void* S GetProcessHeap(void);
DI u S GetTickCount(void);
DI int S SetEvent(void*);
DI void* S CreateThread(void*, u, u (S*)(void*), void*, u, u*);
DI void S Sleep(u);
DI void S EnterCriticalSection(void*);
DI void S LeaveCriticalSection(void*);
DI void S InitializeCriticalSection(void*);
typedef struct { unsigned short tag, ch; u rate, bytes; unsigned short align, bits, extra; } wfx;
typedef struct { u size, flags, bytes, r; wfx* f; } desc;
typedef struct { u at; void* ev; } note;
typedef struct buf { void **vt, **v3, **vl, **vn; int ref; u flags, size; b8* mem; int* memref; wfx f; u freq; hr vol, pan; int on, loop; u t0, p0, seen; int nn; note n[64]; struct buf* next; float mn, mx; } buf;
static buf* g_all; static u g_lock[6]; static int g_ready;
static void* zalloc(u n) { return HeapAlloc(GetProcessHeap(), 8, n); }
static u bps(buf* b) { u r = (b->freq ? b->freq : b->f.rate) * b->f.align; return r ? r : 1; }
static u pos(buf* b) {
    if (!b->on || !b->size) return b->p0;
    unsigned long long p = b->p0; u dt = GetTickCount() - b->t0;
    /* no 64-bit division helper here: whole seconds, then the rest */
    u r = bps(b), add = dt / 1000 * r + (dt % 1000) * (r / 1000) + (dt % 1000) * (r % 1000) / 1000;
    p += add; u q = (u)p;
    if (q >= b->size) { if (!b->loop) { b->on = 0; b->p0 = 0; return 0; } q %= b->size; b->p0 = q; b->t0 = GetTickCount(); }
    return q - q % (b->f.align ? b->f.align : 1);
}
static u S ticker(void* x) {
    for (;;) {
        Sleep(10); EnterCriticalSection(g_lock);
        for (buf* b = g_all; b; b = b->next) {
            if (!b->nn) continue;
            int was = b->on; u p = pos(b), s = b->seen;
            if (was && !b->on) { for (int i = 0; i < b->nn; i++) if (b->n[i].at >= s || b->n[i].at == ~0u) SetEvent(b->n[i].ev); b->seen = 0; continue; }
            if (!b->on) continue;
            for (int i = 0; i < b->nn; i++) { u a = b->n[i].at; if (p >= s ? a > s && a <= p : a > s || a <= p) SetEvent(b->n[i].ev); }
            b->seen = p;
        }
        LeaveCriticalSection(g_lock);
    }
}
#define OF(o, k) ((buf*)((void**)(o) - (k)))
static u S addref_(buf* b) { return ++b->ref; }
static u rel(buf* b) {
    if (--b->ref > 0) return b->ref;
    EnterCriticalSection(g_lock);
    for (buf** p = &g_all; *p; p = &(*p)->next) if (*p == b) { *p = b->next; break; }
    LeaveCriticalSection(g_lock);
    if (b->memref && !--*b->memref) HeapFree(GetProcessHeap(), 0, b->mem), HeapFree(GetProcessHeap(), 0, b->memref);
    HeapFree(GetProcessHeap(), 0, b); return 0;
}
static hr qi(buf* b, const u* id, void** out) {
    int k = id[0] == 0x279AFA85 || id[0] == 0 ? 0 : id[0] == 0x279AFA86 ? 1 : id[0] == 0x279AFA84 ? 2 : id[0] == 0xB0210783 ? 3 : -1;
    if (k < 0) { *out = 0; return 0x80004002; }
    b->ref++; *out = (void**)b + k; return 0;
}
#define TRIO(k) static hr S q##k(void* o, const u* id, void** out) { return qi(OF(o, k), id, out); } static u S a##k(void* o) { return ++OF(o, k)->ref; } static u S r##k(void* o) { return rel(OF(o, k)); }
TRIO(0) TRIO(1) TRIO(2) TRIO(3)
static hr S caps(buf* b, u* c) { c[1] = b->flags; c[2] = b->size; c[3] = c[4] = 0; return 0; }
static hr S getpos(buf* b, u* p, u* w) { EnterCriticalSection(g_lock); u q = pos(b); LeaveCriticalSection(g_lock); if (p) *p = q; if (w) { u n = q + (b->on ? bps(b) / 100 / (b->f.align ? b->f.align : 1) * b->f.align : 0); *w = b->size ? n % b->size : 0; } return 0; }
static hr S getfmt(buf* b, void* f, u n, u* got) { u k = n < 18 ? n : 18; if (f) for (u i = 0; i < k; i++) ((b8*)f)[i] = ((b8*)&b->f)[i]; if (got) *got = f ? k : 18; return 0; }
static hr S getvol(buf* b, hr* v) { *v = b->vol; return 0; } static hr S getpan(buf* b, hr* v) { *v = b->pan; return 0; }
static hr S getfreq(buf* b, u* v) { *v = b->freq ? b->freq : b->f.rate; return 0; }
static hr S status(buf* b, u* v) { EnterCriticalSection(g_lock); pos(b); *v = b->on ? 1 | (b->loop ? 4 : 0) : 0; LeaveCriticalSection(g_lock); return 0; }
static hr S init2(buf* b, void* d, void* e) { return 0x8878000A; }
static hr S lock(buf* b, u at, u n, void** p1, u* n1, void** p2, u* n2, u f) {
    if (f & 1) { u w; getpos(b, 0, &w); at = w; } if (f & 2) n = b->size;
    if (!b->mem || at >= b->size || n > b->size) return 0x80070057;
    u k = b->size - at; if (k > n) k = n; *p1 = b->mem + at; *n1 = k; if (p2) *p2 = n > k ? b->mem : 0; if (n2) *n2 = n - k; return 0; }
static hr S play(buf* b, u r1, u r2, u f) { EnterCriticalSection(g_lock); u q = pos(b); if (!b->on) b->seen = q; b->p0 = q; b->t0 = GetTickCount(); b->loop = f & 1; b->on = 1; LeaveCriticalSection(g_lock); return 0; }
static hr S setpos(buf* b, u p) { EnterCriticalSection(g_lock); b->p0 = b->size ? p % b->size : 0; b->t0 = GetTickCount(); b->seen = b->p0; LeaveCriticalSection(g_lock); return 0; }
static hr S setfmt(buf* b, const void* f) { for (int i = 0; i < 16; i++) ((b8*)&b->f)[i] = ((const b8*)f)[i]; return 0; }
static hr S setvol(buf* b, hr v) { b->vol = v; return 0; } static hr S setpan(buf* b, hr v) { b->pan = v; return 0; }
static hr S setfreq(buf* b, u v) { EnterCriticalSection(g_lock); u q = pos(b); b->p0 = q; b->t0 = GetTickCount(); b->freq = v; LeaveCriticalSection(g_lock); return 0; }
static hr S stop(buf* b) { EnterCriticalSection(g_lock); u q = pos(b); b->p0 = q; if (b->on) for (int i = 0; i < b->nn; i++) if (b->n[i].at == ~0u) SetEvent(b->n[i].ev); b->on = 0; LeaveCriticalSection(g_lock); return 0; }
static hr S unlock(buf* b, void* p, u n, void* q, u m) { return 0; } static hr S ok1(void* o) { return 0; }
static hr S z2(void* o, u* a) { for (int i = 0; i < 1; i++) a[i] = 0; return 0; } static hr S zv(void* o, u* a) { a[0] = a[1] = a[2] = 0; return 0; }
static hr S zz(void* o, u* a, u* b) { *a = *b = 0; return 0; } static hr S or_(void* o, float* a, float* b) { a[0] = a[1] = 0; a[2] = 1; b[0] = b[2] = 0; b[1] = 1; return 0; }
static hr S all3(void* o, u* p) { for (u i = 1; i < p[0] / 4; i++) p[i] = 0; return 0; } static hr S one(void* o, float* f) { *f = 1; return 0; } static hr S big(void* o, float* f) { *f = 1e9f; return 0; }
static hr S o2(void* o, u a) { return 0; } static hr S o3(void* o, u a, u b) { return 0; } static hr S o5(void* o, u a, u b, u c, u d) { return 0; } static hr S o8(void* o, u a, u b, u c, u d, u e, u f, u g) { return 0; }
static hr S setnotes(void* o, u n, const note* p) { buf* b = OF(o, 3); if (n > 64) n = 64; EnterCriticalSection(g_lock); for (u i = 0; i < n; i++) b->n[i] = p[i]; b->nn = n; b->seen = pos(b); LeaveCriticalSection(g_lock); return 0; }
static void* vt0[] = { q0, a0, r0, caps, getpos, getfmt, getvol, getpan, getfreq, status, init2, lock, play, setpos, setfmt, setvol, setpan, setfreq, stop, unlock, ok1 };
/* IDirectSound3DBuffer: GetAllParameters GetConeAngles GetConeOrientation GetConeOutsideVolume GetMaxDistance GetMinDistance GetMode GetPosition GetVelocity, then the setters */
static void* vt1[] = { q1, a1, r1, all3, zz, zv, z2, big, one, z2, zv, zv, o3, (void*)0, (void*)0, o3, o3, o3, o3, (void*)0, (void*)0 };
static hr S cone3(void* o, u a, u b, u c) { return 0; }
/* IDirectSound3DListener: GetAllParameters GetDistanceFactor GetDopplerFactor GetOrientation GetPosition GetRolloffFactor GetVelocity, setters, CommitDeferredSettings */
static void* vt2[] = { q2, a2, r2, all3, one, one, or_, zv, one, zv, o3, o3, o3, o8, o5, o3, o5, ok1 };
static void* vt3[] = { q3, a3, r3, setnotes };
typedef struct { void** vt; int ref; } ds;
static hr S dqi(ds* d, const u* id, void** out) { if (id[0] == 0x279AFA83 || !id[0]) { d->ref++; *out = d; return 0; } *out = 0; return 0x80004002; }
static u S dadd(ds* d) { return ++d->ref; } static u S drel(ds* d) { return --d->ref; }
static buf* newbuf(void) { buf* b = zalloc(sizeof *b); b->vt = vt0; b->v3 = vt1; b->vl = vt2; b->vn = vt3; b->ref = 1; EnterCriticalSection(g_lock); b->next = g_all; g_all = b; LeaveCriticalSection(g_lock); return b; }
static hr S create(ds* d, const desc* k, void** out, void* outer) {
    buf* b = newbuf(); b->flags = k->flags;
    if (k->f) setfmt(b, k->f); else b->f.tag = 1, b->f.ch = 2, b->f.rate = 44100, b->f.bytes = 176400, b->f.align = 4, b->f.bits = 16;
    b->size = k->flags & 1 ? 32768 : k->bytes; b->mem = zalloc(b->size + 16); b->memref = zalloc(4); *b->memref = 1; *out = b; return 0; }
static hr S dcaps(ds* d, u* c) { u n = c[0] / 4; for (u i = 1; i < n; i++) c[i] = 0; if (n > 1) c[1] = 0xF5F; if (n > 2) c[2] = 100, c[3] = 200000, c[4] = 1; if (n > 14) for (int i = 5; i < 14; i++) c[i] = 0; return 0; }
static hr S dup(ds* d, buf* s, void** out) { buf* b = newbuf(); b->flags = s->flags; b->f = s->f; b->size = s->size; b->mem = s->mem; b->memref = s->memref; ++*b->memref; b->vol = s->vol; b->pan = s->pan; b->freq = s->freq; *out = b; return 0; }
static hr S spk(ds* d, u* v) { *v = 4; return 0; }
static void* vtd[] = { dqi, dadd, drel, create, dcaps, dup, o3, ok1, spk, o2, o2 };
hr S DirectSoundCreate(const void* dev, void** out, void* outer) {
    if (!g_ready) { u t; InitializeCriticalSection(g_lock); g_ready = 1; vt1[13] = cone3; vt1[14] = o5; vt1[19] = o5; vt1[20] = o5; CreateThread(0, 0, ticker, 0, 0, &t); }
    ds* d = zalloc(sizeof *d); d->vt = vtd; d->ref = 1; *out = d; return 0; }
hr S DirectSoundEnumerateA(int (S* f)(void*, const char*, const char*, void*), void* ctx) { f(0, "silent", "", ctx); return 0; }
int S DllMain(void* a, u b, void* c) { return 1; }
void* __cdecl memset(void* p, int v, u n) { b8* q = p; while (n--) *q++ = (b8)v; return p; }
void* __cdecl memcpy(void* p, const void* s, u n) { b8* q = p; const b8* r = s; while (n--) *q++ = *r++; return p; }
int _fltused;
