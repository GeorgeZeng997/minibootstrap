/*
 * Stage 4: boot2pe64 — BootCPU-32 to Native Windows x64 PE32+ (.exe) Compiler
 *
 * Written in MiniC-2 and compiled by our bootstrapped c1_stage3 + asm1!
 * Reads any BootCPU-32 binary on stdin and emits a standalone, zero-dependency,
 * W^X-compliant native Windows x64 console executable (.exe) on stdout.
 * Imports only 4 Win32 APIs from KERNEL32.dll:
 *   GetStdHandle, ReadFile, WriteFile, ExitProcess.
 *
 * Runtime register convention (all callee-saved under Windows x64 ABI):
 *   r13 = CODE_VA (0x00401200, translated x86-64 slot 0)
 *   r14 = REGS_VA (64-byte BootCPU-32 guest register file r0..r15)
 *   r15 = GUEST_MEM_VA (1 MiB zero-initialized guest RAM)
 *
 * Each 4-byte BootCPU-32 instruction translates to a fixed 32-byte x86-64 slot
 * (slot_addr = CODE_VA + (guest_pc << 3)), with inline `bswap` big-endian loads/stores!
 */

#define IMAGE_BASE   0x00400000
#define TEXT_RVA     0x00001000
#define TEXT_VA      0x00401000
#define RT_SYS_VA    0x00401100
#define CODE_VA      0x00401200
#define CODE_OFF     0x00000400  /* File offset of slot 0 (0x200 hdr + 0x200 stub) */

char in_bin[65536];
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

void put_str_pad(char *s, int total) {
    int i = 0;
    while (s[i] != 0) {
        put_u8(s[i]);
        i++;
    }
    while (i < total) {
        put_u8(0);
        i++;
    }
}

void pad_to(int target) {
    while (out_pos < target) put_u8(0);
}

void pad_nop(int target) {
    while (out_pos < target) put_u8(0x90);
}

