/*
 * MiniOS-RV32 — Bare-Metal Multitasking RISC-V Operating System
 *
 * Compiled 100% by our 124-byte-bootstrapped toolchain (ZERO GCC/Clang):
 *   124B hex0 -> hex1 -> asm0 -> c0 -> c1 -> asm1 -> boot2rv32_bare -> minios.bare.elf
 *
 * Boots directly on bare-metal QEMU virt RISC-V hardware (NO Linux, NO OpenSBI, NO libc):
 *   qemu-system-riscv32 -machine virt -bios none -nographic -kernel build/minios.bare.elf
 *
 * Features:
 *   - Real M-mode CSRs (misa), CLINT hardware timer interrupts, and real RISC-V ecall syscalls
 *   - Preemptive round-robin multitasking scheduler (4 tasks with private stacks + 128B TCBs)
 *   - 256 KiB Page Frame Allocator (64 x 4 KiB pages at 0x000A0000..0x000DFFFF)
 *   - MiniFS in-memory filesystem (ls, cat, write, rm)
 *   - Embedded MiniLisp S-expression interpreter (fact, fib, defun, let, lambda)
 *   - Embedded MiniC bytecode compiler & stack VM (cc <file>)
 *   - Interactive NS16550A UART0 shell
 */

typedef int fn_t;

/* ======================== HARDWARE MAILBOX & SYSCALL HAL ======================== */

int *hw_mb;

int hw_ecall(int sysno, int a0, int a1, int a2) {
    hw_mb[17] = a0;
    hw_mb[18] = a1;
    hw_mb[19] = a2;
    hw_mb[16] = sysno; /* RT_STW traps 0x000FF040 -> real RISC-V ecall */
    return hw_mb[20];
}

int sys_ticks() { return hw_ecall(1, 0, 0, 0); }
int sys_mtime() { return hw_ecall(2, 0, 0, 0); }
int sys_misa()  { return hw_ecall(3, 0, 0, 0); }
int sys_task_init(int tcb, int entry_pc, int sp) { return hw_ecall(4, tcb, entry_pc, sp); }
int sys_yield() { return hw_ecall(5, 0, 0, 0); }
int sys_sched_cfg(int en, int ring, int cnt) { return hw_ecall(6, en, ring, cnt); }

/* ======================== CONSOLE & STRING UTILITIES ======================== */

void puts_s(const char *s) {
    for (int i = 0; s[i] != 0; i++) putc(s[i]);
}

void puti(int n) {
    if (n < 0) {
        putc('-');
        if (n == -2147483648) { puts_s("2147483648"); return; }
        n = -n;
    }
    if (n >= 10) puti(n / 10);
    putc('0' + (n % 10));
}

void puthex(int v) {
    puts_s("0x");
    for (int i = 7; i >= 0; i--) {
        int d = (v >> (i * 4)) & 15;
        putc(d < 10 ? ('0' + d) : ('a' + d - 10));
    }
}

int slen(const char *s) {
    int i = 0;
    while (s[i] != 0) i++;
    return i;
}

int streq(const char *a, const char *b) {
    for (int i = 0; ; i++) {
        if (a[i] != b[i]) return 0;
        if (a[i] == 0) return 1;
    }
}

int starts_with(const char *s, const char *p) {
    for (int i = 0; p[i] != 0; i++) {
        if (s[i] != p[i]) return 0;
    }
    return 1;
}

void scopy(char *d, const char *s, int maxn) {
    int i = 0;
    while (s[i] != 0 && i < maxn - 1) {
        d[i] = s[i];
        i++;
    }
    d[i] = 0;
}

/* ======================== PAGE FRAME ALLOCATOR (64 x 4 KiB) ======================== */

#define PAGE_BASE 0x000A0000
#define PAGE_MAX  64

int pg_used[64];

void pm_init() {
    for (int i = 0; i < PAGE_MAX; i++) pg_used[i] = 0;
}

int kalloc() {
    for (int i = 0; i < PAGE_MAX; i++) {
        if (pg_used[i] == 0) {
            pg_used[i] = 1;
            return PAGE_BASE + i * 4096;
        }
    }
    return 0;
}

void kfree(int addr) {
    int idx = (addr - PAGE_BASE) >> 12;
    if (idx >= 0 && idx < PAGE_MAX) pg_used[idx] = 0;
}

