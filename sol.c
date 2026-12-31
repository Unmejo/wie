// sol.c - WIPI-C "so-loader" probe for LGT binary.mod (ELF32 ARM, imports MC_*/dlib_*/wipic_*).
//
// Two builds from this one file:
//   native  (armhf, runs on the R36S):   guest pointers are real pointers, guest code runs on the CPU directly.
//   harness (x86_64, SOL_HARNESS):       a tiny ARMv5 interpreter runs the same module so the loader and the
//                                        host functions can be tested without an ARM device.
#define _GNU_SOURCE
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <errno.h>
#include <time.h>
#include <fcntl.h>
#include <unistd.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/mman.h>

typedef uint32_t u32;
typedef int32_t s32;
typedef uint8_t u8;
typedef uint16_t u16;
typedef uint64_t u64;
typedef int64_t s64;

#define SCREEN_W 240
#define SCREEN_H 400

#ifdef SOL_HARNESS
static u8 *g_mem;
#define MEM_SIZE (128u << 20)
#define GP(a) ((void *)(g_mem + (u32)(a)))
#define HP(p) ((u32)((u8 *)(p) - g_mem))
#else
#define GP(a) ((void *)(uintptr_t)(u32)(a))
#define HP(p) ((u32)(uintptr_t)(p))
#endif

static FILE *g_log;
static int g_verbose = 1;
static long g_call_count;
#define LOG(...) do { if (g_log) { fprintf(g_log, __VA_ARGS__); fputc('\n', g_log); fflush(g_log);} } while (0)

static u32 rd32(u32 a) { u32 v; memcpy(&v, GP(a), 4); return v; }
static void wr32(u32 a, u32 v) { memcpy(GP(a), &v, 4); }
static u16 rd16(u32 a) { u16 v; memcpy(&v, GP(a), 2); return v; }
static void wr16(u32 a, u16 v) { memcpy(GP(a), &v, 2); }

// ------------------------------------------------------------------------------------------------------------
// guest heap
// ------------------------------------------------------------------------------------------------------------
#ifdef SOL_HARNESS
static u32 g_heap_next, g_heap_end;
static u32 gcalloc(u32 n) {
    n = (n + 15) & ~15u;
    if (!n) n = 16;
    if (g_heap_next + n > g_heap_end) return 0;
    u32 a = g_heap_next;
    g_heap_next += n;
    memset(GP(a), 0, n);
    return a;
}
static void gfree(u32 a) { (void)a; }
#else
static u32 gcalloc(u32 n) { return HP(calloc(1, n ? n : 1)); }
static void gfree(u32 a) { free(GP(a)); }
#endif
static u32 g_alloc_total;

// ------------------------------------------------------------------------------------------------------------
// ELF loader
// ------------------------------------------------------------------------------------------------------------
typedef struct { u32 off, vaddr, filesz, memsz, flags; } Seg;
static u32 g_base;     // guest address where the image (vaddr 0) lives
static u32 g_image_size;
static u32 g_entry;
static u32 g_sym_start, g_sym_clet[6];

typedef struct { const char *name; u32 value; } Export;
static Export g_exports[4096];
static int g_nexports;

static u32 find_export(const char *n) {
    for (int i = 0; i < g_nexports; i++) if (!strcmp(g_exports[i].name, n)) return g_exports[i].value;
    return 0;
}

// import table ----------------------------------------------------------------------------------------------
typedef u32 (*ImpFn)(u32, u32, u32, u32, u32, u32, u32, u32, u32, u32);
typedef struct { const char *name; ImpFn fn; u32 addr; long calls; } Import;
static Import g_imports[256];
static int g_nimports;
#define IMP_BASE_ADDR 0xE0000000u  // harness: trap addresses


