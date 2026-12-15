/*
 * Stage 4: boot2rv32 — BootCPU-32 to Native Linux RISC-V (RV32IM) Static ELF32 Compiler
 *
 * Written in MiniC-2 and compiled by our bootstrapped c1_stage3 compiler!
 * Reads any BootCPU-32 binary on stdin and emits a standalone, zero-dependency
 * Linux RISC-V 32-bit static ELF executable on stdout (runnable on qemu-riscv32
 * or real RV32IM Linux hardware!).
 *
 * Memory map of generated ELF32 (single RWX PT_LOAD segment at VADDR 0x00010000):
 *   0x00010000 .. 0x00010053 : ELF32 header (52B) + 1 PT_LOAD PHDR (32B)
 *   0x00010054 .. 0x000101FF : RV32IM startup + runtime helpers (rt_ldw, rt_stw, rt_sys)
 *   0x00010200 .. CODE_END   : Compiled RV32IM code (32 bytes = 8 insns per guest insn)
 *   CODE_END   .. DATA_END   : Original BootCPU-32 binary bytes (copied to GUEST_MEM at boot)
 *   0x00100000 .. 0x001FFFFF : 1 MiB zero-initialized guest RAM (GUEST_MEM)
 *
 * Register mapping:
 *   x0        = BootCPU r0 (hardwired zero)
 *   x1 (ra)   = helper return address
 *   x2 (sp)   = host Linux stack (used by syscall byte buffer)
 *   x3 (gp)   = CODE_BASE (0x00010200)
 *   x4 (tp)   = GUEST_MEM (0x00100000)
 *   x5..x7    = scratch t0..t2
 *   x10..x17  = Linux ecall args (a0..a2, a7)
 *   x9 (s1)   = BootCPU r1
 *   x18..x31  = BootCPU r2..r15
 */

#define VADDR      0x00010000
#define CODE_OFF   0x00000200
#define CODE_BASE  0x00010200
#define GUEST_MEM  0x00100000
#define TOTAL_MEM  0x00200000

/* Fixed runtime helper virtual addresses (inside 0x00010054..0x000101FF) */
#define RT_START   0x00010054
#define RT_LDW     0x000100B0
#define RT_STW     0x000100E0
#define RT_SYS     0x00010110

char in_bin[65536];
int in_len;

/* Current output byte position in the ELF file */
int out_pos;

/* Emit little-endian bytes/words (RISC-V & ELF32 are little-endian) */
void put_u8(int b) {
    putc(b & 255);
    out_pos++;
}

void put_u16(int v) {
    put_u8(v);
    put_u8(v >> 8);
}

void put_u32(int v) {
    put_u8(v);
    put_u8(v >> 8);
    put_u8(v >> 16);
    put_u8(v >> 24);
}

void pad_to(int target_off) {
    while (out_pos < target_off) put_u8(0);
}

/* Map BootCPU register 0..15 -> RV32I register */
int rv_reg(int r) {
    if (r == 0) return 0;
    if (r == 1) return 9;
    return 16 + r;
}

/* ======================== RV32IM INSTRUCTION ENCODERS ======================== */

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

/* Emit RV32I load-immediate into rd (1 insn if 12-bit, 2 insns otherwise) */
int emit_li(int rd, int val) {
    if (val >= -2048 && val <= 2047) {
        put_u32(rv_i(val, 0, 0, rd, 0x13)); /* addi rd, x0, val */
        return 1;
    }
    int lo = val & 4095;
    if (lo >= 2048) lo = lo - 4096;
    int hi = (val - lo) >> 12;
    put_u32(rv_u(hi, rd, 0x37));           /* lui rd, hi */
    put_u32(rv_i(lo, rd, 0, rd, 0x13));    /* addi rd, rd, lo */
    return 2;
}

void emit_nop() {
    put_u32(0x00000013); /* addi x0, x0, 0 */
}

/* ======================== ELF32 HEADER & RUNTIME ======================== */

