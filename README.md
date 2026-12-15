# minibootstrap

A minimal, **human-auditable full-source compiler bootstrap chain** — starting from a **124-byte binary seed (`hex0`)**, bootstrapping an **optimizing self-hosting C compiler (`c1`)**, compiling its own **C assembler (`asm1`)** and **3 native hardware backends (Windows x64 `.exe`, Linux x86-64 ELF64, Linux RISC-V RV32IM ELF32)**, running a **self-compiled recursive Lisp interpreter**, and proving **5-way cross-architecture bit-for-bit reproducibility** alongside a **live Ken Thompson "Trusting Trust" backdoor & DDC defense experiment**.

## Full Bootstrap Architecture

```text
Stage 0   : stage0/hex0.bin (124 B, 31 fixed-width instructions — ONLY binary in repo)
              ├─ Self-verifies: hex0(hex0.hex0) == hex0.bin
              └─ Builds Stage 0.5: hex1 (616 B, two-pass arbitrary-length labels)
Stage 1   : stage1/asm0.hex1 -> asm0.bin (2.7 KB)
              └─ Two-pass symbolic assembler with 256-bucket hash table & .bss section
Stage 2   : stage2/c0.asm    -> c0.bin   (7.8 KB)
              └─ Minimal C compiler (MiniC-0) written purely in asm0 assembly
Stage 3   : stage3/c1.c      -> Optimizing self-hosting MiniC-2 compiler
              ├─ Pass 1: c0(c1.c)        -> c1_stage1 (64.7 KB, naive codegen)
              ├─ Pass 2: c1_stage1(c1.c) -> c1_stage2 (46.2 KB, -28.5% size, -35.8% steps!)
              ├─ Pass 3: c1_stage2(c1.c) -> c1_stage3 (46.2 KB)
              └─ Fixed Point Check: SHA256(c1_stage2) == SHA256(c1_stage3) ✓
Stage 4   : Self-Hosted Toolchain & 3 Native Hardware Targets (all compiled by c1_stage3!)
              ├─ stage4/asm1.c      -> asm1.bin (11.8 KB, bit-for-bit identical to asm0!)
              ├─ stage4/boot2pe64.c -> Native Windows x64 PE32+ .exe (c1.exe, lisp.exe, ...)
              ├─ stage4/boot2x64.c  -> Native Linux x86-64 static ELF64 (c1.x64.elf, ...)
              └─ stage4/boot2rv32.c -> Native Linux RISC-V RV32IM ELF32 (c1.rv32.elf, ...)
Security  : experiments/thompson_ddc.py
              └─ Live self-replicating Thompson backdoor quine + DDC detection & eradication!
```

## 5-Way Bit-for-Bit Self-Hosting Reproducibility (Verified in CI)

On every push, GitHub Actions independently builds and executes `c1` compiling its own source `stage3/c1.c` on **5 distinct execution environments**, verifying all 5 produce the **exact same SHA-256** (`99c954ec2d5bd7a2...`):

1. **Python reference VM** (`vm.py`)
2. **Native ANSI C VM** (`vm.c`)
3. **Native Linux x86-64 ELF64** (`./build/c1.x64.elf < stage3/c1.c | ./build/asm1.x64.elf` — zero VM, bare x86-64 CPU!)
4. **Native Windows x64 PE32+ `.exe`** (`.\build\c1.exe` + `.\build\asm1.exe` — zero VM, bare Windows x64 CPU, ~160ms!)
5. **Native Linux RISC-V RV32IM ELF32** (`qemu-riscv32 ./build/c1.rv32.elf | qemu-riscv32 ./build/asm1.rv32.elf`)

## Highlights