void cmd_mem() {
    int used = 0;
    for (int i = 0; i < PAGE_MAX; i++) used += pg_used[i];
    puts_s("[mem] pool="); puthex(PAGE_BASE);
    puts_s("..0x000dffff total="); puti(PAGE_MAX * 4);
    puts_s(" KiB ("); puti(PAGE_MAX);
    puts_s(" pages) used="); puti(used);
    puts_s(" free="); puti(PAGE_MAX - used); putc('\n');

    int p1 = kalloc();
    int p2 = kalloc();
    int p3 = kalloc();
    int ok = 1;
    if (p1 == 0 || p2 == 0 || p3 == 0) ok = 0;
    if (ok) {
        int *a1 = p1;
        int *a2 = p2;
        int *a3 = p3;
        a1[0] = 0x11223344; a1[1023] = 0x13572468;
        a2[0] = 0x55667788; a2[1023] = 0x24681357;
        a3[0] = 0x12345678; a3[1023] = 0x0F0F0F0F;
        if (a1[0] != 0x11223344 || a1[1023] != 0x13572468) ok = 0;
        if (a2[0] != 0x55667788 || a2[1023] != 0x24681357) ok = 0;
        if (a3[0] != 0x12345678 || a3[1023] != 0x0F0F0F0F) ok = 0;
        kfree(p2);
        int p4 = kalloc();
        if (p4 != p2) ok = 0;
        kfree(p1); kfree(p3); kfree(p4);
    }
    puts_s("[mem] alloc/write/verify/reuse/free selftest=");
    puts_s(ok ? "PASS\n" : "FAIL\n");
}

/* ======================== PREEMPTIVE MULTITASKING SCHEDULER ======================== */

int tcb0[32];
int tcb1[32];
int tcb2[32];
int tcb3[32];

int stk1[512];
int stk2[512];
int stk3[512];

int sched_ring[8];
int work_cnt[4];
int sched_runs;

void worker_a() {
    while (1) {
        work_cnt[1] = work_cnt[1] + 1;
        for (int k = 0; k < 20; k++) { }
    }
}

void worker_b() {
    while (1) {
        work_cnt[2] = work_cnt[2] + 1;
        for (int k = 0; k < 20; k++) { }
    }
}

void worker_c() {
    while (1) {
        work_cnt[3] = work_cnt[3] + 1;
        for (int k = 0; k < 20; k++) { }
    }
}

void print_task_row(int pid, const char *name, const char *st, int iters) {
    puts_s("  "); puti(pid);
    puts_s("   "); puts_s(name);
    puts_s("  "); puts_s(st);
    puts_s("   "); puti(iters); putc('\n');
}

void cmd_ps() {
    puts_s("PID  NAME          STATE   ITERS\n");
    print_task_row(0, "kernel_shell", "RUNNING", work_cnt[0]);
    print_task_row(1, "worker_a    ", "READY  ", work_cnt[1]);
    print_task_row(2, "worker_b    ", "READY  ", work_cnt[2]);
    print_task_row(3, "worker_c    ", "READY  ", work_cnt[3]);
    puts_s("[ps] runs="); puti(sched_runs);
    puts_s(" ticks="); puti(sys_ticks());
    puts_s(" preempts="); puti(hw_mb[3]);
    puts_s(" ecalls="); puti(hw_mb[2]); putc('\n');
}

void cmd_sched() {
    work_cnt[0] = 0; work_cnt[1] = 0; work_cnt[2] = 0; work_cnt[3] = 0;
    sched_ring[0] = tcb0;
    sched_ring[1] = tcb1;
    sched_ring[2] = tcb2;
    sched_ring[3] = tcb3;

    fn_t fa = &worker_a;
    fn_t fb = &worker_b;
    fn_t fc = &worker_c;
    sys_task_init(tcb1, fa, stk1 + 2000);
    sys_task_init(tcb2, fb, stk2 + 2000);
    sys_task_init(tcb3, fc, stk3 + 2000);

    int p0 = hw_mb[3];
    int t0 = sys_ticks();
    puts_s("[sched] enabling CLINT timer preemption across 4 RV32 tasks...\n");
    sys_sched_cfg(1, sched_ring, 4);

    while ((hw_mb[3] - p0) < 8 || work_cnt[1] == 0 || work_cnt[2] == 0 || work_cnt[3] == 0) {
        work_cnt[0] = work_cnt[0] + 1;
        for (int k = 0; k < 20; k++) { }
    }

    sys_sched_cfg(0, sched_ring, 1);
    sched_runs++;
    int dt = sys_ticks() - t0;
    int dp = hw_mb[3] - p0;
    puts_s("[sched] done! dt_ticks="); puti(dt);
    puts_s(" preempts="); puti(dp);
    puts_s(" total_ecalls="); puti(hw_mb[2]); putc('\n');
    cmd_ps();
}

