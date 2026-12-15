/*
 * Stage 4 (Direction A): c1_x64 — Direct C -> 3-Address IR -> Linear-Scan RegAlloc -> Native x86-64 ELF64
 *
 * Written in MiniC-2 and compiled by our 124-byte-bootstrapped c1_stage3 + asm1!
 * Unlike boot2x64 (which translates BootCPU-32 bytecode in 32-byte fixed slots),
 * c1_x64 compiles C DIRECTLY through:
 *   1. Recursive-descent frontend -> 3-Address Code (TAC) IR
 *   2. IR Optimizer: constant folding, algebraic simplification, strength reduction, dead jump removal
 *   3. Linear-Scan Register Allocator -> native x86-64 hardware registers (rbx, r12..r15) + stack spill
 *   4. Direct native x86-64 machine code + minimal static Linux ELF64 emitter (no VM, no bswap, ~10x smaller!)
 */

#define ELF_VADDR 0x00400000
#define CODE_BASE 0x00400080

enum IROp {
    IR_NOP = 0,
    IR_CONST,   /* dst = a */
    IR_MOV,     /* dst = a */
    IR_ADD, IR_SUB, IR_MUL, IR_DIV, IR_MOD, IR_SHL,
    IR_EQ, IR_NE, IR_LT, IR_LE, IR_GT, IR_GE,
    IR_NEG, IR_NOT,
    IR_LBL,     /* label a */
    IR_JMP,     /* jmp label a */
    IR_JZ,      /* if a == 0 jmp label b */
    IR_PARAM,   /* dst = param index a (0..5 from SysV regs) */
    IR_ARG,     /* arg slot a = vreg b */
    IR_CALL,    /* dst = call func_id a (with b args) */
    IR_RET,     /* return vreg a */
    IR_STR,     /* dst = address of string literal a */
    IR_LDB,     /* dst = *(u8*)(a + b) */
    IR_STB,     /* *(u8*)(a + b) = dst */
    IR_LDW,     /* dst = *(i32*)(a + b*4) */
    IR_STW,     /* *(i32*)(a + b*4) = dst */
    IR_GADDR    /* dst = address of global array a */
};

struct IR {
    int op;
    int dst;
    int a;
    int b;
};

char src[32768];
int sp;
int tok;
int tval;
char tstr[64];

/* Macros (#define) */
char def_names[1024];
int def_vals[32];
int def_cnt;

/* Globals (arrays & scalars in .bss) */
char gnames[1024];
int gty[32];    /* 0=int, 3=char[], 4=int[] */
int gsz[32];
int goff[32];   /* offset from BSS_VA */
int gcnt;

/* Strings */
char spool[4096];
int spool_len;
int soffs[64];
int scnt;

/* Functions */
char fnames[2048]; /* 64 * 32 */
int faddr[64];     /* emitted x86-64 code offset */
int fcnt;

/* Per-function locals -> vreg id */
char lnames[1024];
int lvreg[32];
int lty[32];
int lcnt;

/* Per-function TAC IR buffer */
struct IR ir[2048];
int ir_cnt;
int vreg_cnt;
int lbl_cnt;

/* Linear-scan register allocator tables */
int v_first[512];
int v_last[512];
int v_reg[512];   /* 0..4 = hw reg (rbx,r12,r13,r14,r15), -1 = spilled */
int v_spill[512]; /* rbp negative offset */
int hw_end[5];    /* end of interval currently occupying hw reg 0..4 */
int spill_cnt;

/* Constant folding state (single basic-block) */
int c_known[512];
int c_val[512];

/* Emitted x86-64 machine code buffer & patch tables */
char code[32768];
int cpos;

int lbl_pos[256];
int jpatch_pos[512];
int jpatch_lbl[512];
int jpatch_cnt;

int cpatch_pos[256];
int cpatch_fid[256];
int cpatch_cnt;

int spatch_pos[256];
int spatch_sid[256];
int spatch_cnt;

int gpatch_pos[256];
int gpatch_gid[256];
int gpatch_cnt;

int brk_lbl[16];
int cont_lbl[16];
int ldepth;

/* ======================== HELPERS ======================== */

int streq(const char *a, const char *b) {
    for (int i = 0; ; i++) {
        if (a[i] != b[i]) return 0;
        if (a[i] == 0) return 1;
    }
}

void strcpy_to(char *d, const char *s) {
    int i = 0;
    while (s[i] != 0) { d[i] = s[i]; i++; }
    d[i] = 0;
}

