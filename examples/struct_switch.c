/* MiniC-2 test: struct, ., ->, struct arrays, sizeof, enum, switch/case, local arrays */

enum Op {
    OP_ADD = 1,
    OP_SUB,
    OP_MUL = 10,
    OP_NEG
};

struct Point {
    int x;
    int y;
    char tag;
};

struct Point pts[3];

int eval_op(int op, int a, int b) {
    int res = 0;
    switch (op) {
    case OP_ADD:
        res = a + b;
        break;
    case OP_SUB:
        res = a - b;
        break;
    case OP_MUL:
        res = a * b;
        break;
    case OP_NEG:
    default:
        res = -a;
        break;
    }
    return res;
}

int sum_ptr(struct Point *p) {
    return p->x + p->y;
}

int main() {
    /* Local struct & local arrays */
    struct Point local_p;
    int nums[4];
    char msg[8];

    local_p.x = 12;
    local_p.y = 30;
    local_p.tag = 'P';

    pts[0].x = 3; pts[0].y = 4;
    pts[1].x = 5; pts[1].y = 6;
    pts[2].x = 7; pts[2].y = 8;

    nums[0] = eval_op(OP_ADD, 10, 5);   /* 15 */
    nums[1] = eval_op(OP_SUB, 20, 7);   /* 13 */
    nums[2] = eval_op(OP_MUL, 3, 4);    /* 12 */
    nums[3] = eval_op(OP_NEG, -5, 0);   /* 5 */

    int total = nums[0] + nums[1] + nums[2] + nums[3]; /* 45 */
    total += sum_ptr(&local_p);                        /* +42 = 87 */
    total += pts[2].x + pts[2].y;                      /* +15 = 102 */

    /* sizeof(struct Point) = 12 (4 + 4 + 1 padded to 12) */
    if (sizeof(struct Point) != 12) return 1;
    if (local_p.tag != 'P') return 2;

    msg[0] = 'O'; msg[1] = 'K'; msg[2] = '\n'; msg[3] = 0;
    for (int i = 0; msg[i] != 0; i++) putc(msg[i]);

    return total; /* 102 */
}
