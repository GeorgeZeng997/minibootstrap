/*
 * Stage 4: asm1 — Self-Hosted BootCPU-32 Symbolic Assembler written in MiniC-2
 *
 * Compiled by our bootstrapped c1_stage3 compiler into asm1.bin.
 * Produces output 100% BIT-FOR-BIT IDENTICAL to Stage 1 asm0.bin (written in hex1),
 * closing the toolchain loop in readable high-level C!
 */

#define MAX_SRC   262144
#define MAX_SYMS  4096
#define HASH_MASK 255

enum Fmt {
    FMT_R3 = 1,
    FMT_I2,
    FMT_I1,
    FMT_MOV,
    FMT_BR2,
    FMT_J1,
    FMT_SYS_RS,
    FMT_SYS_RD,
    FMT_RET,
    FMT_LA,
    FMT_LI32
};

struct Mnem {
    char *name;
    int fmt;
    int op;
    int aux1;
    int aux2;
};

char src[262144];
int pos;
int pc;
int pass;

int htab[256];
int sym_next[4096];
int sym_addr[4096];
char sym_names[131072]; /* 4096 * 32 */
int sym_cnt;

char tok[256];
struct Mnem mnems[48];
int mnem_cnt;

void err_str(char *s) {
    for (int i = 0; s[i] != 0; i++) puterr(s[i]);
}

void die_tok(int prefix, char *s) {
    puterr(prefix);
    err_str(s);
    puterr('\n');
    exit(1);
}

int streq(char *a, char *b) {
    for (int i = 0; ; i++) {
        if (a[i] != b[i]) return 0;
        if (a[i] == 0) return 1;
    }
}

void strcpy_to(char *dst, char *s) {
    int i = 0;
    while (s[i] != 0) {
        dst[i] = s[i];
        i++;
    }
    dst[i] = 0;
}

void emit1(int b) {
    if (pass == 1) putc(b & 255);
    pc++;
}

void emit4(int w) {
    if (pass == 1) {
        putc((w >> 24) & 255);
        putc((w >> 16) & 255);
        putc((w >> 8) & 255);
        putc(w & 255);
    }
    pc += 4;
}

int hash_str(char *s) {
    int h = 0;
    for (int i = 0; s[i] != 0; i++) {
        h = (h * 33 + s[i]) & HASH_MASK;
    }
    return h;
}

void sym_def(char *name, int addr) {
    int h = hash_str(name);
    int idx = sym_cnt;
    sym_cnt++;
    sym_next[idx] = htab[h];
    sym_addr[idx] = addr;
    strcpy_to(sym_names + idx * 32, name);
    htab[h] = idx + 1; /* 1-based so 0 means empty */
}

int sym_find(char *name) {
    int h = hash_str(name);
    int cur = htab[h];
    while (cur != 0) {
        int idx = cur - 1;
        if (sym_names[idx * 32] == name[0] && streq(sym_names + idx * 32, name)) {
            return sym_addr[idx];
        }
        cur = sym_next[idx];
    }
    die_tok('?', name);
    return 0;
}

void skip_ws() {
    while (1) {
        int c = src[pos];
        if (c == 0) return;
        if (c <= 32 || c == ',') {
            pos++;
        } else if (c == '#') {
            while (src[pos] != 0 && src[pos] != '\n') pos++;
        } else {
            return;
        }
    }
}

int read_tok() {
    skip_ws();
    if (src[pos] == 0) return 0;
    int i = 0;
    while (1) {
        int c = src[pos];
        if (c <= 32 || c == ',' || c == '#') break;
        tok[i] = c;
        i++;
        pos++;
    }
    tok[i] = 0;
    return 1;
}

int parse_atoi(char *s) {
    int i = 0;
    int neg = 0;
    int acc = 0;
    if (s[i] == '-') {
        neg = 1;
        i++;
    }
    if (s[i] == '0' && (s[i + 1] == 'x' || s[i + 1] == 'X')) {
        i += 2;
        while (s[i] != 0) {
            int c = s[i];
            int d = 0;
            if (c >= '0' && c <= '9') d = c - '0';
            else if (c >= 'A' && c <= 'F') d = c - 'A' + 10;
            else d = c - 'a' + 10;
            acc = (acc << 4) | d;
            i++;
        }
    } else {
        while (s[i] != 0) {
            acc = acc * 10 + (s[i] - '0');
            i++;
        }
    }
    return neg ? -acc : acc;
}