int align_up(int v, int a) {
    return ((v + a - 1) / a) * a;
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

/* Emit RIP-relative indirect call: call qword ptr [rip + (target_va - (cur_va + 6))] */
void emit_call_rip(int cur_va, int target_va) {
    put_u8(0xFF); put_u8(0x15);
    put_u32(target_va - (cur_va + 6));
}

/* ======================== PE32+ HEADERS & RUNTIME ======================== */

void emit_pe_headers(int text_vsize, int text_raw, int data_rva, int data_raw) {
    int size_of_image = data_rva + 0x00120000;

    /* DOS Header (64 bytes, 0x000..0x03F) */
    put_u8('M'); put_u8('Z');
    for (int i = 2; i < 0x3C; i++) put_u8(0);
    put_u32(0x40); /* e_lfanew = 0x40 */

    /* PE Signature (4B) + COFF File Header (20B) = 0x040..0x057 */
    put_u8('P'); put_u8('E'); put_u8(0); put_u8(0);
    put_u16(0x8664); /* Machine = AMD64 */
    put_u16(2);      /* NumberOfSections = 2 (.text, .data) */
    put_u32(0);      /* TimeDateStamp */
    put_u32(0);      /* PointerToSymbolTable */
    put_u32(0);      /* NumberOfSymbols */
    put_u16(240);    /* SizeOfOptionalHeader (PE32+) */
    put_u16(0x0022); /* EXECUTABLE_IMAGE | LARGE_ADDRESS_AWARE */

    /* Optional Header PE32+ (240B, 0x058..0x147) */
    put_u16(0x020B); /* Magic = PE32+ */
    put_u8(1); put_u8(0);
    put_u32(text_raw);
    put_u32(data_raw);
    put_u32(0);
    put_u32(TEXT_RVA);      /* AddressOfEntryPoint */
    put_u32(TEXT_RVA);      /* BaseOfCode */
    put_u64(IMAGE_BASE, 0); /* ImageBase = 0x00400000 */
    put_u32(0x1000);        /* SectionAlignment */
    put_u32(0x0200);        /* FileAlignment */
    put_u16(6); put_u16(0); /* OS version 6.0 */
    put_u16(0); put_u16(0); /* Image version */
    put_u16(6); put_u16(0); /* Subsystem version 6.0 */
    put_u32(0);             /* Win32VersionValue */
    put_u32(size_of_image); /* SizeOfImage */
    put_u32(0x0200);        /* SizeOfHeaders */
    put_u32(0);             /* CheckSum */
    put_u16(3);             /* Subsystem = WINDOWS_CUI */
    put_u16(0);             /* DllCharacteristics (non-ASLR fixed base) */
    put_u64(0x100000, 0);   /* SizeOfStackReserve */
    put_u64(0x10000, 0);    /* SizeOfStackCommit */
    put_u64(0x100000, 0);   /* SizeOfHeapReserve */
    put_u64(0x1000, 0);     /* SizeOfHeapCommit */
    put_u32(0);             /* LoaderFlags */
    put_u32(16);            /* NumberOfRvaAndSizes */

    /* 16 Data Directories (16 * 8 = 128B) */
    for (int d = 0; d < 16; d++) {
        if (d == 1) {
            /* Import Directory at data_rva + 0x0000 */
            put_u32(data_rva);
            put_u32(40);
        } else if (d == 12) {
            /* IAT at data_rva + 0x0080 */
            put_u32(data_rva + 0x0080);
            put_u32(40);
        } else {
            put_u32(0);
            put_u32(0);
        }
    }

    /* Section 0: .text (40B) */
    put_str_pad(".text", 8);
    put_u32(text_vsize);
    put_u32(TEXT_RVA);
    put_u32(text_raw);
    put_u32(0x0200);
    put_u32(0); put_u32(0); put_u16(0); put_u16(0);
    put_u32(0x60000020); /* CNT_CODE | MEM_EXECUTE | MEM_READ */

    /* Section 1: .data (40B) */
    put_str_pad(".data", 8);
    put_u32(0x00120000);
    put_u32(data_rva);
    put_u32(data_raw);
    put_u32(0x0200 + text_raw);
    put_u32(0); put_u32(0); put_u16(0); put_u16(0);
    put_u32(0xC0000040); /* CNT_INITIALIZED_DATA | MEM_READ | MEM_WRITE */

    pad_to(0x0200);
}

void emit_pe_runtime(int data_rva) {
    int data_va    = IMAGE_BASE + data_rva;
    int iat_std    = data_va + 0x0080; /* GetStdHandle */
    int iat_read   = data_va + 0x0088; /* ReadFile */
    int iat_write  = data_va + 0x0090; /* WriteFile */
    int iat_exit   = data_va + 0x0098; /* ExitProcess */
    int regs_va    = data_va + 0x0140; /* r14 */
    int embed_va   = data_va + 0x0200; /* embedded guest binary */
    int gmem_va    = data_va + 0x10000; /* r15 (1 MiB guest RAM) */

    /* --- Entrypoint _pe_start at TEXT_VA (0x00401000, file offset 0x0200) --- */
    /* sub rsp, 0x38 (align 16 + shadow space) */
    put_u8(0x48); put_u8(0x83); put_u8(0xEC); put_u8(0x38);

    /* mov r13d, CODE_VA; mov r14d, regs_va; mov r15d, gmem_va (zero-ext to 64-bit!) */
    put_u8(0x41); put_u8(0xBD); put_u32(CODE_VA);
    put_u8(0x41); put_u8(0xBE); put_u32(regs_va);
    put_u8(0x41); put_u8(0xBF); put_u32(gmem_va);

    /* GetStdHandle(-10) -> [r14 - 0x30] (hStdin) */
    put_u8(0xB9); put_u32(-10);
    emit_call_rip(TEXT_VA + (out_pos - 0x0200), iat_std);
    put_u8(0x49); put_u8(0x89); put_u8(0x46); put_u8(0xD0); /* mov [r14 - 0x30], rax */

    /* GetStdHandle(-11) -> [r14 - 0x28] (hStdout) */
    put_u8(0xB9); put_u32(-11);
    emit_call_rip(TEXT_VA + (out_pos - 0x0200), iat_std);
    put_u8(0x49); put_u8(0x89); put_u8(0x46); put_u8(0xD8); /* mov [r14 - 0x28], rax */

    /* GetStdHandle(-12) -> [r14 - 0x20] (hStderr) */
    put_u8(0xB9); put_u32(-12);
    emit_call_rip(TEXT_VA + (out_pos - 0x0200), iat_std);
    put_u8(0x49); put_u8(0x89); put_u8(0x46); put_u8(0xE0); /* mov [r14 - 0x20], rax */

    /* Copy in_len bytes from embed_va to gmem_va via rep movsb */
    put_u8(0xBE); put_u32(embed_va);               /* mov esi, embed_va */
    put_u8(0x4C); put_u8(0x89); put_u8(0xFF);      /* mov rdi, r15 */
    put_u8(0xB9); put_u32(in_len);                 /* mov ecx, in_len */
    put_u8(0xFC);                                  /* cld */
    put_u8(0xF3); put_u8(0xA4);                    /* rep movsb */

    /* Init guest sp: mov dword ptr [r14 + 60], 0x000F0000 */
    put_u8(0x41); put_u8(0xC7); put_u8(0x46); put_u8(60); put_u32(0x000F0000);

    /* jmp r13 (CODE_VA) */
    put_u8(0x41); put_u8(0xFF); put_u8(0xE5);

    /* --- RT_SYS at RT_SYS_VA (0x00401100, file offset 0x0300) --- */
    /* Input: eax = sys_id (0=halt, 1=getc, 2=putc, 3=puterr), ecx = arg */
    pad_nop(0x0300);
    /* sub rsp, 0x38 (0x00..0x1F shadow, 0x20 5th arg, 0x28 byte buf, 0x2C nread/nwritten) */
    put_u8(0x48); put_u8(0x83); put_u8(0xEC); put_u8(0x38);

    /* test eax, eax; jnz not_halt */
    put_u8(0x85); put_u8(0xC0);
    put_u8(0x75); put_u8(6);                       /* jnz +6 (skips 6B call) */
    emit_call_rip(TEXT_VA + (out_pos - 0x0200), iat_exit); /* ExitProcess(ecx) */

    /* cmp eax, 1; jne do_write (+63 bytes) */
    put_u8(0x83); put_u8(0xF8); put_u8(1);
    put_u8(0x75); put_u8(63);

    /* getc: ReadFile(hStdin, rsp+0x28, 1, rsp+0x2C, NULL) (63 bytes total) */
    put_u8(0x49); put_u8(0x8B); put_u8(0x4E); put_u8(0xD0);               /* mov rcx, [r14-0x30] */
    put_u8(0x48); put_u8(0x8D); put_u8(0x54); put_u8(0x24); put_u8(0x28); /* lea rdx, [rsp+0x28] */
    put_u8(0x41); put_u8(0xB8); put_u32(1);                               /* mov r8d, 1 */
    put_u8(0x4C); put_u8(0x8D); put_u8(0x4C); put_u8(0x24); put_u8(0x2C); /* lea r9, [rsp+0x2C] */
    put_u8(0x48); put_u8(0xC7); put_u8(0x44); put_u8(0x24); put_u8(0x20); put_u32(0); /* [rsp+0x20]=0 */
    emit_call_rip(TEXT_VA + (out_pos - 0x0200), iat_read);
    put_u8(0x85); put_u8(0xC0);                                           /* test eax, eax */
    put_u8(0x74); put_u8(14);                                             /* jz getc_eof */
    put_u8(0x83); put_u8(0x7C); put_u8(0x24); put_u8(0x2C); put_u8(1);    /* cmp [rsp+0x2C], 1 */
    put_u8(0x75); put_u8(7);                                              /* jne getc_eof */
    put_u8(0x0F); put_u8(0xB6); put_u8(0x44); put_u8(0x24); put_u8(0x28); /* movzx eax, [rsp+0x28] */
    put_u8(0xEB); put_u8(5);                                              /* jmp getc_ret */
    put_u8(0xB8); put_u32(-1);                                            /* getc_eof: mov eax, -1 */
    put_u8(0x48); put_u8(0x83); put_u8(0xC4); put_u8(0x38);               /* getc_ret: add rsp, 0x38 */
    put_u8(0xC3);                                                         /* ret */

    /* do_write: WriteFile(hStdout/hStderr, rsp+0x28, 1, rsp+0x2C, NULL) */
    put_u8(0x88); put_u8(0x4C); put_u8(0x24); put_u8(0x28);               /* mov [rsp+0x28], cl */
    put_u8(0x49); put_u8(0x8B); put_u8(0x4E); put_u8(0xD8);               /* mov rcx, [r14-0x28] (stdout) */
    put_u8(0x83); put_u8(0xF8); put_u8(3);                                /* cmp eax, 3 */
    put_u8(0x75); put_u8(4);                                              /* jne +4 */
    put_u8(0x49); put_u8(0x8B); put_u8(0x4E); put_u8(0xE0);               /* mov rcx, [r14-0x20] (stderr) */
    put_u8(0x48); put_u8(0x8D); put_u8(0x54); put_u8(0x24); put_u8(0x28); /* lea rdx, [rsp+0x28] */
    put_u8(0x41); put_u8(0xB8); put_u32(1);                               /* mov r8d, 1 */
    put_u8(0x4C); put_u8(0x8D); put_u8(0x4C); put_u8(0x24); put_u8(0x2C); /* lea r9, [rsp+0x2C] */
    put_u8(0x48); put_u8(0xC7); put_u8(0x44); put_u8(0x24); put_u8(0x20); put_u32(0); /* [rsp+0x20]=0 */
    emit_call_rip(TEXT_VA + (out_pos - 0x0200), iat_write);
    put_u8(0x48); put_u8(0x83); put_u8(0xC4); put_u8(0x38);               /* add rsp, 0x38 */
    put_u8(0xC3);                                                         /* ret */

    pad_nop(0x0400);
}

/* ======================== INSTRUCTION TRANSLATOR ======================== */

/* Translate 1 BootCPU-32 instruction at guest_pc -> fixed 32-byte x86-64 slot */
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
        put_u8(0xB8); put_u32(imm16);                 /* mov eax, imm16 */
        emit_load_ecx(rs);
        int cur_va = TEXT_VA + (out_pos - 0x0200);
        put_u8(0xE8); put_u32(RT_SYS_VA - (cur_va + 5)); /* call RT_SYS */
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
        case 0:  put_u8(0x01); put_u8(0xC8); break;                              /* add eax, ecx */
        case 1:  put_u8(0x29); put_u8(0xC8); break;                              /* sub eax, ecx */
        case 2:  put_u8(0x0F); put_u8(0xAF); put_u8(0xC1); break;                /* imul eax, ecx */
        case 3:  put_u8(0x99); put_u8(0xF7); put_u8(0xF9); break;                /* cdq; idiv ecx */
        case 4:  put_u8(0x99); put_u8(0xF7); put_u8(0xF9); put_u8(0x89); put_u8(0xD0); break; /* mod */
        case 5:  put_u8(0x21); put_u8(0xC8); break;                              /* and */
        case 6:  put_u8(0x09); put_u8(0xC8); break;                              /* or */
        case 7:  put_u8(0x31); put_u8(0xC8); break;                              /* xor */
        case 8:  put_u8(0xD3); put_u8(0xE0); break;                              /* shl eax, cl */
        case 9:  put_u8(0xD3); put_u8(0xE8); break;                              /* shr eax, cl */
        case 10: put_u8(0xD3); put_u8(0xF8); break;                              /* sar eax, cl */
        case 11: put_u8(0x39); put_u8(0xC8); put_u8(0x0F); put_u8(0x94); put_u8(0xC0); put_u8(0x0F); put_u8(0xB6); put_u8(0xC0); break; /* eq */
        case 12: put_u8(0x39); put_u8(0xC8); put_u8(0x0F); put_u8(0x95); put_u8(0xC0); put_u8(0x0F); put_u8(0xB6); put_u8(0xC0); break; /* ne */
        case 13: put_u8(0x39); put_u8(0xC8); put_u8(0x0F); put_u8(0x9C); put_u8(0xC0); put_u8(0x0F); put_u8(0xB6); put_u8(0xC0); break; /* lt */
        case 14: put_u8(0x39); put_u8(0xC8); put_u8(0x0F); put_u8(0x9E); put_u8(0xC0); put_u8(0x0F); put_u8(0xB6); put_u8(0xC0); break; /* le */
        case 15: put_u8(0x39); put_u8(0xC8); put_u8(0x0F); put_u8(0x9F); put_u8(0xC0); put_u8(0x0F); put_u8(0xB6); put_u8(0xC0); break; /* gt */
        case 16: put_u8(0x39); put_u8(0xC8); put_u8(0x0F); put_u8(0x9D); put_u8(0xC0); put_u8(0x0F); put_u8(0xB6); put_u8(0xC0); break; /* ge */
        }
        emit_store_eax(rd);
        break;
    }

    case 2: /* ADDI */
        if (rd == 0) break;
        emit_load_eax(rs);
        put_u8(0x05); put_u32(simm);
        emit_store_eax(rd);
        break;

    case 3: /* LUI */
        if (rd == 0) break;
        emit_load_eax(rs);
        put_u8(0x25); put_u32(0xFFFF);
        put_u8(0x0D); put_u32(imm16 << 16);
        emit_store_eax(rd);
        break;

    case 4: /* ORI */
        if (rd == 0) break;
        emit_load_eax(rs);
        put_u8(0x0D); put_u32(imm16);
        emit_store_eax(rd);
        break;

    case 5: /* ANDI */
        if (rd == 0) break;
        emit_load_eax(rs);
        put_u8(0x25); put_u32(imm16);
        emit_store_eax(rd);
        break;

    case 6: /* SHLI */
        if (rd == 0) break;
        emit_load_eax(rs);
        put_u8(0xC1); put_u8(0xE0); put_u8(imm16 & 31);
        emit_store_eax(rd);
        break;

    case 7: /* SHRI */
        if (rd == 0) break;
        emit_load_eax(rs);
        put_u8(0xC1); put_u8(0xE8); put_u8(imm16 & 31);
        emit_store_eax(rd);
        break;

    case 8: /* LDW (big-endian via inline bswap!) */
        if (rd == 0) break;
        emit_load_eax(rs);
        put_u8(0x05); put_u32(simm);
        put_u8(0x41); put_u8(0x8B); put_u8(0x04); put_u8(0x07); /* mov eax, [r15+rax] */
        put_u8(0x0F); put_u8(0xC8);                             /* bswap eax */
        emit_store_eax(rd);
        break;

    case 9: /* STW (big-endian via inline bswap!) */
        emit_load_eax(rs);
        put_u8(0x05); put_u32(simm);
        emit_load_ecx(rd);
        put_u8(0x0F); put_u8(0xC9);                             /* bswap ecx */
        put_u8(0x41); put_u8(0x89); put_u8(0x0C); put_u8(0x07); /* mov [r15+rax], ecx */
        break;

    case 10: /* LDB */
        if (rd == 0) break;
        emit_load_eax(rs);
        put_u8(0x05); put_u32(simm);
        put_u8(0x41); put_u8(0x0F); put_u8(0xB6); put_u8(0x04); put_u8(0x07); /* movzx eax, byte [r15+rax] */
        emit_store_eax(rd);
        break;

    case 11: /* STB */
        emit_load_eax(rs);
        put_u8(0x05); put_u32(simm);
        emit_load_ecx(rd);
        put_u8(0x41); put_u8(0x88); put_u8(0x0C); put_u8(0x07); /* mov byte [r15+rax], cl */
        break;

    case 12:
    case 13:
    case 14: { /* BEQ / BNE / BLT */
        int tgt_va = CODE_VA + ((guest_pc + 4 + simm * 4) << 3);
        emit_load_eax(rd);
        emit_load_ecx(rs);
        put_u8(0x39); put_u8(0xC8);                             /* cmp eax, ecx */
        int cur_va = TEXT_VA + (out_pos - 0x0200);
        put_u8(0x0F);
        if (op == 12) put_u8(0x84);
        else if (op == 13) put_u8(0x85);
        else put_u8(0x8C);
        put_u32(tgt_va - (cur_va + 6));
        break;
    }

    case 15: /* JAL / JALR */
        if (rs == 0) {
            int tgt_va = CODE_VA + ((guest_pc + 4 + simm * 4) << 3);
            if (rd != 0) {
                put_u8(0xB8); put_u32(guest_pc + 4);
                emit_store_eax(rd);
            }
            int cur_va = TEXT_VA + (out_pos - 0x0200);
            put_u8(0xE9); put_u32(tgt_va - (cur_va + 5));
        } else {
            emit_load_eax(rs);
            put_u8(0x05); put_u32(simm);
            put_u8(0x48); put_u8(0xC1); put_u8(0xE0); put_u8(3); /* shl rax, 3 */
            put_u8(0x4C); put_u8(0x01); put_u8(0xE8);            /* add rax, r13 */
            if (rd != 0) {
                put_u8(0xB9); put_u32(guest_pc + 4);
                emit_store_ecx(rd);
            }
            put_u8(0xFF); put_u8(0xE0);                          /* jmp rax */
        }
        break;
    }

    pad_nop(slot_end);
}

