/*
 * Stage 4 (Direction E / MiniOS-RV32): boot2rv32_bare — Bare-Metal RV32IM OS Runtime + Compiler
 *
 * Emits a standalone bare-metal ELF32 kernel bootable directly on
 *   qemu-system-riscv32 -machine virt -bios none -nographic -kernel build/minios.bare.elf
 * with ZERO Linux kernel, ZERO OpenSBI, and ZERO libc!
 *
 * Hardware MMIO (QEMU virt board):
 *   0x10000000 : NS16550A UART0 THR/RBR (putc / getc)
 *   0x10000005 : NS16550A UART0 LSR (bit 0 = Data Ready)
 *   0x02004000 : CLINT mtimecmp (lo/hi)
 *   0x0200BFF8 : CLINT mtime (lo/hi)
 *   0x00100000 : SiFive Test Finisher (0x5555 = PASS poweroff, (rc<<16)|0x3333 = FAIL)
 *
 * Memory map (RAM starts at 0x80000000 on QEMU virt; ELF p_off=0x1000 -> p_paddr=0x80000000):
 *   0x80000000 .. 0x800007FF : M-mode runtime (RT_START at 0x80000000, CLINT timer, ecall trap, scheduler, MMIO)
 *   0x80000800 .. 0x801FFDFF : Compiled RV32IM code (32B slot/insn) + embedded guest binary
 *   0x801FFE00 .. 0x801FFE7F : M-mode trap register save frame (29 words: x1, x5..x31, mepc)
 *   0x80200000 .. 0x802FFFFF : 1 MiB guest RAM (GUEST_MEM)
 *
 * Kernel Hardware Mailbox in Guest RAM (0x000FF000..0x000FF05F, big-endian 32-bit words):
 *   0x000FF000 : hw_ticks          0x000FF014 : sched_enabled
 *   0x000FF004 : hw_mtime_lo       0x000FF018 : sched_ring_addr
 *   0x000FF008 : hw_ecall_count    0x000FF01C : sched_count
 *   0x000FF00C : hw_preempt_count  0x000FF020 : sched_cur_idx
 *   0x000FF010 : hw_misa           0x000FF040 : HW_ECALL_TRIG (write sysno -> real ecall!)
 *   0x000FF044..0x000FF04C : ecall_arg0..2    0x000FF050 : ecall_ret
 */

#define VADDR       0x80000000
#define ELF_IMG_OFF 0x00001000
#define CODE_OFF    0x00000800
#define CODE_BASE   0x80000800
#define GUEST_MEM   0x80200000
#define TOTAL_MEM   0x00300000
#define TRAP_FRAME  0x801FFE00
#define RT_START    0x80000000

char in_bin[98304];
int in_len;
int out_pos;

int rt_code[600];
int rt_pc;
int rt_ldw_addr;
int rt_stw_addr;
int rt_sys_addr;
int rt_bswap_off;
int rt_ctx_off;
int j_bswap_misa;
int patch_mtvec;
int exit_patches[16];
int n_exit;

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

