// sol_cpu.inc - minimal ARMv5TE (ARM mode) interpreter, used ONLY by the x86 test harness.
static u32 R[16], g_pc;
static int fN, fZ, fC, fV, g_cpu_fault;
static long g_unal_ldr, g_unal_ldm, g_unal_ldrd, g_unal_half;
#define RET_ADDR 0xE1000000u

static int chk(u32 a, u32 n) {
    if ((u64)a + n > MEM_SIZE) { if (!g_cpu_fault) LOG("!! guest memory fault: addr %#x (pc %#x)", a, g_pc); g_cpu_fault = 1; return 0; }
    return 1;
}
static u32 ld32(u32 a) { if (!chk(a, 4)) return 0; return rd32(a); }
static void st32(u32 a, u32 v) { if (getenv("SOL_W") && a >= 0x1124e40 && a < 0x1124ea0) LOG("  W32 [%#x]=%#x pc %#x", a, v, g_pc - 4 - g_base); if (chk(a, 4)) wr32(a, v); }
static u32 ld16(u32 a) { if (!chk(a, 2)) return 0; return rd16(a); }
static void st16(u32 a, u32 v) { if (chk(a, 2)) wr16(a, (u16)v); }
static u32 ld8(u32 a) { if (!chk(a, 1)) return 0; return *(u8 *)GP(a); }
static void st8(u32 a, u32 v) { if (chk(a, 1)) *(u8 *)GP(a) = (u8)v; }
static u32 ror32(u32 v, u32 n) { n &= 31; return n ? (v >> n) | (v << (32 - n)) : v; }

static int cond_ok(u32 c) {
    switch (c) {
    case 0: return fZ; case 1: return !fZ; case 2: return fC; case 3: return !fC; case 4: return fN; case 5: return !fN;
    case 6: return fV; case 7: return !fV; case 8: return fC && !fZ; case 9: return !fC || fZ; case 10: return fN == fV;
    case 11: return fN != fV; case 12: return !fZ && fN == fV; case 13: return fZ || fN != fV; default: return 1;
    }
}

static u32 shifter(u32 insn, int *carry) {
    *carry = fC;
    if (insn & (1u << 25)) {
        u32 rot = ((insn >> 8) & 15) * 2, v = ror32(insn & 255, rot);
        if (rot) *carry = v >> 31;
        return v;
    }
    int regshift = (insn >> 4) & 1;
    u32 rm = R[insn & 15];
    if (regshift && (insn & 15) == 15) rm += 4;
    u32 amt = regshift ? (R[(insn >> 8) & 15] & 255) : ((insn >> 7) & 31);
    switch ((insn >> 5) & 3) {
    case 0:
        if (amt == 0) return rm;
        if (amt < 32) { *carry = (rm >> (32 - amt)) & 1; return rm << amt; }
        *carry = amt == 32 ? (rm & 1) : 0; return 0;
    case 1:
        if (!regshift && amt == 0) amt = 32;
        if (amt == 0) return rm;
        if (amt < 32) { *carry = (rm >> (amt - 1)) & 1; return rm >> amt; }
        *carry = amt == 32 ? (rm >> 31) : 0; return 0;
    case 2:
        if (!regshift && amt == 0) amt = 32;
        if (amt == 0) return rm;
        if (amt >= 32) { *carry = rm >> 31; return (u32)((s32)rm >> 31); }
        *carry = (rm >> (amt - 1)) & 1; return (u32)((s32)rm >> amt);
    default:
        if (!regshift && amt == 0) { *carry = rm & 1; return (fC << 31) | (rm >> 1); }
        if (amt == 0) return rm;
        amt &= 31;
        if (amt == 0) { *carry = rm >> 31; return rm; }
        *carry = (rm >> (amt - 1)) & 1; return ror32(rm, amt);
    }
}

static void setnz(u32 v) { fN = v >> 31; fZ = v == 0; }
static void branch_to(u32 a) { if (a & 1) { LOG("!! Thumb branch to %#x at pc %#x (unsupported)", a, g_pc); g_cpu_fault = 1; } g_pc = a & ~3u; }