void emit_elf_header(int filesz) {
    /* e_ident (16B): ELF32, little-endian, version 1 */
    put_u8(0x7F); put_u8('E'); put_u8('L'); put_u8('F');
    put_u8(1); put_u8(1); put_u8(1); put_u8(0);
    for (int i = 0; i < 8; i++) put_u8(0);

    put_u16(2);          /* e_type = ET_EXEC */
    put_u16(243);        /* e_machine = EM_RISCV */
    put_u32(1);          /* e_version */
    put_u32(RT_START);   /* e_entry */
    put_u32(52);         /* e_phoff */
    put_u32(0);          /* e_shoff */
    put_u32(0);          /* e_flags */
    put_u16(52);         /* e_ehsize */
    put_u16(32);         /* e_phentsize */
    put_u16(1);          /* e_phnum */
    put_u16(0);          /* e_shentsize */
    put_u16(0);          /* e_shnum */
    put_u16(0);          /* e_shstrndx */

    /* Single PT_LOAD PHDR (32B) */
    put_u32(1);          /* p_type = PT_LOAD */
    put_u32(0);          /* p_offset */
    put_u32(VADDR);      /* p_vaddr */
    put_u32(VADDR);      /* p_paddr */
    put_u32(filesz);     /* p_filesz */
    put_u32(TOTAL_MEM);  /* p_memsz */
    put_u32(7);          /* p_flags = PF_R | PF_W | PF_X */
    put_u32(0x1000);     /* p_align */
}

