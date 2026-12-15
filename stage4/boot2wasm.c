/*
 * Stage 4 (Direction C): boot2wasm — BootCPU-32 to WebAssembly 1.0 (.wasm) AOT Compiler
 *
 * Written in MiniC-2 and compiled by our bootstrapped c1_stage3 + asm1!
 * Reads any BootCPU-32 binary on stdin and emits a spec-compliant WebAssembly 1.0
 * binary module (.wasm) on stdout — runnable directly in V8/Node.js or any browser!
 *
 * Module interface:
 *   Imports: env.getc() -> i32, env.putc(i32), env.puterr(i32)
 *   Exports: run() -> i32 (returns program exit code), memory (16 pages = 1 MiB)
 *
 * Compilation strategy:
 *   - Guest registers r0..r15 -> Wasm i32 locals 0..15 (r15 init to 0x000F0000)
 *   - Guest PC (in instruction indices 0..N-1) -> Wasm i32 local 16
 *   - AOT-compiled into 64-instruction superblock chunks with two-level br_table
 *     dispatch: straight-line code falls through directly at native Wasm JIT speed,
 *     while keeping block nesting depth small (< 260 even for 48 KB c1.wasm!).
 *   - Guest binary embedded at offset 0 via Wasm Data Section (id = 11).
 */

#define CHUNK_SZ 64

char in_bin[98304];
int in_len;

/* Reusable byte buffer for building Wasm sections with exact LEB128 byte lengths */
char sec_buf[524288];
int sec_len;

void sb_reset() { sec_len = 0; }
void sb_u8(int b) { sec_buf[sec_len] = b & 255; sec_len++; }

void sb_uleb(int v) {
    int uv = v;
    while (1) {
        int b = uv & 127;
        uv = (uv >> 7) & 0x01FFFFFF; /* logical shift */
        if (uv != 0) {
            sb_u8(b | 128);
        } else {
            sb_u8(b);
            return;
        }
    }
}

void sb_sleb(int v) {
    int more = 1;
    while (more) {
        int b = v & 127;
        v = v >> 7; /* arithmetic shift right */
        if ((v == 0 && (b & 64) == 0) || (v == -1 && (b & 64) != 0)) {
            more = 0;
        } else {
            b = b | 128;
        }
        sb_u8(b);
    }
}

void sb_str(const char *s) {
    int n = 0;
    while (s[n] != 0) n++;
    sb_uleb(n);
    for (int i = 0; i < n; i++) sb_u8(s[i]);
}

void put_uleb(int v) {
    int uv = v;
    while (1) {
        int b = uv & 127;
        uv = (uv >> 7) & 0x01FFFFFF;
        if (uv != 0) putc(b | 128);
        else { putc(b); return; }
    }
}

void flush_section(int sec_id) {
    putc(sec_id);
    put_uleb(sec_len);
    for (int i = 0; i < sec_len; i++) putc(sec_buf[i]);
}

/* ======================== WASM OPCODE HELPERS ======================== */

void w_get(int loc) {
    if (loc == 0) { sb_u8(0x41); sb_sleb(0); } /* r0 is hardwired 0 */
    else { sb_u8(0x20); sb_uleb(loc); }
}

void w_set(int loc) {
    if (loc == 0) sb_u8(0x1A);                 /* drop */
    else { sb_u8(0x21); sb_uleb(loc); }
}

void w_i32(int v) { sb_u8(0x41); sb_sleb(v); }
void w_call(int fn) { sb_u8(0x10); sb_uleb(fn); }
void w_br(int depth) { sb_u8(0x0C); sb_uleb(depth); }

/* Emit Wasm bytecode for one BootCPU-32 instruction at index `idx` inside a chunk.
 * `exit_depth` = branch depth to jump to outer loop ($L_dispatch). */