/* ======================== MINIFS IN-MEMORY FILESYSTEM ======================== */

#define FS_MAX 16

char fs_name[512];   /* 16 * 32 */
char fs_data[8192];  /* 16 * 512 */
int fs_len[16];
int fs_used[16];

int fs_find(const char *name) {
    for (int i = 0; i < FS_MAX; i++) {
        if (fs_used[i] && streq(fs_name + i * 32, name)) return i;
    }
    return -1;
}

int fs_write(const char *name, const char *text) {
    int id = fs_find(name);
    if (id < 0) {
        for (int i = 0; i < FS_MAX; i++) {
            if (fs_used[i] == 0) { id = i; break; }
        }
    }
    if (id < 0) return -1;
    fs_used[id] = 1;
    scopy(fs_name + id * 32, name, 32);
    scopy(fs_data + id * 512, text, 512);
    fs_len[id] = slen(fs_data + id * 512);
    return id;
}

int fs_rm(const char *name) {
    int id = fs_find(name);
    if (id < 0) return -1;
    fs_used[id] = 0;
    fs_len[id] = 0;
    return 0;
}

void fs_init() {
    for (int i = 0; i < FS_MAX; i++) { fs_used[i] = 0; fs_len[i] = 0; }
    fs_write("/etc/motd", "Welcome to MiniOS-RV32! Bootstrapped from 124B hex0 -> c1 -> asm1 -> bare-metal RV32IM.\n");
    fs_write("/src/hello.mc", "a = 1; b = 1; i = 0; while (i < 10) { t = a + b; a = b; b = t; i = i + 1; } print b;");
    fs_write("/src/math.lisp", "(+ (* 6 7) (- 100 58))");
}

void cmd_ls() {
    int cnt = 0;
    for (int i = 0; i < FS_MAX; i++) {
        if (fs_used[i]) {
            puts_s("  "); puts_s(fs_name + i * 32);
            puts_s("  ("); puti(fs_len[i]); puts_s(" B)\n");
            cnt++;
        }
    }
    puts_s("[fs] "); puti(cnt); puts_s(" files\n");
}

void cmd_cat(const char *name) {
    int id = fs_find(name);
    if (id < 0) { puts_s("cat: not found: "); puts_s(name); putc('\n'); return; }
    puts_s(fs_data + id * 512);
    if (fs_len[id] == 0 || fs_data[id * 512 + fs_len[id] - 1] != '\n') putc('\n');
}

/* ======================== EMBEDDED MINILISP INTERPRETER ======================== */

enum LType { L_NIL = 0, L_INT, L_SYM, L_CONS, L_LAM };

struct LObj {
    int ty;
    int a;
    int b;
};

struct LObj l_heap[8192];
int l_hcnt;
char l_syms[1536]; /* 64 * 24 */
int l_scnt;
char l_buf[1024];
int l_pos;
int l_genv;

int ls_if; int ls_let; int ls_def; int ls_defun; int ls_lam;
int ls_add; int ls_sub; int ls_mul; int ls_div; int ls_mod;
int ls_eq; int ls_lt; int ls_le;

int l_alloc(int ty, int a, int b) {
    int id = l_hcnt;
    if (l_hcnt < 8188) l_hcnt++;
    l_heap[id].ty = ty;
    l_heap[id].a = a;
    l_heap[id].b = b;
    return id;
}

int l_int(int v) { return l_alloc(L_INT, v, 0); }
int l_cons(int a, int b) { return l_alloc(L_CONS, a, b); }
int l_car(int x) { return l_heap[x].a; }
int l_cdr(int x) { return l_heap[x].b; }

int l_intern(const char *name) {
    for (int i = 0; i < l_scnt; i++) {
        if (streq(l_syms + i * 24, name)) return l_alloc(L_SYM, i, 0);
    }
    int id = l_scnt;
    if (l_scnt < 63) l_scnt++;
    scopy(l_syms + id * 24, name, 24);
    return l_alloc(L_SYM, id, 0);
}

int l_sid(const char *name) { return l_heap[l_intern(name)].a; }

void l_skip() {
    while (l_buf[l_pos] != 0 && l_buf[l_pos] <= 32) l_pos++;
}

