// (included from sol.c)

static void fill_rect_px(GFB *f, GCtx *c, int x, int y, int w, int h, u16 col) {
    if (w <= 0 || h <= 0) return;
    for (int j = 0; j < h; j++) for (int i = 0; i < w; i++) put_px(f, c, x + i, y + j, col);
}

IMP(MC_grpFillRect) {   // (fb, x, y, w, h, gc)
    UNUSED;
    GCtx *c = gc_get(s1);
    TRACE("MC_grpFillRect(%#x, %d, %d, %d, %d, gc %#x fg %#x)", a0, (int)a1, (int)a2, (int)a3, (int)s0, s1, c->fg);
    fill_rect_px(FBP(a0), c, (int)a1, (int)a2, (int)a3, (int)s0, (u16)c->fg);
    return 0;
}
IMP(MC_grpPutPixel) { UNUSED; GCtx *c = gc_get(a3); put_px(GP(a0), c, (int)a1, (int)a2, (u16)c->fg); return 0; }
IMP(MC_grpDrawLine) {   // (fb, x1, y1, x2, y2, gc)
    UNUSED;
    GCtx *c = gc_get(s1);
    int x1 = (int)a1, y1 = (int)a2, x2 = (int)a3, y2 = (int)s0;
    int dx = abs(x2 - x1), sx = x1 < x2 ? 1 : -1, dy = -abs(y2 - y1), sy = y1 < y2 ? 1 : -1, err = dx + dy;
    for (int guard = 0; guard < 4096; guard++) {
        put_px(GP(a0), c, x1, y1, (u16)c->fg);
        if (x1 == x2 && y1 == y2) break;
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x1 += sx; }
        if (e2 <= dx) { err += dx; y1 += sy; }
    }
    return 0;
}
IMP(MC_grpDrawArc) { UNUSED; TRACE("MC_grpDrawArc (ignored)"); return 0; }

static void copy_px(GFB *dst, GCtx *c, int dx, int dy, int w, int h, GFB *src, int sx, int sy) {
    for (int j = 0; j < h; j++) for (int i = 0; i < w; i++) {
        int px = sx + i, py = sy + j;
        if (px < 0 || py < 0 || px >= (int)src->width || py >= (int)src->height) continue;
        put_px(dst, c, dx + i, dy + j, *fb_px(src, px, py));
    }
}
IMP(MC_grpCopyArea) {   // (dst, dx, dy, w, h, x, y, gc)
    UNUSED;
    TRACE("MC_grpCopyArea(%#x, %d,%d,%d,%d, %d,%d)", a0, (int)a1, (int)a2, (int)a3, (int)s0, (int)s1, (int)s2);
    GFB *f = GP(a0);
    u32 tmp = new_fb(f->width, f->height);
    memcpy(GP(((GFB *)GP(tmp))->buf), GP(f->buf), f->bpl * f->height);
    copy_px(f, gc_get(s3), (int)a1, (int)a2, (int)a3, (int)s0, GP(tmp), (int)s1, (int)s2);
    gfree(((GFB *)GP(tmp))->buf); gfree(tmp);
    return 0;
}
IMP(MC_grpCopyFrameBuffer) {   // (dst, dx, dy, w, h, src, sx, sy, gc)
    UNUSED;
    TRACE("MC_grpCopyFrameBuffer(%#x, %d,%d,%d,%d, src %#x, %d,%d)", a0, (int)a1, (int)a2, (int)a3, (int)s0, s1, (int)s2, (int)s3);
    copy_px(GP(a0), gc_get(s4), (int)a1, (int)a2, (int)a3, (int)s0, GP(s1), (int)s2, (int)s3);
    return 0;
}