int parse_int() {
    if (!read_tok()) die_tok('!', "EOF");
    return parse_atoi(tok);
}

int parse_reg() {
    if (!read_tok()) die_tok('!', "EOF");
    if (tok[0] != 'r') die_tok('!', tok);
    int r = parse_atoi(tok + 1);
    if (r < 0 || r >= 16) die_tok('!', tok);
    return r;
}

void add_m(char *name, int fmt, int op, int a1, int a2) {
    mnems[mnem_cnt].name = name;
    mnems[mnem_cnt].fmt = fmt;
    mnems[mnem_cnt].op = op;
    mnems[mnem_cnt].aux1 = a1;
    mnems[mnem_cnt].aux2 = a2;
    mnem_cnt++;
}

void init_mnems() {
    add_m("add",  FMT_R3, 1, 0, 0);
    add_m("sub",  FMT_R3, 1, 0, 1);
    add_m("mul",  FMT_R3, 1, 0, 2);
    add_m("div",  FMT_R3, 1, 0, 3);
    add_m("mod",  FMT_R3, 1, 0, 4);
    add_m("and",  FMT_R3, 1, 0, 5);
    add_m("or",   FMT_R3, 1, 0, 6);
    add_m("xor",  FMT_R3, 1, 0, 7);
    add_m("shl",  FMT_R3, 1, 0, 8);
    add_m("shr",  FMT_R3, 1, 0, 9);
    add_m("sar",  FMT_R3, 1, 0, 10);
    add_m("eq",   FMT_R3, 1, 0, 11);
    add_m("ne",   FMT_R3, 1, 0, 12);
    add_m("lt",   FMT_R3, 1, 0, 13);
    add_m("le",   FMT_R3, 1, 0, 14);
    add_m("gt",   FMT_R3, 1, 0, 15);
    add_m("ge",   FMT_R3, 1, 0, 16);

    add_m("addi", FMT_I2, 2,  0, 0);
    add_m("ori",  FMT_I2, 4,  0, 0);
    add_m("andi", FMT_I2, 5,  0, 0);
    add_m("shli", FMT_I2, 6,  0, 0);
    add_m("shri", FMT_I2, 7,  0, 0);
    add_m("ldw",  FMT_I2, 8,  0, 0);
    add_m("stw",  FMT_I2, 9,  0, 0);
    add_m("ldb",  FMT_I2, 10, 0, 0);
    add_m("stb",  FMT_I2, 11, 0, 0);

    add_m("ldi",  FMT_I1, 2, 0, 0);
    add_m("lui",  FMT_I1, 3, 0, 0);
    add_m("mov",  FMT_MOV, 2, 0, 0);

    add_m("beq",  FMT_BR2, 12, 0, 0);
    add_m("bne",  FMT_BR2, 13, 0, 0);
    add_m("blt",  FMT_BR2, 14, 0, 0);

    add_m("jmp",  FMT_J1, 15, 0,  0);
    add_m("call", FMT_J1, 15, 14, 0);

    add_m("halt",   FMT_SYS_RS, 0,  0,  0);
    add_m("putc",   FMT_SYS_RS, 0,  0,  2);
    add_m("puterr", FMT_SYS_RS, 0,  0,  3);
    add_m("jmpr",   FMT_SYS_RS, 15, 0,  0);
    add_m("callr",  FMT_SYS_RS, 15, 14, 0);
    add_m("getc",   FMT_SYS_RD, 0,  0,  1);
    add_m("ret",    FMT_RET,    15, 0,  0);

    add_m("la",   FMT_LA,   0, 0, 0);
    add_m("li32", FMT_LI32, 0, 0, 0);
}

int find_mnem(char *s) {
    int c0 = s[0];
    for (int i = 0; i < mnem_cnt; i++) {
        char *mn = mnems[i].name;
        if (mn[0] == c0 && streq(mn, s)) return i;
    }
    return -1;
}

void emit_lui_ori(int rd, int val) {
    int hi = (val >> 16) & 65535;
    int lo = val & 65535;
    emit4((3 << 24) | (rd << 20) | hi);
    emit4((4 << 24) | (rd << 20) | (rd << 16) | lo);
}