int l_parse();

int l_parse_list() {
    l_skip();
    if (l_buf[l_pos] == 0 || l_buf[l_pos] == ')') {
        if (l_buf[l_pos] == ')') l_pos++;
        return 0;
    }
    int first = l_parse();
    int rest = l_parse_list();
    return l_cons(first, rest);
}

int l_parse() {
    char tok[24];
    l_skip();
    int c = l_buf[l_pos];
    if (c == 0) return 0;
    if (c == '(') { l_pos++; return l_parse_list(); }
    if ((c >= '0' && c <= '9') || (c == '-' && l_buf[l_pos + 1] >= '0' && l_buf[l_pos + 1] <= '9')) {
        int neg = 0;
        int acc = 0;
        if (c == '-') { neg = 1; l_pos++; }
        while (l_buf[l_pos] >= '0' && l_buf[l_pos] <= '9') {
            acc = acc * 10 + (l_buf[l_pos] - '0');
            l_pos++;
        }
        return l_int(neg ? -acc : acc);
    }
    int i = 0;
    while (l_buf[l_pos] > 32 && l_buf[l_pos] != '(' && l_buf[l_pos] != ')' && i < 23) {
        tok[i] = l_buf[l_pos];
        i++; l_pos++;
    }
    tok[i] = 0;
    return l_intern(tok);
}

int l_lookup(int sid, int env) {
    while (env != 0) {
        int p = l_car(env);
        if (l_car(p) == sid) return l_cdr(p);
        env = l_cdr(env);
    }
    return 0;
}

int l_eval(int expr, int env);

int l_evlist(int args, int env) {
    if (args == 0) return 0;
    int first = l_eval(l_car(args), env);
    int rest = l_evlist(l_cdr(args), env);
    return l_cons(first, rest);
}

int l_bind(int params, int vals, int env) {
    while (params != 0 && vals != 0) {
        env = l_cons(l_cons(l_heap[l_car(params)].a, l_car(vals)), env);
        params = l_cdr(params);
        vals = l_cdr(vals);
    }
    return env;
}

int l_eval_prim(int sid, int args, int env) {
    if (sid == ls_add) {
        int s = 0;
        while (args != 0) { s += l_heap[l_eval(l_car(args), env)].a; args = l_cdr(args); }
        return l_int(s);
    }
    if (sid == ls_mul) {
        int p = 1;
        while (args != 0) { p *= l_heap[l_eval(l_car(args), env)].a; args = l_cdr(args); }
        return l_int(p);
    }
    int a = l_heap[l_eval(l_car(args), env)].a;
    if (sid == ls_sub && l_cdr(args) == 0) return l_int(-a);
    int b = l_heap[l_eval(l_car(l_cdr(args)), env)].a;
    if (sid == ls_sub) return l_int(a - b);
    if (sid == ls_div) return l_int(b != 0 ? a / b : 0);
    if (sid == ls_mod) return l_int(b != 0 ? a % b : 0);
    if (sid == ls_eq)  return l_int(a == b ? 1 : 0);
    if (sid == ls_lt)  return l_int(a < b ? 1 : 0);
    if (sid == ls_le)  return l_int(a <= b ? 1 : 0);
    return -1;
}

