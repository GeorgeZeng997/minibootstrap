/*
 * Stage 4: boot2x64 — BootCPU-32 to Native Linux x86-64 Static ELF64 Compiler
 *
 * Written in MiniC-2 and compiled by our bootstrapped c1_stage3 + asm1!
 * Reads any BootCPU-32 binary on stdin and emits a standalone, zero-dependency
 * static Linux x86-64 ELF64 executable on stdout (runs directly on bare x86-64
 * Linux silicon with ZERO VM, ZERO QEMU, and ZERO libc!).
 *
 * Memory map (single PT_LOAD segment at VADDR 0x00400000, memsz = 3 MiB):
 *   0x00400000 .. 0x00400077 : ELF64 header (64B) + 1 PT_LOAD PHDR (56B)
 *   0x00400080 .. 0x004001FF : _elf_start + Linux syscall runtime RT_SYS (0x400100)
 *   0x00400200 .. CODE_END   : Compiled x86-64 code (32B slot per BootCPU-32 insn)
 *   CODE_END   .. DATA_END   : Embedded original BootCPU-32 binary bytes
 *   0x005C0000 .. 0x005C003F : Guest register file r0..r15 (r14)
 *   0x00600000 .. 0x006FFFFF : 1 MiB zero-initialized guest RAM (r15)
 */

#define VADDR        0x00400000
#define ENTRY_VA     0x00400080
#define RT_SYS_VA    0x00400100
#define CODE_OFF     0x00000200
#define CODE_VA      0x00400200
#define REGS_VA      0x005C0000
#define GUEST_MEM_VA 0x00600000
#define TOTAL_MEM    0x00300000

char in_bin[98304];
int in_len;
int out_pos;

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

void put_u64(int lo, int hi) {
    put_u32(lo);
    put_u32(hi);
}

void pad_to(int target) {
    while (out_pos < target) put_u8(0);
}

void pad_nop(int target) {
    while (out_pos < target) put_u8(0x90);
}

/* ======================== X86-64 MICRO-EMITTERS ======================== */

void emit_load_eax(int r) {
    if (r == 0) {
        put_u8(0x31); put_u8(0xC0);                   /* xor eax, eax */
    } else {
        put_u8(0x41); put_u8(0x8B); put_u8(0x46);     /* mov eax, [r14 + 4*r] */
        put_u8(r * 4);
    }
}

void emit_load_ecx(int r) {
    if (r == 0) {
        put_u8(0x31); put_u8(0xC9);                   /* xor ecx, ecx */
    } else {
        put_u8(0x41); put_u8(0x8B); put_u8(0x4E);     /* mov ecx, [r14 + 4*r] */
        put_u8(r * 4);
    }
}

void emit_store_eax(int r) {
    if (r != 0) {
        put_u8(0x41); put_u8(0x89); put_u8(0x46);     /* mov [r14 + 4*r], eax */
        put_u8(r * 4);
    }
}

void emit_store_ecx(int r) {
    if (r != 0) {
        put_u8(0x41); put_u8(0x89); put_u8(0x4E);     /* mov [r14 + 4*r], ecx */
        put_u8(r * 4);
    }
}

/* ======================== ELF64 HEADER & RUNTIME ======================== */

void emit_elf64_header(int filesz) {
    /* e_ident (16B): ELF64, little-endian, version 1 */
    put_u8(0x7F); put_u8('E'); put_u8('L'); put_u8('F');
    put_u8(2); put_u8(1); put_u8(1); put_u8(0);
    for (int i = 0; i < 8; i++) put_u8(0);

    put_u16(2);              /* e_type = ET_EXEC */
    put_u16(62);             /* e_machine = EM_X86_64 */
    put_u32(1);              /* e_version */
    put_u64(ENTRY_VA, 0);    /* e_entry */
    put_u64(64, 0);          /* e_phoff */
    put_u64(0, 0);           /* e_shoff */
    put_u32(0);              /* e_flags */
    put_u16(64);             /* e_ehsize */
    put_u16(56);             /* e_phentsize */
    put_u16(1);              /* e_phnum */
    put_u16(0);              /* e_shentsize */
    put_u16(0);              /* e_shnum */
    put_u16(0);              /* e_shstrndx */

    /* Single PT_LOAD PHDR (56B) */
    put_u32(1);              /* p_type = PT_LOAD */
    put_u32(7);              /* p_flags = PF_R | PF_W | PF_X */
    put_u64(0, 0);           /* p_offset */
    put_u64(VADDR, 0);       /* p_vaddr */
    put_u64(VADDR, 0);       /* p_paddr */
    put_u64(filesz, 0);      /* p_filesz */
    put_u64(TOTAL_MEM, 0);   /* p_memsz */
    put_u64(0x1000, 0);      /* p_align */
}