typedef struct { u32 img, mask; } GImg;   // our own image object (the game only passes it back to us)
IMP(MC_grpCreateImage) {   // (ptr_image, data, offset, len)
    UNUSED;
    const u8 *d = (const u8 *)GP(a1) + a2;
    TRACE("MC_grpCreateImage(%#x, %#x, %u, %u) head %02x %02x %02x %02x %02x %02x %02x %02x", a0, a1, a2, a3, d[0], d[1], d[2], d[3], d[4], d[5], d[6], d[7]);
    u32 w = 16, h = 16, fb = 0;
    if (d[0] == 'B' && d[1] == 'M' && a3 > 54) {   // uncompressed 24/32 bit BMP
        u32 off = d[10] | d[11] << 8 | d[12] << 16 | (u32)d[13] << 24;
        s32 bw = (s32)(d[18] | d[19] << 8 | d[20] << 16 | (u32)d[21] << 24), bh = (s32)(d[22] | d[23] << 8 | d[24] << 16 | (u32)d[25] << 24);
        int bpp = d[28], top = bh < 0;
        if (bh < 0) bh = -bh;
        if ((bpp == 24 || bpp == 32) && bw > 0 && bh > 0 && bw < 2048 && bh < 2048) {
            fb = new_fb((u32)bw, (u32)bh);
            u32 row = (((u32)bw * (u32)bpp / 8) + 3) & ~3u;
            for (int y = 0; y < bh; y++) for (int x = 0; x < bw; x++) {
                const u8 *p = d + off + (u32)(top ? y : bh - 1 - y) * row + (u32)x * (u32)bpp / 8;
                *fb_px(GP(fb), x, y) = (u16)(((p[2] >> 3) << 11) | ((p[1] >> 2) << 5) | (p[0] >> 3));
            }
            w = (u32)bw; h = (u32)bh;
        }
    }
    if (!fb) {
        LOG("  !! image format not decoded yet; using a %ux%u placeholder", w, h);
        fb = new_fb(w, h);
        for (u32 y = 0; y < h; y++) for (u32 x = 0; x < w; x++) *fb_px(GP(fb), (int)x, (int)y) = ((x ^ y) & 4) ? 0xf81f : 0x4208;
    }
    u32 obj = gcalloc(sizeof(GImg));
    ((GImg *)GP(obj))->img = fb;
    wr32(a0, obj);
    return 1;   // MC_GRP_IMAGE_DONE
}
IMP(MC_grpDestroyImage) { UNUSED; return 0; }
IMP(MC_grpGetImageFrameBuffer) { UNUSED; return a0 ? ((GImg *)GP(a0))->img : 0; }
IMP(MC_grpGetImageProperty) {
    UNUSED;
    if (!a0) return 0;
    GFB *f = GP(((GImg *)GP(a0))->img);
    return a1 == 4 ? f->width : a1 == 5 ? f->height : 0;
}
IMP(MC_grpDrawImage) {   // (fb, dx, dy, w, h, image, sx, sy, gc)
    UNUSED;
    TRACE("MC_grpDrawImage(%#x, %d,%d,%d,%d, img %#x, %d,%d)", a0, (int)a1, (int)a2, (int)a3, (int)s0, s1, (int)s2, (int)s3);
    if (!s1) return 0;
    copy_px(GP(a0), gc_get(s4), (int)a1, (int)a2, (int)a3, (int)s0, GP(((GImg *)GP(s1))->img), (int)s2, (int)s3);
    return 0;
}
IMP(MC_grpGetFont) { UNUSED; return 1; }
IMP(MC_grpGetFontHeight) { UNUSED; return 12; }
IMP(MC_grpGetStringWidth) { UNUSED; u32 n = (s32)a2 < 0 ? (u32)strlen(GP(a1)) : a2; return n * 6; }
IMP(MC_grpDrawString) {   // (fb, x, y, str, len, gc)
    UNUSED;
    GCtx *c = gc_get(s1);
    const char *t = GP(a3);
    u32 n = (s32)s0 < 0 ? (u32)strlen(t) : s0;
    TRACE("MC_grpDrawString(%#x, %d,%d, \"%.*s\")", a0, (int)a1, (int)a2, (int)(n > 40 ? 40 : n), t);
    for (u32 i = 0; i < n; i++) if ((u8)t[i] > ' ') fill_rect_px(GP(a0), c, (int)a1 + (int)i * 6, (int)a2 - 9, 4, 9, (u16)c->fg);
    return 0;
}
IMP(MC_grpFlushLcd) {   // (i, fb, x, y, w, h)
    UNUSED;
    g_flush_count++;
    GFB *f = GP(a1 ? a1 : g_screen_fb);
    if (g_flush_count <= 8 || g_flush_count % 120 == 0) {
        char path[512];
        snprintf(path, sizeof path, "%s/frame_%04d.bmp", g_frame_dir, g_flush_count);
        write_bmp(f, path);
        LOG("  flush #%d -> %s", g_flush_count, path);
    }
    return 0;
}