static void cpu_unsupported(u32 insn) { LOG("!! unsupported instruction %08x at pc %#x (image offset %#x)", insn, g_pc, g_pc - g_base); g_cpu_fault = 1; }

static void call_import(int idx) {
    Import *im = &g_imports[idx];
    if (getenv("SOL_LR") && R[0] == 0 && im->calls < 400 && strstr(im->name, "FillRect")) LOG("  caller of %s: lr offset %#x r0=%#x", im->name, R[14] - g_base, R[0]);
    im->calls++;
    u32 a[10] = {R[0], R[1], R[2], R[3], 0, 0, 0, 0, 0, 0};
    for (int i = 0; i < 6; i++) a[4 + i] = ld32(R[13] + (u32)i * 4);
    u32 ret = 0;
    if (!strcmp(im->name, "__aeabi_idiv")) { ret = R[1] ? (u32)((s32)R[0] / (s32)R[1]) : 0; }
    else if (!strcmp(im->name, "__aeabi_idivmod")) { s32 q = R[1] ? (s32)R[0] / (s32)R[1] : 0, m = R[1] ? (s32)R[0] % (s32)R[1] : 0; R[0] = (u32)q; R[1] = (u32)m; ret = R[0]; }
    else if (!strcmp(im->name, "__aeabi_ldivmod")) {
        s64 n = (s64)(((u64)R[1] << 32) | R[0]), d = (s64)(((u64)R[3] << 32) | R[2]);
        s64 q = d ? n / d : 0, m = d ? n % d : 0;
        R[0] = (u32)q; R[1] = (u32)((u64)q >> 32); R[2] = (u32)m; R[3] = (u32)((u64)m >> 32); ret = R[0];
    }
    else if (!strncmp(im->name, "__aeabi_unwind", 14)) ret = 0;
    else if (im->fn) {
        ret = im->fn(a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8], a[9]);
        R[0] = ret;
    } else { LOG("  !! call to unbound import %s", im->name); ret = 0; }
    if (strcmp(im->name, "__aeabi_idivmod") && strcmp(im->name, "__aeabi_ldivmod")) R[0] = ret;
    g_pc = R[14];
}