int l_eval(int expr, int env) {
    int ty = l_heap[expr].ty;
    if (ty == L_NIL || ty == L_INT || ty == L_LAM) return expr;
    if (ty == L_SYM) return l_lookup(l_heap[expr].a, env);

    int head = l_car(expr);
    int args = l_cdr(expr);
    if (l_heap[head].ty == L_SYM) {
        int sid = l_heap[head].a;
        if (sid == ls_if) {
            int c = l_eval(l_car(args), env);
            int ok = (l_heap[c].ty != L_NIL) && !(l_heap[c].ty == L_INT && l_heap[c].a == 0);
            if (ok) return l_eval(l_car(l_cdr(args)), env);
            if (l_cdr(l_cdr(args)) != 0) return l_eval(l_car(l_cdr(l_cdr(args))), env);
            return 0;
        }
        if (sid == ls_let) {
            int binds = l_car(args);
            int nenv = env;
            while (binds != 0) {
                int pair = l_car(binds);
                int vid = l_heap[l_car(pair)].a;
                int vval = l_eval(l_car(l_cdr(pair)), env);
                nenv = l_cons(l_cons(vid, vval), nenv);
                binds = l_cdr(binds);
            }
            return l_eval(l_car(l_cdr(args)), nenv);
        }
        if (sid == ls_lam) {
            return l_alloc(L_LAM, l_car(args), (l_car(l_cdr(args)) << 16) | (env & 65535));
        }
        if (sid == ls_def || sid == ls_defun) {
            int nid = l_heap[l_car(args)].a;
            int val = 0;
            if (sid == ls_def) {
                val = l_eval(l_car(l_cdr(args)), env);
            } else {
                int params = l_car(l_cdr(args));
                int body = l_car(l_cdr(l_cdr(args)));
                val = l_alloc(L_LAM, params, (body << 16) | (l_genv & 65535));
            }
            l_genv = l_cons(l_cons(nid, val), l_genv);
            if (l_heap[val].ty == L_LAM) {
                int bd = (l_heap[val].b >> 16) & 65535;
                int oe = l_heap[val].b & 65535;
                int se = l_cons(l_cons(nid, val), oe);
                l_heap[val].b = (bd << 16) | (se & 65535);
            }
            return val;
        }
        int pr = l_eval_prim(sid, args, env);
        if (pr >= 0) return pr;
    }

    int fn = l_eval(head, env);
    int vals = l_evlist(args, env);
    int params = l_heap[fn].a;
    int body = (l_heap[fn].b >> 16) & 65535;
    int cenv = l_heap[fn].b & 65535;
    return l_eval(body, l_bind(params, vals, cenv));
}

int lisp_run(const char *prog) {
    scopy(l_buf, prog, 1024);
    l_pos = 0;
    int res = 0;
    while (1) {
        l_skip();
        if (l_buf[l_pos] == 0) break;
        res = l_eval(l_parse(), l_genv);
    }
    return l_heap[res].a;
}

void lisp_reset() {
    l_hcnt = 1;
    l_scnt = 0;
    l_genv = 0;
    ls_if = l_sid("if");
    ls_let = l_sid("let");
    ls_def = l_sid("define");
    ls_defun = l_sid("defun");
    ls_lam = l_sid("lambda");
    ls_add = l_sid("+");
    ls_sub = l_sid("-");
    ls_mul = l_sid("*");
    ls_div = l_sid("/");
    ls_mod = l_sid("%");
    ls_eq  = l_sid("=");
    ls_lt  = l_sid("<");
    ls_le  = l_sid("<=");
    lisp_run("(defun fact (n) (if (<= n 1) 1 (* n (fact (- n 1)))))");
    lisp_run("(defun fib (n) (if (<= n 1) n (+ (fib (- n 1)) (fib (- n 2)))))");
}

void cmd_lisp(const char *arg) {
    lisp_reset();
    if (arg[0] == 0) {
        int r1 = lisp_run("(fact 7)");
        int r2 = lisp_run("(fib 10)");
        int fid = fs_find("/src/math.lisp");
        int r3 = (fid >= 0) ? lisp_run(fs_data + fid * 512) : 0;
        puts_s("[lisp] (fact 7)="); puti(r1);
        puts_s(" (fib 10)="); puti(r2);
        puts_s(" /src/math.lisp="); puti(r3); putc('\n');
        return;
    }
    if (arg[0] == '/') {
        int fid = fs_find(arg);
        if (fid < 0) { puts_s("lisp: not found: "); puts_s(arg); putc('\n'); return; }
        int r = lisp_run(fs_data + fid * 512);
        puts_s("[lisp] "); puts_s(arg); puts_s(" => "); puti(r); putc('\n');
        return;
    }
    int r = lisp_run(arg);
    puts_s("[lisp] => "); puti(r); putc('\n');
}

/* ======================== EMBEDDED MINIC COMPILER & STACK VM ======================== */

enum McOp {
    MC_HALT = 0, MC_PUSH, MC_LOAD, MC_STORE,
    MC_ADD, MC_SUB, MC_MUL, MC_DIV, MC_MOD,
    MC_LT, MC_GT, MC_EQ, MC_NE,
    MC_JZ, MC_JMP, MC_PRINT
};

int mc_code[512];
int mc_arg[512];
int mc_len;
int mc_vars[26];
int mc_stk[128];
const char *mc_src;
int mc_p;

void mc_emit(int op, int arg) {
    if (mc_len < 510) {
        mc_code[mc_len] = op;
        mc_arg[mc_len] = arg;
        mc_len++;
    }
}

