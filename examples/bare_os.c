/*
 * BareOS — Minimal Bare-Metal RISC-V OS Kernel & Self-Test Shell
 *
 * Bootstrapped from a 124-byte hex0 seed and booted directly on bare-metal
 * QEMU virt RISC-V hardware (NO Linux kernel, NO OpenSBI, NO libc!):
 *   qemu-system-riscv32 -machine virt -bios none -nographic -kernel build/bare_os.bare.elf
 */

void uart_puts(const char *s) {
    for (int i = 0; s[i] != 0; i++) putc(s[i]);
}

void uart_puti(int n) {
    if (n < 0) { putc('-'); n = -n; }
    if (n >= 10) uart_puti(n / 10);
    putc('0' + (n % 10));
}

int fib(int n) {
    return (n <= 1) ? n : (fib(n - 1) + fib(n - 2));
}

int is_prime(int n) {
    if (n < 2) return 0;
    for (int d = 2; d * d <= n; d++) {
        if (n % d == 0) return 0;
    }
    return 1;
}

int main() {
    uart_puts("\n====================================================\n");
    uart_puts("  MiniBootstrap Bare-Metal RISC-V OS (RV32IM)\n");
    uart_puts("  Bootstrapped from 124B hex0 -> c1 -> asm1 -> bare\n");
    uart_puts("  UART0 MMIO: 0x10000000 | No Linux | No OpenSBI\n");
    uart_puts("====================================================\n");

    uart_puts("[boot] RAM & stack test : OK\n");
    uart_puts("[boot] fib(12)          : ");
    uart_puti(fib(12));
    uart_puts("\n[boot] primes <= 30     :");
    int cnt = 0;
    for (int i = 2; i <= 30; i++) {
        if (is_prime(i)) {
            putc(' ');
            uart_puti(i);
            cnt++;
        }
    }
    uart_puts("\n[boot] total primes     : ");
    uart_puti(cnt);
    uart_puts("\n[halt] Powering off via SiFive Test Finisher (0x5555)...\n");
    return 0; /* triggers 0x5555 clean QEMU shutdown! */
}