#define IMP(name) static u32 imp_##name(u32 a0, u32 a1, u32 a2, u32 a3, u32 s0, u32 s1, u32 s2, u32 s3, u32 s4, u32 s5)
#define UNUSED (void)a0; (void)a1; (void)a2; (void)a3; (void)s0; (void)s1; (void)s2; (void)s3; (void)s4; (void)s5
#define TRACE(fmt, ...) do { g_call_count++; if (g_verbose && g_call_count < 200000) LOG("  [%ld] " fmt, g_call_count, ##__VA_ARGS__); } while (0)

static const char *gstr(u32 a) { return a ? (const char *)GP(a) : "(null)"; }

static int load_elf(const u8 *d, size_t n, u32 base_hint);

// ------------------------------------------------------------------------------------------------------------
// graphics (RGB565 only)
// ------------------------------------------------------------------------------------------------------------
typedef struct { u32 width, height, bpl, bpp, buf; } GFB;      // layout of WIPICFramebuffer in wie-wipi-c
typedef struct { u32 mask, cx, cy, cw, ch, fg, bg, trans, alpha, pixop, p1, font, style, xor_, ox, oy, outline; } GCtx;
typedef struct { u32 key; GCtx c; } GCEntry;
static GCEntry g_gc[512];
static int g_ngc;
static u32 g_screen_fb;       // guest address of the screen GFB
static GCtx g_default_gc = {0, 0, 0, 0, 0, 0, 0, 0, 255};
static int g_flush_count;
static const char *g_frame_dir = ".";

static GCtx *gc_get(u32 key) {
    for (int i = 0; i < g_ngc; i++) if (g_gc[i].key == key) return &g_gc[i].c;
    if (!key || g_ngc >= 512) return &g_default_gc;
    g_gc[g_ngc].key = key;
    g_gc[g_ngc].c = g_default_gc;
    return &g_gc[g_ngc++].c;
}

static u32 new_fb(u32 w, u32 h) {
    u32 fb = gcalloc(sizeof(GFB));
    u32 px = gcalloc(w * h * 2 + 16);
    if (!fb || !px) return 0;
    GFB *f = GP(fb);
    f->width = w; f->height = h; f->bpl = w * 2; f->bpp = 16; f->buf = px;
    return fb;
}

static GFB *FBP(u32 a) { return GP(a ? a : g_screen_fb); }
static u16 *fb_px(GFB *f, int x, int y) { return (u16 *)GP(f->buf + (u32)y * f->bpl + (u32)x * 2); }

static void put_px(GFB *f, GCtx *c, int x, int y, u16 col) {
    x += (int)c->ox; y += (int)c->oy;
    if (x < 0 || y < 0 || x >= (int)f->width || y >= (int)f->height) return;
    if (c->mask & 1) {   // clip
        if (x < (int)c->cx || y < (int)c->cy || x >= (int)(c->cx + c->cw) || y >= (int)(c->cy + c->ch)) return;
    }
    *fb_px(f, x, y) = col;
}

static void write_bmp(GFB *f, const char *path) {
    FILE *o = fopen(path, "wb");
    if (!o) return;
    u32 w = f->width, h = f->height, row = (w * 3 + 3) & ~3u, size = 54 + row * h;
    u8 hd[54] = {'B', 'M'};
    memcpy(hd + 2, &size, 4);
    u32 off = 54, dib = 40, planes_bpp = 1 | (24 << 16);
    memcpy(hd + 10, &off, 4); memcpy(hd + 14, &dib, 4);
    memcpy(hd + 18, &w, 4); memcpy(hd + 22, &h, 4); memcpy(hd + 26, &planes_bpp, 4);
    fwrite(hd, 1, 54, o);
    u8 *line = calloc(1, row);
    for (int y = (int)h - 1; y >= 0; y--) {
        for (u32 x = 0; x < w; x++) {
            u16 p = *fb_px(f, (int)x, y);
            u8 r = (p >> 11) & 31, g = (p >> 5) & 63, b = p & 31;
            line[x * 3 + 0] = (u8)((b << 3) | (b >> 2));
            line[x * 3 + 1] = (u8)((g << 2) | (g >> 4));
            line[x * 3 + 2] = (u8)((r << 3) | (r >> 2));
        }
        fwrite(line, 1, row, o);
    }
    free(line);
    fclose(o);
}