void mc_ws() {
    while (mc_src[mc_p] != 0 && mc_src[mc_p] <= 32) mc_p++;
}

void mc_expr();

void mc_prim() {
    mc_ws();
    int c = mc_src[mc_p];
    if (c == '(') {
        mc_p++;
        mc_expr();
        mc_ws();
        if (mc_src[mc_p] == ')') mc_p++;
        return;
    }
    if (c == '-' && mc_src[mc_p + 1] >= '0' && mc_src[mc_p + 1] <= '9') {
        mc_p++;
        int v = 0;
        while (mc_src[mc_p] >= '0' && mc_src[mc_p] <= '9') { v = v * 10 + (mc_src[mc_p] - '0'); mc_p++; }
        mc_emit(MC_PUSH, -v);
        return;
    }
    if (c >= '0' && c <= '9') {
        int v = 0;
        while (mc_src[mc_p] >= '0' && mc_src[mc_p] <= '9') { v = v * 10 + (mc_src[mc_p] - '0'); mc_p++; }
        mc_emit(MC_PUSH, v);
        return;
    }
    if (c >= 'a' && c <= 'z') {
        mc_p++;
        mc_emit(MC_LOAD, c - 'a');
        return;
    }
}

void mc_mul() {
    mc_prim();
    while (1) {
        mc_ws();
        int c = mc_src[mc_p];
        if (c == '*' || c == '/' || c == '%') {
            mc_p++;
            mc_prim();
            if (c == '*') mc_emit(MC_MUL, 0);
            else if (c == '/') mc_emit(MC_DIV, 0);
            else mc_emit(MC_MOD, 0);
        } else break;
    }
}

void mc_add() {
    mc_mul();
    while (1) {
        mc_ws();
        int c = mc_src[mc_p];
        if (c == '+' || c == '-') {
            mc_p++;
            mc_mul();
            mc_emit(c == '+' ? MC_ADD : MC_SUB, 0);
        } else break;
    }
}

void mc_expr() {
    mc_add();
    mc_ws();
    int c = mc_src[mc_p];
    int c2 = mc_src[mc_p + 1];
    if (c == '<') { mc_p++; mc_add(); mc_emit(MC_LT, 0); }
    else if (c == '>') { mc_p++; mc_add(); mc_emit(MC_GT, 0); }
    else if (c == '=' && c2 == '=') { mc_p += 2; mc_add(); mc_emit(MC_EQ, 0); }
    else if (c == '!' && c2 == '=') { mc_p += 2; mc_add(); mc_emit(MC_NE, 0); }
}

void mc_stmt();

void mc_block() {
    mc_ws();
    if (mc_src[mc_p] == '{') {
        mc_p++;
        while (1) {
            mc_ws();
            if (mc_src[mc_p] == 0 || mc_src[mc_p] == '}') {
                if (mc_src[mc_p] == '}') mc_p++;
                break;
            }
            mc_stmt();
        }
    } else {
        mc_stmt();
    }
}

void mc_stmt() {
    mc_ws();
    if (starts_with(mc_src + mc_p, "print") && mc_src[mc_p + 5] <= 32) {
        mc_p += 5;
        mc_expr();
        mc_ws(); if (mc_src[mc_p] == ';') mc_p++;
        mc_emit(MC_PRINT, 0);
        return;
    }
    if (starts_with(mc_src + mc_p, "if") && (mc_src[mc_p + 2] <= 32 || mc_src[mc_p + 2] == '(')) {
        mc_p += 2;
        mc_ws(); if (mc_src[mc_p] == '(') mc_p++;
        mc_expr();
        mc_ws(); if (mc_src[mc_p] == ')') mc_p++;
        int jz = mc_len; mc_emit(MC_JZ, 0);
        mc_block();
        mc_arg[jz] = mc_len;
        return;
    }
    if (starts_with(mc_src + mc_p, "while") && (mc_src[mc_p + 5] <= 32 || mc_src[mc_p + 5] == '(')) {
        mc_p += 5;
        int top = mc_len;
        mc_ws(); if (mc_src[mc_p] == '(') mc_p++;
        mc_expr();
        mc_ws(); if (mc_src[mc_p] == ')') mc_p++;
        int jz = mc_len; mc_emit(MC_JZ, 0);
        mc_block();
        mc_emit(MC_JMP, top);
        mc_arg[jz] = mc_len;
        return;
    }
    int c = mc_src[mc_p];
    if (c >= 'a' && c <= 'z') {
        mc_p++;
        mc_ws();
        if (mc_src[mc_p] == '=') {
            mc_p++;
            mc_expr();
            mc_ws(); if (mc_src[mc_p] == ';') mc_p++;
            mc_emit(MC_STORE, c - 'a');
            return;
        }
    }
    if (mc_src[mc_p] != 0) mc_p++;
}

