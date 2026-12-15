# minibootstrap

A minimal, **human-auditable full-source compiler bootstrap chain** — starting from a **124-byte binary seed (`hex0`)**, bootstrapping an **optimizing self-hosting C compiler (`c1`)** verified via **3-Stage Fixed-Point Bootstrap**, compiling its own **C assembler (`asm1`)** and **native Linux RISC-V (RV32IM) ELF32 compiler (`boot2rv32`)**, and featuring a **live Ken Thompson "Trusting Trust" backdoor & DDC detection experiment**.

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
Stage 4   : Self-Hosted Toolchain & Real Hardware Target (compiled by c1_stage3!)
              ├─ stage4/asm1.c      -> asm1.bin (11.8 KB, bit-for-bit identical to asm0!)
              └─ stage4/boot2rv32.c -> boot2rv32.bin (16.3 KB) -> Native Linux RV32IM ELF32s!
Security  : experiments/thompson_ddc.py
              └─ Live self-replicating Thompson backdoor quine + DDC detection & eradication!
```

## Highlights

1. **124-Byte Auditable `hex0` Seed** (65% smaller than `stage0-posix`'s 357-byte x86 `hex0`):
   - Treats every compiler stage as a pure `stdin → stdout` filter on a transparent 16-opcode, fixed-width big-endian RISC ISA ([docs/ISA.md](docs/ISA.md)).
   - Uses `ori r1, r1, 0x20` ASCII case-folding to fit full hex + `#` comment parsing into **31 instructions**.
2. **Real Optimizing Self-Hosting C Compiler (`stage3/c1.c`)**:
   - **Language (MiniC-2)**: `struct` (`.`, `->`, struct arrays, `sizeof`), `enum`, `switch`/`case`/`default`, local & global arrays, `for`, `while`, `break`/`continue`, `+=/-=/*=/%=`/`&=|^=`, prefix/postfix `++/--`, `#define`, `~`, `?:`, global initializers, line-numbered diagnostics.
   - **Optimizer**: `.bss` section separation, 1-instruction `ldi`, exact per-function stack frames, unary constant folding, immediate ALU/shift/bitwise (`addi`/`andi`/`ori`/`shli`), power-of-2 strength reduction, stack-free immediate comparisons, **plus a line-level Peephole Optimizer** (push-load-pop elimination `5 → 2 insns`, compare+branch fusion `2 → 1 insn`, dead tail-jump removal).
   - Self-compiling `c1.c` shrinks `c1_stage1 → c1_stage2` by **-28.5% in binary size** and **-35.8% in executed VM instructions** (`77.7M → 49.9M` steps).
3. **Self-Hosted C Assembler (`stage4/asm1.c`)**:
   - Written in MiniC-2 (`struct`, `enum`, `switch`, `for`), compiled by `c1_stage3`, and verified **bit-for-bit identical** to Stage 1 `asm0.bin` when assembling `c1_stage3.asm`.
4. **Native Linux RISC-V (RV32IM) ELF32 Compiler (`stage4/boot2rv32.c`)**:
   - Written in MiniC-2 and compiled by `c1_stage3` + `asm1`.
   - Emits standalone static Linux RV32IM ELF32 executables (standard 52B ELF header + `PT_LOAD` PHDR + RV32IM machine code + Linux `ecall` syscalls `read`/`write`/`exit`), verified in CI on real **`qemu-riscv32`**!
5. **Live Ken Thompson "Trusting Trust" + DDC Experiment (`experiments/thompson_ddc.py`)**:
   - Constructs a real self-replicating assembly quine Trojan inside a binary compiler (`c1_trojan.bin`) and deletes all tainted source.
   - Proves that rebuilding 100% clean `stage3/c1.c` even across multiple generations (`Gen1 == Gen2` fixed point!) **still backdoors** clean `experiments/login.c` to accept `"thompson"`.
   - Runs **Diverse Double-Compiling (DDC)** using our independent 124-byte-bootstrapped `c0.bin` to immediately catch the SHA-256 mismatch and eradicate the backdoor.
6. **Dual-VM Cross-Verification (`vm.py` & `vm.c`)**:
   - CI runs the entire chain on both pure-Python `vm.py` and ~100× faster native ANSI C `vm.c` and asserts bit-for-bit identical SHA-256 hashes.

## Quick Start

### 1. Run the Full Bootstrap + Stage 4 (`asm1` + RV32IM ELFs)

```bash
# Pure Python (zero compilation needed):
python bootstrap.py

# Or ~100x faster with native C VM (sub-second full bootstrap!):
cc -O2 -Wall -Wextra vm.c -o build/vm
python bootstrap.py --vm ./build/vm
```

### 2. Run the Live Ken Thompson Backdoor + DDC Defense Demo

```bash
python experiments/thompson_ddc.py              # Python VM
python experiments/thompson_ddc.py --vm ./build/vm  # Native C VM (~1s)
```

### 3. Run Generated RISC-V Binaries on Linux / QEMU

```bash
chmod +x build/*.rv32.elf
qemu-riscv32 ./build/primes.rv32.elf
qemu-riscv32 ./build/quicksort.rv32.elf
qemu-riscv32 ./build/struct_switch.rv32.elf
```

## Project Structure

```text
minibootstrap/
├── vm.py                       # BootCPU-32 reference VM (pure Python stdlib)
├── vm.c                        # BootCPU-32 native ANSI C VM (~100x faster)
├── bootstrap.py                # End-to-end bootstrap driver (Stages 0..4 + RV32IM)
├── docs/
│   ├── ISA.md                  # Complete 16-opcode BootCPU-32 specification
│   └── AUDIT.md                # Step-by-step human audit guide
├── tools/
│   ├── disasm.py               # BootCPU-32 disassembler for human auditing
│   └── rv32_check.py           # Lightweight RV32IM ELF32 local verifier
├── stage0/
│   ├── hex0.hex0               # Annotated Stage 0 source (31 instructions)
│   ├── hex0.bin                # The ONLY binary seed in the entire repo (124 B)
│   └── hex1.hex0               # Two-pass labeled hex assembler (written in hex0)
├── stage1/
│   └── asm0.hex1               # Two-pass symbolic assembler with .bss (in hex1)
├── stage2/
│   └── c0.asm                  # Minimal MiniC-0 compiler (in asm0)
├── stage3/
│   └── c1.c                    # Optimizing self-hosting MiniC-2 compiler (in MiniC-0)
├── stage4/
│   ├── asm1.c                  # Self-hosted C assembler (MiniC-2, matches asm0 bit-for-bit)
│   └── boot2rv32.c             # BootCPU-32 -> Linux RISC-V RV32IM ELF32 compiler (MiniC-2)
├── experiments/
│   ├── login.c                 # Clean auth program for Thompson/DDC demo
│   └── thompson_ddc.py         # Live self-replicating backdoor + DDC detection demo
└── examples/
    ├── features_test.c         # MiniC-1 language feature suite
    ├── struct_switch.c         # MiniC-2 struct/enum/switch/local-array suite
    ├── fib.c                   # Iterative & recursive Fibonacci
    ├── primes.c                # Prime generator
    └── quicksort.c             # Recursive Quicksort
```

## License

MIT