int rv_csr(int csr, int rs1, int f3, int rd) {
    return rv_i(csr, rs1, f3, rd, 0x73);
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

void rt_emit(int insn) {
    rt_code[rt_pc >> 2] = insn;
    rt_pc = rt_pc + 4;
}

void rt_li(int rd, int val) {
    if (val >= -2048 && val <= 2047) {
        rt_emit(rv_i(val, 0, 0, rd, 0x13));
        return;
    }
    int lo = val & 4095;
    if (lo >= 2048) lo = lo - 4096;
    int hi = (val - lo) >> 12;
    rt_emit(rv_u(hi, rd, 0x37));
    rt_emit(rv_i(lo, rd, 0, rd, 0x13));
}

void rt_patch_b(int at, int target, int rs2, int rs1, int f3) {
    rt_code[at >> 2] = rv_b(target - at, rs2, rs1, f3);
}

void rt_patch_j(int at, int target, int rd) {
    rt_code[at >> 2] = rv_j(target - at, rd);
}

void rt_add_exit() {
    exit_patches[n_exit] = rt_pc;
    n_exit++;
    rt_emit(0);
}

void rt_emit_arm_clint() {
    /* Read CLINT mtime (0x0200BFF8), add 50000 with 64-bit carry, write mtimecmp (0x02004000).
       Leaves old mtime_lo in x18. */
    rt_li(6, 0x0200BFF8);
    rt_emit(rv_i(0, 6, 2, 18, 0x03));
    rt_emit(rv_i(4, 6, 2, 19, 0x03));
    rt_li(7, 50000);
    rt_emit(rv_r(0, 7, 18, 0, 20, 0x33));
    rt_emit(rv_r(0, 18, 20, 3, 21, 0x33));
    rt_emit(rv_r(0, 21, 19, 0, 19, 0x33));
    rt_li(6, 0x02004000);
    rt_emit(rv_i(-1, 0, 0, 7, 0x13));
    rt_emit(rv_s(4, 7, 6, 2, 0x23));
    rt_emit(rv_s(0, 20, 6, 2, 0x23));
    rt_emit(rv_s(4, 19, 6, 2, 0x23));
}

void rt_emit_mb_inc(int off) {
    /* Increment big-endian mailbox word at off(x15) */
    rt_emit(rv_i(off, 15, 2, 10, 0x03));
    rt_emit(rv_j(rt_bswap_off - rt_pc, 8));
    rt_emit(rv_i(1, 10, 0, 10, 0x13));
    rt_emit(rv_j(rt_bswap_off - rt_pc, 8));
    rt_emit(rv_s(off, 10, 15, 2, 0x23));
}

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
    put_u32(ELF_IMG_OFF);/* p_offset = 0x1000 so RT_START is loaded right at 0x80000000! */
    put_u32(VADDR);
    put_u32(VADDR);      /* p_paddr = 0x80000000 for QEMU bare-metal -kernel */
    put_u32(filesz);
    put_u32(TOTAL_MEM);
    put_u32(7);
    put_u32(0x1000);
    pad_to(ELF_IMG_OFF);
    out_pos = 0;         /* out_pos now tracks offset from VADDR (0x80000000) */
}

void emit_rt_start(int data_vaddr, int bin_len) {
    rt_li(3, CODE_BASE);                         /* x3 (gp) = CODE_BASE */
    rt_li(4, GUEST_MEM);                         /* x4 (tp) = GUEST_MEM */

    /* Zero 1 MiB GUEST_MEM (262144 words) */
    rt_emit(rv_i(0, 4, 0, 6, 0x13));
    rt_li(7, 262144);
    int zloop = rt_pc;
    int zbr = rt_pc; rt_emit(0);
    rt_emit(rv_s(0, 0, 6, 2, 0x23));
    rt_emit(rv_i(4, 6, 0, 6, 0x13));
    rt_emit(rv_i(-1, 7, 0, 7, 0x13));
    rt_emit(rv_j(zloop - rt_pc, 0));
    rt_patch_b(zbr, rt_pc, 0, 7, 0);

    /* Copy bin_len bytes from data_vaddr to GUEST_MEM */
    rt_li(5, data_vaddr);
    rt_emit(rv_i(0, 4, 0, 6, 0x13));
    rt_li(7, bin_len);
    int cloop = rt_pc;
    int cbr = rt_pc; rt_emit(0);
    rt_emit(rv_i(0, 5, 4, 10, 0x03));
    rt_emit(rv_s(0, 10, 6, 0, 0x23));
    rt_emit(rv_i(1, 5, 0, 5, 0x13));
    rt_emit(rv_i(1, 6, 0, 6, 0x13));
    rt_emit(rv_i(-1, 7, 0, 7, 0x13));
    rt_emit(rv_j(cloop - rt_pc, 0));
    rt_patch_b(cbr, rt_pc, 0, 7, 0);

    /* Store real CSR misa (0x301) big-endian at GUEST_MEM + 0x000FF010 */
    rt_emit(rv_u(0x802FF, 15, 0x37));
    rt_emit(rv_csr(0x301, 0, 2, 10));
    j_bswap_misa = rt_pc; rt_emit(0);
    rt_emit(rv_s(0x10, 10, 15, 2, 0x23));

    /* Set mscratch = TRAP_FRAME and mtvec = RT_TRAP */
    rt_li(5, TRAP_FRAME);
    rt_emit(rv_csr(0x340, 5, 1, 0));
    rt_emit(rv_u(0x80000, 5, 0x37));
    patch_mtvec = rt_pc; rt_emit(0);
    rt_emit(rv_csr(0x305, 5, 1, 0));

    /* Arm CLINT mtimecmp = mtime + 50000 */
    rt_emit_arm_clint();

    /* Enable mie.MTIE (0x80) and mstatus.MPP=3 | MIE=1 (0x1808) */
    rt_emit(rv_i(0x80, 0, 0, 5, 0x13));
    rt_emit(rv_csr(0x304, 5, 2, 0));
    rt_li(5, 0x1808);
    rt_emit(rv_csr(0x300, 5, 2, 0));

    /* Clear scratch guest regs, init guest sp (x31) = 0x000F0000, jump CODE_BASE */
    rt_emit(rv_i(0, 0, 0, 18, 0x13));
    rt_emit(rv_i(0, 0, 0, 19, 0x13));
    rt_emit(rv_i(0, 0, 0, 20, 0x13));
    rt_emit(rv_i(0, 0, 0, 21, 0x13));
    rt_li(31, 0x000F0000);
    rt_emit(rv_i(0, 3, 0, 0, 0x67));
}