void mc_exec() {
    for (int i = 0; i < 26; i++) mc_vars[i] = 0;
    int sp = 0;
    int ip = 0;
    int steps = 0;
    while (ip < mc_len && steps < 100000) {
        int op = mc_code[ip];
        int a = mc_arg[ip];
        ip++; steps++;
        switch (op) {
        case MC_HALT: return;
        case MC_PUSH: mc_stk[sp++] = a; break;
        case MC_LOAD: mc_stk[sp++] = mc_vars[a]; break;
        case MC_STORE: sp--; mc_vars[a] = mc_stk[sp]; break;
        case MC_ADD: sp--; mc_stk[sp - 1] = mc_stk[sp - 1] + mc_stk[sp]; break;
        case MC_SUB: sp--; mc_stk[sp - 1] = mc_stk[sp - 1] - mc_stk[sp]; break;
        case MC_MUL: sp--; mc_stk[sp - 1] = mc_stk[sp - 1] * mc_stk[sp]; break;
        case MC_DIV: sp--; mc_stk[sp - 1] = (mc_stk[sp] != 0) ? (mc_stk[sp - 1] / mc_stk[sp]) : 0; break;
        case MC_MOD: sp--; mc_stk[sp - 1] = (mc_stk[sp] != 0) ? (mc_stk[sp - 1] % mc_stk[sp]) : 0; break;
        case MC_LT:  sp--; mc_stk[sp - 1] = (mc_stk[sp - 1] < mc_stk[sp]) ? 1 : 0; break;
        case MC_GT:  sp--; mc_stk[sp - 1] = (mc_stk[sp - 1] > mc_stk[sp]) ? 1 : 0; break;
        case MC_EQ:  sp--; mc_stk[sp - 1] = (mc_stk[sp - 1] == mc_stk[sp]) ? 1 : 0; break;
        case MC_NE:  sp--; mc_stk[sp - 1] = (mc_stk[sp - 1] != mc_stk[sp]) ? 1 : 0; break;
        case MC_JZ:  sp--; if (mc_stk[sp] == 0) ip = a; break;
        case MC_JMP: ip = a; break;
        case MC_PRINT: sp--; puts_s("[vm] "); puti(mc_stk[sp]); putc('\n'); break;
        }
    }
}

void cmd_cc(const char *name) {
    int fid = fs_find(name);
    if (fid < 0) { puts_s("cc: not found: "); puts_s(name); putc('\n'); return; }
    mc_src = fs_data + fid * 512;
    mc_p = 0;
    mc_len = 0;
    while (1) {
        mc_ws();
        if (mc_src[mc_p] == 0) break;
        mc_stmt();
    }
    mc_emit(MC_HALT, 0);
    puts_s("[cc] compiled "); puts_s(name);
    puts_s(": "); puti(mc_len); puts_s(" bytecode insns\n");
    mc_exec();
}

/* ======================== INTERACTIVE UART0 SHELL ======================== */

char line_buf[256];
char cmd_tok[32];
char arg1_tok[64];

int read_line() {
    int n = 0;
    while (1) {
        int c = getc();
        if (c < 0 || c == 0 || c == 4) {
            if (n == 0) return -1;
            break;
        }
        if (c == '\r') continue;
        if (c == '\n') break;
        if (c == 8 || c == 127) {
            if (n > 0) n--;
            continue;
        }
        if (n < 254) {
            line_buf[n] = c;
            n++;
        }
    }
    line_buf[n] = 0;
    return n;
}

void cmd_help() {
    puts_s("Commands:\n");
    puts_s("  help                  Show this help\n");
    puts_s("  uname                 Kernel & RV32 CSR misa info\n");
    puts_s("  uptime                Hardware ticks, mtime, ecalls, preempts\n");
    puts_s("  ps                    List OS tasks & iteration counts\n");
    puts_s("  sched                 Run 4-task CLINT preemptive multitasking demo\n");
    puts_s("  mem                   Page frame allocator status & selftest\n");
    puts_s("  ls | cat <f> | rm <f> MiniFS file operations\n");
    puts_s("  write <f> <text>      Write file in MiniFS\n");
    puts_s("  lisp [expr|file]      Run embedded MiniLisp interpreter\n");
    puts_s("  cc <file>             Compile & run MiniC bytecode program\n");
    puts_s("  halt                  Clean SiFive poweroff (0x5555)\n");
}

