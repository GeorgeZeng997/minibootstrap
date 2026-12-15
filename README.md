# minibootstrap

A minimal, **human-auditable full-source compiler bootstrap chain** — from a **124-byte binary seed (`hex0`)** all the way to an **optimizing self-hosting C compiler (`c1`)** verified via **3-Stage Fixed-Point Bootstrap (`SHA256(stage2) == SHA256(stage3)`)**, running completely zero-dependency inside a transparent 16-opcode virtual CPU (`BootCPU-32`, implemented identically in both `vm.py` and native `vm.c`).

## Why?

Real-world full-source bootstrap chains (such as `stage0-posix` → `GNU Mes` → `TinyCC` → `GCC 2.95/4.6/4.7` → modern `GCC`) solve Ken Thompson's *Trusting Trust* problem, but carry decades of historical baggage (ELF headers, x86 CISC quirks, slow Scheme interpreters, autotools, glibc, and multi-million-line legacy GCC stepping stones).

`minibootstrap` distills the entire concept into a **clean, auditable, fast prototype** where a single human can read and verify **every single line of every single stage**:

```text
Stage 0   : stage0/hex0.bin (124 B, 31 fixed-width instructions)
              ├─ Self-verifies: hex0(hex0.hex0) == hex0.bin
              └─ Builds Stage 0.5: hex1 (616 B, arbitrary-length labels :, @, ^, _, $)
Stage 1   : stage1/asm0.hex1 -> asm0.bin (2.7 KB)
              └─ Two-pass symbolic assembler with 256-bucket hash table & .bss section
Stage 2   : stage2/c0.asm    -> c0.bin   (7.8 KB)
              └─ Minimal C compiler (MiniC-0) written purely in asm0 assembly
Stage 3   : stage3/c1.c      -> Optimizing self-hosting MiniC-1 compiler
              ├─ Pass 1: c0(c1.c)        -> c1_stage1 (45.2 KB, naive codegen from c0)
              ├─ Pass 2: c1_stage1(c1.c) -> c1_stage2 (34.0 KB, -24.8% codegen shrinkage!)
              ├─ Pass 3: c1_stage2(c1.c) -> c1_stage3 (34.0 KB)
              └─ Fixed Point Check: SHA256(c1_stage2) == SHA256(c1_stage3) ✓
```

## Key Optimizations Over Classic `stage0-posix` / GCC Chains

1. **124-byte `hex0` (65% smaller than 357-byte Linux x86 `hex0`)**:
   - Eliminates executable file header noise (ELF/PE) and `argc/argv`/`open/close` syscalls by treating every stage as a deterministic `stdin → stdout` filter.
   - Uses `ori r1, r1, 0x20` ASCII case-folding to unify `'A'-'F'` and `'a'-'f'` without affecting `'0'-'9'`, fitting the entire seed into **31 fixed-width instructions**.
   - Runs on a big-endian 16-opcode RISC ISA ([docs/ISA.md](docs/ISA.md)) so hex instructions read left-to-right (`OP DR IMM16`).
2. **Real `.text` / `.rodata` / `.data` / `.bss` Section Separation**:
   - `asm0` supports `.bss <n>` so zero-initialized global arrays consume **0 bytes on disk**, cutting `c1`'s binary size from `208 KB` down to `34 KB` (-83.6%).
3. **Genuine Optimizing Self-Hosting Compiler (`c1`)**:
   - Language upgrades over `c0`: `for`, `break`, `continue`, `+=/-=/*=/%=`/`&=|^=`, prefix/postfix `++/--`, `#define`, `~`, `?:`, global initializers, and line-numbered diagnostics.
   - Codegen optimizations: 1-instruction `ldi` constants, exact per-function stack frame sizing, unary constant folding (`-`, `!`, `~`), immediate ALU/shift/bitwise (`addi`, `andi`, `ori`, `shli`), power-of-2 multiplication strength reduction (`* 2..32` → `shli`), and stack-free immediate comparisons (`ldi r2` + cmp, or direct `r0` compare).
   - Self-compiling `c1.c` shrinks `c1_stage1 → c1_stage2` by **-24.8% in binary size** and **-27.0% in executed VM instructions** (`25.96M → 18.95M` steps).
4. **Dual-VM Cross-Verification (`vm.py` & `vm.c`)**:
   - Includes a zero-dependency ~150-line ANSI C VM (`vm.c`, ~100× faster than Python). CI runs the entire chain on **both** `vm.py` and `vm.c` and verifies identical SHA-256 digests.

## Quick Start

### Using Python (zero compilation needed)

```bash
python bootstrap.py
```

### Using Native C VM (~100× faster, sub-second full bootstrap)

```bash
cc -O2 -Wall -Wextra vm.c -o build/vm
python bootstrap.py --vm ./build/vm
```

### Verified Output (Deterministic Hashes)

```text
  Stage                        |      Size | SHA-256 (prefix) |         VM Steps
  0.0 hex0 -> hex0 (self)      |     124 B | 678fdc171a35c36f |       9326 steps
  0.5 hex0 -> hex1             |     616 B | f90b1ea5310931f9 |      37834 steps
  1.0 hex1 -> asm0             |    2741 B | 74d8bbcb63b9e159 |     759205 steps
  2.0 asm0 -> c0               |    7846 B | 6e120ee910fe0a58 |    2852698 steps
  3.1b asm0 -> c1_stage1.bin   |   45256 B | a7f34f0ae3e40687 |   16322970 steps
  3.2b asm0 -> c1_stage2.bin   |   34052 B | df90270f0e967e39 |   12663329 steps
  3.3b asm0 -> c1_stage3.bin   |   34052 B | df90270f0e967e39 |   12663329 steps

  [OK] Stage 0 self-reproduction : 678fdc171a35c36faf8073773ab14ed1023ea02a65d7e46538405cf83d243266
  [OK] Stage 1 -> Stage 2 shrink : 45256 B -> 34052 B (-11204 B / -24.8%)
  [OK] 3-Stage Fixed Point (2==3): df90270f0e967e397c3e29a6cc58c2e2a982656d12148abcdcec4fe4620857c3
```

### Inspect / Audit Any Binary

```bash
python tools/disasm.py stage0/hex0.bin
```

## Project Structure

```text
minibootstrap/
├── vm.py                   # BootCPU-32 reference VM (pure Python stdlib)
├── vm.c                    # BootCPU-32 native ANSI C VM (~100x faster)
├── bootstrap.py            # End-to-end bootstrap driver & 3-stage verifier
├── docs/
│   ├── ISA.md              # Complete 16-opcode BootCPU-32 specification
│   └── AUDIT.md            # Step-by-step human audit guide
├── tools/
│   └── disasm.py           # Disassembler for human auditing (not used in bootstrap)
├── stage0/
│   ├── hex0.hex0           # Annotated Stage 0 source (31 instructions)
│   ├── hex0.bin            # The ONLY binary seed in the entire repo (124 bytes)
│   └── hex1.hex0           # Two-pass labeled hex assembler (written in hex0)
├── stage1/
│   └── asm0.hex1           # Full two-pass symbolic assembler with .bss (written in hex1)
├── stage2/
│   └── c0.asm              # Minimal MiniC-0 compiler (written in asm0)
├── stage3/
│   └── c1.c                # Optimizing self-hosting MiniC-1 compiler (written in MiniC-0)
└── examples/
    ├── features_test.c     # MiniC-1 language feature suite
    ├── fib.c               # Iterative & recursive Fibonacci
    ├── primes.c            # Prime generator (for, continue, #define, ++)
    └── quicksort.c         # Recursive Quicksort
```

## License

MIT