// file system: no save data yet (report "does not exist") ------------------------------------------------------
static const char *g_save_dir = "save";
static void save_path(char *out, size_t n, const char *name) { snprintf(out, n, "%s/%s", g_save_dir, name[0] == '/' ? name + 1 : name); }
IMP(MC_fsOpen) {   // (name, mode, access); modes seen: 1 read, 8 create+write
    UNUSED;
    char p[512]; save_path(p, sizeof p, gstr(a0));
    int fl = (a1 & 8) ? (O_RDWR | O_CREAT) : (a1 & 4) ? (O_WRONLY | O_CREAT | O_TRUNC) : (a1 & 2) ? (O_WRONLY | O_CREAT) : O_RDONLY;
    int fd = open(p, fl, 0644);
    TRACE("MC_fsOpen(%s, %d, %d) -> %d", gstr(a0), (int)a1, (int)a2, fd);
    return (u32)fd;
}
IMP(MC_fsFileAttribute) { UNUSED; char p[512]; struct stat st; save_path(p, sizeof p, gstr(a0)); u32 r = stat(p, &st) ? (u32)-1 : (u32)st.st_size; TRACE("MC_fsFileAttribute(%s) -> %d", gstr(a0), (int)r); return r; }
IMP(MC_fsRead) { UNUSED; ssize_t n = read((int)a0, GP(a1), a2); TRACE("MC_fsRead(%d, %u) -> %d", (int)a0, a2, (int)n); return (u32)n; }
IMP(MC_fsWrite) { UNUSED; ssize_t n = write((int)a0, GP(a1), a2); TRACE("MC_fsWrite(%d, %u) -> %d", (int)a0, a2, (int)n); return (u32)n; }
IMP(MC_fsClose) { UNUSED; TRACE("MC_fsClose(%d)", (int)a0); return (u32)close((int)a0); }
IMP(MC_fsAvailable) { UNUSED; struct stat st; off_t pos = lseek((int)a0, 0, SEEK_CUR); if (fstat((int)a0, &st) || pos < 0) return 0; return (u32)(st.st_size - pos); }
// sound / net / misc: accepted and ignored ---------------------------------------------------------------------
IMP(MC_mdaClipCreate) { UNUSED; u32 h = gcalloc(16); TRACE("MC_mdaClipCreate(%s, %u) -> %#x", gstr(a0), a1, h); return h; }
IMP(MC_mdaClipPutData) { UNUSED; return 0; }
IMP(MC_mdaClipAllocPlayer) { UNUSED; return 0; }
IMP(MC_mdaClipFreePlayer) { UNUSED; return 0; }
IMP(MC_mdaClipClearData) { UNUSED; return 0; }
IMP(MC_mdaClipFree) { UNUSED; return 0; }
IMP(MC_mdaSetVolume) { UNUSED; return 0; }
IMP(MC_mdaPlay) { UNUSED; TRACE("MC_mdaPlay(%#x, %u)", a0, a1); return 0; }
IMP(MC_mdaStop) { UNUSED; return 0; }
IMP(MC_mdaVibrator) { UNUSED; return 0; }
IMP(MC_miscBackLight) { UNUSED; return 0; }
IMP(MC_netSetReadCB) { UNUSED; return 0; }
IMP(MC_netSetWriteCB) { UNUSED; return 0; }
IMP(MC_netConnect) { UNUSED; TRACE("MC_netConnect -> -1"); return (u32)-1; }
IMP(MC_netSocketConnect) { UNUSED; TRACE("MC_netSocketConnect -> -1"); return (u32)-1; }
IMP(MC_netSocketRead) { UNUSED; return (u32)-1; }
IMP(MC_netSocketWrite) { UNUSED; return (u32)-1; }
IMP(MC_netSocketClose) { UNUSED; return (u32)-1; }
IMP(MC_netClose) { UNUSED; return (u32)-1; }
IMP(MC_netBillSocket) { UNUSED; return (u32)-1; }

