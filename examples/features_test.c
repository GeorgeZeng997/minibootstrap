/* Comprehensive MiniC-1 feature verification test */
#define MAGIC 100
#define MASK 0x0F

int g_val = 23;

int main() {
    int sum = 0;

    /* for + continue + break + += + ++ */
    for (int i = 0; i < 20; i++) {
        if (i % 2 == 0) continue;
        if (i > 10) break;
        sum += i; /* 1 + 3 + 5 + 7 + 9 = 25 */
    }

    /* prefix/postfix ++/-- */
    int a = 10;
    int b = a++; /* b=10, a=11 */
    int c = ++a; /* c=12, a=12 */
    int d = a--; /* d=12, a=11 */
    int e = --a; /* e=10, a=10 */
    if (b != 10 || c != 12 || d != 12 || e != 10 || a != 10) return 1;

    /* compound ops */
    int x = 10;
    x -= 3;  /* 7 */
    x *= 4;  /* 28 */
    x /= 2;  /* 14 */
    x %= 5;  /* 4 */
    x |= 3;  /* 7 */
    x &= 5;  /* 5 */
    x ^= 6;  /* 3 */
    if (x != 3) return 2;

    /* ternary & bitwise NOT & #define & global init */
    int t = (sum == 25) ? MAGIC : 0;
    int inv = (~0) & MASK; /* 15 */
    if (inv != 15) return 3;
    if (g_val != 23) return 4;

    /* 25 + 100 + 23 + 15 = 163 (wait: return 0 on all pass, print OK!) */
    if (sum + t + g_val + inv != 163) return 5;
    putc('O');
    putc('K');
    putc('\n');
    return 0;
}