void emit_rt_mem_sys() {
    /* --- RT_BSWAP: swap endianness of a0 (x10), clobbers a1/a2, link x8 --- */
    rt_bswap_off = rt_pc;
    rt_patch_j(j_bswap_misa, rt_bswap_off, 8);
    rt_emit(rv_i(24, 10, 5, 11, 0x13));
    rt_emit(rv_i(16, 10, 5, 12, 0x13));
    rt_emit(rv_i(255, 12, 7, 12, 0x13));
    rt_emit(rv_i(8, 12, 1, 12, 0x13));
    rt_emit(rv_r(0, 12, 11, 6, 11, 0x33));
    rt_emit(rv_i(8, 10, 5, 12, 0x13));
    rt_emit(rv_i(255, 12, 7, 12, 0x13));
    rt_emit(rv_i(16, 12, 1, 12, 0x13));
    rt_emit(rv_r(0, 12, 11, 6, 11, 0x33));
    rt_emit(rv_i(24, 10, 1, 12, 0x13));
    rt_emit(rv_r(0, 12, 11, 6, 10, 0x33));
    rt_emit(rv_i(0, 8, 0, 0, 0x67));

    /* --- RT_LDW: big-endian load from GUEST_MEM + t0 -> t1 --- */
    rt_ldw_addr = VADDR + rt_pc;
    rt_emit(rv_r(0, 4, 5, 0, 5, 0x33));
    rt_emit(rv_i(0, 5, 4, 6, 0x03));
    rt_emit(rv_i(8, 6, 1, 6, 0x13));
    rt_emit(rv_i(1, 5, 4, 7, 0x03));
    rt_emit(rv_r(0, 7, 6, 6, 6, 0x33));
    rt_emit(rv_i(8, 6, 1, 6, 0x13));
    rt_emit(rv_i(2, 5, 4, 7, 0x03));
    rt_emit(rv_r(0, 7, 6, 6, 6, 0x33));
    rt_emit(rv_i(8, 6, 1, 6, 0x13));
    rt_emit(rv_i(3, 5, 4, 7, 0x03));
    rt_emit(rv_r(0, 7, 6, 6, 6, 0x33));
    rt_emit(rv_i(0, 1, 0, 0, 0x67));

    /* --- RT_STW: big-endian store t1 to GUEST_MEM + t0 (hooks 0x000FF040 -> real ecall!) --- */
    rt_stw_addr = VADDR + rt_pc;
    rt_li(7, 0x000FF040);
    int br_norm_stw = rt_pc; rt_emit(0);
    rt_emit(rv_i(0, 6, 0, 17, 0x13));            /* mv a7 (x17), t1 (x6) */
    rt_emit(0x00000073);                         /* real RISC-V ecall! */
    rt_emit(rv_i(0, 1, 0, 0, 0x67));
    rt_patch_b(br_norm_stw, rt_pc, 7, 5, 1);
    rt_emit(rv_r(0, 4, 5, 0, 5, 0x33));
    rt_emit(rv_i(24, 6, 5, 7, 0x13));
    rt_emit(rv_s(0, 7, 5, 0, 0x23));
    rt_emit(rv_i(16, 6, 5, 7, 0x13));
    rt_emit(rv_s(1, 7, 5, 0, 0x23));
    rt_emit(rv_i(8, 6, 5, 7, 0x13));
    rt_emit(rv_s(2, 7, 5, 0, 0x23));
    rt_emit(rv_s(3, 6, 5, 0, 0x23));
    rt_emit(rv_i(0, 1, 0, 0, 0x67));

    /* --- RT_SYS: BootCPU trap 0 (halt), 1 (UART getc), 2/3 (UART putc) --- */
    rt_sys_addr = VADDR + rt_pc;
    int br_not_halt = rt_pc; rt_emit(0);
    rt_emit(rv_u(0x00100, 7, 0x37));             /* SiFive Test Finisher 0x00100000 */
    int br_fail = rt_pc; rt_emit(0);
    rt_emit(rv_u(5, 10, 0x37));
    rt_emit(rv_i(0x555, 10, 0, 10, 0x13));
    int j_fin = rt_pc; rt_emit(0);
    rt_patch_b(br_fail, rt_pc, 0, 6, 1);
    rt_emit(rv_i(16, 6, 1, 10, 0x13));
    rt_emit(rv_u(3, 5, 0x37));
    rt_emit(rv_i(0x333, 5, 0, 5, 0x13));
    rt_emit(rv_r(0, 5, 10, 6, 10, 0x33));
    rt_patch_j(j_fin, rt_pc, 0);
    rt_emit(rv_s(0, 10, 7, 2, 0x23));
    rt_emit(rv_j(0, 0));

    rt_patch_b(br_not_halt, rt_pc, 0, 5, 1);
    rt_emit(rv_u(0x10000, 7, 0x37));             /* NS16550A UART0 0x10000000 */
    rt_emit(rv_i(1, 0, 0, 11, 0x13));
    int br_putc = rt_pc; rt_emit(0);
    int gloop = rt_pc;
    rt_emit(rv_i(5, 7, 4, 10, 0x03));
    rt_emit(rv_i(1, 10, 7, 10, 0x13));
    rt_emit(rv_b(gloop - rt_pc, 0, 10, 0));
    rt_emit(rv_i(0, 7, 4, 10, 0x03));
    rt_emit(rv_i(0, 1, 0, 0, 0x67));
    rt_patch_b(br_putc, rt_pc, 11, 5, 1);
    rt_emit(rv_s(0, 6, 7, 0, 0x23));
    rt_emit(rv_i(0, 1, 0, 0, 0x67));
}