// unknown imports get a logging stub ---------------------------------------------------------------------------
static const char *g_unk_names[64];
static int g_nunk;
#define UNK(n) IMP(unk##n) { UNUSED; LOG("  !! unimplemented import %s", g_unk_names[n]); return 0; }
UNK(0) UNK(1) UNK(2) UNK(3) UNK(4) UNK(5) UNK(6) UNK(7) UNK(8) UNK(9) UNK(10) UNK(11) UNK(12) UNK(13) UNK(14) UNK(15)
static ImpFn g_unk_fns[16] = {imp_unk0, imp_unk1, imp_unk2, imp_unk3, imp_unk4, imp_unk5, imp_unk6, imp_unk7,
                              imp_unk8, imp_unk9, imp_unk10, imp_unk11, imp_unk12, imp_unk13, imp_unk14, imp_unk15};

#define X(n) {#n, imp_##n}
static const struct { const char *name; ImpFn fn; } k_table[] = {
    X(dlet_set_property), X(wipic_event_handler), X(wipic_get_frame_width), X(wipic_get_frame_height), X(wipic_get_frame_bpp),
    X(wipic_get_frame_pointer), X(dlib_memset), X(dlib_memcpy), X(memcpy), X(dlib_strcpy), X(dlib_strncpy), X(dlib_strlen),
    X(dlib_strcmp), X(dlib_strncmp), X(dlib_strstr), X(dlib_atoi), X(sprintf), X(MC_knlSprintk), X(MC_knlPrintk), X(MC_utilHtons),
    X(MC_utilInetAddrInt), X(MC_knlCalloc), X(MC_knlFree), X(MC_knlGetTotalMemory), X(MC_knlGetFreeMemory), X(MC_knlCurrentTime),
    X(MC_knlExit), X(MC_knlGetSystemProperty), X(MC_knlDefTimer), X(MC_knlSetTimer), X(MC_knlUnsetTimer), X(MC_knlGetResourceID),
    X(MC_knlGetResource), X(MC_grpGetScreenFrameBuffer), X(MC_grpCreateOffScreenFrameBuffer), X(MC_grpDestroyOffScreenFrameBuffer),
    X(MC_grpInitContext), X(MC_grpSetContext), X(MC_grpGetPixelFromRGB), X(MC_grpFillRect), X(MC_grpPutPixel), X(MC_grpDrawLine),
    X(MC_grpDrawArc), X(MC_grpCopyArea), X(MC_grpCopyFrameBuffer), X(MC_grpCreateImage), X(MC_grpDestroyImage),
    X(MC_grpGetImageFrameBuffer), X(MC_grpGetImageProperty), X(MC_grpDrawImage), X(MC_grpGetFont), X(MC_grpGetFontHeight),
    X(MC_grpGetStringWidth), X(MC_grpDrawString), X(MC_grpFlushLcd), X(MC_fsOpen), X(MC_fsFileAttribute), X(MC_fsRead),
    X(MC_fsWrite), X(MC_fsClose), X(MC_fsAvailable), X(MC_mdaClipCreate), X(MC_mdaClipPutData), X(MC_mdaClipAllocPlayer),
    X(MC_mdaClipFreePlayer), X(MC_mdaClipClearData), X(MC_mdaClipFree), X(MC_mdaSetVolume), X(MC_mdaPlay), X(MC_mdaStop),
    X(MC_mdaVibrator), X(MC_miscBackLight), X(MC_netSetReadCB), X(MC_netSetWriteCB), X(MC_netConnect), X(MC_netSocketConnect),
    X(MC_netSocketRead), X(MC_netSocketWrite), X(MC_netSocketClose), X(MC_netClose), X(MC_netBillSocket),
};

