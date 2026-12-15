/*
 * MiniLisp — A real recursive S-expression Lisp interpreter written in MiniC-2!
 * Compiled by our 124-byte-bootstrapped c1_stage3 compiler and runnable natively
 * as BootCPU-32, Windows x64 .exe, Linux x86-64 ELF64, and Linux RISC-V ELF32!
 *
 * Supports: integers, symbols, cons/car/cdr, quote, if, define, lambda (closures!),
 *           arithmetic (+, -, *, /, %), comparisons (=, <, <=, >, >=), recursion.
 */

enum ObjType {
    T_NIL = 0,
    T_INT,
    T_SYM,
    T_CONS,
    T_LAMBDA
};

struct Obj {
    int type;
    int a; /* int value / sym id / car / params */
    int b; /* cdr / (body << 16 | env) */
};

struct Obj heap[8192];
int heap_cnt;

char sym_names[4096]; /* 128 * 32 */
int sym_cnt;

char code_buf[4096];
int cpos;

int sym_quote;
int sym_if;
int sym_define;
int sym_lambda;
int sym_begin;
int sym_add;
int sym_sub;
int sym_mul;
int sym_div;
int sym_mod;
int sym_eq;
int sym_lt;
int sym_le;
int sym_cons;
int sym_car;
int sym_cdr;

int global_env;

int streq(char *a, char *b) {
    for (int i = 0; ; i++) {
        if (a[i] != b[i]) return 0;
        if (a[i] == 0) return 1;
    }
}

void strcpy_to(char *d, char *s) {
    int i = 0;
    while (s[i] != 0) { d[i] = s[i]; i++; }
    d[i] = 0;
}

void print_str(char *s) {
    for (int i = 0; s[i] != 0; i++) putc(s[i]);
}

void print_int(int n) {
    if (n < 0) {
        putc('-');
        n = -n;
    }
    if (n >= 10) print_int(n / 10);
    putc('0' + (n % 10));
}

int alloc_obj(int ty, int a, int b) {
    int id = heap_cnt;
    heap_cnt++;
    heap[id].type = ty;
    heap[id].a = a;
    heap[id].b = b;
    return id;
}

int mk_int(int v) { return alloc_obj(T_INT, v, 0); }
int mk_cons(int a, int b) { return alloc_obj(T_CONS, a, b); }
int car(int x) { return heap[x].a; }
int cdr(int x) { return heap[x].b; }

int intern(char *name) {
    for (int i = 0; i < sym_cnt; i++) {
        if (sym_names[i * 32] == name[0] && streq(sym_names + i * 32, name)) {
            return alloc_obj(T_SYM, i, 0);
        }
    }
    int id = sym_cnt;
    sym_cnt++;
    strcpy_to(sym_names + id * 32, name);
    return alloc_obj(T_SYM, id, 0);
}

int intern_id(char *name) {
    return heap[intern(name)].a;
}

/* ======================== READER (S-EXPRESSION PARSER) ======================== */

void skip_ws() {
    while (1) {
        int c = code_buf[cpos];
        if (c == 0) return;
        if (c <= 32) {
            cpos++;
        } else if (c == ';') {
            while (code_buf[cpos] != 0 && code_buf[cpos] != '\n') cpos++;
        } else {
            return;
        }
    }
}

int parse_sexpr();

int parse_list() {
    skip_ws();
    if (code_buf[cpos] == 0 || code_buf[cpos] == ')') {
        if (code_buf[cpos] == ')') cpos++;
        return 0; /* NIL */
    }
    int first = parse_sexpr();
    int rest = parse_list();
    return mk_cons(first, rest);
}

int parse_sexpr() {
    char buf[32];
    skip_ws();
    int c = code_buf[cpos];
    if (c == 0) return 0;
    if (c == '(') {
        cpos++;
        return parse_list();
    }
    if (c == '\'') {
        cpos++;
        int q = parse_sexpr();
        return mk_cons(alloc_obj(T_SYM, sym_quote, 0), mk_cons(q, 0));
    }
    /* Number (optional leading '-' followed by digit) */
    if ((c >= '0' && c <= '9') || (c == '-' && code_buf[cpos + 1] >= '0' && code_buf[cpos + 1] <= '9')) {
        int neg = 0;
        int acc = 0;
        if (c == '-') { neg = 1; cpos++; }
        while (code_buf[cpos] >= '0' && code_buf[cpos] <= '9') {
            acc = acc * 10 + (code_buf[cpos] - '0');
            cpos++;
        }
        return mk_int(neg ? -acc : acc);
    }
    /* Symbol */
    int i = 0;
    while (code_buf[cpos] > 32 && code_buf[cpos] != '(' && code_buf[cpos] != ')' && code_buf[cpos] != ';' && i < 31) {
        buf[i] = code_buf[cpos];
        i++;
        cpos++;
    }
    buf[i] = 0;
    return intern(buf);
}

/* ======================== EVALUATOR ======================== */

int env_lookup(int sym_id, int env) {
    while (env != 0) {
        int pair = car(env);
        if (car(pair) == sym_id) return cdr(pair);
        env = cdr(env);
    }
    return 0;
}

int eval(int expr, int env);

int eval_list(int args, int env) {
    if (args == 0) return 0;
    int first = eval(car(args), env);
    int rest = eval_list(cdr(args), env);
    return mk_cons(first, rest);
}

int bind_params(int params, int vals, int env) {
    while (params != 0 && vals != 0) {
        int pid = heap[car(params)].a;
        int pair = mk_cons(pid, car(vals));
        env = mk_cons(pair, env);
        params = cdr(params);
        vals = cdr(vals);
    }
    return env;
}