void emit_rt_ctx_switch() {
    rt_ctx_off = rt_pc;
    rt_emit(rv_i(0x1C, 15, 2, 10, 0x03));
    rt_emit(rv_j(rt_bswap_off - rt_pc, 8));
    rt_emit(rv_i(0, 10, 0, 18, 0x13));           /* x18 = sched_count */
    rt_emit(rv_i(2, 0, 0, 5, 0x13));
    int br_ctx_ret = rt_pc; rt_emit(0);

    rt_emit(rv_i(0x18, 15, 2, 10, 0x03));
    rt_emit(rv_j(rt_bswap_off - rt_pc, 8));
    rt_emit(rv_r(0, 10, 4, 0, 19, 0x33));        /* x19 = GUEST_MEM + ring_addr */

    rt_emit(rv_i(0x20, 15, 2, 10, 0x03));
    rt_emit(rv_j(rt_bswap_off - rt_pc, 8));
    rt_emit(rv_i(0, 10, 0, 20, 0x13));           /* x20 = cur_idx */

    /* Save 29 words: TRAP_FRAME (x2) -> GUEST_MEM + ring[cur_idx] */
    rt_emit(rv_i(2, 20, 1, 5, 0x13));
    rt_emit(rv_r(0, 5, 19, 0, 5, 0x33));
    rt_emit(rv_i(0, 5, 2, 10, 0x03));
    rt_emit(rv_j(rt_bswap_off - rt_pc, 8));
    rt_emit(rv_r(0, 10, 4, 0, 6, 0x33));
    rt_emit(rv_i(0, 2, 0, 5, 0x13));
    rt_emit(rv_i(29, 0, 0, 7, 0x13));
    int sloop = rt_pc;
    rt_emit(rv_i(0, 5, 2, 10, 0x03));
    rt_emit(rv_s(0, 10, 6, 2, 0x23));
    rt_emit(rv_i(4, 5, 0, 5, 0x13));
    rt_emit(rv_i(4, 6, 0, 6, 0x13));
    rt_emit(rv_i(-1, 7, 0, 7, 0x13));
    rt_emit(rv_b(sloop - rt_pc, 0, 7, 1));

    /* cur_idx = (cur_idx + 1) % sched_count */
    rt_emit(rv_i(1, 20, 0, 20, 0x13));
    int br_nowrap = rt_pc; rt_emit(0);
    rt_emit(rv_i(0, 0, 0, 20, 0x13));
    rt_patch_b(br_nowrap, rt_pc, 18, 20, 4);
    rt_emit(rv_i(0, 20, 0, 10, 0x13));
    rt_emit(rv_j(rt_bswap_off - rt_pc, 8));
    rt_emit(rv_s(0x20, 10, 15, 2, 0x23));

    /* Load 29 words: GUEST_MEM + ring[cur_idx] -> TRAP_FRAME (x2) */
    rt_emit(rv_i(2, 20, 1, 5, 0x13));
    rt_emit(rv_r(0, 5, 19, 0, 5, 0x33));
    rt_emit(rv_i(0, 5, 2, 10, 0x03));
    rt_emit(rv_j(rt_bswap_off - rt_pc, 8));
    rt_emit(rv_r(0, 10, 4, 0, 5, 0x33));
    rt_emit(rv_i(0, 2, 0, 6, 0x13));
    rt_emit(rv_i(29, 0, 0, 7, 0x13));
    int lloop = rt_pc;
    rt_emit(rv_i(0, 5, 2, 10, 0x03));
    rt_emit(rv_s(0, 10, 6, 2, 0x23));
    rt_emit(rv_i(4, 5, 0, 5, 0x13));
    rt_emit(rv_i(4, 6, 0, 6, 0x13));
    rt_emit(rv_i(-1, 7, 0, 7, 0x13));
    rt_emit(rv_b(lloop - rt_pc, 0, 7, 1));
    rt_patch_b(br_ctx_ret, rt_pc, 5, 18, 4);
    rt_emit(rv_i(0, 1, 0, 0, 0x67));
}

