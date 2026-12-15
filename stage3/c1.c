/*
 * Stage 3: c1 — Self-Hosting C Compiler for BootCPU-32
 *
 * Written strictly in MiniC-0 so Stage 2 (c0) can compile it into c1_stage1.
 * Compiles MiniC-1 -> BootCPU-32 asm0 assembly with real upgrades over c0:
 *   Language upgrades:
 *     - for (init; cond; step) loops
 *     - break / continue inside while and for loops
 *     - Compound assignments: +=, -=, *=, /=, %=, &=, |=, ^=
 *     - Prefix and postfix ++ / -- (scalars and array elements)
 *     - #define NAME VALUE integer macro constants
 *     - Unary bitwise NOT (~) and ternary operator (cond ? a : b)
 *     - Global scalar initializers (int x = 42;)
 *     - Line-numbered error diagnostics on stderr
 *   Codegen optimizations (making c1_stage2 smaller & faster than c1_stage1):
 *     - Compact 1-instruction `ldi` for 16-bit signed constants (-32768..32767)
 *     - Exact per-function stack frame sizing (omits frame alloc if 0 locals)
 */

/* ======================== GLOBAL BUFFERS & STATE ======================== */

char src[81920];
int src_pos;
int cur_line;

char fbuf[65536];
int fbuf_len;
int out_mode; /* 0 = direct stdout, 1 = buffer into fbuf */

/* Peephole optimizer line index */
int pl_off[4096];
int pl_len[4096];

/* Struct definitions & fields */
char st_names[1024];  /* 32 * 32 */
int st_size[32];
int st_fstart[32];
int st_fcount[32];
int st_cnt;

char sf_names[4096];  /* 128 * 32 */
int sf_ty[128];
int sf_off[128];
int sf_cnt;

/* Switch case dispatch tables */
int sw_vals[256];
int sw_lbls[256];
int sw_cnt;
int sw_cur_def;

/* Typedef alias table */
char td_names[1024];  /* 32 * 32 */
int td_ty[32];
int td_cnt;

char strpool[12288];
int strpool_len;
int stroffs[512];
int str_cnt;

char gsym_names[8192]; /* 256 * 32 */
int gsym_ty[256];      /* 0=int, 1=char*, 2=int*, 3=char[], 4=int[] */
int gsym_sz[256];
int gsym_init[256];
int gsym_has_init[256];
int gsym_cnt;

char lsym_names[4096]; /* 128 * 32 */
int lsym_ty[128];
int lsym_off[128];
int lsym_cnt;
int lslot;

char def_names[4096];  /* 128 * 32 */
int def_vals[128];
int def_cnt;

char nstk[4096];       /* Re-entrant saved identifier stack (128 * 32) */
int nstk_top;

char pp_dname[32];
char pp_mname[32];

char tokstr[256];
int tok;
int tok_val;

int lbl_cnt;
int cur_epilogue;

/* Loop label stacks for break / continue */
int brk_stk[32];
int cont_stk[32];
int loop_depth;

/* Forward declarations for mutual recursion */
void parse_expr();
void parse_stmt();
void parse_block();

/* ======================== OUTPUT & STRING HELPERS ======================== */

void out_ch(int c) {
    if (out_mode == 0) {
        putc(c);
    } else {
        fbuf[fbuf_len] = c;
        fbuf_len = fbuf_len + 1;
    }
}

void out_str(char *s) {
    int i = 0;
    if (out_mode == 0) {
        while (s[i] != 0) {
            putc(s[i]);
            i = i + 1;
        }
    } else {
        while (s[i] != 0) {
            fbuf[fbuf_len] = s[i];
            fbuf_len = fbuf_len + 1;
            i = i + 1;
        }
    }
}

void out_uint_rec(int n) {
    if (n >= 10) out_uint_rec(n / 10);
    out_ch('0' + (n % 10));
}

void out_int(int n) {
    if (n == 0) {
        out_ch('0');
        return;
    }
    if (n < 0) {
        out_ch('-');
        /* Handle INT_MIN safely via digit extraction */
        if (n <= -10) {
            out_uint_rec(-(n / 10));
        }
        int d = -(n % 10);
        out_ch('0' + d);
        return;
    }
    out_uint_rec(n);
}

void err_str(char *s) {
    int i = 0;
    while (s[i] != 0) {
        puterr(s[i]);
        i = i + 1;
    }
}

void err_int(int n) {
    if (n >= 10) err_int(n / 10);
    puterr('0' + (n % 10));
}

void die(char *msg) {
    err_str("c1: line ");
    err_int(cur_line);
    err_str(": ");
    err_str(msg);
    puterr('\n');
    exit(1);
}

int streq(char *a, char *b) {
    int i = 0;
    while (a[i] == b[i]) {
        if (a[i] == 0) return 1;
        i = i + 1;
    }
    return 0;
}

void strcpy_to(char *dst, char *src_s) {
    int i = 0;
    while (src_s[i] != 0) {
        dst[i] = src_s[i];
        i = i + 1;
    }
    dst[i] = 0;
}

int new_lbl() {
    int id = lbl_cnt;
    lbl_cnt = lbl_cnt + 1;
    return id;
}

void emit_lbl_ref(int id) {
    out_str("__L");
    out_int(id);
}

void emit_lbl_def(int id) {
    out_str(":__L");
    out_int(id);
    out_ch('\n');
}

void emit_const(int val) {
    /* Optimization: 1-instruction ldi for signed 16-bit values */
    if (val >= -32768 && val <= 32767) {
        out_str("  ldi r1, ");
        out_int(val);
        out_ch('\n');
    } else {
        out_str("  li32 r1, ");
        out_int(val);
        out_ch('\n');
    }
}

void emit_push() {
    out_str("  addi r15, r15, -4\n  stw r1, r15, 0\n");
}

void emit_pop_r2() {
    out_str("  ldw r2, r15, 0\n  addi r15, r15, 4\n");
}

/* ======================== SYMBOL & MACRO TABLES ======================== */

int find_define(char *name) {
    int c0 = name[0];
    int i = def_cnt - 1;
    while (i >= 0) {
        if (def_names[i * 32] == c0 && streq(def_names + i * 32, name)) return i;
        i = i - 1;
    }
    return -1;
}

void add_define(char *name, int val) {
    strcpy_to(def_names + def_cnt * 32, name);
    def_vals[def_cnt] = val;
    def_cnt = def_cnt + 1;
}

int find_global(char *name) {
    int c0 = name[0];
    int i = 0;
    while (i < gsym_cnt) {
        if (gsym_names[i * 32] == c0 && streq(gsym_names + i * 32, name)) return i;
        i = i + 1;
    }
    return -1;
}

void add_global(char *name, int ty, int sz, int has_init, int init_val) {
    strcpy_to(gsym_names + gsym_cnt * 32, name);
    gsym_ty[gsym_cnt] = ty;
    gsym_sz[gsym_cnt] = sz;
    gsym_has_init[gsym_cnt] = has_init;
    gsym_init[gsym_cnt] = init_val;
    gsym_cnt = gsym_cnt + 1;
}

int find_local(char *name) {
    int c0 = name[0];
    int i = lsym_cnt - 1;
    while (i >= 0) {
        if (lsym_names[i * 32] == c0 && streq(lsym_names + i * 32, name)) return i;
        i = i - 1;
    }
    return -1;
}

void add_local(char *name, int ty, int off) {
    strcpy_to(lsym_names + lsym_cnt * 32, name);
    lsym_ty[lsym_cnt] = ty;
    lsym_off[lsym_cnt] = off;
    lsym_cnt = lsym_cnt + 1;
}

int find_struct(char *name) {
    int c0 = name[0];
    int i = 0;
    while (i < st_cnt) {
        if (st_names[i * 32] == c0 && streq(st_names + i * 32, name)) return i;
        i = i + 1;
    }
    return -1;
}

int find_field(int sid, char *fname) {
    int c0 = fname[0];
    int start = st_fstart[sid];
    int end = start + st_fcount[sid];
    int i = start;
    while (i < end) {
        if (sf_names[i * 32] == c0 && streq(sf_names + i * 32, fname)) return i;
        i = i + 1;
    }
    return -1;
}