int is_id0(int c) { return c == '_' || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
int is_id(int c) { return is_id0(c) || (c >= '0' && c <= '9'); }

void cb_u8(int b) { code[cpos] = b & 255; cpos++; }
void cb_u32(int v) { cb_u8(v); cb_u8(v >> 8); cb_u8(v >> 16); cb_u8(v >> 24); }

void patch_u32(int at, int v) {
    code[at]     = v & 255;
    code[at + 1] = (v >> 8) & 255;
    code[at + 2] = (v >> 16) & 255;
    code[at + 3] = (v >> 24) & 255;
}

int get_func_id(const char *name) {
    for (int i = 0; i < fcnt; i++) {
        if (streq(fnames + i * 32, name)) return i;
    }
    int id = fcnt;
    fcnt++;
    strcpy_to(fnames + id * 32, name);
    faddr[id] = -1;
    return id;
}

int find_local(const char *name) {
    for (int i = lcnt - 1; i >= 0; i--) {
        if (streq(lnames + i * 32, name)) return i;
    }
    return -1;
}

int find_global(const char *name) {
    for (int i = 0; i < gcnt; i++) {
        if (streq(gnames + i * 32, name)) return i;
    }
    return -1;
}

int new_vreg() { int v = vreg_cnt; vreg_cnt++; return v; }
int new_lbl()  { int l = lbl_cnt; lbl_cnt++; return l; }

void emit_ir(int op, int dst, int a, int b) {
    ir[ir_cnt].op = op;
    ir[ir_cnt].dst = dst;
    ir[ir_cnt].a = a;
    ir[ir_cnt].b = b;
    ir_cnt++;
}

/* ======================== LEXER ======================== */

void next_tok() {
    while (1) {
        int c = src[sp];
        if (c == 0) { tok = 0; return; }
        if (c <= 32) { sp++; continue; }
        if (c == '#') {
            sp++;
            while (src[sp] == ' ' || src[sp] == '\t') sp++;
            char kw[16]; int k = 0;
            while (is_id(src[sp]) && k < 15) { kw[k] = src[sp]; k++; sp++; }
            kw[k] = 0;
            if (streq(kw, "define")) {
                while (src[sp] == ' ' || src[sp] == '\t') sp++;
                int j = 0;
                while (is_id(src[sp]) && j < 31) { def_names[def_cnt * 32 + j] = src[sp]; j++; sp++; }
                def_names[def_cnt * 32 + j] = 0;
                while (src[sp] == ' ' || src[sp] == '\t') sp++;
                int neg = 0; int acc = 0;
                if (src[sp] == '-') { neg = 1; sp++; }
                while (src[sp] >= '0' && src[sp] <= '9') { acc = acc * 10 + (src[sp] - '0'); sp++; }
                def_vals[def_cnt] = neg ? -acc : acc;
                def_cnt++;
            }
            while (src[sp] != 0 && src[sp] != '\n') sp++;
            continue;
        }
        if (c == '/' && src[sp + 1] == '/') {
            sp += 2;
            while (src[sp] != 0 && src[sp] != '\n') sp++;
            continue;
        }
        if (c == '/' && src[sp + 1] == '*') {
            sp += 2;
            while (src[sp] != 0 && !(src[sp] == '*' && src[sp + 1] == '/')) sp++;
            if (src[sp] != 0) sp += 2;
            continue;
        }
        if (c >= '0' && c <= '9') {
            int acc = 0;
            while (src[sp] >= '0' && src[sp] <= '9') { acc = acc * 10 + (src[sp] - '0'); sp++; }
            tok = 2; tval = acc; return;
        }
        if (c == '\'') {
            sp++; c = src[sp]; sp++;
            if (c == '\\') {
                c = src[sp]; sp++;
                if (c == 'n') c = 10; else if (c == 't') c = 9; else if (c == '0') c = 0;
            }
            if (src[sp] == '\'') sp++;
            tok = 2; tval = c; return;
        }
        if (c == '"') {
            sp++;
            int id = scnt; scnt++;
            soffs[id] = spool_len;
            while (src[sp] != 0 && src[sp] != '"') {
                int ch = src[sp]; sp++;
                if (ch == '\\') {
                    int c2 = src[sp]; sp++;
                    if (c2 == 'n') ch = 10; else if (c2 == 't') ch = 9; else if (c2 == '0') ch = 0; else ch = c2;
                }
                spool[spool_len] = ch; spool_len++;
            }
            if (src[sp] == '"') sp++;
            spool[spool_len] = 0; spool_len++;
            tok = 3; tval = id; return;
        }
        if (is_id0(c)) {
            int i = 0;
            while (is_id(src[sp]) && i < 63) { tstr[i] = src[sp]; i++; sp++; }
            tstr[i] = 0;
            if (streq(tstr, "const") || streq(tstr, "static") || streq(tstr, "unsigned")) continue;
            if (streq(tstr, "int")) { tok = 10; return; }
            if (streq(tstr, "char")) { tok = 11; return; }
            if (streq(tstr, "void")) { tok = 12; return; }
            if (streq(tstr, "if")) { tok = 13; return; }
            if (streq(tstr, "else")) { tok = 14; return; }
            if (streq(tstr, "while")) { tok = 15; return; }
            if (streq(tstr, "return")) { tok = 16; return; }
            if (streq(tstr, "for")) { tok = 17; return; }
            if (streq(tstr, "break")) { tok = 18; return; }
            if (streq(tstr, "continue")) { tok = 19; return; }
            for (int d = def_cnt - 1; d >= 0; d--) {
                if (streq(def_names + d * 32, tstr)) { tok = 2; tval = def_vals[d]; return; }
            }
            tok = 1; return;
        }
        int c2 = src[sp + 1];
        sp++;
        if (c == '=' && c2 == '=') { sp++; tok = 20; return; }
        if (c == '!' && c2 == '=') { sp++; tok = 21; return; }
        if (c == '<' && c2 == '=') { sp++; tok = 22; return; }
        if (c == '>' && c2 == '=') { sp++; tok = 23; return; }
        if (c == '+' && c2 == '+') { sp++; tok = 28; return; }
        if (c == '-' && c2 == '-') { sp++; tok = 29; return; }
        if (c == '+' && c2 == '=') { sp++; tok = 130; return; }
        if (c == '-' && c2 == '=') { sp++; tok = 131; return; }
        tok = c; return;
    }
}

void expect(int t) { if (tok != t) exit(1); next_tok(); }

int parse_type() {
    int b = tok;
    next_tok();
    if (tok == '*') { next_tok(); return (b == 11) ? 1 : 2; }
    return (b == 11) ? 11 : 0;
}

/* ======================== PARSER -> 3-ADDRESS IR ======================== */

int parse_expr();
void parse_stmt();

int parse_primary() {
    if (tok == 2) {
        int r = new_vreg(); emit_ir(IR_CONST, r, tval, 0); next_tok(); return r;
    }
    if (tok == 3) {
        int r = new_vreg(); emit_ir(IR_STR, r, tval, 0); next_tok(); return r;
    }
    if (tok == '(') {
        next_tok(); int r = parse_expr(); expect(')'); return r;
    }
    char name[32];
    strcpy_to(name, tstr);
    expect(1);

    /* Call */
    if (tok == '(') {
        next_tok();
        int argv[8];
        int argc = 0;
        if (tok != ')') {
            argv[argc] = parse_expr(); argc++;
            while (tok == ',') { next_tok(); argv[argc] = parse_expr(); argc++; }
        }
        expect(')');
        for (int i = 0; i < argc; i++) emit_ir(IR_ARG, 0, i, argv[i]);
        int dst = new_vreg();
        emit_ir(IR_CALL, dst, get_func_id(name), argc);
        return dst;
    }

    int li = find_local(name);
    int gi = (li < 0) ? find_global(name) : -1;
    int ty = (li >= 0) ? lty[li] : gty[gi];

    /* Indexing */
    if (tok == '[') {
        next_tok();
        int base = 0;
        if (li >= 0) base = lvreg[li];
        else { base = new_vreg(); emit_ir(IR_GADDR, base, gi, 0); }
        int idx = parse_expr();
        expect(']');
        int is_b = (ty == 1 || ty == 3);
        if (tok == '=') {
            next_tok();
            int val = parse_expr();
            emit_ir(is_b ? IR_STB : IR_STW, val, base, idx);
            return val;
        }
        int r = new_vreg();
        emit_ir(is_b ? IR_LDB : IR_LDW, r, base, idx);
        return r;
    }

    /* Scalar assign / compound / ++ / -- */
    if (li >= 0) {
        int v = lvreg[li];
        if (tok == '=') {
            next_tok(); int rhs = parse_expr(); emit_ir(IR_MOV, v, rhs, 0); return v;
        }
        if (tok == 130 || tok == 131) {
            int op = (tok == 130) ? IR_ADD : IR_SUB;
            next_tok(); int rhs = parse_expr(); emit_ir(op, v, v, rhs); return v;
        }
        if (tok == 28 || tok == 29) {
            int op = (tok == 28) ? IR_ADD : IR_SUB;
            next_tok();
            int old = new_vreg(); emit_ir(IR_MOV, old, v, 0);
            int one = new_vreg(); emit_ir(IR_CONST, one, 1, 0);
            emit_ir(op, v, v, one);
            return old;
        }
        return v;
    }

    /* Global array address */
    int r = new_vreg();
    emit_ir(IR_GADDR, r, gi, 0);
    return r;
}

int parse_unary() {
    if (tok == '-') { next_tok(); int a = parse_unary(); int r = new_vreg(); emit_ir(IR_NEG, r, a, 0); return r; }
    if (tok == '!') { next_tok(); int a = parse_unary(); int r = new_vreg(); emit_ir(IR_NOT, r, a, 0); return r; }
    return parse_primary();
}

int parse_mul() {
    int l = parse_unary();
    while (tok == '*' || tok == '/' || tok == '%') {
        int op = (tok == '*') ? IR_MUL : ((tok == '/') ? IR_DIV : IR_MOD);
        next_tok(); int r = parse_unary(); int d = new_vreg();
        emit_ir(op, d, l, r); l = d;
    }
    return l;
}

int parse_add() {
    int l = parse_mul();
    while (tok == '+' || tok == '-') {
        int op = (tok == '+') ? IR_ADD : IR_SUB;
        next_tok(); int r = parse_mul(); int d = new_vreg();
        emit_ir(op, d, l, r); l = d;
    }
    return l;
}

int parse_rel() {
    int l = parse_add();
    while (tok == '<' || tok == '>' || tok == 22 || tok == 23 || tok == 20 || tok == 21) {
        int op = IR_EQ;
        if (tok == '<') op = IR_LT;
        else if (tok == 22) op = IR_LE;
        else if (tok == '>') op = IR_GT;
        else if (tok == 23) op = IR_GE;
        else if (tok == 21) op = IR_NE;
        next_tok(); int r = parse_add(); int d = new_vreg();
        emit_ir(op, d, l, r); l = d;
    }
    return l;
}

int parse_expr() { return parse_rel(); }

void parse_decl() {
    int ty = parse_type();
    if (ty == 11) ty = 0;
    int v = new_vreg();
    strcpy_to(lnames + lcnt * 32, tstr);
    lvreg[lcnt] = v;
    lty[lcnt] = ty;
    lcnt++;
    expect(1);
    if (tok == '=') {
        next_tok(); int rhs = parse_expr(); emit_ir(IR_MOV, v, rhs, 0);
    } else {
        emit_ir(IR_CONST, v, 0, 0);
    }
}

void parse_block() {
    expect('{');
    while (tok != 0 && tok != '}') parse_stmt();
    expect('}');
}

void parse_stmt() {
    if (tok == '{') { parse_block(); return; }
    if (tok == 10 || tok == 11) { parse_decl(); expect(';'); return; }
    if (tok == 13) { /* if */
        next_tok(); expect('('); int c = parse_expr(); expect(')');
        int l1 = new_lbl();
        emit_ir(IR_JZ, 0, c, l1);
        parse_stmt();
        if (tok == 14) {
            next_tok(); int l2 = new_lbl();
            emit_ir(IR_JMP, 0, l2, 0);
            emit_ir(IR_LBL, 0, l1, 0);
            parse_stmt();
            emit_ir(IR_LBL, 0, l2, 0);
        } else {
            emit_ir(IR_LBL, 0, l1, 0);
        }
        return;
    }
    if (tok == 15) { /* while */
        next_tok();
        int lc = new_lbl(); int le = new_lbl();
        cont_lbl[ldepth] = lc; brk_lbl[ldepth] = le; ldepth++;
        emit_ir(IR_LBL, 0, lc, 0);
        expect('('); int c = parse_expr(); expect(')');
        emit_ir(IR_JZ, 0, c, le);
        parse_stmt();
        emit_ir(IR_JMP, 0, lc, 0);
        emit_ir(IR_LBL, 0, le, 0);
        ldepth--;
        return;
    }
    if (tok == 17) { /* for */
        next_tok(); expect('(');
        if (tok == 10 || tok == 11) parse_decl();
        else if (tok != ';') parse_expr();
        expect(';');
        int lc = new_lbl(); int lb = new_lbl(); int ls = new_lbl(); int le = new_lbl();
        emit_ir(IR_LBL, 0, lc, 0);
        if (tok != ';') { int c = parse_expr(); emit_ir(IR_JZ, 0, c, le); }
        expect(';');
        emit_ir(IR_JMP, 0, lb, 0);
        emit_ir(IR_LBL, 0, ls, 0);
        if (tok != ')') parse_expr();
        expect(')');
        emit_ir(IR_JMP, 0, lc, 0);
        cont_lbl[ldepth] = ls; brk_lbl[ldepth] = le; ldepth++;
        emit_ir(IR_LBL, 0, lb, 0);
        parse_stmt();
        emit_ir(IR_JMP, 0, ls, 0);
        emit_ir(IR_LBL, 0, le, 0);
        ldepth--;
        return;
    }
    if (tok == 18) { next_tok(); expect(';'); emit_ir(IR_JMP, 0, brk_lbl[ldepth - 1], 0); return; }
    if (tok == 19) { next_tok(); expect(';'); emit_ir(IR_JMP, 0, cont_lbl[ldepth - 1], 0); return; }
    if (tok == 16) {
        next_tok();
        int r = 0;
        if (tok != ';') r = parse_expr();
        else { r = new_vreg(); emit_ir(IR_CONST, r, 0, 0); }
        expect(';');
        emit_ir(IR_RET, 0, r, 0);
        return;
    }
    if (tok != ';') parse_expr();
    expect(';');
}

/* ======================== MIDDLE-END IR OPTIMIZER ======================== */

void optimize_ir() {
    for (int i = 0; i < vreg_cnt; i++) c_known[i] = 0;
    for (int i = 0; i < ir_cnt; i++) {
        int op = ir[i].op;
        int d = ir[i].dst;
        int a = ir[i].a;
        int b = ir[i].b;
        /* Reset constant tracking on control-flow join labels */
        if (op == IR_LBL) {
            for (int k = 0; k < vreg_cnt; k++) c_known[k] = 0;
            continue;
        }
        /* Dead jump to immediately following label */
        if (op == IR_JMP && i + 1 < ir_cnt && ir[i + 1].op == IR_LBL && ir[i + 1].a == a) {
            ir[i].op = IR_NOP;
            continue;
        }
        if (op == IR_CONST) {
            c_known[d] = 1; c_val[d] = a;
            continue;
        }
        if (op == IR_MOV) {
            if (d == a) { ir[i].op = IR_NOP; continue; }
            if (c_known[a]) {
                ir[i].op = IR_CONST; ir[i].a = c_val[a];
                c_known[d] = 1; c_val[d] = c_val[a];
            } else c_known[d] = 0;
            continue;
        }
        /* Constant folding + algebraic simplification for binary ops */
        if (op >= IR_ADD && op <= IR_GE) {
            if (c_known[a] && c_known[b]) {
                int x = c_val[a]; int y = c_val[b]; int res = 0;
                if (op == IR_ADD) res = x + y;
                else if (op == IR_SUB) res = x - y;
                else if (op == IR_MUL) res = x * y;
                else if (op == IR_DIV && y != 0) res = x / y;
                else if (op == IR_MOD && y != 0) res = x % y;
                else if (op == IR_SHL) res = x << (y & 31);
                else if (op == IR_EQ) res = (x == y);
                else if (op == IR_NE) res = (x != y);
                else if (op == IR_LT) res = (x < y);
                else if (op == IR_LE) res = (x <= y);
                else if (op == IR_GT) res = (x > y);
                else if (op == IR_GE) res = (x >= y);
                ir[i].op = IR_CONST; ir[i].a = res; ir[i].b = 0;
                c_known[d] = 1; c_val[d] = res;
                continue;
            }
            /* Strength reduction: x * 2/4/8/16 -> x << k */
            if (op == IR_MUL && c_known[b]) {
                int y = c_val[b];
                if (y == 1) { ir[i].op = IR_MOV; ir[i].b = 0; }
                else if (y == 2)  { ir[i].op = IR_SHL; ir[i].b = 1; }
                else if (y == 4)  { ir[i].op = IR_SHL; ir[i].b = 2; }
                else if (y == 8)  { ir[i].op = IR_SHL; ir[i].b = 3; }
                else if (y == 16) { ir[i].op = IR_SHL; ir[i].b = 4; }
            } else if ((op == IR_ADD || op == IR_SUB) && c_known[b] && c_val[b] == 0) {
                ir[i].op = IR_MOV; ir[i].b = 0;
            }
            c_known[d] = 0;
            continue;
        }
        if (op == IR_NEG && c_known[a]) {
            ir[i].op = IR_CONST; ir[i].a = -c_val[a];
            c_known[d] = 1; c_val[d] = ir[i].a;
            continue;
        }
        if (d > 0 && d < vreg_cnt) c_known[d] = 0;
    }
}

/* ======================== LINEAR-SCAN REGISTER ALLOCATOR ======================== */

void note_vreg(int v, int idx) {
    if (v <= 0 || v >= vreg_cnt) return;
    if (v_first[v] < 0) v_first[v] = idx;
    if (idx > v_last[v]) v_last[v] = idx;
}

void allocate_regs() {
    for (int v = 0; v < vreg_cnt; v++) {
        v_first[v] = -1; v_last[v] = -1; v_reg[v] = -1; v_spill[v] = 0;
    }
    for (int i = 0; i < ir_cnt; i++) {
        int op = ir[i].op;
        if (op == IR_NOP || op == IR_LBL || op == IR_JMP) continue;
        if (op == IR_JZ) { note_vreg(ir[i].a, i); continue; }
        if (op == IR_ARG) { note_vreg(ir[i].b, i); continue; }
        if (op == IR_RET) { note_vreg(ir[i].a, i); continue; }
        if (op == IR_PARAM || op == IR_CONST || op == IR_STR || op == IR_GADDR) { note_vreg(ir[i].dst, i); continue; }
        if (op == IR_CALL) { note_vreg(ir[i].dst, i); continue; }
        note_vreg(ir[i].dst, i);
        note_vreg(ir[i].a, i);
        if (op >= IR_ADD && op <= IR_GE && op != IR_SHL) note_vreg(ir[i].b, i);
        if (op == IR_LDB || op == IR_STB || op == IR_LDW || op == IR_STW) note_vreg(ir[i].b, i);
    }
    /* Extend live ranges across backward loop edges for sound linear-scan regalloc */
    for (int i = 0; i < ir_cnt; i++) {
        if (ir[i].op == IR_JMP) {
            int tgt_lbl = ir[i].a;
            int lpos = -1;
            for (int k = 0; k < i; k++) {
                if (ir[k].op == IR_LBL && ir[k].a == tgt_lbl) { lpos = k; break; }
            }
            if (lpos >= 0) {
                for (int v = 1; v < vreg_cnt; v++) {
                    if (v_first[v] >= 0 && v_first[v] < i && v_last[v] >= lpos && v_last[v] < i) {
                        v_last[v] = i;
                    }
                }
            }
        }
    }

    for (int h = 0; h < 5; h++) hw_end[h] = -1;
    spill_cnt = 0;

    /* Linear scan over virtual registers in order of appearance */
    for (int v = 1; v < vreg_cnt; v++) {
        if (v_first[v] < 0) continue;
        int chosen = -1;
        for (int h = 0; h < 5; h++) {
            if (hw_end[h] < v_first[v]) {
                chosen = h;
                hw_end[h] = v_last[v];
                break;
            }
        }
        if (chosen >= 0) {
            v_reg[v] = chosen; /* 0=rbx, 1=r12, 2=r13, 3=r14, 4=r15 */
        } else {
            spill_cnt++;
            v_reg[v] = -1;
            v_spill[v] = -40 - spill_cnt * 8; /* below 5 saved callee-saved regs (40B) */
        }
    }
}

/* ======================== DIRECT NATIVE X86-64 CODEGEN ======================== */

/* Load vreg (64-bit) into rax (reg 0) or rcx (reg 1) */
void x64_load(int v, int dst_reg) {
    int h = v_reg[v];
    if (h == 0) { /* rbx */
        cb_u8(0x48); cb_u8(0x89); cb_u8(dst_reg == 0 ? 0xD8 : 0xD9); /* mov rax/rcx, rbx */
    } else if (h >= 1) { /* r12..r15 (regs 4..7 with REX.R) */
        cb_u8(0x4C); cb_u8(0x89); cb_u8(0xC0 + ((h + 3) << 3) + dst_reg);
    } else { /* spilled at [rbp + disp32] */
        cb_u8(0x48); cb_u8(0x8B); cb_u8(dst_reg == 0 ? 0x85 : 0x8D); cb_u32(v_spill[v]);
    }
}

/* Store rax (64-bit) into vreg */
void x64_store_rax(int v) {
    int h = v_reg[v];
    if (h == 0) { /* mov rbx, rax */
        cb_u8(0x48); cb_u8(0x89); cb_u8(0xC3);
    } else if (h >= 1) { /* mov r12..r15, rax */
        cb_u8(0x49); cb_u8(0x89); cb_u8(0xC0 + (h + 3));
    } else { /* mov [rbp + disp32], rax */
        cb_u8(0x48); cb_u8(0x89); cb_u8(0x85); cb_u32(v_spill[v]);
    }
}

void emit_func_x64(int fid) {
    optimize_ir();
    allocate_regs();

    faddr[fid] = cpos;
    jpatch_cnt = 0;

    /* Prologue: push rbp; mov rbp, rsp; save rbx, r12..r15; reserve spill frame (16B aligned) */
    cb_u8(0x55);                                     /* push rbp */
    cb_u8(0x48); cb_u8(0x89); cb_u8(0xE5);           /* mov rbp, rsp */
    cb_u8(0x53);                                     /* push rbx (-8) */
    cb_u8(0x41); cb_u8(0x54);                        /* push r12 (-16) */
    cb_u8(0x41); cb_u8(0x55);                        /* push r13 (-24) */
    cb_u8(0x41); cb_u8(0x56);                        /* push r14 (-32) */
    cb_u8(0x41); cb_u8(0x57);                        /* push r15 (-40) */
    int frame = ((spill_cnt * 8 + 15) / 16) * 16 + 8; /* 40 + frame is always 16B aligned */
    cb_u8(0x48); cb_u8(0x81); cb_u8(0xEC); cb_u32(frame); /* sub rsp, frame */

    int epi_lbl = new_lbl();

    for (int i = 0; i < ir_cnt; i++) {
        int op = ir[i].op;
        int d = ir[i].dst;
        int a = ir[i].a;
        int b = ir[i].b;

        switch (op) {
        case IR_NOP: break;
        case IR_LBL: lbl_pos[a] = cpos; break;
        case IR_CONST:
            cb_u8(0x48); cb_u8(0xC7); cb_u8(0xC0); cb_u32(a); /* mov rax, sext(imm32) */
            x64_store_rax(d);
            break;
        case IR_MOV:
            x64_load(a, 0);
            x64_store_rax(d);
            break;
        case IR_PARAM:
            /* SysV ABI: 0=rdi, 1=rsi, 2=rdx, 3=rcx, 4=r8, 5=r9 */
            if (a == 0) { cb_u8(0x48); cb_u8(0x89); cb_u8(0xF8); }      /* mov rax, rdi */
            else if (a == 1) { cb_u8(0x48); cb_u8(0x89); cb_u8(0xF0); } /* mov rax, rsi */
            else if (a == 2) { cb_u8(0x48); cb_u8(0x89); cb_u8(0xD0); } /* mov rax, rdx */
            else if (a == 3) { cb_u8(0x48); cb_u8(0x89); cb_u8(0xC8); } /* mov rax, rcx */
            else if (a == 4) { cb_u8(0x4C); cb_u8(0x89); cb_u8(0xC0); } /* mov rax, r8 */
            else { cb_u8(0x4C); cb_u8(0x89); cb_u8(0xC8); }             /* mov rax, r9 */
            x64_store_rax(d);
            break;
        case IR_ADD: x64_load(a, 0); x64_load(b, 1); cb_u8(0x48); cb_u8(0x01); cb_u8(0xC8); x64_store_rax(d); break;
        case IR_SUB: x64_load(a, 0); x64_load(b, 1); cb_u8(0x48); cb_u8(0x29); cb_u8(0xC8); x64_store_rax(d); break;
        case IR_MUL: x64_load(a, 0); x64_load(b, 1); cb_u8(0x48); cb_u8(0x0F); cb_u8(0xAF); cb_u8(0xC1); x64_store_rax(d); break;
        case IR_DIV: x64_load(a, 0); x64_load(b, 1); cb_u8(0x48); cb_u8(0x99); cb_u8(0x48); cb_u8(0xF7); cb_u8(0xF9); x64_store_rax(d); break;
        case IR_MOD: x64_load(a, 0); x64_load(b, 1); cb_u8(0x48); cb_u8(0x99); cb_u8(0x48); cb_u8(0xF7); cb_u8(0xF9); cb_u8(0x48); cb_u8(0x89); cb_u8(0xD0); x64_store_rax(d); break;
        case IR_SHL: x64_load(a, 0); cb_u8(0x48); cb_u8(0xC1); cb_u8(0xE0); cb_u8(b & 31); x64_store_rax(d); break;
        case IR_NEG: x64_load(a, 0); cb_u8(0x48); cb_u8(0xF7); cb_u8(0xD8); x64_store_rax(d); break;
        case IR_NOT: x64_load(a, 0); cb_u8(0x48); cb_u8(0x85); cb_u8(0xC0); cb_u8(0x0F); cb_u8(0x94); cb_u8(0xC0); cb_u8(0x0F); cb_u8(0xB6); cb_u8(0xC0); x64_store_rax(d); break;
        case IR_EQ: case IR_NE: case IR_LT: case IR_LE: case IR_GT: case IR_GE:
            x64_load(a, 0); x64_load(b, 1);
            cb_u8(0x48); cb_u8(0x39); cb_u8(0xC8); /* cmp rax, rcx */
            cb_u8(0x0F);
            if (op == IR_EQ) cb_u8(0x94);
            else if (op == IR_NE) cb_u8(0x95);
            else if (op == IR_LT) cb_u8(0x9C);
            else if (op == IR_LE) cb_u8(0x9E);
            else if (op == IR_GT) cb_u8(0x9F);
            else cb_u8(0x9D);
            cb_u8(0xC0);
            cb_u8(0x0F); cb_u8(0xB6); cb_u8(0xC0); /* movzx eax, al */
            x64_store_rax(d);
            break;
        case IR_JMP:
            cb_u8(0xE9);
            jpatch_pos[jpatch_cnt] = cpos; jpatch_lbl[jpatch_cnt] = a; jpatch_cnt++;
            cb_u32(0);
            break;
        case IR_JZ:
            x64_load(a, 0);
            cb_u8(0x48); cb_u8(0x85); cb_u8(0xC0); /* test rax, rax */
            cb_u8(0x0F); cb_u8(0x84);              /* jz rel32 */
            jpatch_pos[jpatch_cnt] = cpos; jpatch_lbl[jpatch_cnt] = b; jpatch_cnt++;
            cb_u32(0);
            break;
        case IR_ARG:
            x64_load(b, 0);
            if (a == 0) { cb_u8(0x48); cb_u8(0x89); cb_u8(0xC7); }      /* mov rdi, rax */
            else if (a == 1) { cb_u8(0x48); cb_u8(0x89); cb_u8(0xC6); } /* mov rsi, rax */
            else if (a == 2) { cb_u8(0x48); cb_u8(0x89); cb_u8(0xC2); } /* mov rdx, rax */
            else if (a == 3) { cb_u8(0x48); cb_u8(0x89); cb_u8(0xC1); } /* mov rcx, rax */
            else if (a == 4) { cb_u8(0x49); cb_u8(0x89); cb_u8(0xC0); } /* mov r8, rax */
            else { cb_u8(0x49); cb_u8(0x89); cb_u8(0xC1); }             /* mov r9, rax */
            break;
        case IR_CALL:
            cb_u8(0xE8);
            cpatch_pos[cpatch_cnt] = cpos; cpatch_fid[cpatch_cnt] = a; cpatch_cnt++;
            cb_u32(0);
            x64_store_rax(d);
            break;
        case IR_RET:
            x64_load(a, 0);
            cb_u8(0xE9);
            jpatch_pos[jpatch_cnt] = cpos; jpatch_lbl[jpatch_cnt] = epi_lbl; jpatch_cnt++;
            cb_u32(0);
            break;
        case IR_STR:
            cb_u8(0xB8); /* mov eax, str_va (patched later) */
            spatch_pos[spatch_cnt] = cpos; spatch_sid[spatch_cnt] = a; spatch_cnt++;
            cb_u32(0);
            x64_store_rax(d);
            break;
        case IR_GADDR:
            cb_u8(0xB8); /* mov eax, glob_va (patched later) */
            gpatch_pos[gpatch_cnt] = cpos; gpatch_gid[gpatch_cnt] = a; gpatch_cnt++;
            cb_u32(0);
            x64_store_rax(d);
            break;
        case IR_LDB:
            x64_load(a, 0); x64_load(b, 1);
            cb_u8(0x0F); cb_u8(0xB6); cb_u8(0x04); cb_u8(0x08); /* movzx eax, byte [rax+rcx] */
            x64_store_rax(d);
            break;
        case IR_STB:
            x64_load(a, 0); x64_load(b, 1);
            cb_u8(0x48); cb_u8(0x01); cb_u8(0xC8); /* rax = base + idx */
            cb_u8(0x48); cb_u8(0x89); cb_u8(0xC1); /* rcx = addr */
            x64_load(d, 0);                        /* rax = val */
            cb_u8(0x88); cb_u8(0x01);              /* mov [rcx], al */
            break;
        case IR_LDW:
            x64_load(a, 0); x64_load(b, 1);
            cb_u8(0x48); cb_u8(0x63); cb_u8(0x04); cb_u8(0x88); /* movsxd rax, dword [rax+rcx*4] */
            x64_store_rax(d);
            break;
        case IR_STW:
            x64_load(a, 0); x64_load(b, 1);
            cb_u8(0x48); cb_u8(0x8D); cb_u8(0x0C); cb_u8(0x88); /* lea rcx, [rax+rcx*4] */
            x64_load(d, 0);
            cb_u8(0x89); cb_u8(0x01);                           /* mov [rcx], eax */
            break;
        }
    }

    /* Epilogue */
    lbl_pos[epi_lbl] = cpos;
    cb_u8(0x48); cb_u8(0x81); cb_u8(0xC4); cb_u32(frame); /* add rsp, frame */
    cb_u8(0x41); cb_u8(0x5F); /* pop r15 */
    cb_u8(0x41); cb_u8(0x5E); /* pop r14 */
    cb_u8(0x41); cb_u8(0x5D); /* pop r13 */
    cb_u8(0x41); cb_u8(0x5C); /* pop r12 */
    cb_u8(0x5B);              /* pop rbx */
    cb_u8(0x5D);              /* pop rbp */
    cb_u8(0xC3);              /* ret */

    /* Patch intra-function branch/jump targets */
    for (int p = 0; p < jpatch_cnt; p++) {
        int at = jpatch_pos[p];
        int tgt = lbl_pos[jpatch_lbl[p]];
        patch_u32(at, tgt - (at + 4));
    }
}

void parse_top() {
    int ty = parse_type();
    char name[32];
    strcpy_to(name, tstr);
    expect(1);

    if (tok == '[') {
        next_tok();
        int n = tval; expect(2); expect(']'); expect(';');
        strcpy_to(gnames + gcnt * 32, name);
        gty[gcnt] = (ty == 11) ? 3 : 4;
        gsz[gcnt] = (ty == 11) ? ((n + 3) & ~3) : (n * 4);
        gcnt++;
        return;
    }
    if (tok == ';') {
        next_tok();
        strcpy_to(gnames + gcnt * 32, name);
        gty[gcnt] = ty; gsz[gcnt] = 4; gcnt++;
        return;
    }

    /* Function */
    expect('(');
    lcnt = 0; ir_cnt = 0; vreg_cnt = 1; lbl_cnt = 0;
    int pcnt = 0;
    if (tok != ')') {
        while (1) {
            int pty = parse_type();
            int v = new_vreg();
            strcpy_to(lnames + lcnt * 32, tstr);
            lvreg[lcnt] = v; lty[lcnt] = pty; lcnt++;
            expect(1);
            emit_ir(IR_PARAM, v, pcnt, 0);
            pcnt++;
            if (tok != ',') break;
            next_tok();
        }
    }
    expect(')');
    if (tok == ';') { next_tok(); return; }
    int fid = get_func_id(name);
    parse_block();
    emit_func_x64(fid);
}

void put_le16(int v) { putc(v & 255); putc((v >> 8) & 255); }
void put_le32(int v) { putc(v & 255); putc((v >> 8) & 255); putc((v >> 16) & 255); putc((v >> 24) & 255); }
void put_le64(int lo) { put_le32(lo); put_le32(0); }

int main() {
    int c = 0; int len = 0;
    while ((c = getc()) >= 0) { src[len] = c; len++; }
    src[len] = 0;

    /* Emit tiny native Linux x86-64 startup + putc/getc runtime at code[0..] */
    int f_main_id = get_func_id("main");
    int f_putc_id = get_func_id("putc");
    int f_getc_id = get_func_id("getc");

    /* _start (offset 0): call main; mov rdi, rax; mov eax, 60; syscall */
    cb_u8(0xE8);
    cpatch_pos[cpatch_cnt] = cpos; cpatch_fid[cpatch_cnt] = f_main_id; cpatch_cnt++;
    cb_u32(0);
    cb_u8(0x48); cb_u8(0x89); cb_u8(0xC7);       /* mov rdi, rax */
    cb_u8(0xB8); cb_u32(60);                     /* mov eax, 60 (SYS_exit) */
    cb_u8(0x0F); cb_u8(0x05);                    /* syscall */

    /* putc(rdi): sub rsp,8; mov [rsp],dil; mov edi,1; mov rsi,rsp; mov edx,1; mov eax,1; syscall; add rsp,8; ret */
    faddr[f_putc_id] = cpos;
    cb_u8(0x48); cb_u8(0x83); cb_u8(0xEC); cb_u8(8);
    cb_u8(0x40); cb_u8(0x88); cb_u8(0x3C); cb_u8(0x24); /* mov [rsp], dil */
    cb_u8(0xBF); cb_u32(1);
    cb_u8(0x48); cb_u8(0x89); cb_u8(0xE6);
    cb_u8(0xBA); cb_u32(1);
    cb_u8(0xB8); cb_u32(1);
    cb_u8(0x0F); cb_u8(0x05);
    cb_u8(0x48); cb_u8(0x83); cb_u8(0xC4); cb_u8(8);
    cb_u8(0xC3);

    /* getc(): sub rsp,8; xor edi,edi; mov rsi,rsp; mov edx,1; xor eax,eax; syscall; cmp eax,1; jne eof; ... */
    faddr[f_getc_id] = cpos;
    cb_u8(0x48); cb_u8(0x83); cb_u8(0xEC); cb_u8(8);
    cb_u8(0x31); cb_u8(0xFF);
    cb_u8(0x48); cb_u8(0x89); cb_u8(0xE6);
    cb_u8(0xBA); cb_u32(1);
    cb_u8(0x31); cb_u8(0xC0);
    cb_u8(0x0F); cb_u8(0x05);
    cb_u8(0x83); cb_u8(0xF8); cb_u8(1);
    cb_u8(0x75); cb_u8(6);
    cb_u8(0x0F); cb_u8(0xB6); cb_u8(0x04); cb_u8(0x24);
    cb_u8(0xEB); cb_u8(5);
    cb_u8(0xB8); cb_u32(-1);
    cb_u8(0x48); cb_u8(0x83); cb_u8(0xC4); cb_u8(8);
    cb_u8(0xC3);

    next_tok();
    while (tok != 0) parse_top();

    /* Patch inter-function calls */
    for (int i = 0; i < cpatch_cnt; i++) {
        int at = cpatch_pos[i];
        int tgt = faddr[cpatch_fid[i]];
        patch_u32(at, tgt - (at + 4));
    }

    /* Layout: [ELF64+PHDR: 0x80][code: cpos][rodata strings: spool_len][.bss globals] */
    int str_va = CODE_BASE + cpos;
    int bss_va = ((str_va + spool_len + 15) / 16) * 16;
    int bss_sz = 0;
    for (int g = 0; g < gcnt; g++) {
        goff[g] = bss_sz;
        bss_sz += gsz[g];
    }

    for (int i = 0; i < spatch_cnt; i++) {
        patch_u32(spatch_pos[i], str_va + soffs[spatch_sid[i]]);
    }
    for (int i = 0; i < gpatch_cnt; i++) {
        patch_u32(gpatch_pos[i], bss_va + goff[gpatch_gid[i]]);
    }

    int filesz = 0x80 + cpos + spool_len;
    int memsz = (bss_va - ELF_VADDR) + bss_sz + 4096;

    /* Emit ELF64 Header (64B) + PT_LOAD PHDR (56B) + 8B pad = 0x80 bytes */
    putc(0x7F); putc('E'); putc('L'); putc('F');
    putc(2); putc(1); putc(1); putc(0);
    for (int i = 0; i < 8; i++) putc(0);
    put_le16(2); put_le16(62); put_le32(1);
    put_le64(CODE_BASE); put_le64(64); put_le64(0);
    put_le32(0); put_le16(64); put_le16(56); put_le16(1);
    put_le16(0); put_le16(0); put_le16(0);

    put_le32(1); put_le32(7);
    put_le64(0); put_le64(ELF_VADDR); put_le64(ELF_VADDR);
    put_le64(filesz); put_le64(memsz); put_le64(0x1000);
    for (int i = 0; i < 8; i++) putc(0);

    for (int i = 0; i < cpos; i++) putc(code[i]);
    for (int i = 0; i < spool_len; i++) putc(spool[i]);
    return 0;
}
