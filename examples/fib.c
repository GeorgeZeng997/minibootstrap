/* Iterative & recursive Fibonacci comparison in MiniC-1 */
#define TARGET 12

void print_int(int n) {
    if (n < 0) {
        putc('-');
        n = -n;
    }
    if (n >= 10) print_int(n / 10);
    putc('0' + (n % 10));
}

int fib_rec(int n) {
    return (n <= 1) ? n : (fib_rec(n - 1) + fib_rec(n - 2));
}

int fib_iter(int n) {
    int a = 0;
    int b = 1;
    for (int i = 0; i < n; i++) {
        int next = a + b;
        a = b;
        b = next;
    }
    return a;
}

int main() {
    int r = fib_rec(TARGET);
    int it = fib_iter(TARGET);
    print_int(r);
    putc('\n');
    return (r == it) ? r : -1; /* fib(12) = 144 */
}