int find_typedef(char *name) {
    int c0 = name[0];
    int i = td_cnt - 1;
    while (i >= 0) {
        if (td_names[i * 32] == c0 && streq(td_names + i * 32, name)) return i;
        i = i - 1;
    }
    return -1;
}

void add_typedef(char *name, int ty) {
    strcpy_to(td_names + td_cnt * 32, name);
    td_ty[td_cnt] = ty;
    td_cnt = td_cnt + 1;
}

/* ======================== PEEPHOLE OPTIMIZER ======================== */

int line_eq(int idx, char *s) {
    int off = pl_off[idx];
    int len = pl_len[idx];
    int i = 0;
    while (i < len) {
        if (s[i] == 0) return 0;
        if (fbuf[off + i] != s[i]) return 0;
        i = i + 1;
    }
    return s[i] == 0;
}

int line_pfx(int idx, char *p) {
    int off = pl_off[idx];
    int len = pl_len[idx];
    int i = 0;
    while (p[i] != 0) {
        if (i >= len || fbuf[off + i] != p[i]) return 0;
        i = i + 1;
    }
    return 1;
}

void put_line(int idx) {
    int off = pl_off[idx];
    int end = off + pl_len[idx];
    int k = off;
    while (k < end) {
        putc(fbuf[k]);
        k = k + 1;
    }
    putc('\n');
}

void put_line_tail(int idx, int skip) {
    int off = pl_off[idx] + skip;
    int end = pl_off[idx] + pl_len[idx];
    int k = off;
    while (k < end) {
        putc(fbuf[k]);
        k = k + 1;
    }
    putc('\n');
}

int is_same_lbl_jmp_def(int i_jmp, int i_def) {
    /* Line i_jmp: "  jmp <X>" (skip 6), Line i_def: ":<X>" (skip 1) */
    int l1 = pl_len[i_jmp] - 6;
    int l2 = pl_len[i_def] - 1;
    int o1 = pl_off[i_jmp] + 6;
    int o2 = pl_off[i_def] + 1;
    int k = 0;
    if (l1 != l2 || l1 <= 0) return 0;
    while (k < l1) {
        if (fbuf[o1 + k] != fbuf[o2 + k]) return 0;
        k = k + 1;
    }
    return 1;
}

void flush_peephole_fbuf() {
    int n = 0;
    int pos = 0;
    int start = 0;
    int i = 0;

    /* Index lines in fbuf */
    while (pos < fbuf_len) {
        start = pos;
        while (pos < fbuf_len && fbuf[pos] != '\n') {
            pos = pos + 1;
        }
        pl_off[n] = start;
        pl_len[n] = pos - start;
        n = n + 1;
        if (pos < fbuf_len) pos = pos + 1;
    }

    i = 0;
    while (i < n) {
        /* Pattern 1: Push-Load-Pop elimination (5 insns -> 2 insns) */
        if (i + 4 < n &&
            line_eq(i, "  addi r15, r15, -4") &&
            line_eq(i + 1, "  stw r1, r15, 0") &&
            (line_pfx(i + 2, "  ldi r1, ") || line_pfx(i + 2, "  ldw r1, r13, ") || line_pfx(i + 2, "  la r1, ")) &&
            line_eq(i + 3, "  ldw r2, r15, 0") &&
            line_eq(i + 4, "  addi r15, r15, 4")) {
            out_str("  mov r2, r1\n");
            put_line(i + 2);
            i = i + 5;
        }
        /* Pattern 2: Dead jump to immediately following label */
        else if (i + 1 < n && line_pfx(i, "  jmp ") && line_pfx(i + 1, ":") && is_same_lbl_jmp_def(i, i + 1)) {
            i = i + 1;
        }
        /* Pattern 3: Compare + Branch fusion (2 insns -> 1 insn) */
        else if (i + 1 < n && line_pfx(i + 1, "  beq r1, r0, ") && line_eq(i, "  eq r1, r1, r0")) {
            out_str("  bne r1, r0, ");
            put_line_tail(i + 1, 14);
            i = i + 2;
        } else if (i + 1 < n && line_pfx(i + 1, "  beq r1, r0, ") && line_eq(i, "  ne r1, r1, r0")) {
            out_str("  beq r1, r0, ");
            put_line_tail(i + 1, 14);
            i = i + 2;
        } else if (i + 1 < n && line_pfx(i + 1, "  beq r1, r0, ") && line_eq(i, "  eq r1, r1, r2")) {
            out_str("  bne r1, r2, ");
            put_line_tail(i + 1, 14);
            i = i + 2;
        } else if (i + 1 < n && line_pfx(i + 1, "  beq r1, r0, ") && line_eq(i, "  ne r1, r1, r2")) {
            out_str("  beq r1, r2, ");
            put_line_tail(i + 1, 14);
            i = i + 2;
        } else if (i + 1 < n && line_pfx(i + 1, "  beq r1, r0, ") && line_eq(i, "  eq r1, r2, r1")) {
            out_str("  bne r2, r1, ");
            put_line_tail(i + 1, 14);
            i = i + 2;
        } else if (i + 1 < n && line_pfx(i + 1, "  beq r1, r0, ") && line_eq(i, "  ne r1, r2, r1")) {
            out_str("  beq r2, r1, ");
            put_line_tail(i + 1, 14);
            i = i + 2;
        } else if (i + 1 < n && line_pfx(i + 1, "  bne r1, r0, ") && line_eq(i, "  lt r1, r2, r1")) {
            out_str("  blt r2, r1, ");
            put_line_tail(i + 1, 14);
            i = i + 2;
        } else if (i + 1 < n && line_pfx(i + 1, "  bne r1, r0, ") && line_eq(i, "  lt r1, r1, r2")) {
            out_str("  blt r1, r2, ");
            put_line_tail(i + 1, 14);
            i = i + 2;
        } else {
            put_line(i);
            i = i + 1;
        }
    }
}

/* ======================== LEXER & PREPROCESSOR ======================== */

int is_ident_start(int c) {
    if (c == '_') return 1;
    if (c >= 'a' && c <= 'z') return 1;
    if (c >= 'A' && c <= 'Z') return 1;
    return 0;
}

int is_ident_char(int c) {
    if (is_ident_start(c)) return 1;
    if (c >= '0' && c <= '9') return 1;
    return 0;
}

int is_digit(int c) {
    return c >= '0' && c <= '9';
}

int parse_pp_int() {
    int neg = 0;
    int acc = 0;
    int going = 1;
    while (src[src_pos] == ' ' || src[src_pos] == '\t') {
        src_pos = src_pos + 1;
    }
    if (src[src_pos] == '-') {
        neg = 1;
        src_pos = src_pos + 1;
    }
    if (src[src_pos] == '0' && (src[src_pos + 1] == 'x' || src[src_pos + 1] == 'X')) {
        src_pos = src_pos + 2;
        while (going) {
            int c = src[src_pos];
            int d = -1;
            if (c >= '0' && c <= '9') d = c - '0';
            else if (c >= 'a' && c <= 'f') d = c - 'a' + 10;
            else if (c >= 'A' && c <= 'F') d = c - 'A' + 10;
            if (d < 0) {
                going = 0;
            } else {
                acc = (acc << 4) | d;
                src_pos = src_pos + 1;
            }
        }
        if (neg) return -acc;
        return acc;
    }
    while (is_digit(src[src_pos])) {
        acc = acc * 10 + (src[src_pos] - '0');
        src_pos = src_pos + 1;
    }
    if (neg) return -acc;
    return acc;
}