// ------------------------------------------------------------------------------------------------------------
// timers & resources
// ------------------------------------------------------------------------------------------------------------
typedef struct { u32 timer, cb, param; u64 due; int active; } Timer;
static Timer g_timers[32];
static u64 g_t0_ms;
static const char *g_res_dir = "res";

static u64 now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (u64)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static int g_exit_requested;

// sprintf ------------------------------------------------------------------------------------------------------
static int gformat(char *out, int cap, const char *fmt, const u32 *args, int nargs) {
    int o = 0, ai = 0;
#define PUT(ch) do { if (o < cap - 1) out[o] = (ch); o++; } while (0)
    for (const char *p = fmt; *p; p++) {
        if (*p != '%') { PUT(*p); continue; }
        p++;
        char flags[8] = {0}; int nf = 0, width = 0, prec = -1;
        while (*p == '-' || *p == '0' || *p == '+' || *p == ' ' || *p == '#') { if (nf < 7) flags[nf++] = *p; p++; }
        if (*p == '*') { width = (int)(ai < nargs ? args[ai++] : 0); p++; } else while (*p >= '0' && *p <= '9') width = width * 10 + (*p++ - '0');
        if (*p == '.') { p++; prec = 0; while (*p >= '0' && *p <= '9') prec = prec * 10 + (*p++ - '0'); }
        while (*p == 'l' || *p == 'h') p++;
        char tmp[64]; int len = 0; const char *s = tmp;
        u32 v = ai < nargs ? args[ai] : 0;
        switch (*p) {
        case 'd': case 'i': ai++; len = snprintf(tmp, sizeof tmp, "%d", (int)v); break;
        case 'u': ai++; len = snprintf(tmp, sizeof tmp, "%u", v); break;
        case 'x': ai++; len = snprintf(tmp, sizeof tmp, "%x", v); break;
        case 'X': ai++; len = snprintf(tmp, sizeof tmp, "%X", v); break;
        case 'c': ai++; tmp[0] = (char)v; len = 1; break;
        case 's': ai++; s = v ? (const char *)GP(v) : "(null)"; len = (int)strlen(s); if (prec >= 0 && len > prec) len = prec; break;
        case '%': PUT('%'); continue;
        case 0: p--; continue;
        default: PUT('%'); PUT(*p); continue;
        }
        int left = strchr(flags, '-') != NULL, zero = strchr(flags, '0') != NULL && !left && *p != 's';
        int pad = width > len ? width - len : 0;
        if (!left) for (int i = 0; i < pad; i++) PUT(zero ? '0' : ' ');
        for (int i = 0; i < len; i++) PUT(s[i]);
        if (left) for (int i = 0; i < pad; i++) PUT(' ');
    }
    if (cap > 0) out[o < cap ? o : cap - 1] = 0;
    return o;
}

// ------------------------------------------------------------------------------------------------------------
// host functions (the imports of binary.mod)
// ------------------------------------------------------------------------------------------------------------
IMP(dlet_set_property) { UNUSED; TRACE("dlet_set_property(%u, %u, %u)", a0, a1, a2); return 0; }
IMP(wipic_event_handler) { UNUSED; TRACE("wipic_event_handler(%#x, %#x)", a0, a1); return 0; }
IMP(wipic_get_frame_width) { UNUSED; return SCREEN_W; }
IMP(wipic_get_frame_height) { UNUSED; return SCREEN_H; }
IMP(wipic_get_frame_bpp) { UNUSED; return 16; }
IMP(wipic_get_frame_pointer) { UNUSED; TRACE("wipic_get_frame_pointer()"); return ((GFB *)GP(g_screen_fb))->buf; }

