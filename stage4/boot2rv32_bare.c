/*
 * Stage 4 (Direction E): boot2rv32_bare — Bare-Metal RISC-V (RV32IM) Firmware Compiler
 *
 * Emits a standalone bare-metal ELF32 kernel bootable directly on
 *   qemu-system-riscv32 -machine virt -bios none -nographic -kernel build/bare_os.bare.elf
 * with ZERO Linux kernel, ZERO OpenSBI, and ZERO libc!
 *
 * Hardware MMIO (QEMU virt board):
 *   0x10000000 : NS16550A UART0 THR/RBR (putc / getc)
 *   0x10000005 : NS16550A UART0 LSR (bit 0 = Data Ready)
 *   0x00100000 : SiFive Test Finisher (0x5555 = PASS poweroff, (rc<<16)|0x3333 = FAIL)
 *
 * Memory map (RAM starts at 0x80000000 on QEMU virt):
 *   0x80000000 .. 0x80000053 : ELF32 header + 1 PT_LOAD PHDR
 *   0x80000054 .. 0x800001FF : Bare-metal startup (zero BSS + copy guest) & MMIO RT_SYS
 *   0x80000200 .. CODE_END   : Compiled RV32IM code (32B slot per BootCPU-32 insn)
 *   0x80100000 .. 0x801FFFFF : 1 MiB guest RAM (GUEST_MEM)
 */

#define VADDR      0x80000000
#define CODE_OFF   0x00000200
#define CODE_BASE  0x80000200
#define GUEST_MEM  0x80100000
#define TOTAL_MEM  0x00200000

#define RT_START   0x80000054
#define RT_LDW     0x800000D0
#define RT_STW     0x80000100
#define RT_SYS     0x80000130

char in_bin[98304];
int in_len;
int out_pos;

void put_u8(int b) { putc(b & 255); out_pos++; }
void put_u16(int v) { put_u8(v); put_u8(v >> 8); }
void put_u32(int v) { put_u8(v); put_u8(v >> 8); put_u8(v >> 16); put_u8(v >> 24); }
void pad_to(int target_off) { while (out_pos < target_off) put_u8(0); }

int rv_reg(int r) {
    if (r == 0) return 0;
    if (r == 1) return 9;
    return 16 + r;
}

int rv_r(int f7, int rs2, int rs1, int f3, int rd, int op) {
    return ((f7 & 127) << 25) | ((rs2 & 31) << 20) | ((rs1 & 31) << 15) |
           ((f3 & 7) << 12) | ((rd & 31) << 7) | (op & 127);
}

int rv_i(int imm, int rs1, int f3, int rd, int op) {
    return ((imm & 4095) << 20) | ((rs1 & 31) << 15) |
           ((f3 & 7) << 12) | ((rd & 31) << 7) | (op & 127);
}

int rv_s(int imm, int rs2, int rs1, int f3, int op) {
    int hi = (imm >> 5) & 127;
    int lo = imm & 31;
    return (hi << 25) | ((rs2 & 31) << 20) | ((rs1 & 31) << 15) |
           ((f3 & 7) << 12) | (lo << 7) | (op & 127);
}

int rv_b(int off, int rs2, int rs1, int f3) {
    int b12 = (off >> 12) & 1;
    int b11 = (off >> 11) & 1;
    int b10_5 = (off >> 5) & 63;
    int b4_1 = (off >> 1) & 15;
    return (b12 << 31) | (b10_5 << 25) | ((rs2 & 31) << 20) |
           ((rs1 & 31) << 15) | ((f3 & 7) << 12) | (b4_1 << 8) | (b11 << 7) | 0x63;
}

int rv_u(int imm20, int rd, int op) {
    return ((imm20 & 0xFFFFF) << 12) | ((rd & 31) << 7) | (op & 127);
}

int rv_j(int off, int rd) {
    int b20 = (off >> 20) & 1;
    int b19_12 = (off >> 12) & 255;
    int b11 = (off >> 11) & 1;
    int b10_1 = (off >> 1) & 1023;
    return (b20 << 31) | (b10_1 << 21) | (b11 << 20) | (b19_12 << 12) |
           ((rd & 31) << 7) | 0x6F;
}