void emit_rt_ecall_cases() {
    /* sysno == 1: SYS_GET_TICKS */
    rt_emit(rv_i(1, 0, 0, 5, 0x13));
    int br_s2 = rt_pc; rt_emit(0);
    rt_emit(rv_i(0x00, 15, 2, 10, 0x03));
    rt_emit(rv_s(0x50, 10, 15, 2, 0x23));
    rt_add_exit();

    /* sysno == 2: SYS_GET_MTIME */
    rt_patch_b(br_s2, rt_pc, 5, 16, 1);
    rt_emit(rv_i(2, 0, 0, 5, 0x13));
    int br_s3 = rt_pc; rt_emit(0);
    rt_li(6, 0x0200BFF8);
    rt_emit(rv_i(0, 6, 2, 10, 0x03));
    rt_emit(rv_j(rt_bswap_off - rt_pc, 8));
    rt_emit(rv_s(0x50, 10, 15, 2, 0x23));
    rt_add_exit();

    /* sysno == 3: SYS_GET_MISA */
    rt_patch_b(br_s3, rt_pc, 5, 16, 1);
    rt_emit(rv_i(3, 0, 0, 5, 0x13));
    int br_s4 = rt_pc; rt_emit(0);
    rt_emit(rv_csr(0x301, 0, 2, 10));
    rt_emit(rv_j(rt_bswap_off - rt_pc, 8));
    rt_emit(rv_s(0x50, 10, 15, 2, 0x23));
    rt_add_exit();

    /* sysno == 4: SYS_TASK_INIT(arg0=tcb, arg1=entry_pc, arg2=sp) */
    rt_patch_b(br_s4, rt_pc, 5, 16, 1);
    rt_emit(rv_i(4, 0, 0, 5, 0x13));
    int br_s5 = rt_pc; rt_emit(0);
    rt_emit(rv_i(0x44, 15, 2, 10, 0x03));
    rt_emit(rv_j(rt_bswap_off - rt_pc, 8));
    rt_emit(rv_r(0, 10, 4, 0, 21, 0x33));
    rt_emit(rv_i(0, 21, 0, 5, 0x13));
    rt_emit(rv_i(32, 0, 0, 7, 0x13));
    int tzero = rt_pc;
    rt_emit(rv_s(0, 0, 5, 2, 0x23));
    rt_emit(rv_i(4, 5, 0, 5, 0x13));
    rt_emit(rv_i(-1, 7, 0, 7, 0x13));
    rt_emit(rv_b(tzero - rt_pc, 0, 7, 1));
    rt_emit(rv_i(0x4C, 15, 2, 10, 0x03));
    rt_emit(rv_j(rt_bswap_off - rt_pc, 8));
    rt_emit(rv_s(108, 10, 21, 2, 0x23));         /* tcb[27] = x31 (guest sp) */
    rt_emit(rv_i(0x48, 15, 2, 10, 0x03));
    rt_emit(rv_j(rt_bswap_off - rt_pc, 8));
    rt_emit(rv_i(3, 10, 1, 10, 0x13));
    rt_emit(rv_r(0, 10, 3, 0, 10, 0x33));
    rt_emit(rv_s(112, 10, 21, 2, 0x23));         /* tcb[28] = mepc */
    rt_emit(rv_s(0x50, 0, 15, 2, 0x23));
    rt_add_exit();

    /* sysno == 5: SYS_YIELD */
    rt_patch_b(br_s5, rt_pc, 5, 16, 1);
    rt_emit(rv_i(5, 0, 0, 5, 0x13));
    int br_s6 = rt_pc; rt_emit(0);
    rt_emit(rv_s(0x50, 0, 15, 2, 0x23));
    rt_emit(rv_j(rt_ctx_off - rt_pc, 1));
    rt_add_exit();

    /* sysno == 6: SYS_SCHED_CFG(arg0=en, arg1=ring, arg2=cnt) */
    rt_patch_b(br_s6, rt_pc, 5, 16, 1);
    rt_emit(rv_i(6, 0, 0, 5, 0x13));
    int br_s7 = rt_pc; rt_emit(0);
    rt_emit(rv_i(0x48, 15, 2, 10, 0x03));
    rt_emit(rv_s(0x18, 10, 15, 2, 0x23));
    rt_emit(rv_i(0x4C, 15, 2, 10, 0x03));
    rt_emit(rv_s(0x1C, 10, 15, 2, 0x23));
    rt_emit(rv_s(0x20, 0, 15, 2, 0x23));
    rt_emit(rv_i(0x44, 15, 2, 10, 0x03));
    rt_emit(rv_s(0x14, 10, 15, 2, 0x23));
    rt_emit(rv_s(0x50, 0, 15, 2, 0x23));
    rt_add_exit();

    /* sysno == 7: SYS_UART_POLL */
    rt_patch_b(br_s7, rt_pc, 5, 16, 1);
    rt_emit(rv_i(7, 0, 0, 5, 0x13));
    int br_sdef = rt_pc; rt_emit(0);
    rt_emit(rv_u(0x10000, 6, 0x37));
    rt_emit(rv_i(5, 6, 4, 10, 0x03));
    rt_emit(rv_i(1, 10, 7, 10, 0x13));
    int br_uempty = rt_pc; rt_emit(0);
    rt_emit(rv_i(0, 6, 4, 10, 0x03));
    rt_emit(rv_j(rt_bswap_off - rt_pc, 8));
    rt_emit(rv_s(0x50, 10, 15, 2, 0x23));
    rt_add_exit();
    rt_patch_b(br_uempty, rt_pc, 0, 10, 0);
    rt_patch_b(br_sdef, rt_pc, 5, 16, 1);
    rt_emit(rv_i(-1, 0, 0, 10, 0x13));
    rt_emit(rv_s(0x50, 10, 15, 2, 0x23));
}