IMP(dlib_memset) { UNUSED; memset(GP(a0), (int)a1, a2); return a0; }
IMP(dlib_memcpy) { UNUSED; memmove(GP(a0), GP(a1), a2); return a0; }
IMP(memcpy) { UNUSED; memmove(GP(a0), GP(a1), a2); return a0; }
IMP(dlib_strcpy) { UNUSED; strcpy(GP(a0), GP(a1)); return a0; }
IMP(dlib_strncpy) { UNUSED; strncpy(GP(a0), GP(a1), a2); return a0; }
IMP(dlib_strlen) { UNUSED; return (u32)strlen(GP(a0)); }
IMP(dlib_strcmp) { UNUSED; return (u32)strcmp(GP(a0), GP(a1)); }
IMP(dlib_strncmp) { UNUSED; return (u32)strncmp(GP(a0), GP(a1), a2); }
IMP(dlib_strstr) { UNUSED; char *r = strstr(GP(a0), GP(a1)); return r ? HP(r) : 0; }
IMP(dlib_atoi) { UNUSED; return (u32)atoi(GP(a0)); }
IMP(sprintf) { UNUSED; u32 args[8] = {a2, a3, s0, s1, s2, s3, s4, s5}; return (u32)gformat(GP(a0), 0x7fffffff, gstr(a1), args, 8); }
IMP(MC_knlSprintk) { UNUSED; u32 args[8] = {a2, a3, s0, s1, s2, s3, s4, s5}; return (u32)gformat(GP(a0), 0x7fffffff, gstr(a1), args, 8); }
IMP(MC_knlPrintk) { UNUSED; char b[512]; u32 args[8] = {a1, a2, a3, s0, s1, s2, s3, s4}; gformat(b, sizeof b, gstr(a0), args, 8); LOG("  printk: %s", b); return 0; }
IMP(MC_utilHtons) { UNUSED; return ((a0 & 0xff) << 8) | ((a0 >> 8) & 0xff); }
IMP(MC_utilInetAddrInt) { UNUSED; TRACE("MC_utilInetAddrInt(%s)", gstr(a0)); return 0; }

IMP(MC_knlCalloc) { UNUSED; u32 p = gcalloc(a0); g_alloc_total += a0; if (!p) LOG("  !! MC_knlCalloc(%u) failed", a0); return p; }
IMP(MC_knlFree) { UNUSED; if (a0) gfree(a0); return 0; }
IMP(MC_knlGetTotalMemory) { UNUSED; return 24u << 20; }
IMP(MC_knlGetFreeMemory) { UNUSED; return 16u << 20; }
IMP(MC_knlCurrentTime) { UNUSED; return (u32)(now_ms() - g_t0_ms); }
IMP(MC_knlExit) { UNUSED; LOG("  MC_knlExit(%d)", (int)a0); g_exit_requested = 1; return 0; }
IMP(MC_knlGetSystemProperty) {
    UNUSED;
    const char *id = gstr(a0), *v = "0";
    if (!strcmp(id, "PHONEMODEL")) v = "Emulator";
    else if (!strcmp(id, "BATTERYLEVEL")) v = "100";
    else if (!strcmp(id, "RSSILEVEL")) v = "30";
    TRACE("MC_knlGetSystemProperty(%s, %#x, %u) -> %s", id, a1, a2, v);
    if (a1 && a2) { strncpy(GP(a1), v, a2); ((char *)GP(a1))[a2 - 1] = 0; }
    return (u32)strlen(v);
}
IMP(MC_knlDefTimer) {
    UNUSED;
    TRACE("MC_knlDefTimer(%#x, %#x)", a0, a1);
    for (int i = 0; i < 32; i++) if (g_timers[i].timer == a0) { g_timers[i].cb = a1; g_timers[i].active = 0; return 0; }
    for (int i = 0; i < 32; i++) if (!g_timers[i].timer) { g_timers[i].timer = a0; g_timers[i].cb = a1; return 0; }
    return (u32)-1;
}
IMP(MC_knlSetTimer) {
    // EABI: (timer*, int64 ms, param): r1 is padding, ms = r2:r3, param on the stack. (observed: a1 == stale callback value, a2 == 50)
    UNUSED;
    TRACE("MC_knlSetTimer(%#x, ms %u, param %u)", a0, a2, s0);
    for (int i = 0; i < 32; i++) if (g_timers[i].timer == a0) {
        g_timers[i].param = s0; g_timers[i].due = now_ms() + a2; g_timers[i].active = 1; return 0;
    }
    return (u32)-1;
}
IMP(MC_knlUnsetTimer) {
    UNUSED;
    TRACE("MC_knlUnsetTimer(%#x)", a0);
    for (int i = 0; i < 32; i++) if (g_timers[i].timer == a0) g_timers[i].active = 0;
    return 0;
}

