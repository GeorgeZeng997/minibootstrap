# minibootstrap

A minimal, **human-auditable full-source compiler bootstrap ecosystem** — starting exclusively from a **124-byte binary seed (`hex0.bin`)**, bootstrapping an **optimizing self-hosting C compiler (`c1`)** via **two completely independent bootstrap trees (Assembly vs Forth)**, compiling **6 native/WebAssembly/bare-metal targets**, booting a **preemptive multitasking bare-metal RISC-V OS (`MiniOS-RV32`)** with **ZERO GCC/Clang**, running **real C utilities (Lisp, LZ77, JSON)**, and proving **6-way cross-architecture bit-for-bit reproducibility** plus a **live Ken Thompson "Trusting Trust" backdoor & DDC defense experiment**.

## Dual Independent Bootstrap Trees (Cross-Tree DDC Proof)

```text
                         stage0/hex0.bin (124 B, 31 fixed-width insns — ONLY binary in repo)
                                   ┌──────────────────────────────┴──────────────────────────────┐
                                   ▼                                                             ▼
                    [Tree 1: Assembly Route]                                      [Tree 2: Forth Route]
                 stage0/hex1.hex0  (616 B)                                     alt_forth/forth0.hex0 (1.9 KB)
                         │                                                               │
                 stage1/asm0.hex1  (2.7 KB)                                    alt_forth/minic.fth   (Forth)
                         │                                                               │
                 stage2/c0.asm     (7.8 KB)                                              │
                         └──────────────────────────────┬────────────────────────────────┘
                                                        ▼
                                       stage3/c1.c (Optimizing Self-Hosting C)
                                  SHA256(Tree 1 c1_stage3) == SHA256(Tree 2 c1)  ✓
                                                        │
        ┌──────────────┬──────────────┬─────────────────┼────────────────┬────────────────┬──────────────┐
        ▼              ▼              ▼                 ▼                ▼                ▼              ▼
   stage4/asm1.c   boot2pe64.c    boot2x64.c       boot2rv32.c     boot2rv32_bare.c  boot2wasm.c    stage4/c1_x64.c
   Self-hosted C  Windows x64    Linux x86-64     Linux RISC-V     Bare-Metal RISC-V WebAssembly   Direct 3-Addr IR
   assembler      PE32+ (.exe)   static ELF64     RV32IM ELF32     UART0 OS Firmware 1.0 (.wasm)   + Linear-Scan RA
   (== asm0!)     (bare CPU!)    (bare CPU!)      (qemu-riscv32)   (no Linux/SBI!)   (V8/Browser!) (~6x smaller ELF!)
```

## 6-Way Bit-for-Bit Self-Hosting Reproducibility (Verified in CI)

On every push, GitHub Actions verifies that compiling `stage3/c1.c` produces the **exact same SHA-256** across **6 independent execution environments** and **2 independent bootstrap trees**:

1. **Python reference VM** (`vm.py`)
2. **Native ANSI C VM** (`vm.c`)
3. **Native Linux x86-64 ELF64** (`./build/c1.x64.elf < stage3/c1.c | ./build/asm1.x64.elf` — zero VM!)
4. **Native Windows x64 PE32+ `.exe`** (`.\build\c1.exe` + `.\build\asm1.exe` — zero VM!)
5. **Native Linux RISC-V RV32IM ELF32** (`qemu-riscv32 ./build/c1.rv32.elf | qemu-riscv32 ./build/asm1.rv32.elf`)
6. **AOT WebAssembly 1.0 in V8** (`build/c1_stage3.wasm` — 58ms self-compile!) + **Browser Playground** ([docs/index.html](docs/index.html))

## Feature Highlights