void handle_directive() {
    int i = 0;
    int val = 0;
    src_pos = src_pos + 1; /* skip '#' */
    while (src[src_pos] == ' ' || src[src_pos] == '\t') {
        src_pos = src_pos + 1;
    }
    while (is_ident_char(src[src_pos]) && i < 31) {
        pp_dname[i] = src[src_pos];
        i = i + 1;
        src_pos = src_pos + 1;
    }
    pp_dname[i] = 0;
    if (streq(pp_dname, "define")) {
        while (src[src_pos] == ' ' || src[src_pos] == '\t') {
            src_pos = src_pos + 1;
        }
        i = 0;
        while (is_ident_char(src[src_pos]) && i < 31) {
            pp_mname[i] = src[src_pos];
            i = i + 1;
            src_pos = src_pos + 1;
        }
        pp_mname[i] = 0;
        val = parse_pp_int();
        add_define(pp_mname, val);
    }
    while (src[src_pos] != 0 && src[src_pos] != '\n') {
        src_pos = src_pos + 1;
    }
}

void next_tok() {
    int c = 0;
    int c2 = 0;
    int i = 0;
    int acc = 0;
    int going = 0;
    int idx = 0;

    while (1) {
        c = src[src_pos];
        if (c == 0) {
            tok = 0;
            return;
        }
        if (c == '\n') {
            cur_line = cur_line + 1;
            src_pos = src_pos + 1;
        } else if (c <= 32) {
            src_pos = src_pos + 1;
        } else if (c == '#') {
            handle_directive();
        } else if (c == '/' && src[src_pos + 1] == '/') {
            src_pos = src_pos + 2;
            while (src[src_pos] != 0 && src[src_pos] != '\n') {
                src_pos = src_pos + 1;
            }
        } else if (c == '/' && src[src_pos + 1] == '*') {
            src_pos = src_pos + 2;
            going = 1;
            while (going && src[src_pos] != 0) {
                if (src[src_pos] == '\n') cur_line = cur_line + 1;
                if (src[src_pos] == '*' && src[src_pos + 1] == '/') {
                    src_pos = src_pos + 2;
                    going = 0;
                } else {
                    src_pos = src_pos + 1;
                }
            }
        } else {
            /* Number literal */
            if (is_digit(c)) {
                acc = 0;
                if (c == '0' && (src[src_pos + 1] == 'x' || src[src_pos + 1] == 'X')) {
                    src_pos = src_pos + 2;
                    going = 1;
                    while (going) {
                        c = src[src_pos];
                        if (c >= '0' && c <= '9') {
                            acc = (acc << 4) | (c - '0');
                            src_pos = src_pos + 1;
                        } else if (c >= 'a' && c <= 'f') {
                            acc = (acc << 4) | (c - 'a' + 10);
                            src_pos = src_pos + 1;
                        } else if (c >= 'A' && c <= 'F') {
                            acc = (acc << 4) | (c - 'A' + 10);
                            src_pos = src_pos + 1;
                        } else {
                            going = 0;
                        }
                    }
                } else {
                    while (is_digit(src[src_pos])) {
                        acc = acc * 10 + (src[src_pos] - '0');
                        src_pos = src_pos + 1;
                    }
                }
                tok = 2;
                tok_val = acc;
                return;
            }

            /* Char literal */
            if (c == '\'') {
                src_pos = src_pos + 1;
                c = src[src_pos];
                src_pos = src_pos + 1;
                if (c == '\\') {
                    c = src[src_pos];
                    src_pos = src_pos + 1;
                    if (c == 'n') c = 10;
                    else if (c == 'r') c = 13;
                    else if (c == 't') c = 9;
                    else if (c == '0') c = 0;
                }
                if (src[src_pos] == '\'') src_pos = src_pos + 1;
                tok = 2;
                tok_val = c;
                return;
            }

            /* String literal */
            if (c == '"') {
                src_pos = src_pos + 1;
                idx = str_cnt;
                str_cnt = str_cnt + 1;
                stroffs[idx] = strpool_len;
                while (src[src_pos] != 0 && src[src_pos] != '"') {
                    c = src[src_pos];
                    src_pos = src_pos + 1;
                    strpool[strpool_len] = c;
                    strpool_len = strpool_len + 1;
                    if (c == '\\' && src[src_pos] != 0) {
                        strpool[strpool_len] = src[src_pos];
                        strpool_len = strpool_len + 1;
                        src_pos = src_pos + 1;
                    }
                }
                if (src[src_pos] == '"') src_pos = src_pos + 1;
                strpool[strpool_len] = 0;
                strpool_len = strpool_len + 1;
                tok = 3;
                tok_val = idx;
                return;
            }

            /* Identifier / keyword / #define */
            if (is_ident_start(c)) {
                i = 0;
                while (is_ident_char(src[src_pos]) && i < 255) {
                    tokstr[i] = src[src_pos];
                    i = i + 1;
                    src_pos = src_pos + 1;
                }
                tokstr[i] = 0;
                if (streq(tokstr, "int")) { tok = 10; return; }
                if (streq(tokstr, "char")) { tok = 11; return; }
                if (streq(tokstr, "void")) { tok = 12; return; }
                if (streq(tokstr, "if")) { tok = 13; return; }
                if (streq(tokstr, "else")) { tok = 14; return; }
                if (streq(tokstr, "while")) { tok = 15; return; }
                if (streq(tokstr, "return")) { tok = 16; return; }
                if (streq(tokstr, "for")) { tok = 17; return; }
                if (streq(tokstr, "break")) { tok = 18; return; }
                if (streq(tokstr, "continue")) { tok = 19; return; }
                if (streq(tokstr, "enum")) { tok = 140; return; }
                if (streq(tokstr, "switch")) { tok = 141; return; }
                if (streq(tokstr, "case")) { tok = 142; return; }
                if (streq(tokstr, "default")) { tok = 143; return; }
                if (streq(tokstr, "struct")) { tok = 144; return; }
                if (streq(tokstr, "sizeof")) { tok = 146; return; }
                if (streq(tokstr, "union")) { tok = 147; return; }
                if (streq(tokstr, "typedef")) { tok = 148; return; }
                if (streq(tokstr, "const") || streq(tokstr, "static") || streq(tokstr, "unsigned") || streq(tokstr, "signed")) {
                    next_tok();
                    return;
                }
                idx = find_define(tokstr);
                if (idx >= 0) {
                    tok = 2;
                    tok_val = def_vals[idx];
                    return;
                }
                tok = 1;
                return;
            }

            /* Operators */
            c2 = src[src_pos + 1];
            src_pos = src_pos + 1;
            if (c == '=' && c2 == '=') { src_pos = src_pos + 1; tok = 20; return; }
            if (c == '!' && c2 == '=') { src_pos = src_pos + 1; tok = 21; return; }
            if (c == '<' && c2 == '=') { src_pos = src_pos + 1; tok = 22; return; }
            if (c == '>' && c2 == '=') { src_pos = src_pos + 1; tok = 23; return; }
            if (c == '&' && c2 == '&') { src_pos = src_pos + 1; tok = 24; return; }
            if (c == '|' && c2 == '|') { src_pos = src_pos + 1; tok = 25; return; }
            if (c == '<' && c2 == '<') { src_pos = src_pos + 1; tok = 26; return; }
            if (c == '>' && c2 == '>') { src_pos = src_pos + 1; tok = 27; return; }
            if (c == '+' && c2 == '+') { src_pos = src_pos + 1; tok = 28; return; }
            if (c == '-' && c2 == '-') { src_pos = src_pos + 1; tok = 29; return; }
            if (c == '-' && c2 == '>') { src_pos = src_pos + 1; tok = 145; return; }
            if (c == '+' && c2 == '=') { src_pos = src_pos + 1; tok = 130; return; }
            if (c == '-' && c2 == '=') { src_pos = src_pos + 1; tok = 131; return; }
            if (c == '*' && c2 == '=') { src_pos = src_pos + 1; tok = 132; return; }
            if (c == '/' && c2 == '=') { src_pos = src_pos + 1; tok = 133; return; }
            if (c == '%' && c2 == '=') { src_pos = src_pos + 1; tok = 134; return; }
            if (c == '&' && c2 == '=') { src_pos = src_pos + 1; tok = 135; return; }
            if (c == '|' && c2 == '=') { src_pos = src_pos + 1; tok = 136; return; }
            if (c == '^' && c2 == '=') { src_pos = src_pos + 1; tok = 137; return; }
            tok = c;
            return;
        }
    }
}