void emit_wasm_insn(int idx, int insn, int exit_depth) {
    int op = (insn >> 24) & 255;
    int rd = (insn >> 20) & 15;
    int rs = (insn >> 16) & 15;
    int imm16 = insn & 65535;
    int simm = imm16;
    if (simm >= 32768) simm = simm - 65536;

    switch (op) {
    case 0: /* SYS */
        if (imm16 == 0) { /* HALT(rs): return r[rs] */
            w_get(rs);
            sb_u8(0x0F); /* return */
        } else if (imm16 == 1) { /* GETC -> rd */
            w_call(0);
            w_set(rd);
        } else if (imm16 == 2) { /* PUTC(rs) */
            w_get(rs);
            w_call(1);
        } else if (imm16 == 3) { /* PUTERR(rs) */
            w_get(rs);
            w_call(2);
        }
        break;

    case 1: { /* ALU */
        int rt = (imm16 >> 8) & 15;
        int fn = imm16 & 255;
        if (rd == 0) break;
        w_get(rs);
        w_get(rt);
        switch (fn) {
        case 0:  sb_u8(0x6A); break; /* i32.add */
        case 1:  sb_u8(0x6B); break; /* i32.sub */
        case 2:  sb_u8(0x6C); break; /* i32.mul */
        case 3:  sb_u8(0x6D); break; /* i32.div_s */
        case 4:  sb_u8(0x6F); break; /* i32.rem_s */
        case 5:  sb_u8(0x71); break; /* i32.and */
        case 6:  sb_u8(0x72); break; /* i32.or */
        case 7:  sb_u8(0x73); break; /* i32.xor */
        case 8:  sb_u8(0x74); break; /* i32.shl */
        case 9:  sb_u8(0x76); break; /* i32.shr_u */
        case 10: sb_u8(0x75); break; /* i32.shr_s */
        case 11: sb_u8(0x46); break; /* i32.eq */
        case 12: sb_u8(0x47); break; /* i32.ne */
        case 13: sb_u8(0x48); break; /* i32.lt_s */
        case 14: sb_u8(0x4C); break; /* i32.le_s */
        case 15: sb_u8(0x4A); break; /* i32.gt_s */
        case 16: sb_u8(0x4E); break; /* i32.ge_s */
        }
        w_set(rd);
        break;
    }

    case 2: /* ADDI */
        if (rd == 0) break;
        w_get(rs); w_i32(simm); sb_u8(0x6A); w_set(rd);
        break;

    case 3: /* LUI */
        if (rd == 0) break;
        if (rs == 0) {
            w_i32(imm16 << 16);
        } else {
            w_get(rs); w_i32(65535); sb_u8(0x71);
            w_i32(imm16 << 16); sb_u8(0x72);
        }
        w_set(rd);
        break;

    case 4: /* ORI */
        if (rd != 0) { w_get(rs); w_i32(imm16); sb_u8(0x72); w_set(rd); }
        break;

    case 5: /* ANDI */
        if (rd != 0) { w_get(rs); w_i32(imm16); sb_u8(0x71); w_set(rd); }
        break;

    case 6: /* SHLI */
        if (rd != 0) { w_get(rs); w_i32(imm16 & 31); sb_u8(0x74); w_set(rd); }
        break;

    case 7: /* SHRI */
        if (rd != 0) { w_get(rs); w_i32(imm16 & 31); sb_u8(0x76); w_set(rd); }
        break;

    case 8: /* LDW (big-endian u32 from linear memory) */
        if (rd == 0) break;
        w_get(rs); w_i32(simm); sb_u8(0x6A); sb_u8(0x21); sb_uleb(17); /* tmp0 = addr */
        sb_u8(0x20); sb_uleb(17); sb_u8(0x2D); sb_u8(0); sb_u8(0); w_i32(24); sb_u8(0x74);
        sb_u8(0x20); sb_uleb(17); sb_u8(0x2D); sb_u8(0); sb_u8(1); w_i32(16); sb_u8(0x74); sb_u8(0x72);
        sb_u8(0x20); sb_uleb(17); sb_u8(0x2D); sb_u8(0); sb_u8(2); w_i32(8);  sb_u8(0x74); sb_u8(0x72);
        sb_u8(0x20); sb_uleb(17); sb_u8(0x2D); sb_u8(0); sb_u8(3); sb_u8(0x72);
        w_set(rd);
        break;

    case 9: /* STW (big-endian u32 to linear memory) */
        w_get(rs); w_i32(simm); sb_u8(0x6A); sb_u8(0x21); sb_uleb(17); /* tmp0 = addr */
        w_get(rd); sb_u8(0x21); sb_uleb(18);                            /* tmp1 = val */
        sb_u8(0x20); sb_uleb(17); sb_u8(0x20); sb_uleb(18); w_i32(24); sb_u8(0x76); sb_u8(0x3A); sb_u8(0); sb_u8(0);
        sb_u8(0x20); sb_uleb(17); sb_u8(0x20); sb_uleb(18); w_i32(16); sb_u8(0x76); sb_u8(0x3A); sb_u8(0); sb_u8(1);
        sb_u8(0x20); sb_uleb(17); sb_u8(0x20); sb_uleb(18); w_i32(8);  sb_u8(0x76); sb_u8(0x3A); sb_u8(0); sb_u8(2);
        sb_u8(0x20); sb_uleb(17); sb_u8(0x20); sb_uleb(18); sb_u8(0x3A); sb_u8(0); sb_u8(3);
        break;

    case 10: /* LDB */
        if (rd == 0) break;
        w_get(rs); w_i32(simm); sb_u8(0x6A);
        sb_u8(0x2D); sb_u8(0); sb_u8(0); /* i32.load8_u align=0 offset=0 */
        w_set(rd);
        break;

    case 11: /* STB */
        w_get(rs); w_i32(simm); sb_u8(0x6A);
        w_get(rd);
        sb_u8(0x3A); sb_u8(0); sb_u8(0); /* i32.store8 align=0 offset=0 */
        break;

    case 12:
    case 13:
    case 14: { /* BEQ / BNE / BLT */
        int tgt_idx = idx + 1 + simm;
        w_get(rd); w_get(rs);
        if (op == 12) sb_u8(0x46);
        else if (op == 13) sb_u8(0x47);
        else sb_u8(0x48);
        sb_u8(0x04); sb_u8(0x40); /* if (void) */
        w_i32(tgt_idx); sb_u8(0x21); sb_uleb(16); /* pc = tgt_idx */
        w_br(exit_depth + 1);     /* br $L_dispatch (extra +1 for `if` block!) */
        sb_u8(0x0B);              /* end if */
        break;
    }

    case 15: /* JAL / JALR */
        if (rs == 0) {
            int tgt_idx = idx + 1 + simm;
            if (rd != 0) { w_i32((idx + 1) * 4); w_set(rd); }
            w_i32(tgt_idx); sb_u8(0x21); sb_uleb(16);
            w_br(exit_depth);
        } else {
            w_get(rs); w_i32(simm); sb_u8(0x6A);
            w_i32(2); sb_u8(0x76); /* byte addr >> 2 = insn idx */
            sb_u8(0x21); sb_uleb(17); /* tmp0 = target idx */
            if (rd != 0) { w_i32((idx + 1) * 4); w_set(rd); }
            sb_u8(0x20); sb_uleb(17); sb_u8(0x21); sb_uleb(16);
            w_br(exit_depth);
        }
        break;
    }
}

