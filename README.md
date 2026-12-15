# minibootstrap

A minimal, **human-auditable full-source compiler bootstrap chain** — from a **144-byte binary seed (`hex0`)** all the way to a **self-hosting C compiler (`c1`)** verified via **3-Stage Fixed-Point Bootstrap (`SHA256(stage2) == SHA256(stage3)`)**, running completely zero-dependency inside a transparent 16-opcode virtual CPU (`BootCPU-32`).

## Why?

Real-world full-source bootstrap chains (such as `stage0-posix` → `GNU Mes` → `TinyCC` → `GCC 2.95/4.6/4.7` → modern `GCC`) solve Ken Thompson's *Trusting Trust* problem, but carry decades of historical baggage (ELF headers, x86 CISC quirks, slow Scheme interpreters, autotools, glibc, and multi-million-line legacy GCC stepping stones).

`minibootstrap` distills the entire concept into a **clean, auditable, sub-minute prototype** where a single human can read and verify **every single line of every single stage**:

```text
Stage 0   : stage0/hex0.bin (144 B, 36 fixed-width instructions)
              ├─ Self-verifies: hex0(hex0.hex0) == hex0.bin
              └─ Builds Stage 0.5: hex1 (616 B, arbitrary-length labels :, @, ^, _, $)
Stage 1   : stage1/asm0.hex1 -> asm0.bin (2.7 KB)
              └─ Full two-pass symbolic assembler with 256-bucket hash symbol table
Stage 2   : stage2/c0.asm    -> c0.bin   (7.8 KB)
              └─ Minimal C compiler (MiniC-0) written purely in asm0 assembly
Stage 3   : stage3/c1.c      -> Self-hosting MiniC-1 compiler
              ├─ Pass 1: c0(c1.c)        -> c1_stage1 (naive codegen from c0)
              ├─ Pass 2: c1_stage1(c1.c) -> c1_stage2 (optimized: ldi + exact frames)
              ├─ Pass 3: c1_stage2(c1.c) -> c1_stage3
              └─ Fixed Point Check: SHA256(c1_stage2) == SHA256(c1_stage3) ✓
```

## Key Optimizations Over Classic `stage0-posix` / GCC Chains

1. **144-byte `hex0` (vs 357-byte Linux x86 `hex0`)**:
   - Eliminates executable file header noise (ELF/PE) and `argc/argv`/`open/close` syscalls by treating every stage as a deterministic `stdin → stdout` filter.
   - Runs on a fixed-width, big-endian 16-opcode RISC ISA ([docs/ISA.md](docs/ISA.md)) so hex instructions read left-to-right (`OP DR IMM16`) and can be audited in 2 minutes.
2. **No interpreted Scheme bottleneck (`GNU Mes`) & no legacy stepping-stone GCCs**:
   - Goes directly `hex0 → hex1 → asm0 → c0 (in assembly) → c1 (self-hosting C)`.
3. **Genuine Stage 1 → Stage 2 → Stage 3 Upgrade**:
   - `c0` always emits 2-instruction `li32` constants and fixed 256-byte stack frames.
   - `c1` upgrades the language (`for`, `break`, `continue`, `+=/-=/*=/%=`, `++/--`, `#define`, `~`, `?:`, global initializers, line-numbered errors) **and** optimizes codegen (1-instruction `ldi` for 16-bit signed constants + exact per-function stack frame sizing).
   - As a result, `c1_stage1 != c1_stage2` (smaller binary!), while `c1_stage2 == c1_stage3` bit-for-bit.

## Quick Start

Requires only **Python 3.10+** (standard library only — `vm.py` is purely the virtual CPU; Python never compiles or generates any stage artifact).

```bash
python bootstrap.py
```

### Verified Output (Deterministic Hashes)

```text
  Stage                        |      Size | SHA-256 (prefix) |         VM Steps
  0.0 hex0 -> hex0 (self)      |     144 B | 850573a73015e58d |       9231 steps
  0.5 hex0 -> hex1             |     616 B | f90b1ea5310931f9 |      36020 steps
  1.0 hex1 -> asm0             |    2704 B | 0fdd3d852c38d6dc |     743547 steps
  2.0 asm0 -> c0               |    7851 B | 1687684385d3e0cb |    2849431 steps
  3.1b asm0 -> c1_stage1.bin   |  210528 B | 541cfc5694c87a51 |   17069229 steps
  3.2b asm0 -> c1_stage2.bin   |  207872 B | c7bce181adda8974 |   16680272 steps
  3.3b asm0 -> c1_stage3.bin   |  207872 B | c7bce181adda8974 |   16680272 steps

  [OK] Stage 0 self-reproduction : 850573a73015e58d00cdd6dfcbc4d28a1eac7b2b944d8bb44927ace2dedc8651
  [OK] Stage 1 -> Stage 2 shrink : 210528 B -> 207872 B (-2656 B, -1.72M steps on self-compile)
  [OK] 3-Stage Fixed Point (2==3): c7bce181adda8974ac6a5a9db70263536bbafa6d1c4282892344f4aaf3cfe412
```

### Inspect / Audit Any Binary

```bash
python tools/disasm.py stage0/hex0.bin
```

### Run Any Compiled Binary Manually

```bash
python vm.py build/c1_stage3.bin < examples/primes.c > build/primes.asm
python vm.py build/asm0.bin      < build/primes.asm  > build/primes.bin
python vm.py build/primes.bin --stats
```

## Project Structure

```text
minibootstrap/
├── vm.py                   # BootCPU-32 virtual machine (~150 lines of core logic)
├── bootstrap.py            # End-to-end bootstrap driver & 3-stage verifier
├── docs/
│   └── ISA.md              # Complete 16-opcode BootCPU-32 specification
├── tools/
│   └── disasm.py           # Disassembler for human auditing (not used in bootstrap)
├── stage0/
│   ├── hex0.hex0           # Annotated Stage 0 source (36 instructions)
│   ├── hex0.bin            # The ONLY binary seed in the entire repo (144 bytes)
│   └── hex1.hex0           # Two-pass labeled hex assembler (written in hex0)
├── stage1/
│   └── asm0.hex1           # Full two-pass symbolic assembler (written in hex1)
├── stage2/
│   └── c0.asm              # Minimal MiniC-0 compiler (written in asm0)
├── stage3/
│   └── c1.c                # Self-hosting MiniC-1 compiler (written in MiniC-0)
└── examples/
    ├── features_test.c     # MiniC-1 language feature suite
    ├── primes.c            # Prime generator (for, continue, #define, ++)
    └── quicksort.c         # Recursive Quicksort
```

## License

MIT