#ifndef SOL_HARNESS
extern void __aeabi_idiv(void), __aeabi_idivmod(void), __aeabi_ldivmod(void), __aeabi_unwind_cpp_pr0(void), __aeabi_unwind_cpp_pr1(void);
#endif

static int import_index(const char *name) {
    for (int i = 0; i < g_nimports; i++) if (!strcmp(g_imports[i].name, name)) return i;
    if (g_nimports >= 256) return -1;
    Import *im = &g_imports[g_nimports];
    im->name = strdup(name);
    for (size_t k = 0; k < sizeof k_table / sizeof k_table[0]; k++) if (!strcmp(k_table[k].name, name)) im->fn = k_table[k].fn;
    if (!im->fn && g_nunk < 16) { g_unk_names[g_nunk] = im->name; im->fn = g_unk_fns[g_nunk++]; }
#ifdef SOL_HARNESS
    im->addr = IMP_BASE_ADDR + (u32)g_nimports * 4;
#else
    if (!strcmp(name, "__aeabi_idiv")) im->addr = HP(&__aeabi_idiv);
    else if (!strcmp(name, "__aeabi_idivmod")) im->addr = HP(&__aeabi_idivmod);
    else if (!strcmp(name, "__aeabi_ldivmod")) im->addr = HP(&__aeabi_ldivmod);
    else if (!strcmp(name, "__aeabi_unwind_cpp_pr0")) im->addr = HP(&__aeabi_unwind_cpp_pr0);
    else if (!strcmp(name, "__aeabi_unwind_cpp_pr1")) im->addr = HP(&__aeabi_unwind_cpp_pr1);
    else im->addr = HP(im->fn);
#endif
    if (!im->fn && strncmp(name, "__aeabi", 7)) LOG("!! no implementation for import %s", name);
    return g_nimports++;
}