void emit_rt_trap() {
    int rt_trap_off = rt_pc;
    rt_code[patch_mtvec >> 2] = rv_i(rt_trap_off, 5, 0, 5, 0x13);

    rt_emit(rv_csr(0x340, 2, 1, 2));             /* csrrw x2, mscratch, x2 */
    rt_emit(rv_s(0, 1, 2, 2, 0x23));             /* save x1 */
    for (int r = 5; r <= 31; r++) {
        rt_emit(rv_s(4 + (r - 5) * 4, r, 2, 2, 0x23));
    }
    rt_emit(rv_csr(0x341, 0, 2, 5));
    rt_emit(rv_s(112, 5, 2, 2, 0x23));           /* save mepc */

    rt_emit(rv_u(0x802FF, 15, 0x37));
    rt_emit(rv_csr(0x342, 0, 2, 5));             /* t0 = mcause */

    /* Case 1: mcause == 0x80000007 (CLINT Machine Timer Interrupt) */
    rt_li(6, 0x80000007);
    int br_not_timer = rt_pc; rt_emit(0);
    rt_emit_arm_clint();
    rt_emit(rv_i(0, 18, 0, 10, 0x13));
    rt_emit(rv_j(rt_bswap_off - rt_pc, 8));
    rt_emit(rv_s(0x04, 10, 15, 2, 0x23));        /* hw_mtime_lo */
    rt_emit_mb_inc(0x00);                        /* hw_ticks++ */

    rt_emit(rv_i(0x14, 15, 2, 10, 0x03));        /* sched_enabled */
    int br_t_no_sched = rt_pc; rt_emit(0);
    rt_emit(rv_i(0x1C, 15, 2, 10, 0x03));        /* sched_count */
    rt_emit(rv_j(rt_bswap_off - rt_pc, 8));
    rt_emit(rv_i(2, 0, 0, 5, 0x13));
    int br_t_few = rt_pc; rt_emit(0);
    rt_emit_mb_inc(0x0C);                        /* hw_preempt_count++ */
    rt_emit(rv_j(rt_ctx_off - rt_pc, 1));
    rt_patch_b(br_t_no_sched, rt_pc, 0, 10, 0);
    rt_patch_b(br_t_few, rt_pc, 5, 10, 4);
    rt_add_exit();

    /* Case 2: mcause == 11 (ecall from M-mode) */
    rt_patch_b(br_not_timer, rt_pc, 6, 5, 1);
    rt_emit(rv_i(11, 0, 0, 6, 0x13));
    int br_not_ecall = rt_pc; rt_emit(0);

    rt_emit(rv_i(112, 2, 2, 5, 0x03));
    rt_emit(rv_i(4, 5, 0, 5, 0x13));
    rt_emit(rv_s(112, 5, 2, 2, 0x23));           /* mepc += 4 */
    rt_emit_mb_inc(0x08);                        /* hw_ecall_count++ */
    rt_emit(rv_i(52, 2, 2, 16, 0x03));           /* x16 = saved a7 */

    emit_rt_ecall_cases();

    /* --- trap_exit: restore mepc + 28 regs and mret --- */
    int trap_exit = rt_pc;
    rt_patch_b(br_not_ecall, trap_exit, 6, 5, 1);
    for (int i = 0; i < n_exit; i++) {
        rt_patch_j(exit_patches[i], trap_exit, 0);
    }
    rt_emit(rv_i(112, 2, 2, 5, 0x03));
    rt_emit(rv_csr(0x341, 5, 1, 0));
    rt_emit(rv_i(0, 2, 2, 1, 0x03));
    for (int r = 5; r <= 31; r++) {
        rt_emit(rv_i(4 + (r - 5) * 4, 2, 2, r, 0x03));
    }
    rt_emit(rv_csr(0x340, 2, 1, 2));
    rt_emit(0x30200073);                         /* mret */
}