void emit_elf64_runtime(int data_va) {
    /* --- _elf_start at 0x00400080 (file offset 0x0080) --- */
    pad_nop(0x0080);
    put_u8(0x41); put_u8(0xBD); put_u32(CODE_VA);       /* mov r13d, CODE_VA */
    put_u8(0x41); put_u8(0xBE); put_u32(REGS_VA);       /* mov r14d, REGS_VA */
    put_u8(0x41); put_u8(0xBF); put_u32(GUEST_MEM_VA);  /* mov r15d, GUEST_MEM_VA */

    /* Copy in_len bytes from data_va to GUEST_MEM_VA */
    put_u8(0xBE); put_u32(data_va);                     /* mov esi, data_va */
    put_u8(0x4C); put_u8(0x89); put_u8(0xFF);           /* mov rdi, r15 */
    put_u8(0xB9); put_u32(in_len);                      /* mov ecx, in_len */
    put_u8(0xFC);                                       /* cld */
    put_u8(0xF3); put_u8(0xA4);                         /* rep movsb */

    /* Init guest sp = 0x000F0000 and jump to CODE_VA */
    put_u8(0x41); put_u8(0xC7); put_u8(0x46); put_u8(60); put_u32(0x000F0000);
    put_u8(0x41); put_u8(0xFF); put_u8(0xE5);           /* jmp r13 */

    /* --- RT_SYS at 0x00400100 (file offset 0x0100) --- */
    /* Input: eax = sys_id (0=halt, 1=getc, 2=putc, 3=puterr), ecx = arg */
    pad_nop(0x0100);

    /* if eax == 0 -> SYS_exit(60) with edi = ecx */
    put_u8(0x85); put_u8(0xC0);                         /* test eax, eax (2B) */
    put_u8(0x75); put_u8(9);                            /* jnz +9 (skips 2+5+2=9B) */
    put_u8(0x89); put_u8(0xCF);                         /* mov edi, ecx (2B) */
    put_u8(0xB8); put_u32(60);                          /* mov eax, 60 (5B) */
    put_u8(0x0F); put_u8(0x05);                         /* syscall (2B) */

    /* if eax != 1 -> do_write (+39B) */
    put_u8(0x83); put_u8(0xF8); put_u8(1);              /* cmp eax, 1 (3B) */
    put_u8(0x75); put_u8(39);                           /* jnz +39 -> do_write */

    /* getc: read(0, rsp, 1) (39 bytes total) */
    put_u8(0x48); put_u8(0x83); put_u8(0xEC); put_u8(8); /* sub rsp, 8 (4B) */
    put_u8(0x31); put_u8(0xFF);                          /* xor edi, edi (2B) */
    put_u8(0x48); put_u8(0x89); put_u8(0xE6);            /* mov rsi, rsp (3B) */
    put_u8(0xBA); put_u32(1);                            /* mov edx, 1 (5B) */
    put_u8(0x31); put_u8(0xC0);                          /* xor eax, eax (2B: SYS_read=0) */
    put_u8(0x0F); put_u8(0x05);                          /* syscall (2B) */
    put_u8(0x83); put_u8(0xF8); put_u8(1);               /* cmp eax, 1 (3B) */
    put_u8(0x75); put_u8(6);                             /* jne +6 -> eof (skips 4+2=6B) */
    put_u8(0x0F); put_u8(0xB6); put_u8(0x04); put_u8(0x24); /* movzx eax, byte [rsp] (4B) */
    put_u8(0xEB); put_u8(5);                             /* jmp +5 -> ret (skips 5B) */
    put_u8(0xB8); put_u32(-1);                           /* eof: mov eax, -1 (5B) */
    put_u8(0x48); put_u8(0x83); put_u8(0xC4); put_u8(8); /* add rsp, 8 (4B) */
    put_u8(0xC3);                                        /* ret (1B) */

    /* do_write: write(eax-1, rsp, 1) */
    put_u8(0x48); put_u8(0x83); put_u8(0xEC); put_u8(8); /* sub rsp, 8 */
    put_u8(0x88); put_u8(0x0C); put_u8(0x24);            /* mov [rsp], cl */
    put_u8(0x8D); put_u8(0x78); put_u8(0xFF);            /* lea edi, [rax - 1] (fd 1 or 2) */
    put_u8(0x48); put_u8(0x89); put_u8(0xE6);            /* mov rsi, rsp */
    put_u8(0xBA); put_u32(1);                            /* mov edx, 1 */
    put_u8(0xB8); put_u32(1);                            /* mov eax, 1 (SYS_write) */
    put_u8(0x0F); put_u8(0x05);                          /* syscall */
    put_u8(0x48); put_u8(0x83); put_u8(0xC4); put_u8(8); /* add rsp, 8 */
    put_u8(0xC3);                                        /* ret */

    pad_nop(CODE_OFF);
}