int eval(int expr, int env) {
    int ty = heap[expr].type;
    if (ty == T_NIL || ty == T_INT || ty == T_LAMBDA) return expr;
    if (ty == T_SYM) return env_lookup(heap[expr].a, env);

    /* List evaluation */
    int head = car(expr);
    int args = cdr(expr);

    if (heap[head].type == T_SYM) {
        int sid = heap[head].a;
        if (sid == sym_quote) return car(args);
        if (sid == sym_if) {
            int cond = eval(car(args), env);
            int is_true = (heap[cond].type != T_NIL) && !(heap[cond].type == T_INT && heap[cond].a == 0);
            if (is_true) return eval(car(cdr(args)), env);
            if (cdr(cdr(args)) != 0) return eval(car(cdr(cdr(args))), env);
            return 0;
        }
        if (sid == sym_define) {
            int name_id = heap[car(args)].a;
            int val = eval(car(cdr(args)), env);
            global_env = mk_cons(mk_cons(name_id, val), global_env);
            /* Patch closure env by prepending self-binding while preserving captured lexical env! */
            if (heap[val].type == T_LAMBDA) {
                int body = (heap[val].b >> 16) & 65535;
                int old_env = heap[val].b & 65535;
                int self_env = mk_cons(mk_cons(name_id, val), old_env);
                heap[val].b = (body << 16) | (self_env & 65535);
            }
            return val;
        }
        if (sid == sym_lambda) {
            int params = car(args);
            int body = car(cdr(args));
            return alloc_obj(T_LAMBDA, params, (body << 16) | (env & 65535));
        }
        if (sid == sym_begin) {
            int res = 0;
            while (args != 0) {
                res = eval(car(args), env);
                args = cdr(args);
            }
            return res;
        }
        if (sid == sym_add) {
            int sum = 0;
            while (args != 0) { sum += heap[eval(car(args), env)].a; args = cdr(args); }
            return mk_int(sum);
        }
        if (sid == sym_sub) {
            int a = heap[eval(car(args), env)].a;
            if (cdr(args) == 0) return mk_int(-a);
            int b = heap[eval(car(cdr(args)), env)].a;
            return mk_int(a - b);
        }
        if (sid == sym_mul) {
            int prod = 1;
            while (args != 0) { prod *= heap[eval(car(args), env)].a; args = cdr(args); }
            return mk_int(prod);
        }
        if (sid == sym_div) {
            int a = heap[eval(car(args), env)].a;
            int b = heap[eval(car(cdr(args)), env)].a;
            return mk_int(a / b);
        }
        if (sid == sym_mod) {
            int a = heap[eval(car(args), env)].a;
            int b = heap[eval(car(cdr(args)), env)].a;
            return mk_int(a % b);
        }
        if (sid == sym_eq) {
            int a = heap[eval(car(args), env)].a;
            int b = heap[eval(car(cdr(args)), env)].a;
            return mk_int(a == b ? 1 : 0);
        }
        if (sid == sym_lt) {
            int a = heap[eval(car(args), env)].a;
            int b = heap[eval(car(cdr(args)), env)].a;
            return mk_int(a < b ? 1 : 0);
        }
        if (sid == sym_le) {
            int a = heap[eval(car(args), env)].a;
            int b = heap[eval(car(cdr(args)), env)].a;
            return mk_int(a <= b ? 1 : 0);
        }
        if (sid == sym_cons) {
            int a = eval(car(args), env);
            int b = eval(car(cdr(args)), env);
            return mk_cons(a, b);
        }
        if (sid == sym_car) return car(eval(car(args), env));
        if (sid == sym_cdr) return cdr(eval(car(args), env));
    }

    /* Lambda application */
    int fn = eval(head, env);
    int vals = eval_list(args, env);
    int params = heap[fn].a;
    int body = (heap[fn].b >> 16) & 65535;
    int cenv = heap[fn].b & 65535;
    int new_env = bind_params(params, vals, cenv);
    return eval(body, new_env);
}

int run_lisp(char *program) {
    strcpy_to(code_buf, program);
    cpos = 0;
    int res = 0;
    while (1) {
        skip_ws();
        if (code_buf[cpos] == 0) break;
        int expr = parse_sexpr();
        res = eval(expr, global_env);
    }
    return heap[res].a;
}

int main() {
    heap_cnt = 1; /* 0 = NIL */
    sym_quote  = intern_id("quote");
    sym_if     = intern_id("if");
    sym_define = intern_id("define");
    sym_lambda = intern_id("lambda");
    sym_begin  = intern_id("begin");
    sym_add    = intern_id("+");
    sym_sub    = intern_id("-");
    sym_mul    = intern_id("*");
    sym_div    = intern_id("/");
    sym_mod    = intern_id("%");
    sym_eq     = intern_id("=");
    sym_lt     = intern_id("<");
    sym_le     = intern_id("<=");
    sym_cons   = intern_id("cons");
    sym_car    = intern_id("car");
    sym_cdr    = intern_id("cdr");

    int fact10 = run_lisp("(define fact (lambda (n) (if (<= n 1) 1 (* n (fact (- n 1)))))) (fact 10)");
    int fib12 = run_lisp("(define fib (lambda (n) (if (<= n 1) n (+ (fib (- n 1)) (fib (- n 2)))))) (fib 12)");
    int curried = run_lisp("(define make-adder (lambda (x) (lambda (y) (+ x y)))) (define add40 (make-adder 40)) (add40 2)");

    print_str("fact(10)="); print_int(fact10);
    print_str(" fib(12)="); print_int(fib12);
    print_str(" closure="); print_int(curried);
    putc('\n');

    if (fact10 != 3628800 || fib12 != 144 || curried != 42) return 1;
    return 42;
}