- **124-Byte Auditable `hex0` Seed** (65% smaller than `stage0-posix`'s 357-byte x86 `hex0`): 31 fixed-width big-endian instructions on a 16-opcode RISC ISA ([docs/ISA.md](docs/ISA.md)), using `ori r1, r1, 0x20` ASCII case-folding.
- **Optimizing Self-Hosting MiniC-2 Compiler (`stage3/c1.c`)**:
  - Supports `struct` (`.`, `->`, struct arrays, `sizeof`), `enum`, `switch`/`case`/`default`, local & global arrays, `for`/`while`/`break`/`continue`, `+=..^=`, `++/--`, `#define`, `~`, `?:`, global initializers.
  - Optimizations: `.bss` section separation, 1-instruction `ldi`, exact per-function stack frames, unary folding, immediate ALU/shift/bitwise & power-of-2 strength reduction, stack-free comparisons, and a **line-level Peephole Optimizer** (push-load-pop elimination, compare+branch fusion, dead tail-jump removal).
- **Real Recursive Lisp Interpreter (`examples/lisp.c`)**: S-expression parser + lexical closures (`lambda`, `define`, `if`, recursion, `cons`/`car`/`cdr`) compiled by our own `c1_stage3` and executed natively on Windows `.exe`, Linux x86-64 ELF64, and RISC-V RV32IM ELF32 (`fact(10)=3628800 fib(12)=144 closure=42`).
- **Live Ken Thompson "Trusting Trust" + DDC Defense (`experiments/thompson_ddc.py`)**: Real self-replicating assembly quine Trojan that survives multi-generation clean recompilation (`Gen1 == Gen2`), silently backdoors clean `experiments/login.c`, and is caught & eradicated via Diverse Double-Compiling (DDC) against our 124-byte-bootstrapped `c0`.

## Quick Start

```bash
# 1. Full bootstrap + Stage 4 native targets (pure Python, zero deps):
python bootstrap.py

# Or ~100x faster with native C VM:
cc -O2 -Wall -Wextra vm.c -o build/vm
python bootstrap.py --vm ./build/vm

# 2. Run generated native binaries directly (no VM!):
# On Windows:
.\build\lisp.exe
.\build\primes.exe
# On Linux x86-64:
chmod +x build/*.x64.elf && ./build/lisp.x64.elf && ./build/primes.x64.elf
# On Linux RISC-V / QEMU:
chmod +x build/*.rv32.elf && qemu-riscv32 ./build/lisp.rv32.elf

# 3. Run live Ken Thompson backdoor + DDC defense demo:
python experiments/thompson_ddc.py
```

## Project Structure

```text
minibootstrap/
├── vm.py                       # BootCPU-32 reference VM (pure Python stdlib)
├── vm.c                        # BootCPU-32 native ANSI C VM (~100x faster)
├── bootstrap.py                # End-to-end driver (Stages 0..4 + 3 native targets)
├── docs/
│   ├── ISA.md                  # Complete 16-opcode BootCPU-32 specification
│   └── AUDIT.md                # Step-by-step human audit guide
├── tools/
│   ├── disasm.py               # BootCPU-32 disassembler for human auditing
│   └── rv32_check.py           # Lightweight RV32IM ELF32 local verifier
├── stage0/
│   ├── hex0.hex0               # Annotated Stage 0 source (31 instructions)
│   ├── hex0.bin                # The ONLY binary seed in the entire repo (124 B)
│   └── hex1.hex0               # Two-pass labeled hex assembler (in hex0)
├── stage1/
│   └── asm0.hex1               # Two-pass symbolic assembler with .bss (in hex1)
├── stage2/
│   └── c0.asm                  # Minimal MiniC-0 compiler (in asm0)
├── stage3/
│   └── c1.c                    # Optimizing self-hosting MiniC-2 compiler (in MiniC-0)
├── stage4/
│   ├── asm1.c                  # Self-hosted C assembler (matches asm0 bit-for-bit)
│   ├── boot2pe64.c             # BootCPU-32 -> Native Windows x64 PE32+ .exe compiler
│   ├── boot2x64.c              # BootCPU-32 -> Native Linux x86-64 static ELF64 compiler
│   └── boot2rv32.c             # BootCPU-32 -> Native Linux RISC-V RV32IM ELF32 compiler
├── experiments/
│   ├── login.c                 # Clean auth program for Thompson/DDC demo
│   └── thompson_ddc.py         # Live self-replicating backdoor + DDC detection demo
└── examples/
    ├── features_test.c         # MiniC-1 language feature suite
    ├── struct_switch.c         # MiniC-2 struct/enum/switch/local-array suite
    ├── fib.c                   # Iterative & recursive Fibonacci
    ├── primes.c                # Prime generator
    ├── quicksort.c             # Recursive Quicksort
    └── lisp.c                  # Recursive Lisp interpreter with lexical closures
```

## License

MIT