void run_pass() {
    pos = 0;
    pc = 0;
    while (read_tok()) {
        if (tok[0] == ':') {
            if (pass == 0) sym_def(tok + 1, pc);
            continue;
        }
        if (tok[0] == '.') {
            if (streq(tok, ".byte")) {
                emit1(parse_int());
            } else if (streq(tok, ".word")) {
                if (!read_tok()) die_tok('!', "EOF");
                int c0 = tok[0];
                if (c0 == '-' || (c0 >= '0' && c0 <= '9')) {
                    emit4(parse_atoi(tok));
                } else {
                    emit4(pass == 1 ? sym_find(tok) : 0);
                }
            } else if (streq(tok, ".zero")) {
                int n = parse_int();
                for (int i = 0; i < n; i++) emit1(0);
            } else if (streq(tok, ".align4")) {
                while ((pc & 3) != 0) emit1(0);
            } else if (streq(tok, ".bss")) {
                pc += parse_int();
            } else if (streq(tok, ".str")) {
                skip_ws();
                if (src[pos] != '"') die_tok('!', tok);
                pos++;
                while (src[pos] != 0 && src[pos] != '"') {
                    int ch = src[pos];
                    pos++;
                    if (ch == '\\') {
                        int c2 = src[pos];
                        pos++;
                        if (c2 == 'n') ch = 10;
                        else if (c2 == 'r') ch = 13;
                        else if (c2 == 't') ch = 9;
                        else if (c2 == '0') ch = 0;
                        else ch = c2;
                    }
                    emit1(ch);
                }
                if (src[pos] == '"') pos++;
                emit1(0);
            } else {
                die_tok('!', tok);
            }
            continue;
        }

        int mi = find_mnem(tok);
        if (mi < 0) die_tok('!', tok);
        int fmt = mnems[mi].fmt;
        int op = mnems[mi].op;
        int a1 = mnems[mi].aux1;
        int a2 = mnems[mi].aux2;

        int rd = 0;
        int rs = 0;
        int rt = 0;
        int imm = 0;

        switch (fmt) {
        case FMT_R3:
            rd = parse_reg(); rs = parse_reg(); rt = parse_reg();
            emit4((op << 24) | (rd << 20) | (rs << 16) | (rt << 8) | a2);
            break;
        case FMT_I2:
            rd = parse_reg(); rs = parse_reg(); imm = parse_int() & 65535;
            emit4((op << 24) | (rd << 20) | (rs << 16) | imm);
            break;
        case FMT_I1:
            rd = parse_reg(); imm = parse_int() & 65535;
            emit4((op << 24) | (rd << 20) | imm);
            break;
        case FMT_MOV:
            rd = parse_reg(); rs = parse_reg();
            emit4((op << 24) | (rd << 20) | (rs << 16));
            break;
        case FMT_BR2:
            rd = parse_reg(); rs = parse_reg();
            if (!read_tok()) die_tok('!', "EOF");
            imm = (pass == 1) ? (((sym_find(tok) - (pc + 4)) >> 2) & 65535) : 0;
            emit4((op << 24) | (rd << 20) | (rs << 16) | imm);
            break;
        case FMT_J1:
            if (!read_tok()) die_tok('!', "EOF");
            imm = (pass == 1) ? (((sym_find(tok) - (pc + 4)) >> 2) & 65535) : 0;
            emit4((op << 24) | (a1 << 20) | imm);
            break;
        case FMT_SYS_RS:
            rs = parse_reg();
            emit4((op << 24) | (a1 << 20) | (rs << 16) | a2);
            break;
        case FMT_SYS_RD:
            rd = parse_reg();
            emit4((op << 24) | (rd << 20) | a2);
            break;
        case FMT_RET:
            emit4(0x0F0E0000);
            break;
        case FMT_LA:
            rd = parse_reg();
            if (!read_tok()) die_tok('!', "EOF");
            emit_lui_ori(rd, pass == 1 ? sym_find(tok) : 0);
            break;
        case FMT_LI32:
            rd = parse_reg();
            imm = parse_int();
            emit_lui_ori(rd, imm);
            break;
        }
    }
}

int main() {
    int c = 0;
    int len = 0;
    while ((c = getc()) >= 0) {
        src[len] = c;
        len++;
    }
    src[len] = 0;
    init_mnems();
    pass = 0;
    run_pass();
    pass = 1;
    run_pass();
    return 0;
}