static u32 g_res_ids[512];
static int g_nres;
IMP(MC_knlGetResourceID) {
    UNUSED;
    char path[512];
    const char *name = gstr(a0);
    snprintf(path, sizeof path, "%s/%s", g_res_dir, name[0] == '/' ? name + 1 : name);
    struct stat st;
    if (stat(path, &st) != 0) {
        TRACE("MC_knlGetResourceID(%s) -> not found", name);
        if (a1) wr32(a1, 0);
        return (u32)-1;
    }
    u32 id = gcalloc((u32)strlen(path) + 1);
    strcpy(GP(id), path);
    if (a1) wr32(a1, (u32)st.st_size);
    TRACE("MC_knlGetResourceID(%s) -> id %#x size %u", name, id, (u32)st.st_size);
    (void)g_res_ids; (void)g_nres;
    return id;
}
IMP(MC_knlGetResource) {
    UNUSED;
    if ((s32)a0 <= 0) return (u32)-1;
    FILE *f = fopen(GP(a0), "rb");
    if (!f) return (u32)-1;
    size_t n = fread(GP(a1), 1, a2, f);
    fclose(f);
    TRACE("MC_knlGetResource(%s, %#x, %u) -> %u", (char *)GP(a0), a1, a2, (u32)n);
    return (u32)n;
}

// graphics ------------------------------------------------------------------------------------------------------
IMP(MC_grpGetScreenFrameBuffer) { UNUSED; TRACE("MC_grpGetScreenFrameBuffer()"); return g_screen_fb; }
IMP(MC_grpCreateOffScreenFrameBuffer) { UNUSED; u32 fb = new_fb(a0, a1); TRACE("MC_grpCreateOffScreenFrameBuffer(%u, %u) -> %#x", a0, a1, fb); return fb; }
IMP(MC_grpDestroyOffScreenFrameBuffer) { UNUSED; TRACE("MC_grpDestroyOffScreenFrameBuffer(%#x)", a0); return 0; }
IMP(MC_grpInitContext) { UNUSED; GCtx *c = gc_get(a0); *c = g_default_gc; return 0; }
IMP(MC_grpSetContext) {
    UNUSED;
    GCtx *c = gc_get(a0);
    switch (a1) {
    case 0: if (!a2) c->mask &= ~1u; else { c->cx = rd32(a2); c->cy = rd32(a2 + 4); c->cw = rd32(a2 + 8); c->ch = rd32(a2 + 12); c->mask |= 1; } break;
    case 1: c->fg = a2; break;
    case 2: c->bg = a2; break;
    case 3: c->trans = a2; break;
    case 4: c->alpha = a2; break;
    case 7: c->font = a2; break;
    case 10: c->ox = rd32(a2); c->oy = rd32(a2 + 4); break;
    default: break;
    }
    TRACE("MC_grpSetContext(%#x, %u, %#x)", a0, a1, a2);
    return 0;
}
IMP(MC_grpGetPixelFromRGB) { UNUSED; return ((a0 >> 3) << 11) | ((a1 >> 2) << 5) | (a2 >> 3); }
#include "sol_rest.inc"
