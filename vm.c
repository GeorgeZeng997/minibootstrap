/*
 * BootCPU-32 Native C Virtual Machine (vm.c)
 *
 * Bit-for-bit identical semantics to vm.py (~100x faster when compiled with -O2).
 * Build: cc -O2 -Wall -Wextra vm.c -o vm
 * Usage: ./vm <program.bin> [--stats] < input > output
 */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

#define MEM_SIZE  (1024 * 1024)
#define INIT_SP   0x000F0000u
#define MAX_STEPS 2000000000ULL

static uint8_t mem[MEM_SIZE];

static inline uint32_t load_u32(uint32_t addr) {
    return ((uint32_t)mem[addr] << 24) |
           ((uint32_t)mem[addr + 1] << 16) |
           ((uint32_t)mem[addr + 2] << 8) |
           ((uint32_t)mem[addr + 3]);
}

static inline void store_u32(uint32_t addr, uint32_t v) {
    mem[addr]     = (uint8_t)(v >> 24);
    mem[addr + 1] = (uint8_t)(v >> 16);
    mem[addr + 2] = (uint8_t)(v >> 8);
    mem[addr + 3] = (uint8_t)(v);
}

int main(int argc, char **argv) {
#ifdef _WIN32
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
#endif
    if (argc < 2) {
        fprintf(stderr, "Usage: %s <program.bin> [--stats]\n", argv[0]);
        return 2;
    }

    int show_stats = (argc >= 3 && strcmp(argv[2], "--stats") == 0);
    FILE *fp = fopen(argv[1], "rb");
    if (!fp) {
        fprintf(stderr, "vm: cannot open %s\n", argv[1]);
        return 2;
    }
    size_t nread = fread(mem, 1, INIT_SP, fp);
    fclose(fp);
    (void)nread;

    uint32_t regs[16] = {0};
    regs[15] = INIT_SP;
    uint32_t pc = 0;
    uint64_t steps = 0;

    while (steps < MAX_STEPS) {
        if (pc + 4 > MEM_SIZE) {
            fprintf(stderr, "vm: PC out of bounds: 0x%08X\n", pc);
            return 1;
        }
        uint32_t insn = load_u32(pc);
        pc += 4;
        steps++;

        uint32_t op = (insn >> 24) & 0xFFu;
        uint32_t rd = (insn >> 20) & 0xFu;
        uint32_t rs = (insn >> 16) & 0xFu;
        uint32_t imm16 = insn & 0xFFFFu;
        int32_t simm = (int16_t)imm16;

        switch (op) {
        case 0x00: /* SYS */
            if (imm16 == 0) {
                fflush(stdout);
                if (show_stats) {
                    fprintf(stderr, "[vm.c] exit=%d steps=%llu\n", (int32_t)regs[rs], (unsigned long long)steps);
                }
                return (int32_t)regs[rs];
            } else if (imm16 == 1) {
                int ch = getchar();
                if (rd) regs[rd] = (ch == EOF) ? 0xFFFFFFFFu : (uint32_t)(ch & 0xFF);
            } else if (imm16 == 2) {
                putchar((int)(regs[rs] & 0xFFu));
            } else if (imm16 == 3) {
                fputc((int)(regs[rs] & 0xFFu), stderr);
            } else {
                fprintf(stderr, "vm: unknown syscall %u\n", imm16);
                return 1;
            }
            break;

        case 0x01: { /* ALU */
            uint32_t rt = (imm16 >> 8) & 0xFu;
            uint32_t func = imm16 & 0xFFu;
            uint32_t a = regs[rs], b = regs[rt], res = 0;
            int32_t sa = (int32_t)a, sb = (int32_t)b;
            switch (func) {
            case 0x00: res = a + b; break;
            case 0x01: res = a - b; break;
            case 0x02: res = (uint32_t)(sa * sb); break;
            case 0x03: res = (uint32_t)(sa / sb); break;
            case 0x04: res = (uint32_t)(sa % sb); break;
            case 0x05: res = a & b; break;
            case 0x06: res = a | b; break;
            case 0x07: res = a ^ b; break;
            case 0x08: res = a << (b & 31u); break;
            case 0x09: res = a >> (b & 31u); break;
            case 0x0A: res = (uint32_t)(sa >> (b & 31u)); break;
            case 0x0B: res = (a == b) ? 1u : 0u; break;
            case 0x0C: res = (a != b) ? 1u : 0u; break;
            case 0x0D: res = (sa < sb) ? 1u : 0u; break;
            case 0x0E: res = (sa <= sb) ? 1u : 0u; break;
            case 0x0F: res = (sa > sb) ? 1u : 0u; break;
            case 0x10: res = (sa >= sb) ? 1u : 0u; break;
            default:
                fprintf(stderr, "vm: unknown ALU func 0x%02X\n", func);
                return 1;
            }
            if (rd) regs[rd] = res;
            break;
        }
        case 0x02: if (rd) regs[rd] = (uint32_t)((int32_t)regs[rs] + simm); break;
        case 0x03: if (rd) regs[rd] = (imm16 << 16) | (regs[rs] & 0xFFFFu); break;
        case 0x04: if (rd) regs[rd] = regs[rs] | imm16; break;
        case 0x05: if (rd) regs[rd] = regs[rs] & imm16; break;
        case 0x06: if (rd) regs[rd] = regs[rs] << (imm16 & 31u); break;
        case 0x07: if (rd) regs[rd] = regs[rs] >> (imm16 & 31u); break;
        case 0x08: {
            uint32_t addr = (uint32_t)((int32_t)regs[rs] + simm);
            if (rd) regs[rd] = load_u32(addr);
            break;
        }
        case 0x09: {
            uint32_t addr = (uint32_t)((int32_t)regs[rs] + simm);
            store_u32(addr, regs[rd]);
            break;
        }
        case 0x0A: {
            uint32_t addr = (uint32_t)((int32_t)regs[rs] + simm);
            if (rd) regs[rd] = mem[addr];
            break;
        }
        case 0x0B: {
            uint32_t addr = (uint32_t)((int32_t)regs[rs] + simm);
            mem[addr] = (uint8_t)(regs[rd] & 0xFFu);
            break;
        }
        case 0x0C: if (regs[rd] == regs[rs]) pc = (uint32_t)((int32_t)pc + simm * 4); break;
        case 0x0D: if (regs[rd] != regs[rs]) pc = (uint32_t)((int32_t)pc + simm * 4); break;
        case 0x0E: if ((int32_t)regs[rd] < (int32_t)regs[rs]) pc = (uint32_t)((int32_t)pc + simm * 4); break;
        case 0x0F: {
            uint32_t target = (rs == 0)
                ? (uint32_t)((int32_t)pc + simm * 4)
                : (uint32_t)((int32_t)regs[rs] + simm);
            if (rd) regs[rd] = pc;
            pc = target;
            break;
        }
        default:
            fprintf(stderr, "vm: unknown opcode 0x%02X\n", op);
            return 1;
        }
    }

    fprintf(stderr, "vm: exceeded max steps (%llu)\n", (unsigned long long)MAX_STEPS);
    return 1;
}