int emit_li(int rd, int val) {
    if (val >= -2048 && val <= 2047) {
        put_u32(rv_i(val, 0, 0, rd, 0x13));
        return 1;
    }
    int lo = val & 4095;
    if (lo >= 2048) lo = lo - 4096;
    int hi = (val - lo) >> 12;
    put_u32(rv_u(hi, rd, 0x37));
    put_u32(rv_i(lo, rd, 0, rd, 0x13));
    return 2;
}

void emit_nop() { put_u32(0x00000013); }

void emit_elf_header(int filesz) {
    put_u8(0x7F); put_u8('E'); put_u8('L'); put_u8('F');
    put_u8(1); put_u8(1); put_u8(1); put_u8(0);
    for (int i = 0; i < 8; i++) put_u8(0);

    put_u16(2);          /* ET_EXEC */
    put_u16(243);        /* EM_RISCV */
    put_u32(1);
    put_u32(RT_START);
    put_u32(52);
    put_u32(0);
    put_u32(0);
    put_u16(52);
    put_u16(32);
    put_u16(1);
    put_u16(0); put_u16(0); put_u16(0);

    put_u32(1);          /* PT_LOAD */
    put_u32(0);
    put_u32(VADDR);
    put_u32(VADDR);      /* p_paddr = 0x80000000 for QEMU bare-metal -kernel */
    put_u32(filesz);
    put_u32(TOTAL_MEM);
    put_u32(7);
    put_u32(0x1000);
}