void expect(int t) {
    if (tok != t) die("unexpected token");
    next_tok();
}

/* ======================== TYPE PARSER ======================== */

int is_type_start() {
    if (tok == 10 || tok == 11 || tok == 12 || tok == 144 || tok == 147) return 1;
    if (tok == 1 && find_typedef(tokstr) >= 0) return 1;
    return 0;
}

/* Returns: 0=int/void, 1=char*, 2=int*, 11=char, 100+sid=struct/union S, 200+sid=struct/union S* */
int parse_type() {
    int base = tok;
    int sid = 0;
    int tdi = 0;
    if (base == 1) {
        tdi = find_typedef(tokstr);
        if (tdi < 0) die("expected type");
        sid = td_ty[tdi];
        next_tok();
        if (tok == '*') {
            next_tok();
            if (sid == 11) return 1;
            if (sid >= 100 && sid < 200) return 200 + (sid - 100);
            return 2;
        }
        return sid;
    }
    next_tok();
    if (base == 144 || base == 147) { /* struct/union Name [*] */
        sid = find_struct(tokstr);
        if (sid < 0) die("unknown struct/union");
        expect(1);
        if (tok == '*') {
            next_tok();
            return 200 + sid;
        }
        return 100 + sid;
    }
    if (tok == '*') {
        next_tok();
        if (base == 11) return 1;
        return 2;
    }
    if (base == 11) return 11;
    return 0;
}

void parse_enum_def() {
    int val = 0;
    int neg = 0;
    int nslot = 0;
    char *ename = 0;
    expect(140);
    if (tok == 1) next_tok(); /* optional enum tag */
    expect('{');
    while (tok != 0 && tok != '}') {
        nslot = nstk_top;
        nstk_top = nstk_top + 32;
        ename = nstk + nslot;
        strcpy_to(ename, tokstr);
        expect(1);
        if (tok == '=') {
            next_tok();
            neg = 0;
            if (tok == '-') {
                neg = 1;
                next_tok();
            }
            val = tok_val;
            expect(2);
            if (neg) val = -val;
        }
        add_define(ename, val);
        val = val + 1;
        nstk_top = nstk_top - 32;
        if (tok == ',') next_tok();
    }
    expect('}');
    expect(';');
}

void parse_struct_def(char *sname, int is_union) {
    int sid = st_cnt;
    int off = 0;
    int max_sz = 0;
    int fty = 0;
    int fsz = 0;
    st_cnt = st_cnt + 1;
    strcpy_to(st_names + sid * 32, sname);
    st_fstart[sid] = sf_cnt;
    st_fcount[sid] = 0;
    expect('{');
    while (tok != 0 && tok != '}') {
        fty = parse_type();
        if (is_union == 0 && fty != 11) {
            off = ((off + 3) >> 2) << 2;
        }
        strcpy_to(sf_names + sf_cnt * 32, tokstr);
        sf_ty[sf_cnt] = fty;
        if (is_union) sf_off[sf_cnt] = 0;
        else sf_off[sf_cnt] = off;
        sf_cnt = sf_cnt + 1;
        st_fcount[sid] = st_fcount[sid] + 1;
        expect(1);
        expect(';');
        if (fty == 11) fsz = 1;
        else fsz = 4;
        if (is_union) {
            if (fsz > max_sz) max_sz = fsz;
        } else {
            off = off + fsz;
        }
    }
    expect('}');
    expect(';');
    if (is_union) st_size[sid] = ((max_sz + 3) >> 2) << 2;
    else st_size[sid] = ((off + 3) >> 2) << 2;
}

/* ======================== CODEGEN HELPERS ======================== */

void emit_compound_alu(int op) {
    /* r2 = old_val, r1 = rhs -> r1 = old_val OP rhs */
    if (op == 130) out_str("  add r1, r2, r1\n");
    else if (op == 131) out_str("  sub r1, r2, r1\n");
    else if (op == 132) out_str("  mul r1, r2, r1\n");
    else if (op == 133) out_str("  div r1, r2, r1\n");
    else if (op == 134) out_str("  mod r1, r2, r1\n");
    else if (op == 135) out_str("  and r1, r2, r1\n");
    else if (op == 136) out_str("  or r1, r2, r1\n");
    else if (op == 137) out_str("  xor r1, r2, r1\n");
}

void emit_var_load(int is_loc, int ty, int off, char *name) {
    if (is_loc) {
        if (ty == 5 || ty == 6 || (ty >= 100 && ty < 200) || ty >= 300) {
            /* Local array or local struct value -> address on stack */
            out_str("  addi r1, r13, ");
            out_int(off);
            out_ch('\n');
        } else {
            out_str("  ldw r1, r13, ");
            out_int(off);
            out_ch('\n');
        }
    } else if (ty == 3 || ty == 4 || (ty >= 100 && ty < 200) || ty >= 300) {
        out_str("  la r1, g_");
        out_str(name);
        out_ch('\n');
    } else {
        out_str("  la r2, g_");
        out_str(name);
        out_str("\n  ldw r1, r2, 0\n");
    }
}

void emit_mem_access(int is_byte) {
    /* r1 holds element/field address; handles =, op=, ++/--, or load */
    int op = 0;
    int delta = 0;
    if (tok == '=') {
        next_tok();
        emit_push();
        parse_expr();
        emit_pop_r2();
        if (is_byte) out_str("  stb r1, r2, 0\n");
        else out_str("  stw r1, r2, 0\n");
    } else if (tok >= 130 && tok <= 137) {
        op = tok;
        next_tok();
        emit_push();
        if (is_byte) out_str("  ldb r1, r1, 0\n");
        else out_str("  ldw r1, r1, 0\n");
        emit_push();
        parse_expr();
        emit_pop_r2();
        emit_compound_alu(op);
        emit_pop_r2();
        if (is_byte) out_str("  stb r1, r2, 0\n");
        else out_str("  stw r1, r2, 0\n");
    } else if (tok == 28 || tok == 29) {
        delta = 1;
        if (tok == 29) delta = -1;
        next_tok();
        out_str("  mov r2, r1\n");
        if (is_byte) out_str("  ldb r1, r2, 0\n");
        else out_str("  ldw r1, r2, 0\n");
        out_str("  addi r3, r1, ");
        out_int(delta);
        out_ch('\n');
        if (is_byte) out_str("  stb r3, r2, 0\n");
        else out_str("  stw r3, r2, 0\n");
    } else {
        if (is_byte) out_str("  ldb r1, r1, 0\n");
        else out_str("  ldw r1, r1, 0\n");
    }
}

void emit_field_access(int sid) {
    /* r1 holds struct base address; consumes field name and emits access */
    int fi = find_field(sid, tokstr);
    int foff = 0;
    int fbyte = 0;
    if (fi < 0) die("unknown struct field");
    expect(1);
    foff = sf_off[fi];
    if (sf_ty[fi] == 11) fbyte = 1;
    if (foff != 0) {
        out_str("  addi r1, r1, ");
        out_int(foff);
        out_ch('\n');
    }
    emit_mem_access(fbyte);
}

void emit_var_store(int is_loc, int off, char *name) {
    if (is_loc) {
        out_str("  stw r1, r13, ");
        out_int(off);
        out_ch('\n');
    } else {
        out_str("  la r2, g_");
        out_str(name);
        out_str("\n  stw r1, r2, 0\n");
    }
}

/* ======================== EXPRESSION PARSER ======================== */

