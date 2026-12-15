/* Prime sieve & trial division test using MiniC-1 features */
#define LIMIT 50

void print_int(int n) {
    if (n < 0) {
        putc('-');
        n = -n;
    }
    if (n >= 10) print_int(n / 10);
    putc('0' + (n % 10));
}

void print_str(char *s) {
    for (int i = 0; s[i] != 0; i++) {
        putc(s[i]);
    }
}

int is_prime(int n) {
    if (n < 2) return 0;
    for (int d = 2; d * d <= n; d++) {
        if (n % d == 0) return 0;
    }
    return 1;
}

int main() {
    int count = 0;
    print_str("Primes up to 50:");
    for (int i = 2; i <= LIMIT; i++) {
        if (!is_prime(i)) continue;
        putc(' ');
        print_int(i);
        count++;
    }
    putc('\n');
    return count; /* 15 primes <= 50 */
}