- **124-Byte Auditable `hex0` Seed** (65% smaller than `stage0-posix`'s 357-byte x86 `hex0`): 31 fixed-width big-endian instructions on a 16-opcode RISC ISA ([docs/ISA.md](docs/ISA.md)).
- **Optimizing Self-Hosting MiniC-2/C99 Compiler (`stage3/c1.c`)**:
  - Supports `struct` (`.`, `->`, struct arrays, `sizeof`), `union`, `typedef`, `enum`, `switch`/`case`/`default`, function pointers (`callr`), `const`/`static`/`unsigned` qualifiers, local & global arrays, `for`/`while`/`break`/`continue`, `+=..^=`, `++/--`, `#define`, `~`, `?:`.
  - Peephole optimizer (push-load-pop elimination, compare+branch fusion, dead tail-jump removal) + `.bss` separation + immediate ALU/strength reduction → **-28.3% binary shrinkage** from `c1_stage1` to `c1_stage2`.
- **Direct 3-Address IR + Register Allocation Native Compiler (`stage4/c1_x64.c`)**: Compiles C directly through TAC IR, constant folding, strength reduction, and linear-scan register allocation (`rbx`, `r12..r15`) to compact Linux x86-64 ELF64 (**1,427 B** for `primes`, ~6× smaller than translated code!).
- **Parallel Independent Forth Bootstrap Tree (`alt_forth/`)**: `hex0 → forth0 → minic.fth → c1` bypasses `hex1`, `asm0`, and `c0`, proving bit-for-bit identical `c1_stage3.bin` output with far fewer pre-`c1` TCB lines.
- **Bare-Metal Multitasking RISC-V OS (`MiniOS-RV32`: `stage4/boot2rv32_bare.c` + `examples/minios.c` + `examples/bare_os.c`)**:
  - Compiled 100% by our 124B-bootstrapped `c1 -> asm1 -> boot2rv32_bare` chain (ZERO GCC/Clang!) and booted directly on `qemu-system-riscv32 -machine virt -bios none -nographic` (NO Linux, NO OpenSBI, NO libc!).
  - Full M-mode trap handler (`mtvec`/`mscratch`/`mepc`/`mcause`/`misa`), real CLINT hardware timer interrupts (`mtime`/`mtimecmp`, `mcause=0x80000007`), and real RISC-V `ecall` syscalls (`mcause=11`).
  - Includes a **4-task preemptive round-robin scheduler** (`sched`, `ps`), **256 KiB page frame allocator** (`mem`), **MiniFS** in-memory filesystem (`ls`, `cat`, `write`, `rm`), embedded **MiniLisp** interpreter (`lisp`), embedded **MiniC bytecode compiler & stack VM** (`cc`), and interactive **NS16550A UART0 shell** with clean SiFive Test Finisher (`0x5555`) shutdown.
  - Verified both on real `qemu-system-riscv32` in CI and locally via our pure-Python RV32IM hardware simulator (`tools/rv32_bare_check.py`).
- **Real Single-File C Programs**: [lisp.c](examples/lisp.c) (recursive Lisp with lexical closures), [lz77.c](examples/lz77.c) (lossless LZ77 compressor), [json.c](examples/json.c) (recursive JSON parser + function-pointer visitor), [quicksort.c](examples/quicksort.c), [primes.c](examples/primes.c).
- **Live Ken Thompson "Trusting Trust" + DDC Experiment (`experiments/thompson_ddc.py`)**: Real self-replicating assembly quine Trojan that passes ordinary 3-stage bootstrap yet backdoors clean `experiments/login.c`, caught and eradicated via DDC.
- **Interactive Browser Playground (`docs/index.html`)**: Run the entire 124B bootstrap chain and compile/run MiniC-2 & MiniLisp to WebAssembly live in your browser (GitHub Pages ready).

## Quick Start

```bash
# 1. Full bootstrap + Stage 4 native targets (pure Python or native C VM):
python bootstrap.py
# Or ~100x faster with native C VM:
cc -O2 -Wall -Wextra vm.c -o build/vm && python bootstrap.py --vm ./build/vm

# 2. Cross-Tree Forth DDC Proof (Assembly tree vs Forth tree):
python alt_forth/compare_trees.py --vm ./build/vm

# 3. Live Ken Thompson Backdoor + DDC Defense Demo:
python experiments/thompson_ddc.py --vm ./build/vm

# 4. Boot Bare-Metal RISC-V OSes on QEMU (NO Linux, NO OpenSBI, ZERO GCC!):
qemu-system-riscv32 -machine virt -bios none -nographic -kernel build/bare_os.bare.elf
qemu-system-riscv32 -machine virt -bios none -nographic -kernel build/minios.bare.elf
# Or test locally without QEMU using our bare-metal RV32IM hardware simulator:
python tools/rv32_bare_check.py build/minios.bare.elf --stats --input "uname\nsched\nmem\nlisp\ncc /src/hello.mc\nhalt\n"

# 5. Open Interactive Browser Playground:
# Open docs/index.html directly in any browser (zero build step, zero server needed!)
```

## License

MIT