void parse_primary() {
    int nslot = 0;
    char *name = 0;
    int argc = 0;
    int li = 0;
    int gi = 0;
    int is_loc = 0;
    int ty = 0;
    int off = 0;
    int is_byte = 0;
    int op = 0;
    int delta = 0;

    if (tok == 2) {
        emit_const(tok_val);
        next_tok();
        return;
    }
    if (tok == 3) {
        out_str("  la r1, __str_");
        out_int(tok_val);
        out_ch('\n');
        next_tok();
        return;
    }
    if (tok == '(') {
        next_tok();
        parse_expr();
        expect(')');
        return;
    }
    if (tok == 146) { /* sizeof(type) */
        int sty = 0;
        next_tok();
        expect('(');
        sty = parse_type();
        expect(')');
        if (sty == 11) emit_const(1);
        else if (sty >= 100 && sty < 200) emit_const(st_size[sty - 100]);
        else emit_const(4);
        return;
    }
    if (tok != 1) {
        die("expected expression");
    }

    /* Save identifier on re-entrant name stack */
    nslot = nstk_top;
    nstk_top = nstk_top + 32;
    name = nstk + nslot;
    strcpy_to(name, tokstr);
    next_tok();

    /* Function call: name(args...) — supports direct call AND function pointer callr! */
    if (tok == '(') {
        next_tok();
        argc = 0;
        if (tok != ')') {
            parse_expr();
            emit_push();
            argc = argc + 1;
            while (tok == ',') {
                next_tok();
                parse_expr();
                emit_push();
                argc = argc + 1;
            }
        }
        expect(')');
        li = find_local(name);
        if (li >= 0) {
            emit_var_load(1, lsym_ty[li], lsym_off[li], name);
            out_str("  callr r1\n");
        } else {
            gi = find_global(name);
            if (gi >= 0) {
                emit_var_load(0, gsym_ty[gi], 0, name);
                out_str("  callr r1\n");
            } else {
                out_str("  call f_");
                out_str(name);
                out_ch('\n');
            }
        }
        if (argc > 0) {
            out_str("  addi r15, r15, ");
            out_int(argc * 4);
            out_ch('\n');
        }
        nstk_top = nstk_top - 32;
        return;
    }

    /* Variable / array lookup */
    li = find_local(name);
    if (li >= 0) {
        is_loc = 1;
        ty = lsym_ty[li];
        off = lsym_off[li];
    } else {
        gi = find_global(name);
        if (gi < 0) die("undefined variable");
        is_loc = 0;
        ty = gsym_ty[gi];
        off = 0;
    }

    /* Indexed access: name[idx] (load, =, op=, ++, --, or .field for struct arrays) */
    if (tok == '[') {
        next_tok();
        emit_var_load(is_loc, ty, off, name);
        emit_push();
        parse_expr();
        expect(']');
        if (ty >= 200 && ty < 300) {
            /* struct S *p; p[i].field */
            int sid = ty - 200;
            out_str("  ldi r2, ");
            out_int(st_size[sid]);
            out_str("\n  mul r1, r1, r2\n");
            emit_pop_r2();
            out_str("  add r1, r2, r1\n");
            if (tok == '.') {
                next_tok();
                emit_field_access(sid);
            }
            nstk_top = nstk_top - 32;
            return;
        }
        if (ty >= 300) {
            /* struct S arr[N]; arr[i].field */
            int sid = ty - 300;
            out_str("  ldi r2, ");
            out_int(st_size[sid]);
            out_str("\n  mul r1, r1, r2\n");
            emit_pop_r2();
            out_str("  add r1, r2, r1\n");
            if (tok == '.') {
                next_tok();
                emit_field_access(sid);
            }
            nstk_top = nstk_top - 32;
            return;
        }
        if (ty == 1 || ty == 3 || ty == 5) {
            is_byte = 1;
        } else {
            is_byte = 0;
            out_str("  shli r1, r1, 2\n");
        }
        emit_pop_r2();
        out_str("  add r1, r2, r1\n");
        emit_mem_access(is_byte);
        nstk_top = nstk_top - 32;
        return;
    }

    /* Struct member access: v.field or p->field */
    if (tok == '.' && ty >= 100 && ty < 200) {
        next_tok();
        emit_var_load(is_loc, ty, off, name);
        emit_field_access(ty - 100);
        nstk_top = nstk_top - 32;
        return;
    }
    if (tok == 145 && ty >= 200 && ty < 300) { /* '->' */
        next_tok();
        emit_var_load(is_loc, ty, off, name);
        emit_field_access(ty - 200);
        nstk_top = nstk_top - 32;
        return;
    }

    /* Scalar assignment: name = expr */
    if (tok == '=') {
        next_tok();
        parse_expr();
        emit_var_store(is_loc, off, name);
        nstk_top = nstk_top - 32;
        return;
    }

    /* Scalar compound assignment: name += expr, etc. */
    if (tok >= 130 && tok <= 137) {
        op = tok;
        next_tok();
        emit_var_load(is_loc, ty, off, name);
        emit_push();
        parse_expr();
        emit_pop_r2();
        emit_compound_alu(op);
        emit_var_store(is_loc, off, name);
        nstk_top = nstk_top - 32;
        return;
    }

    /* Scalar postfix ++ / -- */
    if (tok == 28 || tok == 29) {
        delta = 1;
        if (tok == 29) delta = -1;
        next_tok();
        emit_var_load(is_loc, ty, off, name);
        out_str("  mov r3, r1\n  addi r1, r1, ");
        out_int(delta);
        out_ch('\n');
        emit_var_store(is_loc, off, name);
        out_str("  mov r1, r3\n");
        nstk_top = nstk_top - 32;
        return;
    }

    /* Plain rvalue load */
    emit_var_load(is_loc, ty, off, name);
    nstk_top = nstk_top - 32;
}

void parse_unary() {
    int li = 0;
    int gi = 0;
    int delta = 0;
    int nslot = 0;
    char *name = 0;

    if (tok == '-') {
        next_tok();
        /* Optimization: fold negative integer constant directly */
        if (tok == 2) {
            emit_const(-tok_val);
            next_tok();
            return;
        }
        parse_unary();
        out_str("  sub r1, r0, r1\n");
        return;
    }
    if (tok == '!') {
        next_tok();
        if (tok == 2) {
            if (tok_val == 0) emit_const(1);
            else emit_const(0);
            next_tok();
            return;
        }
        parse_unary();
        out_str("  eq r1, r1, r0\n");
        return;
    }
    if (tok == '~') {
        next_tok();
        if (tok == 2) {
            emit_const(-tok_val - 1);
            next_tok();
            return;
        }
        parse_unary();
        out_str("  ldi r2, -1\n  xor r1, r1, r2\n");
        return;
    }
    if (tok == 28 || tok == 29) {
        /* Prefix ++x / --x */
        delta = 1;
        if (tok == 29) delta = -1;
        next_tok();
        if (tok != 1) die("expected ident after ++/--");
        nslot = nstk_top;
        nstk_top = nstk_top + 32;
        name = nstk + nslot;
        strcpy_to(name, tokstr);
        next_tok();
        li = find_local(name);
        if (li >= 0) {
            emit_var_load(1, lsym_ty[li], lsym_off[li], name);
            out_str("  addi r1, r1, ");
            out_int(delta);
            out_ch('\n');
            emit_var_store(1, lsym_off[li], name);
        } else {
            gi = find_global(name);
            if (gi < 0) die("undefined variable");
            emit_var_load(0, gsym_ty[gi], 0, name);
            out_str("  addi r1, r1, ");
            out_int(delta);
            out_ch('\n');
            emit_var_store(0, 0, name);
        }
        nstk_top = nstk_top - 32;
        return;
    }
    if (tok == '&') {
        next_tok();
        if (tok != 1) die("expected ident after &");
        li = find_local(tokstr);
        if (li >= 0) {
            out_str("  addi r1, r13, ");
            out_int(lsym_off[li]);
            out_ch('\n');
        } else if (find_global(tokstr) >= 0) {
            out_str("  la r1, g_");
            out_str(tokstr);
            out_ch('\n');
        } else {
            /* Function pointer address: &func_name -> la r1, f_func_name */
            out_str("  la r1, f_");
            out_str(tokstr);
            out_ch('\n');
        }
        next_tok();
        return;
    }
    parse_primary();
}

/* Peek next non-space char in source to verify a literal RHS has no tighter operator */
int peek_ch() {
    int p = src_pos;
    while (src[p] == ' ' || src[p] == '\t') {
        p = p + 1;
    }
    return src[p];
}