int main() {
    int c = 0;
    while ((c = getc()) >= 0) { in_bin[in_len] = c; in_len++; }
    int n_insns = (in_len + 3) >> 2;
    int n_chunks = (n_insns + CHUNK_SZ - 1) / CHUNK_SZ;
    if (n_chunks == 0) n_chunks = 1;

    /* 1. Wasm Magic + Version (1) */
    putc(0); putc('a'); putc('s'); putc('m');
    putc(1); putc(0); putc(0); putc(0);

    /* 2. Type Section (id = 1): Type 0 = ()->i32, Type 1 = (i32)->() */
    sb_reset();
    sb_uleb(2);
    sb_u8(0x60); sb_u8(0); sb_u8(1); sb_u8(0x7F);
    sb_u8(0x60); sb_u8(1); sb_u8(0x7F); sb_u8(0);
    flush_section(1);

    /* 3. Import Section (id = 2): env.getc, env.putc, env.puterr */
    sb_reset();
    sb_uleb(3);
    sb_str("env"); sb_str("getc");   sb_u8(0); sb_uleb(0);
    sb_str("env"); sb_str("putc");   sb_u8(0); sb_uleb(1);
    sb_str("env"); sb_str("puterr"); sb_u8(0); sb_uleb(1);
    flush_section(2);

    /* 4. Function Section (id = 3): 1 func (type 0) */
    sb_reset();
    sb_uleb(1); sb_uleb(0);
    flush_section(3);

    /* 5. Memory Section (id = 5): 1 memory, min 16 pages (1 MiB) */
    sb_reset();
    sb_uleb(1); sb_u8(0); sb_uleb(16);
    flush_section(5);

    /* 6. Export Section (id = 7): "run" -> func 3, "memory" -> mem 0 */
    sb_reset();
    sb_uleb(2);
    sb_str("run");    sb_u8(0); sb_uleb(3);
    sb_str("memory"); sb_u8(2); sb_uleb(0);
    flush_section(7);

    /* 7. Code Section (id = 10): build func body in sec_buf */
    sb_reset();
    /* Locals: 20 x i32 (0..15 = r0..r15, 16 = pc, 17..19 = tmps) */
    sb_uleb(1); sb_uleb(20); sb_u8(0x7F);

    /* Init r15 (sp) = 0x000F0000 */
    w_i32(0x000F0000); w_set(15);

    /* Outer dispatch loop ($L_dispatch) */
    sb_u8(0x03); sb_u8(0x40); /* loop (void) */

    /* Open n_chunks + 1 blocks for outer chunk br_table */
    for (int ch = 0; ch <= n_chunks; ch++) {
        sb_u8(0x02); sb_u8(0x40); /* block (void) */
    }
    /* Compute chunk_id = pc >> 6 and br_table */
    sb_u8(0x20); sb_uleb(16); w_i32(6); sb_u8(0x76); /* pc >>> 6 */
    sb_u8(0x0E); /* br_table */
    sb_uleb(n_chunks);
    for (int ch = 0; ch < n_chunks; ch++) sb_uleb(ch);
    sb_uleb(n_chunks); /* default -> exit */
    sb_u8(0x0B); /* end block 0 */

    /* Emit each chunk */
    for (int ch = 0; ch < n_chunks; ch++) {
        int start = ch * CHUNK_SZ;
        int end = start + CHUNK_SZ;
        if (end > n_insns) end = n_insns;
        int cnt = end - start;
        /* Current nesting inside loop: (n_chunks - ch) outer blocks remain above us. */
        int outer_rem = n_chunks - ch;

        /* Open cnt + 1 inner blocks for intra-chunk br_table */
        for (int k = 0; k <= cnt; k++) {
            sb_u8(0x02); sb_u8(0x40);
        }
        sb_u8(0x20); sb_uleb(16); w_i32(start); sb_u8(0x6B); /* pc - start */
        sb_u8(0x0E);
        sb_uleb(cnt);
        for (int k = 0; k < cnt; k++) sb_uleb(k);
        sb_uleb(cnt); /* default -> chunk exit */
        sb_u8(0x0B); /* end inner block 0 */

        for (int k = 0; k < cnt; k++) {
            int idx = start + k;
            int off = idx * 4;
            int b0 = (off < in_len) ? in_bin[off] : 0;
            int b1 = (off + 1 < in_len) ? in_bin[off + 1] : 0;
            int b2 = (off + 2 < in_len) ? in_bin[off + 2] : 0;
            int b3 = (off + 3 < in_len) ? in_bin[off + 3] : 0;
            int insn = (b0 << 24) | (b1 << 16) | (b2 << 8) | b3;
            /* Depth to reach $L_dispatch (outer loop): (cnt - k) inner blocks + outer_rem outer blocks */
            int loop_depth = (cnt - k) + outer_rem;
            emit_wasm_insn(idx, insn, loop_depth);
            sb_u8(0x0B); /* end inner block k+1 */
        }
        /* Fallthrough past chunk end: pc = end; br $L_dispatch */
        w_i32(end); sb_u8(0x21); sb_uleb(16);
        w_br(outer_rem);
        sb_u8(0x0B); /* end outer block ch+1 */
    }

    sb_u8(0x0B); /* end outer loop */
    w_i32(0);    /* fallback return 0 */
    sb_u8(0x0B); /* end func */

    /* Emit Code Section wrapping single func body */
    int body_len = sec_len;
    /* Compute LEB size of (1 + uleb(body_len) + body_len) */
    int blen_leb = 0;
    int tmp = body_len;
    while (1) {
        blen_leb++;
        tmp = (tmp >> 7) & 0x01FFFFFF;
        if (tmp == 0) break;
    }
    putc(10); /* Code section id */
    put_uleb(1 + blen_leb + body_len);
    put_uleb(1); /* 1 function body */
    put_uleb(body_len);
    for (int i = 0; i < body_len; i++) putc(sec_buf[i]);

    /* 8. Data Section (id = 11): embed guest binary at linear memory offset 0 */
    putc(11);
    int dlen_leb = 0;
    tmp = in_len;
    while (1) {
        dlen_leb++;
        tmp = (tmp >> 7) & 0x01FFFFFF;
        if (tmp == 0) break;
    }
    /* payload: count(1) + memidx(0) + i32.const 0 (0x41 0x00) + end (0x0B) + uleb(in_len) + bytes */
    put_uleb(1 + 1 + 2 + 1 + dlen_leb + in_len);
    put_uleb(1);
    putc(0);
    putc(0x41); putc(0x00); putc(0x0B);
    put_uleb(in_len);
    for (int i = 0; i < in_len; i++) putc(in_bin[i]);

    return 0;
}