void emit_data_section(int data_rva, int data_file_off, int data_raw) {
    /* +0x0000: Import Directory (1 KERNEL32.dll entry + 1 null entry = 40B) */
    put_u32(data_rva + 0x0040); /* OriginalFirstThunk (ILT) */
    put_u32(0);                 /* TimeDateStamp */
    put_u32(0);                 /* ForwarderChain */
    put_u32(data_rva + 0x00C0); /* Name -> "KERNEL32.dll" */
    put_u32(data_rva + 0x0080); /* FirstThunk (IAT) */
    for (int i = 0; i < 20; i++) put_u8(0);
    pad_to(data_file_off + 0x0040);

    /* +0x0040: ILT (4 entries + null = 40B) */
    put_u64(data_rva + 0x00D0, 0);
    put_u64(data_rva + 0x00E0, 0);
    put_u64(data_rva + 0x00F0, 0);
    put_u64(data_rva + 0x0100, 0);
    put_u64(0, 0);
    pad_to(data_file_off + 0x0080);

    /* +0x0080: IAT (initial copy of ILT, patched by Windows loader) */
    put_u64(data_rva + 0x00D0, 0);
    put_u64(data_rva + 0x00E0, 0);
    put_u64(data_rva + 0x00F0, 0);
    put_u64(data_rva + 0x0100, 0);
    put_u64(0, 0);
    pad_to(data_file_off + 0x00C0);

    /* +0x00C0: DLL name & Hint/Name entries */
    put_str_pad("KERNEL32.dll", 16);
    put_u16(0); put_str_pad("GetStdHandle", 14);
    put_u16(0); put_str_pad("ReadFile", 14);
    put_u16(0); put_str_pad("WriteFile", 14);
    put_u16(0); put_str_pad("ExitProcess", 14);

    /* Pad to +0x0200 and emit embedded original BootCPU-32 binary */
    pad_to(data_file_off + 0x0200);
    for (int i = 0; i < in_len; i++) put_u8(in_bin[i]);
    pad_to(data_file_off + data_raw);
}

int main() {
    int c = 0;
    while ((c = getc()) >= 0) {
        in_bin[in_len] = c;
        in_len++;
    }
    int n_insns = (in_len + 3) >> 2;
    int text_vsize = 0x0200 + n_insns * 32;
    int text_raw = align_up(text_vsize, 0x0200);
    int data_rva = TEXT_RVA + align_up(text_vsize, 0x1000);
    int data_raw = align_up(0x0200 + in_len, 0x0200);

    emit_pe_headers(text_vsize, text_raw, data_rva, data_raw);
    emit_pe_runtime(data_rva);

    for (int i = 0; i < n_insns; i++) {
        int off = i * 4;
        int b0 = (off < in_len) ? in_bin[off] : 0;
        int b1 = (off + 1 < in_len) ? in_bin[off + 1] : 0;
        int b2 = (off + 2 < in_len) ? in_bin[off + 2] : 0;
        int b3 = (off + 3 < in_len) ? in_bin[off + 3] : 0;
        int insn = (b0 << 24) | (b1 << 16) | (b2 << 8) | b3;
        translate_insn(off, insn);
    }

    pad_to(0x0200 + text_raw);
    emit_data_section(data_rva, 0x0200 + text_raw, data_raw);
    return 0;
}