void emit_runtime(int data_vaddr, int bin_len) {
    /* --- RT_START (0x00010054): copy embedded guest binary to GUEST_MEM, init regs, jmp CODE_BASE --- */
    pad_to(RT_START - VADDR);
    emit_li(3, CODE_BASE);               /* x3 (gp) = CODE_BASE */
    emit_li(4, GUEST_MEM);               /* x4 (tp) = GUEST_MEM */
    emit_li(5, data_vaddr);              /* t0 = src (embedded guest bin) */
    put_u32(rv_i(0, 4, 0, 6, 0x13));     /* t1 = dst (GUEST_MEM) */
    emit_li(7, bin_len);                 /* t2 = count */
    /* copy_loop: */
    int loop_off = out_pos;
    put_u32(rv_b(28, 0, 7, 0));          /* beq t2, x0, copy_done (+28B = 7 insns) */
    put_u32(rv_i(0, 5, 4, 10, 0x03));    /* lbu a0, 0(t0) */
    put_u32(rv_s(0, 10, 6, 0, 0x23));    /* sb  a0, 0(t1) */
    put_u32(rv_i(1, 5, 0, 5, 0x13));     /* addi t0, t0, 1 */
    put_u32(rv_i(1, 6, 0, 6, 0x13));     /* addi t1, t1, 1 */
    put_u32(rv_i(-1, 7, 0, 7, 0x13));    /* addi t2, t2, -1 */
    put_u32(rv_j(loop_off - out_pos, 0));/* jal x0, copy_loop */
    /* copy_done: init guest sp (r15 -> x31) = 0x000F0000 and jump to CODE_BASE */
    emit_li(31, 0x000F0000);
    put_u32(rv_i(0, 3, 0, 0, 0x67));     /* jalr x0, x3, 0 (jmp CODE_BASE) */

    /* --- RT_LDW (0x000100B0): t0 = guest addr -> t1 = big-endian u32 --- */
    pad_to(RT_LDW - VADDR);
    put_u32(rv_r(0, 4, 5, 0, 5, 0x33));  /* add t0, t0, tp (GUEST_MEM) */
    put_u32(rv_i(0, 5, 4, 6, 0x03));     /* lbu t1, 0(t0) */
    put_u32(rv_i(8, 6, 1, 6, 0x13));     /* slli t1, t1, 8 */
    put_u32(rv_i(1, 5, 4, 7, 0x03));     /* lbu t2, 1(t0) */
    put_u32(rv_r(0, 7, 6, 6, 6, 0x33));  /* or  t1, t1, t2 */
    put_u32(rv_i(8, 6, 1, 6, 0x13));     /* slli t1, t1, 8 */
    put_u32(rv_i(2, 5, 4, 7, 0x03));     /* lbu t2, 2(t0) */
    put_u32(rv_r(0, 7, 6, 6, 6, 0x33));  /* or  t1, t1, t2 */
    put_u32(rv_i(8, 6, 1, 6, 0x13));     /* slli t1, t1, 8 */
    put_u32(rv_i(3, 5, 4, 7, 0x03));     /* lbu t2, 3(t0) */
    put_u32(rv_r(0, 7, 6, 6, 6, 0x33));  /* or  t1, t1, t2 */
    put_u32(rv_i(0, 1, 0, 0, 0x67));     /* ret (jalr x0, ra, 0) */

    /* --- RT_STW (0x000100E0): t0 = guest addr, t1 = big-endian u32 --- */
    pad_to(RT_STW - VADDR);
    put_u32(rv_r(0, 4, 5, 0, 5, 0x33));  /* add t0, t0, tp */
    put_u32(rv_i(24, 6, 5, 7, 0x13));    /* srli t2, t1, 24 */
    put_u32(rv_s(0, 7, 5, 0, 0x23));     /* sb t2, 0(t0) */
    put_u32(rv_i(16, 6, 5, 7, 0x13));    /* srli t2, t1, 16 */
    put_u32(rv_s(1, 7, 5, 0, 0x23));     /* sb t2, 1(t0) */
    put_u32(rv_i(8, 6, 5, 7, 0x13));     /* srli t2, t1, 8 */
    put_u32(rv_s(2, 7, 5, 0, 0x23));     /* sb t2, 2(t0) */
    put_u32(rv_s(3, 6, 5, 0, 0x23));     /* sb t1, 3(t0) */
    put_u32(rv_i(0, 1, 0, 0, 0x67));     /* ret */

    /* --- RT_SYS (0x00010110): t0 = sys_id (0=halt, 1=getc, 2=putc, 3=puterr), t1 = arg -> a0 --- */
    pad_to(RT_SYS - VADDR);
    /* if t0 == 0: exit(t1) -> Linux syscall 93 */
    put_u32(rv_b(16, 0, 5, 1));          /* bne t0, x0, not_halt (+16B = 4 insns) */
    put_u32(rv_i(0, 6, 0, 10, 0x13));    /* a0 = t1 */
    put_u32(rv_i(93, 0, 0, 17, 0x13));   /* a7 = 93 (SYS_exit) */
    put_u32(0x00000073);                 /* ecall */

    /* not_halt: if t0 == 1: getc() -> read(0, sp-4, 1) (Linux syscall 63) */
    put_u32(rv_i(1, 0, 0, 7, 0x13));     /* t2 = 1 */
    put_u32(rv_b(52, 7, 5, 1));          /* bne t0, t2, do_write (+52B = 13 insns) */
    put_u32(rv_i(-4, 2, 0, 2, 0x13));    /* addi sp, sp, -4 */
    put_u32(rv_i(0, 0, 0, 10, 0x13));    /* a0 = 0 (stdin) */
    put_u32(rv_i(0, 2, 0, 11, 0x13));    /* a1 = sp */
    put_u32(rv_i(1, 0, 0, 12, 0x13));    /* a2 = 1 */
    put_u32(rv_i(63, 0, 0, 17, 0x13));   /* a7 = 63 (SYS_read) */
    put_u32(0x00000073);                 /* ecall */
    put_u32(rv_b(12, 7, 10, 1));         /* bne a0, t2(1), getc_eof (+12B) */
    put_u32(rv_i(0, 2, 4, 10, 0x03));    /* lbu a0, 0(sp) */
    put_u32(rv_j(8, 0));                 /* jal x0, getc_ret (+8B) */
    put_u32(rv_i(-1, 0, 0, 10, 0x13));   /* getc_eof: a0 = -1 */
    put_u32(rv_i(4, 2, 0, 2, 0x13));     /* getc_ret: addi sp, sp, 4 */
    put_u32(rv_i(0, 1, 0, 0, 0x67));     /* ret */

    /* do_write: fd = t0 - 1 (2->1 stdout, 3->2 stderr), write(fd, sp-4, 1) (syscall 64) */
    put_u32(rv_i(-4, 2, 0, 2, 0x13));    /* addi sp, sp, -4 */
    put_u32(rv_s(0, 6, 2, 0, 0x23));     /* sb t1, 0(sp) */
    put_u32(rv_i(-1, 5, 0, 10, 0x13));   /* a0 = t0 - 1 (fd) */
    put_u32(rv_i(0, 2, 0, 11, 0x13));    /* a1 = sp */
    put_u32(rv_i(1, 0, 0, 12, 0x13));    /* a2 = 1 */
    put_u32(rv_i(64, 0, 0, 17, 0x13));   /* a7 = 64 (SYS_write) */
    put_u32(0x00000073);                 /* ecall */
    put_u32(rv_i(4, 2, 0, 2, 0x13));     /* addi sp, sp, 4 */
    put_u32(rv_i(0, 1, 0, 0, 0x67));     /* ret */

    pad_to(CODE_OFF);
}

/* ======================== INSTRUCTION TRANSLATOR ======================== */