int is_cmp_delim(int c) {
    if (c == ')' || c == ';' || c == ',' || c == ']' || c == '?' || c == ':') return 1;
    if (c == '&' || c == '|' || c == '^') return 1;
    return 0;
}

void parse_mul() {
    int op = 0;
    int v = 0;
    parse_unary();
    while (tok == '*' || tok == '/' || tok == '%') {
        op = tok;
        next_tok();
        if (tok == 2 && tok_val >= -32768 && tok_val <= 32767) {
            v = tok_val;
            next_tok();
            if (op == '*' && v == 1) {
                /* x * 1 -> no-op */
            } else if (op == '/' && v == 1) {
                /* x / 1 -> no-op */
            } else if (op == '*' && v == 2) {
                out_str("  shli r1, r1, 1\n");
            } else if (op == '*' && v == 4) {
                out_str("  shli r1, r1, 2\n");
            } else if (op == '*' && v == 8) {
                out_str("  shli r1, r1, 3\n");
            } else if (op == '*' && v == 16) {
                out_str("  shli r1, r1, 4\n");
            } else if (op == '*' && v == 32) {
                out_str("  shli r1, r1, 5\n");
            } else {
                out_str("  ldi r2, ");
                out_int(v);
                out_ch('\n');
                if (op == '*') out_str("  mul r1, r1, r2\n");
                else if (op == '/') out_str("  div r1, r1, r2\n");
                else out_str("  mod r1, r1, r2\n");
            }
        } else {
            emit_push();
            parse_unary();
            emit_pop_r2();
            if (op == '*') out_str("  mul r1, r2, r1\n");
            else if (op == '/') out_str("  div r1, r2, r1\n");
            else out_str("  mod r1, r2, r1\n");
        }
    }
}

void parse_add() {
    int op = 0;
    int v = 0;
    int nc = 0;
    parse_mul();
    while (tok == '+' || tok == '-') {
        op = tok;
        next_tok();
        nc = peek_ch();
        if (tok == 2 && nc != '*' && nc != '/' && nc != '%' && tok_val >= -32767 && tok_val <= 32767) {
            v = tok_val;
            next_tok();
            if (op == '-') v = -v;
            if (v != 0) {
                out_str("  addi r1, r1, ");
                out_int(v);
                out_ch('\n');
            }
        } else {
            emit_push();
            parse_mul();
            emit_pop_r2();
            if (op == '+') out_str("  add r1, r2, r1\n");
            else out_str("  sub r1, r2, r1\n");
        }
    }
}

void parse_shift() {
    int op = 0;
    int v = 0;
    int nc = 0;
    parse_add();
    while (tok == 26 || tok == 27) {
        op = tok;
        next_tok();
        nc = peek_ch();
        if (op == 26 && tok == 2 && nc != '*' && nc != '/' && nc != '%' && nc != '+' && nc != '-') {
            v = tok_val & 31;
            next_tok();
            if (v != 0) {
                out_str("  shli r1, r1, ");
                out_int(v);
                out_ch('\n');
            }
        } else {
            emit_push();
            parse_add();
            emit_pop_r2();
            if (op == 26) out_str("  shl r1, r2, r1\n");
            else out_str("  sar r1, r2, r1\n");
        }
    }
}

void parse_rel() {
    int op = 0;
    int v = 0;
    parse_shift();
    while (tok == '<' || tok == '>' || tok == 22 || tok == 23) {
        op = tok;
        next_tok();
        if (tok == 2 && tok_val >= -32768 && tok_val <= 32767 && is_cmp_delim(peek_ch())) {
            v = tok_val;
            next_tok();
            if (v == 0) {
                if (op == '<') out_str("  lt r1, r1, r0\n");
                else if (op == 22) out_str("  le r1, r1, r0\n");
                else if (op == '>') out_str("  gt r1, r1, r0\n");
                else out_str("  ge r1, r1, r0\n");
            } else {
                out_str("  ldi r2, ");
                out_int(v);
                out_ch('\n');
                if (op == '<') out_str("  lt r1, r1, r2\n");
                else if (op == 22) out_str("  le r1, r1, r2\n");
                else if (op == '>') out_str("  gt r1, r1, r2\n");
                else out_str("  ge r1, r1, r2\n");
            }
        } else {
            emit_push();
            parse_shift();
            emit_pop_r2();
            if (op == '<') out_str("  lt r1, r2, r1\n");
            else if (op == 22) out_str("  le r1, r2, r1\n");
            else if (op == '>') out_str("  gt r1, r2, r1\n");
            else out_str("  ge r1, r2, r1\n");
        }
    }
}

void parse_eq() {
    int op = 0;
    int v = 0;
    parse_rel();
    while (tok == 20 || tok == 21) {
        op = tok;
        next_tok();
        if (tok == 2 && tok_val >= -32768 && tok_val <= 32767 && is_cmp_delim(peek_ch())) {
            v = tok_val;
            next_tok();
            if (v == 0) {
                if (op == 20) out_str("  eq r1, r1, r0\n");
                else out_str("  ne r1, r1, r0\n");
            } else {
                out_str("  ldi r2, ");
                out_int(v);
                out_ch('\n');
                if (op == 20) out_str("  eq r1, r1, r2\n");
                else out_str("  ne r1, r1, r2\n");
            }
        } else {
            emit_push();
            parse_rel();
            emit_pop_r2();
            if (op == 20) out_str("  eq r1, r2, r1\n");
            else out_str("  ne r1, r2, r1\n");
        }
    }
}

void parse_bitand() {
    int v = 0;
    parse_eq();
    while (tok == '&') {
        next_tok();
        if (tok == 2 && tok_val >= 0 && tok_val <= 65535 && is_cmp_delim(peek_ch())) {
            v = tok_val;
            next_tok();
            out_str("  andi r1, r1, ");
            out_int(v);
            out_ch('\n');
        } else {
            emit_push();
            parse_eq();
            emit_pop_r2();
            out_str("  and r1, r2, r1\n");
        }
    }
}

void parse_bitxor() {
    parse_bitand();
    while (tok == '^') {
        next_tok();
        emit_push();
        parse_bitand();
        emit_pop_r2();
        out_str("  xor r1, r2, r1\n");
    }
}

void parse_bitor() {
    int v = 0;
    int nc = 0;
    parse_bitxor();
    while (tok == '|') {
        next_tok();
        nc = peek_ch();
        if (tok == 2 && tok_val >= 0 && tok_val <= 65535 && nc != '&' && nc != '^' && is_cmp_delim(nc)) {
            v = tok_val;
            next_tok();
            out_str("  ori r1, r1, ");
            out_int(v);
            out_ch('\n');
        } else {
            emit_push();
            parse_bitxor();
            emit_pop_r2();
            out_str("  or r1, r2, r1\n");
        }
    }
}

void parse_logand() {
    int l_false = 0;
    int l_end = 0;
    parse_bitor();
    while (tok == 24) {
        next_tok();
        l_false = new_lbl();
        l_end = new_lbl();
        out_str("  beq r1, r0, ");
        emit_lbl_ref(l_false);
        out_ch('\n');
        parse_bitor();
        out_str("  beq r1, r0, ");
        emit_lbl_ref(l_false);
        out_ch('\n');
        out_str("  ldi r1, 1\n  jmp ");
        emit_lbl_ref(l_end);
        out_ch('\n');
        emit_lbl_def(l_false);
        out_str("  ldi r1, 0\n");
        emit_lbl_def(l_end);
    }
}

void parse_logor() {
    int l_true = 0;
    int l_end = 0;
    parse_logand();
    while (tok == 25) {
        next_tok();
        l_true = new_lbl();
        l_end = new_lbl();
        out_str("  bne r1, r0, ");
        emit_lbl_ref(l_true);
        out_ch('\n');
        parse_logand();
        out_str("  bne r1, r0, ");
        emit_lbl_ref(l_true);
        out_ch('\n');
        out_str("  ldi r1, 0\n  jmp ");
        emit_lbl_ref(l_end);
        out_ch('\n');
        emit_lbl_def(l_true);
        out_str("  ldi r1, 1\n");
        emit_lbl_def(l_end);
    }
}