static void step(void) {
    u32 pc = g_pc;
    if (pc >= IMP_BASE_ADDR && pc < IMP_BASE_ADDR + 0x1000) { call_import((int)((pc - IMP_BASE_ADDR) / 4)); return; }
    if (pc & 3) { LOG("!! misaligned pc %#x", pc); g_cpu_fault = 1; return; }
    u32 insn = ld32(pc);
    if (getenv("SOL_DBG") && pc == g_base + 0x260ec) { static int k; if (k++ < 1) { LOG("  DBG obj=r3=%#x", R[3]); for (int i = 0; i < 24; i++) LOG("   +%02d: %#x", i * 4, ld32(R[3] + i * 4)); } }
    R[15] = pc + 8;
    g_pc = pc + 4;
    u32 cond = insn >> 28;
    if (cond == 15) { cpu_unsupported(insn); return; }
    if (!cond_ok(cond)) return;
    u32 top = (insn >> 25) & 7;
    int c;
    if (top == 0 && (insn & 0x90) == 0x90) {
        u32 sh = (insn >> 5) & 3;
        if (sh == 0) {   // multiply
            u32 op = (insn >> 21) & 15, rd = (insn >> 16) & 15, rn = (insn >> 12) & 15, rs = (insn >> 8) & 15, rm = insn & 15;
            if (op <= 1) { u32 v = R[rm] * R[rs] + (op ? R[rn] : 0); R[rd] = v; if (insn & (1 << 20)) setnz(v); }
            else if (op >= 4 && op <= 7) {
                u64 v; if (op & 2) v = (u64)((s64)(s32)R[rm] * (s64)(s32)R[rs]); else v = (u64)R[rm] * R[rs];
                if (op & 1) v += ((u64)R[rd] << 32) | R[rn];
                R[rn] = (u32)v; R[rd] = (u32)(v >> 32);
                if (insn & (1 << 20)) { fN = (int)(v >> 63); fZ = v == 0; }
            } else cpu_unsupported(insn);
            return;
        }
        // halfword / signed / doubleword
        int P = (insn >> 24) & 1, U = (insn >> 23) & 1, I = (insn >> 22) & 1, W = (insn >> 21) & 1, L = (insn >> 20) & 1;
        u32 rn = (insn >> 16) & 15, rd = (insn >> 12) & 15;
        u32 off = I ? (((insn >> 4) & 0xf0) | (insn & 15)) : R[insn & 15];
        u32 base = R[rn], addr = P ? (U ? base + off : base - off) : base;
        if (sh == 1 && L) { if (addr & 1) g_unal_half++; R[rd] = ld16(addr); }
        else if (sh == 1) { st16(addr, R[rd]); }
        else if (sh == 2 && L) { R[rd] = (u32)(s32)(int8_t)ld8(addr); }
        else if (sh == 3 && L) { R[rd] = (u32)(s32)(int16_t)ld16(addr); }
        else if (sh == 2 && !L) {   // LDRD
            if (addr & 7) { g_unal_ldrd++; if (g_unal_ldrd < 10) LOG("  note: LDRD at pc %#x with addr %#x (not 8-aligned)", pc, addr); }
            u32 v0 = ld32(addr), v1 = ld32(addr + 4); R[rd] = v0; R[rd + 1] = v1;
        } else if (sh == 3 && !L) {   // STRD
            if (addr & 7) { g_unal_ldrd++; if (g_unal_ldrd < 10) LOG("  note: STRD at pc %#x with addr %#x (not 8-aligned)", pc, addr); }
            st32(addr, R[rd]); st32(addr + 4, R[rd + 1]);
        } else { cpu_unsupported(insn); return; }
        if (!P || W) { u32 nb = U ? base + off : base - off; if (!(L && rd == rn)) R[rn] = nb; }
        if (L && rd == 15) branch_to(R[15]);
        return;
    }
    if (top == 0 && (insn & 0x0ff000d0) == 0x01200010) {   // BX / BLX reg
        u32 rm = insn & 15, t = R[rm];
        if (insn & 0x20) R[14] = pc + 4;
        branch_to(t);
        return;
    }
    if (top == 0 && (insn & 0x01900000) == 0x01000000) { cpu_unsupported(insn); return; }   // MRS/MSR/CLZ/etc.
    if (top == 1 && (insn & 0x01900000) == 0x01000000) { cpu_unsupported(insn); return; }
    if (top <= 1) {   // data processing
        u32 op = (insn >> 21) & 15, rn = (insn >> 16) & 15, rd = (insn >> 12) & 15, S = (insn >> 20) & 1;
        u32 a = R[rn];
        u32 b = shifter(insn, &c);
        u64 r64 = 0; u32 res = 0; int wr = 1, arith = 0, addop = 0;
        u32 x = a, y = b, cin = 0;
        switch (op) {
        case 0: res = a & b; break; case 1: res = a ^ b; break;
        case 2: arith = 1; x = a; y = ~b; cin = 1; break;            // SUB
        case 3: arith = 1; x = b; y = ~a; cin = 1; break;            // RSB
        case 4: arith = 1; addop = 1; x = a; y = b; cin = 0; break;
        case 5: arith = 1; x = a; y = b; cin = fC; break;            // ADC
        case 6: arith = 1; x = a; y = ~b; cin = fC; break;           // SBC
        case 7: arith = 1; x = b; y = ~a; cin = fC; break;           // RSC
        case 8: res = a & b; wr = 0; break; case 9: res = a ^ b; wr = 0; break;
        case 10: arith = 1; wr = 0; x = a; y = ~b; cin = 1; break;   // CMP
        case 11: arith = 1; wr = 0; x = a; y = b; cin = 0; break;    // CMN
        case 12: res = a | b; break; case 13: res = b; break; case 14: res = a & ~b; break; default: res = ~b; break;
        }
        (void)addop;
        if (arith) {
            r64 = (u64)x + (u64)y + cin; res = (u32)r64;
            if (S) { fC = (int)(r64 >> 32); fV = (int)((~(x ^ y) & (x ^ res)) >> 31); setnz(res); }
        } else if (S) { fC = c; setnz(res); }
        if (wr) { if (rd == 15) branch_to(res); else R[rd] = res; }
        return;
    }
    if (top == 2 || top == 3) {   // LDR / STR
        if (top == 3 && (insn & 0x10)) { cpu_unsupported(insn); return; }
        int P = (insn >> 24) & 1, U = (insn >> 23) & 1, B = (insn >> 22) & 1, W = (insn >> 21) & 1, L = (insn >> 20) & 1;
        u32 rn = (insn >> 16) & 15, rd = (insn >> 12) & 15, off;
        if (top == 2) off = insn & 0xfff;
        else { u32 save = insn; int cc; off = shifter(save & ~(1u << 25), &cc); }
        u32 base = R[rn], nb = U ? base + off : base - off, addr = P ? nb : base;
        if (!P || W) R[rn] = nb;
        if (L) {
            u32 v;
            if (B) v = ld8(addr);
            else { if (addr & 3) { g_unal_ldr++; if (g_unal_ldr < 10) LOG("  note: unaligned LDR at pc %#x addr %#x", pc, addr); } v = ld32(addr); }
            if (rd == 15) branch_to(v); else R[rd] = v;
        } else {
            u32 v = R[rd]; if (rd == 15) v += 4;
            if (B) st8(addr, v); else { if (addr & 3) { g_unal_ldr++; if (g_unal_ldr < 10) LOG("  note: unaligned STR at pc %#x addr %#x", pc, addr); } st32(addr, v); }
        }
        return;
    }
    if (top == 4) {   // LDM / STM
        int P = (insn >> 24) & 1, U = (insn >> 23) & 1, W = (insn >> 21) & 1, L = (insn >> 20) & 1;
        u32 rn = (insn >> 16) & 15, list = insn & 0xffff, n = (u32)__builtin_popcount(list), base = R[rn];
        u32 start = U ? (P ? base + 4 : base) : (P ? base - 4 * n : base - 4 * n + 4);
        if (start & 3) { g_unal_ldm++; if (g_unal_ldm < 10) LOG("  note: unaligned LDM/STM at pc %#x addr %#x", pc, start); }
        u32 a = start;
        u32 nb = U ? base + 4 * n : base - 4 * n;
        if (W && !L) R[rn] = nb;   // store: writeback after reading first reg is fine for our use; approximate
        u32 w_saved = R[rn];
        (void)w_saved;
        for (int i = 0; i < 16; i++) if (list & (1u << i)) {
            if (L) { u32 v = ld32(a); if (i == 15) { branch_to(v); } else R[i] = v; }
            else { u32 v = R[i]; if (i == 15) v += 4; if (i == (int)rn && W) v = base; st32(a, v); }
            a += 4;
        }
        if (W && L && !(list & (1u << rn))) R[rn] = nb;
        return;
    }
    if (top == 5) {   // B / BL
        s32 off = (s32)(insn << 8) >> 6;
        if (insn & (1u << 24)) { R[14] = pc + 4; if (getenv("SOL_BL") && g_flush_count == 5) LOG("  BL %#x -> %#x", pc - g_base, pc + 8 + (u32)off - g_base); }
        g_pc = pc + 8 + (u32)off;
        return;
    }
    cpu_unsupported(insn);
}

static u32 guest_call(u32 addr, u32 a0, u32 a1, u32 a2, u32 a3) {
    R[0] = a0; R[1] = a1; R[2] = a2; R[3] = a3;
    R[13] = 0x07f00000u; R[14] = RET_ADDR; g_pc = addr;
    long steps = 0;
    while (g_pc != RET_ADDR && !g_cpu_fault) {
        step();
        if (++steps > 400000000L) { LOG("!! step limit reached at pc %#x", g_pc); g_cpu_fault = 1; }
    }
    LOG("  (call took %ld instructions; unaligned: ldr %ld ldm %ld ldrd %ld half %ld)", steps, g_unal_ldr, g_unal_ldm, g_unal_ldrd, g_unal_half);
    if (g_cpu_fault) { LOG("!! CPU fault, stopping"); exit(9); }
    return R[0];
}