/* ======================== INSTRUCTION TRANSLATOR ======================== */

void translate_insn(int guest_pc, int insn) {
    int op = (insn >> 24) & 255;
    int rd = (insn >> 20) & 15;
    int rs = (insn >> 16) & 15;
    int imm16 = insn & 65535;
    int simm = imm16;
    if (simm >= 32768) simm = simm - 65536;

    int slot_end = out_pos + 32;

    switch (op) {
    case 0: { /* SYS */
        put_u8(0xB8); put_u32(imm16);
        emit_load_ecx(rs);
        int cur_va = VADDR + out_pos;
        put_u8(0xE8); put_u32(RT_SYS_VA - (cur_va + 5));
        if (imm16 == 1) emit_store_eax(rd);
        break;
    }

    case 1: { /* ALU */
        int rt = (imm16 >> 8) & 15;
        int fn = imm16 & 255;
        if (rd == 0) break;
        emit_load_eax(rs);
        emit_load_ecx(rt);
        switch (fn) {
        case 0:  put_u8(0x01); put_u8(0xC8); break;
        case 1:  put_u8(0x29); put_u8(0xC8); break;
        case 2:  put_u8(0x0F); put_u8(0xAF); put_u8(0xC1); break;
        case 3:  put_u8(0x99); put_u8(0xF7); put_u8(0xF9); break;
        case 4:  put_u8(0x99); put_u8(0xF7); put_u8(0xF9); put_u8(0x89); put_u8(0xD0); break;
        case 5:  put_u8(0x21); put_u8(0xC8); break;
        case 6:  put_u8(0x09); put_u8(0xC8); break;
        case 7:  put_u8(0x31); put_u8(0xC8); break;
        case 8:  put_u8(0xD3); put_u8(0xE0); break;
        case 9:  put_u8(0xD3); put_u8(0xE8); break;
        case 10: put_u8(0xD3); put_u8(0xF8); break;
        case 11: put_u8(0x39); put_u8(0xC8); put_u8(0x0F); put_u8(0x94); put_u8(0xC0); put_u8(0x0F); put_u8(0xB6); put_u8(0xC0); break;
        case 12: put_u8(0x39); put_u8(0xC8); put_u8(0x0F); put_u8(0x95); put_u8(0xC0); put_u8(0x0F); put_u8(0xB6); put_u8(0xC0); break;
        case 13: put_u8(0x39); put_u8(0xC8); put_u8(0x0F); put_u8(0x9C); put_u8(0xC0); put_u8(0x0F); put_u8(0xB6); put_u8(0xC0); break;
        case 14: put_u8(0x39); put_u8(0xC8); put_u8(0x0F); put_u8(0x9E); put_u8(0xC0); put_u8(0x0F); put_u8(0xB6); put_u8(0xC0); break;
        case 15: put_u8(0x39); put_u8(0xC8); put_u8(0x0F); put_u8(0x9F); put_u8(0xC0); put_u8(0x0F); put_u8(0xB6); put_u8(0xC0); break;
        case 16: put_u8(0x39); put_u8(0xC8); put_u8(0x0F); put_u8(0x9D); put_u8(0xC0); put_u8(0x0F); put_u8(0xB6); put_u8(0xC0); break;
        }
        emit_store_eax(rd);
        break;
    }

    case 2:
        if (rd == 0) break;
        emit_load_eax(rs);
        put_u8(0x05); put_u32(simm);
        emit_store_eax(rd);
        break;

    case 3:
        if (rd == 0) break;
        emit_load_eax(rs);
        put_u8(0x25); put_u32(0xFFFF);
        put_u8(0x0D); put_u32(imm16 << 16);
        emit_store_eax(rd);
        break;

    case 4:
        if (rd == 0) break;
        emit_load_eax(rs);
        put_u8(0x0D); put_u32(imm16);
        emit_store_eax(rd);
        break;

    case 5:
        if (rd == 0) break;
        emit_load_eax(rs);
        put_u8(0x25); put_u32(imm16);
        emit_store_eax(rd);
        break;

    case 6:
        if (rd == 0) break;
        emit_load_eax(rs);
        put_u8(0xC1); put_u8(0xE0); put_u8(imm16 & 31);
        emit_store_eax(rd);
        break;

    case 7:
        if (rd == 0) break;
        emit_load_eax(rs);
        put_u8(0xC1); put_u8(0xE8); put_u8(imm16 & 31);
        emit_store_eax(rd);
        break;

    case 8: /* LDW */
        if (rd == 0) break;
        emit_load_eax(rs);
        put_u8(0x05); put_u32(simm);
        put_u8(0x41); put_u8(0x8B); put_u8(0x04); put_u8(0x07);
        put_u8(0x0F); put_u8(0xC8);
        emit_store_eax(rd);
        break;

    case 9: /* STW */
        emit_load_eax(rs);
        put_u8(0x05); put_u32(simm);
        emit_load_ecx(rd);
        put_u8(0x0F); put_u8(0xC9);
        put_u8(0x41); put_u8(0x89); put_u8(0x0C); put_u8(0x07);
        break;

    case 10: /* LDB */
        if (rd == 0) break;
        emit_load_eax(rs);
        put_u8(0x05); put_u32(simm);
        put_u8(0x41); put_u8(0x0F); put_u8(0xB6); put_u8(0x04); put_u8(0x07);
        emit_store_eax(rd);
        break;

    case 11: /* STB */
        emit_load_eax(rs);
        put_u8(0x05); put_u32(simm);
        emit_load_ecx(rd);
        put_u8(0x41); put_u8(0x88); put_u8(0x0C); put_u8(0x07);
        break;

    case 12:
    case 13:
    case 14: {
        int tgt_va = CODE_VA + ((guest_pc + 4 + simm * 4) << 3);
        emit_load_eax(rd);
        emit_load_ecx(rs);
        put_u8(0x39); put_u8(0xC8);
        int cur_va = VADDR + out_pos;
        put_u8(0x0F);
        if (op == 12) put_u8(0x84);
        else if (op == 13) put_u8(0x85);
        else put_u8(0x8C);
        put_u32(tgt_va - (cur_va + 6));
        break;
    }

    case 15:
        if (rs == 0) {
            int tgt_va = CODE_VA + ((guest_pc + 4 + simm * 4) << 3);
            if (rd != 0) {
                put_u8(0xB8); put_u32(guest_pc + 4);
                emit_store_eax(rd);
            }
            int cur_va = VADDR + out_pos;
            put_u8(0xE9); put_u32(tgt_va - (cur_va + 5));
        } else {
            emit_load_eax(rs);
            put_u8(0x05); put_u32(simm);
            put_u8(0x48); put_u8(0xC1); put_u8(0xE0); put_u8(3);
            put_u8(0x4C); put_u8(0x01); put_u8(0xE8);
            if (rd != 0) {
                put_u8(0xB9); put_u32(guest_pc + 4);
                emit_store_ecx(rd);
            }
            put_u8(0xFF); put_u8(0xE0);
        }
        break;
    }

    pad_nop(slot_end);
}

int main() {
    int c = 0;
    while ((c = getc()) >= 0) {
        in_bin[in_len] = c;
        in_len++;
    }
    int n_insns = (in_len + 3) >> 2;
    int data_off = CODE_OFF + n_insns * 32;
    int data_va = VADDR + data_off;
    int total_filesz = data_off + in_len;

    emit_elf64_header(total_filesz);
    emit_elf64_runtime(data_va);

    for (int i = 0; i < n_insns; i++) {
        int off = i * 4;
        int b0 = (off < in_len) ? in_bin[off] : 0;
        int b1 = (off + 1 < in_len) ? in_bin[off + 1] : 0;
        int b2 = (off + 2 < in_len) ? in_bin[off + 2] : 0;
        int b3 = (off + 3 < in_len) ? in_bin[off + 3] : 0;
        int insn = (b0 << 24) | (b1 << 16) | (b2 << 8) | b3;
        translate_insn(off, insn);
    }

    for (int i = 0; i < in_len; i++) put_u8(in_bin[i]);
    return 0;
}