void parse_ternary() {
    int l_else = 0;
    int l_end = 0;
    parse_logor();
    if (tok == '?') {
        next_tok();
        l_else = new_lbl();
        l_end = new_lbl();
        out_str("  beq r1, r0, ");
        emit_lbl_ref(l_else);
        out_ch('\n');
        parse_expr();
        expect(':');
        out_str("  jmp ");
        emit_lbl_ref(l_end);
        out_ch('\n');
        emit_lbl_def(l_else);
        parse_ternary();
        emit_lbl_def(l_end);
    }
}

void parse_expr() {
    parse_ternary();
}

/* ======================== STATEMENT PARSER ======================== */

void parse_local_decl() {
    int ty = parse_type();
    int off = 0;
    int arr_len = 0;
    int bytes = 0;
    int nslot = nstk_top;
    char *vname = 0;
    nstk_top = nstk_top + 32;
    vname = nstk + nslot;
    strcpy_to(vname, tokstr);
    expect(1);

    /* Local array: int a[N], char s[N], struct S a[N] */
    if (tok == '[') {
        next_tok();
        arr_len = tok_val;
        expect(2);
        expect(']');
        if (ty == 11) {
            bytes = ((arr_len + 3) >> 2) << 2;
            ty = 5; /* local char[] */
        } else if (ty >= 100 && ty < 200) {
            bytes = arr_len * st_size[ty - 100];
            ty = 300 + (ty - 100); /* local struct S[] */
        } else {
            bytes = arr_len * 4;
            ty = 6; /* local int[] */
        }
        lslot = lslot + (bytes >> 2);
        off = -4 * lslot;
        add_local(vname, ty, off);
        nstk_top = nstk_top - 32;
        return;
    }

    /* Local struct value: struct S v; */
    if (ty >= 100 && ty < 200) {
        bytes = st_size[ty - 100];
        lslot = lslot + (bytes >> 2);
        off = -4 * lslot;
        add_local(vname, ty, off);
        nstk_top = nstk_top - 32;
        return;
    }

    if (ty == 11) ty = 0;
    lslot = lslot + 1;
    off = -4 * lslot;
    add_local(vname, ty, off);
    if (tok == '=') {
        next_tok();
        parse_expr();
        out_str("  stw r1, r13, ");
        out_int(off);
        out_ch('\n');
    }
    nstk_top = nstk_top - 32;
}

void parse_block() {
    expect('{');
    while (tok != 0 && tok != '}') {
        parse_stmt();
    }
    expect('}');
}

void parse_stmt() {
    int l1 = 0;
    int l2 = 0;
    int l3 = 0;
    int l4 = 0;

    if (tok == '{') {
        parse_block();
        return;
    }

    if (is_type_start()) {
        parse_local_decl();
        expect(';');
        return;
    }

    if (tok == 140) { /* local enum */
        parse_enum_def();
        return;
    }

    if (tok == 141) { /* switch (expr) { case C: ... default: ... } */
        int sw_off = 0;
        int l_disp = 0;
        int l_end = 0;
        int c_start = sw_cnt;
        int prev_def = sw_cur_def;
        int i = 0;
        next_tok();
        expect('(');
        parse_expr();
        expect(')');
        lslot = lslot + 1;
        sw_off = -4 * lslot;
        out_str("  stw r1, r13, ");
        out_int(sw_off);
        out_ch('\n');

        l_disp = new_lbl();
        l_end = new_lbl();
        out_str("  jmp ");
        emit_lbl_ref(l_disp);
        out_ch('\n');

        sw_cur_def = -1;
        brk_stk[loop_depth] = l_end;
        if (loop_depth > 0) cont_stk[loop_depth] = cont_stk[loop_depth - 1];
        else cont_stk[loop_depth] = -1;
        loop_depth = loop_depth + 1;

        expect('{');
        while (tok != 0 && tok != '}') {
            if (tok == 142) { /* case [-]NUM: */
                int cval = 0;
                int cneg = 0;
                int clbl = new_lbl();
                next_tok();
                if (tok == '-') {
                    cneg = 1;
                    next_tok();
                }
                cval = tok_val;
                expect(2);
                if (cneg) cval = -cval;
                expect(':');
                sw_vals[sw_cnt] = cval;
                sw_lbls[sw_cnt] = clbl;
                sw_cnt = sw_cnt + 1;
                emit_lbl_def(clbl);
            } else if (tok == 143) { /* default: */
                int dlbl = new_lbl();
                next_tok();
                expect(':');
                sw_cur_def = dlbl;
                emit_lbl_def(dlbl);
            } else {
                parse_stmt();
            }
        }
        expect('}');

        out_str("  jmp ");
        emit_lbl_ref(l_end);
        out_ch('\n');

        /* Emit dispatch table */
        emit_lbl_def(l_disp);
        out_str("  ldw r1, r13, ");
        out_int(sw_off);
        out_ch('\n');
        i = c_start;
        while (i < sw_cnt) {
            if (sw_vals[i] >= -32768 && sw_vals[i] <= 32767) {
                out_str("  ldi r2, ");
                out_int(sw_vals[i]);
                out_ch('\n');
            } else {
                out_str("  li32 r2, ");
                out_int(sw_vals[i]);
                out_ch('\n');
            }
            out_str("  beq r1, r2, ");
            emit_lbl_ref(sw_lbls[i]);
            out_ch('\n');
            i = i + 1;
        }
        if (sw_cur_def >= 0) {
            out_str("  jmp ");
            emit_lbl_ref(sw_cur_def);
            out_ch('\n');
        }
        emit_lbl_def(l_end);

        sw_cnt = c_start;
        sw_cur_def = prev_def;
        loop_depth = loop_depth - 1;
        return;
    }

    if (tok == 13) { /* if */
        next_tok();
        expect('(');
        parse_expr();
        expect(')');
        l1 = new_lbl();
        out_str("  beq r1, r0, ");
        emit_lbl_ref(l1);
        out_ch('\n');
        parse_stmt();
        if (tok == 14) { /* else */
            next_tok();
            l2 = new_lbl();
            out_str("  jmp ");
            emit_lbl_ref(l2);
            out_ch('\n');
            emit_lbl_def(l1);
            parse_stmt();
            emit_lbl_def(l2);
        } else {
            emit_lbl_def(l1);
        }
        return;
    }

    if (tok == 15) { /* while */
        next_tok();
        l1 = new_lbl(); /* cond / continue */
        l2 = new_lbl(); /* end / break */
        cont_stk[loop_depth] = l1;
        brk_stk[loop_depth] = l2;
        loop_depth = loop_depth + 1;

        emit_lbl_def(l1);
        expect('(');
        parse_expr();
        expect(')');
        out_str("  beq r1, r0, ");
        emit_lbl_ref(l2);
        out_ch('\n');
        parse_stmt();
        out_str("  jmp ");
        emit_lbl_ref(l1);
        out_ch('\n');
        emit_lbl_def(l2);

        loop_depth = loop_depth - 1;
        return;
    }

    if (tok == 17) { /* for (init; cond; step) body */
        next_tok();
        expect('(');
        /* init */
        if (is_type_start()) {
            parse_local_decl();
        } else if (tok != ';') {
            parse_expr();
        }
        expect(';');

        l1 = new_lbl(); /* cond */
        l2 = new_lbl(); /* body */
        l3 = new_lbl(); /* step / continue */
        l4 = new_lbl(); /* end / break */

        emit_lbl_def(l1);
        if (tok != ';') {
            parse_expr();
            out_str("  beq r1, r0, ");
            emit_lbl_ref(l4);
            out_ch('\n');
        }
        expect(';');
        out_str("  jmp ");
        emit_lbl_ref(l2);
        out_ch('\n');

        /* step */
        emit_lbl_def(l3);
        if (tok != ')') {
            parse_expr();
        }
        expect(')');
        out_str("  jmp ");
        emit_lbl_ref(l1);
        out_ch('\n');

        /* body */
        cont_stk[loop_depth] = l3;
        brk_stk[loop_depth] = l4;
        loop_depth = loop_depth + 1;

        emit_lbl_def(l2);
        parse_stmt();
        out_str("  jmp ");
        emit_lbl_ref(l3);
        out_ch('\n');
        emit_lbl_def(l4);

        loop_depth = loop_depth - 1;
        return;
    }

    if (tok == 18) { /* break */
        next_tok();
        expect(';');
        if (loop_depth <= 0) die("break outside loop");
        out_str("  jmp ");
        emit_lbl_ref(brk_stk[loop_depth - 1]);
        out_ch('\n');
        return;
    }

    if (tok == 19) { /* continue */
        next_tok();
        expect(';');
        if (loop_depth <= 0) die("continue outside loop");
        out_str("  jmp ");
        emit_lbl_ref(cont_stk[loop_depth - 1]);
        out_ch('\n');
        return;
    }

    if (tok == 16) { /* return */
        next_tok();
        if (tok != ';') {
            parse_expr();
        }
        expect(';');
        out_str("  jmp ");
        emit_lbl_ref(cur_epilogue);
        out_ch('\n');
        return;
    }

    if (tok != ';') {
        parse_expr();
    }
    expect(';');
}