void cmd_uname() {
    puts_s("MiniOS-RV32 1.0 riscv32 (RV32IM bare-metal, 124B hex0 bootstrap) misa=");
    puthex(sys_misa());
    putc('\n');
}

void cmd_uptime() {
    int tk = sys_ticks();
    int mt = sys_mtime();
    puts_s("[uptime] ticks="); puti(tk);
    puts_s(" mtime="); puti(mt);
    puts_s(" ecalls="); puti(hw_mb[2]);
    puts_s(" preempts="); puti(hw_mb[3]); putc('\n');
}

int dispatch_line() {
    int p = 0;
    while (line_buf[p] == ' ' || line_buf[p] == '\t') p++;
    if (line_buf[p] == 0) return 0;

    int ci = 0;
    while (line_buf[p] > 32 && ci < 31) { cmd_tok[ci++] = line_buf[p++]; }
    cmd_tok[ci] = 0;
    while (line_buf[p] == ' ' || line_buf[p] == '\t') p++;
    char *rest = line_buf + p;

    if (streq(cmd_tok, "halt") || streq(cmd_tok, "exit")) return 1;
    if (streq(cmd_tok, "help")) { cmd_help(); return 0; }
    if (streq(cmd_tok, "uname")) { cmd_uname(); return 0; }
    if (streq(cmd_tok, "uptime")) { cmd_uptime(); return 0; }
    if (streq(cmd_tok, "ps")) { cmd_ps(); return 0; }
    if (streq(cmd_tok, "sched")) { cmd_sched(); return 0; }
    if (streq(cmd_tok, "mem")) { cmd_mem(); return 0; }
    if (streq(cmd_tok, "ls")) { cmd_ls(); return 0; }
    if (streq(cmd_tok, "cat")) { cmd_cat(rest); return 0; }
    if (streq(cmd_tok, "rm")) {
        if (fs_rm(rest) == 0) puts_s("[fs] removed\n");
        else puts_s("rm: not found\n");
        return 0;
    }
    if (streq(cmd_tok, "write")) {
        int ai = 0;
        while (rest[ai] > 32 && ai < 63) { arg1_tok[ai] = rest[ai]; ai++; }
        arg1_tok[ai] = 0;
        int q = ai;
        while (rest[q] == ' ' || rest[q] == '\t') q++;
        if (arg1_tok[0] == 0) { puts_s("usage: write <file> <text>\n"); return 0; }
        if (fs_write(arg1_tok, rest + q) >= 0) {
            puts_s("[fs] wrote "); puts_s(arg1_tok); putc('\n');
        } else {
            puts_s("[fs] full\n");
        }
        return 0;
    }
    if (streq(cmd_tok, "lisp")) { cmd_lisp(rest); return 0; }
    if (streq(cmd_tok, "cc")) { cmd_cc(rest); return 0; }
    puts_s("unknown cmd: "); puts_s(cmd_tok); putc('\n');
    return 0;
}

int main() {
    hw_mb = 0x000FF000;
    pm_init();
    fs_init();

    int misa = sys_misa();
    int mt = sys_mtime();
    puts_s("\n==========================================================\n");
    puts_s("  MiniOS-RV32 — Bare-Metal Multitasking RISC-V OS\n");
    puts_s("  100% Self-Bootstrapped from 124B hex0 (ZERO GCC/Clang!)\n");
    puts_s("==========================================================\n");
    puts_s("[boot] CSR misa  : "); puthex(misa); putc('\n');
    puts_s("[boot] CLINT mt  : "); puti(mt); putc('\n');
    puts_s("[boot] RAM map   : code=0x80000800 guest=0x80200000 pool=256KiB\n");
    puts_s("[boot] MiniFS    : 3 files preloaded (/etc/motd, /src/hello.mc, /src/math.lisp)\n");
    puts_s("[boot] Type 'help' for commands, 'halt' to power off.\n");

    while (1) {
        puts_s("minios> ");
        int n = read_line();
        if (n < 0) break;
        if (dispatch_line() != 0) break;
    }

    puts_s("[halt] MiniOS-RV32 powering off via SiFive Test Finisher (0x5555)...\n");
    return 0;
}