void emit_bare_runtime(int data_vaddr, int bin_len) {
    /* --- RT_START (0x80000054): zero 1MiB GUEST_MEM, copy guest binary, jump CODE_BASE --- */
    pad_to(RT_START - VADDR);
    emit_li(3, CODE_BASE);               /* x3 (gp) = CODE_BASE */
    emit_li(4, GUEST_MEM);               /* x4 (tp) = GUEST_MEM */

    /* Zero 1 MiB GUEST_MEM (word-by-word: 262144 words) */
    put_u32(rv_i(0, 4, 0, 6, 0x13));     /* t1 = GUEST_MEM */
    emit_li(7, 262144);                  /* t2 = 262144 words */
    int zloop = out_pos;
    put_u32(rv_b(20, 0, 7, 0));          /* beq t2, x0, zdone (+20B = 5 insns) */
    put_u32(rv_s(0, 0, 6, 2, 0x23));     /* sw x0, 0(t1) */
    put_u32(rv_i(4, 6, 0, 6, 0x13));     /* addi t1, t1, 4 */
    put_u32(rv_i(-1, 7, 0, 7, 0x13));    /* addi t2, t2, -1 */
    put_u32(rv_j(zloop - out_pos, 0));   /* jal x0, zloop */

    /* Copy in_len bytes from data_vaddr to GUEST_MEM */
    emit_li(5, data_vaddr);
    put_u32(rv_i(0, 4, 0, 6, 0x13));
    emit_li(7, bin_len);
    int cloop = out_pos;
    put_u32(rv_b(28, 0, 7, 0));
    put_u32(rv_i(0, 5, 4, 10, 0x03));
    put_u32(rv_s(0, 10, 6, 0, 0x23));
    put_u32(rv_i(1, 5, 0, 5, 0x13));
    put_u32(rv_i(1, 6, 0, 6, 0x13));
    put_u32(rv_i(-1, 7, 0, 7, 0x13));
    put_u32(rv_j(cloop - out_pos, 0));

    /* Init guest sp = 0x000F0000 and jump to CODE_BASE */
    emit_li(31, 0x000F0000);
    put_u32(rv_i(0, 3, 0, 0, 0x67));

    /* --- RT_LDW (0x800000D0) --- */
    pad_to(RT_LDW - VADDR);
    put_u32(rv_r(0, 4, 5, 0, 5, 0x33));
    put_u32(rv_i(0, 5, 4, 6, 0x03));
    put_u32(rv_i(8, 6, 1, 6, 0x13));
    put_u32(rv_i(1, 5, 4, 7, 0x03));
    put_u32(rv_r(0, 7, 6, 6, 6, 0x33));
    put_u32(rv_i(8, 6, 1, 6, 0x13));
    put_u32(rv_i(2, 5, 4, 7, 0x03));
    put_u32(rv_r(0, 7, 6, 6, 6, 0x33));
    put_u32(rv_i(8, 6, 1, 6, 0x13));
    put_u32(rv_i(3, 5, 4, 7, 0x03));
    put_u32(rv_r(0, 7, 6, 6, 6, 0x33));
    put_u32(rv_i(0, 1, 0, 0, 0x67));

    /* --- RT_STW (0x80000100) --- */
    pad_to(RT_STW - VADDR);
    put_u32(rv_r(0, 4, 5, 0, 5, 0x33));
    put_u32(rv_i(24, 6, 5, 7, 0x13));
    put_u32(rv_s(0, 7, 5, 0, 0x23));
    put_u32(rv_i(16, 6, 5, 7, 0x13));
    put_u32(rv_s(1, 7, 5, 0, 0x23));
    put_u32(rv_i(8, 6, 5, 7, 0x13));
    put_u32(rv_s(2, 7, 5, 0, 0x23));
    put_u32(rv_s(3, 6, 5, 0, 0x23));
    put_u32(rv_i(0, 1, 0, 0, 0x67));

    /* --- RT_SYS (0x80000130): Bare-metal MMIO UART & SiFive Test Finisher --- */
    pad_to(RT_SYS - VADDR);
    /* if t0 == 0: SiFive Test Finisher at 0x00100000 (0x5555 = PASS, else FAIL) */
    put_u32(rv_b(40, 0, 5, 1));           /* bne t0, x0, not_halt (+40B = 10 insns) */
    put_u32(rv_u(0x00100, 7, 0x37));      /* lui t2, 0x00100 -> 0x00100000 */
    put_u32(rv_b(16, 0, 6, 1));           /* bne t1, x0, halt_fail (+16B = 4 insns) */
    put_u32(rv_u(5, 10, 0x37));           /* lui a0, 5 (0x5000) */
    put_u32(rv_i(0x555, 10, 0, 10, 0x13));/* addi a0, a0, 0x555 -> 0x5555 (PASS!) */
    put_u32(rv_j(12, 0));                 /* jal x0, do_fin (+12B = 3 insns) */
    /* halt_fail: a0 = (t1 << 16) | 0x3333 */
    put_u32(rv_u(3, 10, 0x37));
    put_u32(rv_i(0x333, 10, 0, 10, 0x13));
    /* do_fin: sw a0, 0(t2); j . */
    put_u32(rv_s(0, 10, 7, 2, 0x23));
    put_u32(rv_j(0, 0));

    /* not_halt: t2 = 0x10000000 (NS16550A UART0) */
    put_u32(rv_u(0x10000, 7, 0x37));      /* lui t2, 0x10000 -> 0x10000000 */
    put_u32(rv_i(1, 0, 0, 11, 0x13));     /* a1 = 1 */
    put_u32(rv_b(24, 11, 5, 1));          /* bne t0, a1, do_putc (+24B = 6 insns) */
    /* getc: poll LSR bit 0 at 0x10000005, then read RBR at 0x10000000 */
    int gloop = out_pos;
    put_u32(rv_i(5, 7, 4, 10, 0x03));     /* lbu a0, 5(t2) */
    put_u32(rv_i(1, 10, 7, 10, 0x13));    /* andi a0, a0, 1 */
    put_u32(rv_b(gloop - out_pos, 0, 10, 0)); /* beq a0, x0, gloop */
    put_u32(rv_i(0, 7, 4, 10, 0x03));     /* lbu a0, 0(t2) */
    put_u32(rv_i(0, 1, 0, 0, 0x67));      /* ret */
    emit_nop();

    /* do_putc: sb t1, 0(t2); ret */
    put_u32(rv_s(0, 6, 7, 0, 0x23));
    put_u32(rv_i(0, 1, 0, 0, 0x67));

    pad_to(CODE_OFF);
}