// ------------------------------------------------------------------------------------------------------------
// ELF loading
// ------------------------------------------------------------------------------------------------------------
static int load_elf(const u8 *d, size_t n, u32 base_hint) {
    if (n < 52 || memcmp(d, "\x7f""ELF\1\1", 6) || d[18] != 40) { LOG("not an ELF32 ARM file"); return -1; }
    u32 phoff, phnum, phentsize;
    memcpy(&phoff, d + 28, 4); phentsize = d[42] | d[43] << 8; phnum = d[44] | d[45] << 8;
    memcpy(&g_entry, d + 24, 4);
    u32 maxaddr = 0, dynoff = 0;
    for (u32 i = 0; i < phnum; i++) {
        const u8 *p = d + phoff + i * phentsize;
        u32 type, off, va, fsz, msz; memcpy(&type, p, 4); memcpy(&off, p + 4, 4); memcpy(&va, p + 8, 4); memcpy(&fsz, p + 16, 4); memcpy(&msz, p + 20, 4);
        if (type == 1 && va + msz > maxaddr) maxaddr = va + msz;
        if (type == 2) dynoff = va;
    }
    g_image_size = (maxaddr + 0xfff) & ~0xfffu;
#ifdef SOL_HARNESS
    g_base = base_hint;
#else
    void *m = mmap(NULL, g_image_size, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (m == MAP_FAILED) { LOG("mmap failed: %s", strerror(errno)); return -1; }
    g_base = HP(m);
    (void)base_hint;
#endif
    LOG("image: base %#x size %#x entry %#x", g_base, g_image_size, g_base + g_entry);
    for (u32 i = 0; i < phnum; i++) {
        const u8 *p = d + phoff + i * phentsize;
        u32 type, off, va, fsz, msz; memcpy(&type, p, 4); memcpy(&off, p + 4, 4); memcpy(&va, p + 8, 4); memcpy(&fsz, p + 16, 4); memcpy(&msz, p + 20, 4);
        if (type != 1) continue;
        memset(GP(g_base + va), 0, msz);
        memcpy(GP(g_base + va), d + off, fsz);
    }
    // dynamic section
    u32 symtab = 0, strtab = 0, rel = 0, relsz = 0, jmprel = 0, pltrelsz = 0, hash = 0;
    for (u32 o = dynoff;; o += 8) {
        u32 tag = rd32(g_base + o), val = rd32(g_base + o + 4);
        if (!tag) break;
        switch (tag) { case 6: symtab = val; break; case 5: strtab = val; break; case 17: rel = val; break; case 18: relsz = val; break;
        case 23: jmprel = val; break; case 2: pltrelsz = val; break; case 4: hash = val; break; default: break; }
    }
    u32 nsyms = rd32(g_base + hash + 4);
    for (u32 i = 1; i < nsyms; i++) {
        u32 sa = g_base + symtab + i * 16;
        u32 nm = rd32(sa), val = rd32(sa + 4); u16 shndx = rd16(sa + 14);
        if (shndx != 0 && g_nexports < 4096) { g_exports[g_nexports].name = strdup((char *)GP(g_base + strtab + nm)); g_exports[g_nexports++].value = g_base + val; }
    }
    u32 nrel = 0;
    for (int pass = 0; pass < 2; pass++) {
        u32 ra = pass ? jmprel : rel, rs = pass ? pltrelsz : relsz;
        for (u32 o = 0; o < rs; o += 8) {
            u32 roff = rd32(g_base + ra + o), info = rd32(g_base + ra + o + 4);
            u32 type = info & 0xff, sym = info >> 8, where = g_base + roff;
            if (type == 23) { wr32(where, rd32(where) + g_base); nrel++; }
            else if (type == 22 || type == 21 || type == 2) {
                u32 sa = g_base + symtab + sym * 16;
                const char *name = (const char *)GP(g_base + strtab + rd32(sa));
                u32 v;
                if (rd16(sa + 14) != 0) v = g_base + rd32(sa + 4);
                else { int ix = import_index(name); v = ix < 0 ? 0 : g_imports[ix].addr; }
                wr32(where, type == 2 ? v + rd32(where) : v);
                nrel++;
            } else LOG("!! unsupported relocation type %u at %#x", type, roff);
        }
    }
    LOG("relocations applied: %u, imports bound: %d", nrel, g_nimports);
#ifndef SOL_HARNESS
    __builtin___clear_cache((char *)GP(g_base), (char *)GP(g_base + g_image_size));
#endif
    return 0;
}

#ifdef SOL_HARNESS
#include "sol_cpu.inc"
#else
static u32 guest_call(u32 addr, u32 a0, u32 a1, u32 a2, u32 a3) {
    u32 (*f)(u32, u32, u32, u32) = (u32 (*)(u32, u32, u32, u32))(uintptr_t)addr;
    return f(a0, a1, a2, a3);
}
#endif

// ------------------------------------------------------------------------------------------------------------
// start-up and main loop
// ------------------------------------------------------------------------------------------------------------
static void run_timers(int seconds, u32 unused) {
    (void)unused;
    u64 end = now_ms() + (u64)seconds * 1000;
    while (!g_exit_requested && now_ms() < end) {
        int fired = 0;
        for (int i = 0; i < 32; i++) {
            Timer *t = &g_timers[i];
            if (t->timer && t->active && now_ms() >= t->due) {
                t->active = 0;
                guest_call(t->cb, t->timer, t->param, 0, 0);
                fired++;
            }
        }
        if (!fired) { struct timespec ts = {0, 2 * 1000 * 1000}; nanosleep(&ts, NULL); }
    }
}

static int sol_run(const char *game_dir, int seconds) {
    char path[1024];
    snprintf(path, sizeof path, "%s/binary.mod", game_dir);
    FILE *f = fopen(path, "rb");
    if (!f) { LOG("cannot open %s", path); return 2; }
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    u8 *buf = malloc((size_t)n);
    if (fread(buf, 1, (size_t)n, f) != (size_t)n) { LOG("read error"); return 2; }
    fclose(f);
    g_t0_ms = now_ms();
    snprintf(path, sizeof path, "%s/res", game_dir);
    g_res_dir = strdup(path); { char sp[1024]; snprintf(sp, sizeof sp, "%s/save", game_dir); mkdir(sp, 0755); g_save_dir = strdup(sp); }
    g_screen_fb = new_fb(SCREEN_W, SCREEN_H);
    if (load_elf(buf, (size_t)n, 0x01000000u) != 0) return 3;
    free(buf);

    u32 init_module = find_export("_init_module"), start = find_export("startClet"), paint = find_export("paintClet");
    LOG("exports: _init_module=%#x startClet=%#x paintClet=%#x handleCletEvent=%#x", init_module, start, paint, find_export("handleCletEvent"));

    u32 ctx = gcalloc(0x400);
    LOG("--- _init_module(ctx=%#x, 0, 0)", ctx);
    u32 r = guest_call(init_module, ctx, 0, 0, 0);
    LOG("--- returned %#x", r);
    LOG("--- init() [ELF entry]");
    r = guest_call(g_base + g_entry, 0, 0, 0, 0);
    LOG("--- returned %#x", r);
    LOG("--- startClet()");
    r = guest_call(start, 0, 0, 0, 0);
    LOG("--- returned %#x", r);
    LOG("--- paintClet(0, 0, %d, %d)", SCREEN_W, SCREEN_H);
    r = guest_call(paint, 0, 0, SCREEN_W, SCREEN_H);
    LOG("--- returned %#x; running timers for %d s", r, seconds);
    if (getenv("SOL_PROBE")) {
        u32 hce = find_export("handleCletEvent");
        run_timers(1, 0);
        for (u32 t = 0; t < 16; t++) for (u32 p1 = 0; p1 < 3; p1++) {
            static const u32 keys[3] = {5, 13, 53};
            LOG("=== handleCletEvent(%u, %u, 0)", t, keys[p1]);
            guest_call(hce, t, keys[p1], 0, 0);
            run_timers(1, 0);
        }
    }
    run_timers(seconds, 0);
    write_bmp(GP(g_screen_fb), "screen_final.bmp");
    LOG("done: %ld host calls, %d flushes, guest heap %u bytes", g_call_count, g_flush_count, g_alloc_total);
    return 0;
}

#ifndef SOL_HARNESS
#include <ucontext.h>
static void on_fault(int sig, siginfo_t *si, void *uc_) {
    ucontext_t *uc = uc_;
#ifdef __arm__
    LOG("!! signal %d (%s) at address %p, pc=%#lx lr=%#lx (image base %#x, pc offset %#lx)", sig, sig == SIGBUS ? "SIGBUS: alignment?" : "SIGSEGV",
        si->si_addr, (unsigned long)uc->uc_mcontext.arm_pc, (unsigned long)uc->uc_mcontext.arm_lr, g_base, (unsigned long)uc->uc_mcontext.arm_pc - g_base);
#else
    (void)uc; LOG("!! signal %d at %p", sig, si->si_addr);
#endif
    _exit(100 + sig);
}

int main(int argc, char **argv) {
    const char *dir = argc > 1 ? argv[1] : ".";
    int seconds = argc > 2 ? atoi(argv[2]) : 20;
    g_frame_dir = argc > 3 ? argv[3] : dir;
    g_log = stderr;
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_sigaction = on_fault; sa.sa_flags = SA_SIGINFO;
    sigaction(SIGSEGV, &sa, NULL); sigaction(SIGBUS, &sa, NULL); sigaction(SIGILL, &sa, NULL);
    LOG("sol probe: pointer size %d (must be 4 on the device)", (int)sizeof(void *));
    return sol_run(dir, seconds);
}
#endif

#ifdef SOL_HARNESS
int main(int argc, char **argv) {
    const char *dir = argc > 1 ? argv[1] : ".";
    int seconds = argc > 2 ? atoi(argv[2]) : 3;
    g_frame_dir = argc > 3 ? argv[3] : dir;
    g_log = stderr;
    g_mem = mmap(NULL, MEM_SIZE, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    g_heap_next = 0x04000000u; g_heap_end = 0x06f00000u;
    return sol_run(dir, seconds);
}
#endif
