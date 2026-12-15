/*
 * MiniJSON — Real recursive-descent JSON parser & callback visitor
 * Exercises MiniC-2/C99 features: typedef, union, struct, enum, switch, function pointers!
 */

typedef int fn_t;

enum JType {
    J_NULL = 0,
    J_BOOL,
    J_NUM,
    J_STR,
    J_ARR,
    J_OBJ
};

union JPayload {
    int num;
    int first_child;
    int str_off;
};

struct JNode {
    int type;
    int val;
    int next;
};

struct JNode nodes[128];
int node_cnt;

char jsrc[512];
int jpos;

void print_str(const char *s) {
    for (int i = 0; s[i] != 0; i++) putc(s[i]);
}

void print_int(int n) {
    if (n < 0) { putc('-'); n = -n; }
    if (n >= 10) print_int(n / 10);
    putc('0' + (n % 10));
}

void skip_ws() {
    while (jsrc[jpos] != 0 && jsrc[jpos] <= 32) jpos++;
}

int alloc_node(int ty, int val) {
    int id = node_cnt;
    node_cnt++;
    nodes[id].type = ty;
    nodes[id].val = val;
    nodes[id].next = -1;
    return id;
}

int parse_val();

void skip_string() {
    jpos++; /* '"' */
    while (jsrc[jpos] != 0 && jsrc[jpos] != '"') {
        if (jsrc[jpos] == '\\') jpos++;
        jpos++;
    }
    if (jsrc[jpos] == '"') jpos++;
}

int parse_val() {
    skip_ws();
    int c = jsrc[jpos];
    if (c == '[') {
        jpos++;
        int head = -1;
        int tail = -1;
        skip_ws();
        while (jsrc[jpos] != 0 && jsrc[jpos] != ']') {
            int child = parse_val();
            if (head < 0) head = child;
            else nodes[tail].next = child;
            tail = child;
            skip_ws();
            if (jsrc[jpos] == ',') jpos++;
            skip_ws();
        }
        if (jsrc[jpos] == ']') jpos++;
        return alloc_node(J_ARR, head);
    }
    if (c == '{') {
        jpos++;
        int head = -1;
        int tail = -1;
        skip_ws();
        while (jsrc[jpos] != 0 && jsrc[jpos] != '}') {
            skip_string();
            skip_ws();
            if (jsrc[jpos] == ':') jpos++;
            int child = parse_val();
            if (head < 0) head = child;
            else nodes[tail].next = child;
            tail = child;
            skip_ws();
            if (jsrc[jpos] == ',') jpos++;
            skip_ws();
        }
        if (jsrc[jpos] == '}') jpos++;
        return alloc_node(J_OBJ, head);
    }
    if (c == '"') {
        int start = jpos + 1;
        skip_string();
        return alloc_node(J_STR, start);
    }
    if (c == 't') { jpos += 4; return alloc_node(J_BOOL, 1); }
    if (c == 'f') { jpos += 5; return alloc_node(J_BOOL, 0); }
    if (c == 'n') { jpos += 4; return alloc_node(J_NULL, 0); }
    /* Number */
    int neg = 0;
    int acc = 0;
    if (c == '-') { neg = 1; jpos++; }
    while (jsrc[jpos] >= '0' && jsrc[jpos] <= '9') {
        acc = acc * 10 + (jsrc[jpos] - '0');
        jpos++;
    }
    return alloc_node(J_NUM, neg ? -acc : acc);
}

int sum_visitor(int acc, int val) { return acc + val; }
int max_visitor(int acc, int val) { return (val > acc) ? val : acc; }

int walk_nums(int id, int acc, fn_t cb) {
    if (id < 0) return acc;
    switch (nodes[id].type) {
    case J_NUM:
        return cb(acc, nodes[id].val);
    case J_ARR:
    case J_OBJ: {
        int ch = nodes[id].val;
        while (ch >= 0) {
            acc = walk_nums(ch, acc, cb);
            ch = nodes[ch].next;
        }
        return acc;
    }
    default:
        return acc;
    }
}

int main() {
    union JPayload u;
    u.num = 7;
    if (sizeof(union JPayload) != 4 || u.str_off != 7) return 1;

    const char *doc = "{\"seed\":124,\"stages\":[0,1,2,3,4],\"meta\":{\"ok\":true,\"bonus\":10,\"neg\":-4}}";
    int i = 0;
    while (doc[i] != 0) { jsrc[i] = doc[i]; i++; }
    jsrc[i] = 0;

    int root = parse_val();
    fn_t f_sum = &sum_visitor;
    fn_t f_max = &max_visitor;
    int total = walk_nums(root, 0, f_sum); /* 124 + 0+1+2+3+4 + 10 + (-4) = 140 */
    int mx = walk_nums(root, -999, f_max); /* 124 */

    print_str("JSON sum="); print_int(total);
    print_str(" max="); print_int(mx);
    putc('\n');

    if (total != 140 || mx != 124) return 2;
    return 0;
}