void translate_insn(int guest_pc, int insn) {
    int op = (insn >> 24) & 255;
    int rd_g = (insn >> 20) & 15;
    int rs_g = (insn >> 16) & 15;
    int imm16 = insn & 65535;
    int simm = imm16;
    if (simm >= 32768) simm = simm - 65536;

    int rd = rv_reg(rd_g);
    int rs = rv_reg(rs_g);
    int slot_end = out_pos + 32;

    switch (op) {
    case 0:
        put_u32(rv_i(imm16, 0, 0, 5, 0x13));
        put_u32(rv_i(0, rs, 0, 6, 0x13));
        put_u32(rv_j(RT_SYS - (VADDR + out_pos), 1));
        if (imm16 == 1 && rd != 0) put_u32(rv_i(0, 10, 0, rd, 0x13));
        break;
    case 1: {
        int rt = rv_reg((imm16 >> 8) & 15);
        int fn = imm16 & 255;
        if (rd == 0) break;
        switch (fn) {
        case 0:  put_u32(rv_r(0x00, rt, rs, 0, rd, 0x33)); break;
        case 1:  put_u32(rv_r(0x20, rt, rs, 0, rd, 0x33)); break;
        case 2:  put_u32(rv_r(0x01, rt, rs, 0, rd, 0x33)); break;
        case 3:  put_u32(rv_r(0x01, rt, rs, 4, rd, 0x33)); break;
        case 4:  put_u32(rv_r(0x01, rt, rs, 6, rd, 0x33)); break;
        case 5:  put_u32(rv_r(0x00, rt, rs, 7, rd, 0x33)); break;
        case 6:  put_u32(rv_r(0x00, rt, rs, 6, rd, 0x33)); break;
        case 7:  put_u32(rv_r(0x00, rt, rs, 4, rd, 0x33)); break;
        case 8:  put_u32(rv_r(0x00, rt, rs, 1, rd, 0x33)); break;
        case 9:  put_u32(rv_r(0x00, rt, rs, 5, rd, 0x33)); break;
        case 10: put_u32(rv_r(0x20, rt, rs, 5, rd, 0x33)); break;
        case 11: put_u32(rv_r(0x20, rt, rs, 0, 5, 0x33)); put_u32(rv_i(1, 5, 3, rd, 0x13)); break;
        case 12: put_u32(rv_r(0x20, rt, rs, 0, 5, 0x33)); put_u32(rv_r(0x00, 5, 0, 3, rd, 0x33)); break;
        case 13: put_u32(rv_r(0x00, rt, rs, 2, rd, 0x33)); break;
        case 14: put_u32(rv_r(0x00, rs, rt, 2, 5, 0x33)); put_u32(rv_i(1, 5, 4, rd, 0x13)); break;
        case 15: put_u32(rv_r(0x00, rs, rt, 2, rd, 0x33)); break;
        case 16: put_u32(rv_r(0x00, rt, rs, 2, 5, 0x33)); put_u32(rv_i(1, 5, 4, rd, 0x13)); break;
        }
        break;
    }
    case 2:
        if (rd == 0) break;
        if (simm >= -2048 && simm <= 2047) put_u32(rv_i(simm, rs, 0, rd, 0x13));
        else { emit_li(5, simm); put_u32(rv_r(0, 5, rs, 0, rd, 0x33)); }
        break;
    case 3:
        if (rd == 0) break;
        if (rs == 0) put_u32(rv_u(imm16 << 4, rd, 0x37));
        else {
            put_u32(rv_u(imm16 << 4, 5, 0x37));
            put_u32(rv_i(16, rs, 1, 6, 0x13));
            put_u32(rv_i(16, 6, 5, 6, 0x13));
            put_u32(rv_r(0, 6, 5, 6, rd, 0x33));
        }
        break;
    case 4: if (rd != 0) { emit_li(5, imm16); put_u32(rv_r(0, 5, rs, 6, rd, 0x33)); } break;
    case 5: if (rd != 0) { emit_li(5, imm16); put_u32(rv_r(0, 5, rs, 7, rd, 0x33)); } break;
    case 6: if (rd != 0) put_u32(rv_i(imm16 & 31, rs, 1, rd, 0x13)); break;
    case 7: if (rd != 0) put_u32(rv_i(imm16 & 31, rs, 5, rd, 0x13)); break;
    case 8:
        emit_li(5, simm); put_u32(rv_r(0, rs, 5, 0, 5, 0x33));
        put_u32(rv_j(RT_LDW - (VADDR + out_pos), 1));
        if (rd != 0) put_u32(rv_i(0, 6, 0, rd, 0x13));
        break;
    case 9:
        emit_li(5, simm); put_u32(rv_r(0, rs, 5, 0, 5, 0x33));
        put_u32(rv_i(0, rd, 0, 6, 0x13));
        put_u32(rv_j(RT_STW - (VADDR + out_pos), 1));
        break;
    case 10:
        if (rd == 0) break;
        emit_li(5, simm); put_u32(rv_r(0, rs, 5, 0, 5, 0x33));
        put_u32(rv_r(0, 4, 5, 0, 5, 0x33));
        put_u32(rv_i(0, 5, 4, rd, 0x03));
        break;
    case 11:
        emit_li(5, simm); put_u32(rv_r(0, rs, 5, 0, 5, 0x33));
        put_u32(rv_r(0, 4, 5, 0, 5, 0x33));
        put_u32(rv_s(0, rd, 5, 0, 0x23));
        break;
    case 12: { int t = CODE_BASE + ((guest_pc + 4 + simm * 4) << 3); put_u32(rv_b(8, rs, rd, 1)); put_u32(rv_j(t - (VADDR + out_pos), 0)); break; }
    case 13: { int t = CODE_BASE + ((guest_pc + 4 + simm * 4) << 3); put_u32(rv_b(8, rs, rd, 0)); put_u32(rv_j(t - (VADDR + out_pos), 0)); break; }
    case 14: { int t = CODE_BASE + ((guest_pc + 4 + simm * 4) << 3); put_u32(rv_b(8, rs, rd, 5)); put_u32(rv_j(t - (VADDR + out_pos), 0)); break; }
    case 15:
        if (rs_g == 0) {
            int t = CODE_BASE + ((guest_pc + 4 + simm * 4) << 3);
            if (rd != 0) emit_li(rd, guest_pc + 4);
            put_u32(rv_j(t - (VADDR + out_pos), 0));
        } else {
            emit_li(5, simm); put_u32(rv_r(0, rs, 5, 0, 5, 0x33));
            put_u32(rv_i(3, 5, 1, 5, 0x13));
            put_u32(rv_r(0, 3, 5, 0, 5, 0x33));
            if (rd != 0) emit_li(rd, guest_pc + 4);
            put_u32(rv_i(0, 5, 0, 0, 0x67));
        }
        break;
    }
    while (out_pos < slot_end) emit_nop();
}

int main() {
    int c = 0;
    while ((c = getc()) >= 0) { in_bin[in_len] = c; in_len++; }
    int n_insns = (in_len + 3) >> 2;
    int data_off = CODE_OFF + n_insns * 32;
    int data_vaddr = VADDR + data_off;
    int total_filesz = data_off + in_len;

    emit_elf_header(total_filesz);
    emit_bare_runtime(data_vaddr, in_len);

    for (int i = 0; i < n_insns; i++) {
        int off = i * 4;
        int b0 = (off < in_len) ? in_bin[off] : 0;
        int b1 = (off + 1 < in_len) ? in_bin[off + 1] : 0;
        int b2 = (off + 2 < in_len) ? in_bin[off + 2] : 0;
        int b3 = (off + 3 < in_len) ? in_bin[off + 3] : 0;
        translate_insn(off, (b0 << 24) | (b1 << 16) | (b2 << 8) | b3);
    }
    for (int i = 0; i < in_len; i++) put_u8(in_bin[i]);
    return 0;
}