int emit_bare_runtime(int data_vaddr, int bin_len) {
    for (int i = 0; i < 600; i++) rt_code[i] = 0x00000013;
    rt_pc = RT_START - VADDR;
    n_exit = 0;

    emit_rt_start(data_vaddr, bin_len);
    emit_rt_mem_sys();
    emit_rt_ctx_switch();
    emit_rt_trap();

    if (rt_pc > CODE_OFF) return 1;

    pad_to(RT_START - VADDR);
    for (int off = RT_START - VADDR; off < CODE_OFF; off += 4) {
        put_u32(rt_code[off >> 2]);
    }
    return 0;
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
        put_u32(rv_j(rt_sys_addr - (VADDR + out_pos), 1));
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
        put_u32(rv_j(rt_ldw_addr - (VADDR + out_pos), 1));
        if (rd != 0) put_u32(rv_i(0, 6, 0, rd, 0x13));
        break;
    case 9:
        emit_li(5, simm); put_u32(rv_r(0, rs, 5, 0, 5, 0x33));
        put_u32(rv_i(0, rd, 0, 6, 0x13));
        put_u32(rv_j(rt_stw_addr - (VADDR + out_pos), 1));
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
    if (emit_bare_runtime(data_vaddr, in_len) != 0) return 99;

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