/* ======================== TOP-LEVEL PARSER ======================== */

void parse_top() {
    int ty = 0;
    int nslot = 0;
    char *name = 0;
    int pcnt = 0;
    int pty = 0;
    int i = 0;
    int arr_len = 0;
    int has_init = 0;
    int init_val = 0;
    int neg = 0;

    if (tok == 140) { /* top-level enum */
        parse_enum_def();
        return;
    }

    if (tok == 148) { /* typedef <type> <alias>; */
        int tty = 0;
        next_tok();
        tty = parse_type();
        add_typedef(tokstr, tty);
        expect(1);
        expect(';');
        return;
    }

    if (tok == 144 || tok == 147) { /* struct/union Name { ... }; OR struct/union Name var... */
        int is_u = 0;
        int sslot = nstk_top;
        char *sname = 0;
        if (tok == 147) is_u = 1;
        next_tok();
        nstk_top = nstk_top + 32;
        sname = nstk + sslot;
        strcpy_to(sname, tokstr);
        expect(1);
        if (tok == '{') {
            parse_struct_def(sname, is_u);
            nstk_top = nstk_top - 32;
            return;
        }
        /* Otherwise it is a global variable or function returning struct/union S / S* */
        int sid = find_struct(sname);
        if (sid < 0) die("unknown struct/union");
        nstk_top = nstk_top - 32;
        if (tok == '*') {
            next_tok();
            ty = 200 + sid;
        } else {
            ty = 100 + sid;
        }
    } else {
        ty = parse_type();
    }

    nslot = nstk_top;
    nstk_top = nstk_top + 32;
    name = nstk + nslot;
    strcpy_to(name, tokstr);
    expect(1);

    /* Function declaration or definition */
    if (tok == '(') {
        next_tok();
        lsym_cnt = 0;
        lslot = 0;
        pcnt = 0;

        if (tok != ')') {
            pty = parse_type();
            if (pty == 11) pty = 0;
            add_local(tokstr, pty, pcnt);
            expect(1);
            pcnt = pcnt + 1;
            while (tok == ',') {
                next_tok();
                pty = parse_type();
                if (pty == 11) pty = 0;
                add_local(tokstr, pty, pcnt);
                expect(1);
                pcnt = pcnt + 1;
            }
        }
        expect(')');

        if (tok == ';') {
            next_tok();
            nstk_top = nstk_top - 32;
            return;
        }

        /* Fix up parameter offsets: param k -> 8 + (pcnt - 1 - k) * 4 */
        i = 0;
        while (i < pcnt) {
            lsym_off[i] = 8 + (pcnt - 1 - i) * 4;
            i = i + 1;
        }

        cur_epilogue = new_lbl();

        /* Buffer function body + epilogue label into fbuf so peephole can drop dead tail jmp! */
        fbuf_len = 0;
        out_mode = 1;
        parse_block();
        emit_lbl_def(cur_epilogue);
        out_mode = 0;

        /* Emit function label & optimized exact-frame prologue */
        out_str(":f_");
        out_str(name);
        out_str("\n  addi r15, r15, -4\n  stw r14, r15, 0\n  addi r15, r15, -4\n  stw r13, r15, 0\n  mov r13, r15\n");
        if (lslot > 0) {
            out_str("  addi r15, r15, ");
            out_int(-4 * lslot);
            out_ch('\n');
        }

        /* Run peephole optimizer and flush body */
        flush_peephole_fbuf();

        /* Emit epilogue return sequence */
        out_str("  mov r15, r13\n  ldw r13, r15, 0\n  ldw r14, r15, 4\n  addi r15, r15, 8\n  ret\n");

        nstk_top = nstk_top - 32;
        return;
    }

    /* Global array */
    if (tok == '[') {
        next_tok();
        arr_len = tok_val;
        expect(2);
        expect(']');
        expect(';');
        if (ty == 11) {
            add_global(name, 3, arr_len, 0, 0);
        } else if (ty >= 100 && ty < 200) {
            add_global(name, 300 + (ty - 100), arr_len * st_size[ty - 100], 0, 0);
        } else {
            add_global(name, 4, arr_len * 4, 0, 0);
        }
        nstk_top = nstk_top - 32;
        return;
    }

    /* Global struct value */
    if (ty >= 100 && ty < 200) {
        add_global(name, ty, st_size[ty - 100], 0, 0);
        expect(';');
        nstk_top = nstk_top - 32;
        return;
    }

    /* Global scalar (with optional constant initializer) */
    if (ty == 11) ty = 0;
    if (tok == '=') {
        next_tok();
        has_init = 1;
        neg = 0;
        if (tok == '-') {
            neg = 1;
            next_tok();
        }
        init_val = tok_val;
        expect(2);
        if (neg) init_val = -init_val;
    }
    add_global(name, ty, 4, has_init, init_val);
    expect(';');
    nstk_top = nstk_top - 32;
}

/* ======================== MAIN ======================== */

int main() {
    int c = 0;
    int len = 0;
    int i = 0;

    /* Read all of stdin into src[] */
    while ((c = getc()) >= 0) {
        src[len] = c;
        len = len + 1;
    }
    src[len] = 0;
    cur_line = 1;

    /* Emit runtime preamble */
    out_str(":_start\n  call f_main\n  halt r1\n");
    out_str(":f_getc\n  getc r1\n  ret\n");
    out_str(":f_putc\n  ldw r1, r15, 0\n  putc r1\n  ret\n");
    out_str(":f_puterr\n  ldw r1, r15, 0\n  puterr r1\n  ret\n");
    out_str(":f_exit\n  ldw r1, r15, 0\n  halt r1\n");

    next_tok();
    while (tok != 0) {
        parse_top();
    }

    /* Emit string pool */
    i = 0;
    while (i < str_cnt) {
        out_str(":__str_");
        out_int(i);
        out_str("\n  .str \"");
        out_str(strpool + stroffs[i]);
        out_str("\"\n");
        i = i + 1;
    }
    out_str("  .align4\n");

    /* Emit initialized globals (.data) first */
    i = 0;
    while (i < gsym_cnt) {
        if (gsym_has_init[i]) {
            out_str(":g_");
            out_str(gsym_names + i * 32);
            out_str("\n  .word ");
            out_int(gsym_init[i]);
            out_ch('\n');
        }
        i = i + 1;
    }

    /* Emit zero-initialized globals & arrays in .bss (0 bytes on disk!) */
    i = 0;
    while (i < gsym_cnt) {
        if (!gsym_has_init[i]) {
            int sz = ((gsym_sz[i] + 3) >> 2) << 2;
            out_str(":g_");
            out_str(gsym_names + i * 32);
            out_str("\n  .bss ");
            out_int(sz);
            out_ch('\n');
        }
        i = i + 1;
    }
    return 0;
}