/* Translate 1 BootCPU-32 instruction at guest_pc -> exactly 8 RV32IM insns (32 bytes) */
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
    int cur_vaddr = VADDR + out_pos;

    switch (op) {
    case 0: /* SYS */
        put_u32(rv_i(imm16, 0, 0, 5, 0x13));          /* addi t0, x0, imm16 */
        put_u32(rv_i(0, rs, 0, 6, 0x13));             /* mv t1, rs */
        put_u32(rv_j(RT_SYS - (VADDR + out_pos), 1)); /* jal ra, RT_SYS */
        if (imm16 == 1 && rd != 0) {
            put_u32(rv_i(0, 10, 0, rd, 0x13));        /* mv rd, a0 */
        }
        break;

    case 1: { /* ALU */
        int rt = rv_reg((imm16 >> 8) & 15);
        int fn = imm16 & 255;
        if (rd == 0) break;
        switch (fn) {
        case 0:  put_u32(rv_r(0x00, rt, rs, 0, rd, 0x33)); break; /* add */
        case 1:  put_u32(rv_r(0x20, rt, rs, 0, rd, 0x33)); break; /* sub */
        case 2:  put_u32(rv_r(0x01, rt, rs, 0, rd, 0x33)); break; /* mul */
        case 3:  put_u32(rv_r(0x01, rt, rs, 4, rd, 0x33)); break; /* div */
        case 4:  put_u32(rv_r(0x01, rt, rs, 6, rd, 0x33)); break; /* rem */
        case 5:  put_u32(rv_r(0x00, rt, rs, 7, rd, 0x33)); break; /* and */
        case 6:  put_u32(rv_r(0x00, rt, rs, 6, rd, 0x33)); break; /* or */
        case 7:  put_u32(rv_r(0x00, rt, rs, 4, rd, 0x33)); break; /* xor */
        case 8:  put_u32(rv_r(0x00, rt, rs, 1, rd, 0x33)); break; /* sll */
        case 9:  put_u32(rv_r(0x00, rt, rs, 5, rd, 0x33)); break; /* srl */
        case 10: put_u32(rv_r(0x20, rt, rs, 5, rd, 0x33)); break; /* sra */
        case 11: /* eq */
            put_u32(rv_r(0x20, rt, rs, 0, 5, 0x33));
            put_u32(rv_i(1, 5, 3, rd, 0x13)); /* sltiu rd, t0, 1 */
            break;
        case 12: /* ne */
            put_u32(rv_r(0x20, rt, rs, 0, 5, 0x33));
            put_u32(rv_r(0x00, 5, 0, 3, rd, 0x33)); /* sltu rd, x0, t0 */
            break;
        case 13: /* lt */
            put_u32(rv_r(0x00, rt, rs, 2, rd, 0x33)); /* slt rd, rs, rt */
            break;
        case 14: /* le: !(rt < rs) */
            put_u32(rv_r(0x00, rs, rt, 2, 5, 0x33));
            put_u32(rv_i(1, 5, 4, rd, 0x13)); /* xori rd, t0, 1 */
            break;
        case 15: /* gt: rt < rs */
            put_u32(rv_r(0x00, rs, rt, 2, rd, 0x33));
            break;
        case 16: /* ge: !(rs < rt) */
            put_u32(rv_r(0x00, rt, rs, 2, 5, 0x33));
            put_u32(rv_i(1, 5, 4, rd, 0x13));
            break;
        }
        break;
    }

    case 2: /* ADDI */
        if (rd == 0) break;
        if (simm >= -2048 && simm <= 2047) {
            put_u32(rv_i(simm, rs, 0, rd, 0x13));
        } else {
            emit_li(5, simm);
            put_u32(rv_r(0, 5, rs, 0, rd, 0x33));
        }
        break;

    case 3: /* LUI rd, rs, uimm16 */
        if (rd == 0) break;
        if (rs == 0) {
            put_u32(rv_u(imm16 << 4, rd, 0x37));
        } else {
            put_u32(rv_u(imm16 << 4, 5, 0x37));
            put_u32(rv_i(16, rs, 1, 6, 0x13));
            put_u32(rv_i(16, 6, 5, 6, 0x13));
            put_u32(rv_r(0, 6, 5, 6, rd, 0x33));
        }
        break;

    case 4: /* ORI */
        if (rd == 0) break;
        emit_li(5, imm16);
        put_u32(rv_r(0, 5, rs, 6, rd, 0x33));
        break;

    case 5: /* ANDI */
        if (rd == 0) break;
        emit_li(5, imm16);
        put_u32(rv_r(0, 5, rs, 7, rd, 0x33));
        break;

    case 6: /* SHLI */
        if (rd != 0) put_u32(rv_i(imm16 & 31, rs, 1, rd, 0x13));
        break;

    case 7: /* SHRI */
        if (rd != 0) put_u32(rv_i(imm16 & 31, rs, 5, rd, 0x13));
        break;

    case 8: /* LDW */
        emit_li(5, simm);
        put_u32(rv_r(0, rs, 5, 0, 5, 0x33));
        put_u32(rv_j(RT_LDW - (VADDR + out_pos), 1));
        if (rd != 0) put_u32(rv_i(0, 6, 0, rd, 0x13));
        break;

    case 9: /* STW */
        emit_li(5, simm);
        put_u32(rv_r(0, rs, 5, 0, 5, 0x33));
        put_u32(rv_i(0, rd, 0, 6, 0x13));
        put_u32(rv_j(RT_STW - (VADDR + out_pos), 1));
        break;

    case 10: /* LDB */
        if (rd == 0) break;
        emit_li(5, simm);
        put_u32(rv_r(0, rs, 5, 0, 5, 0x33));
        put_u32(rv_r(0, 4, 5, 0, 5, 0x33));
        put_u32(rv_i(0, 5, 4, rd, 0x03));
        break;

    case 11: /* STB */
        emit_li(5, simm);
        put_u32(rv_r(0, rs, 5, 0, 5, 0x33));
        put_u32(rv_r(0, 4, 5, 0, 5, 0x33));
        put_u32(rv_s(0, rd, 5, 0, 0x23));
        break;

    case 12: { /* BEQ */
        int tgt_vaddr = CODE_BASE + ((guest_pc + 4 + simm * 4) << 3);
        put_u32(rv_b(8, rs, rd, 1)); /* bne rd, rs, +8 */
        put_u32(rv_j(tgt_vaddr - (VADDR + out_pos), 0));
        break;
    }

    case 13: { /* BNE */
        int tgt_vaddr = CODE_BASE + ((guest_pc + 4 + simm * 4) << 3);
        put_u32(rv_b(8, rs, rd, 0)); /* beq rd, rs, +8 */
        put_u32(rv_j(tgt_vaddr - (VADDR + out_pos), 0));
        break;
    }

    case 14: { /* BLT */
        int tgt_vaddr = CODE_BASE + ((guest_pc + 4 + simm * 4) << 3);
        put_u32(rv_b(8, rs, rd, 5)); /* bge rd, rs, +8 */
        put_u32(rv_j(tgt_vaddr - (VADDR + out_pos), 0));
        break;
    }

    case 15: /* JAL / JALR */
        if (rs_g == 0) {
            int tgt_vaddr = CODE_BASE + ((guest_pc + 4 + simm * 4) << 3);
            if (rd != 0) emit_li(rd, guest_pc + 4);
            put_u32(rv_j(tgt_vaddr - (VADDR + out_pos), 0));
        } else {
            emit_li(5, simm);
            put_u32(rv_r(0, rs, 5, 0, 5, 0x33)); /* t0 = rs + simm */
            put_u32(rv_i(3, 5, 1, 5, 0x13));     /* t0 <<= 3 (32B per 4B guest insn) */
            put_u32(rv_r(0, 3, 5, 0, 5, 0x33));  /* t0 += CODE_BASE */
            if (rd != 0) emit_li(rd, guest_pc + 4);
            put_u32(rv_i(0, 5, 0, 0, 0x67));     /* jalr x0, t0, 0 */
        }
        break;
    }

    while (out_pos < slot_end) emit_nop();
}

int main() {
    int c = 0;
    while ((c = getc()) >= 0) {
        in_bin[in_len] = c;
        in_len++;
    }
    int n_insns = (in_len + 3) >> 2;
    int code_bytes = n_insns * 32;
    int data_off = CODE_OFF + code_bytes;
    int data_vaddr = VADDR + data_off;
    int total_filesz = data_off + in_len;

    emit_elf_header(total_filesz);
    emit_runtime(data_vaddr, in_len);

    for (int i = 0; i < n_insns; i++) {
        int off = i * 4;
        int b0 = (off < in_len) ? in_bin[off] : 0;
        int b1 = (off + 1 < in_len) ? in_bin[off + 1] : 0;
        int b2 = (off + 2 < in_len) ? in_bin[off + 2] : 0;
        int b3 = (off + 3 < in_len) ? in_bin[off + 3] : 0;
        int insn = (b0 << 24) | (b1 << 16) | (b2 << 8) | b3;
        translate_insn(off, insn);
    }

    /* Append original guest binary bytes (copied to GUEST_MEM at startup) */
    for (int i = 0; i < in_len; i++) {
        put_u8(in_bin[i]);
    }
    return 0;
}
