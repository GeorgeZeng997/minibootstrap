# Human Audit Guide for `minibootstrap`

The entire security property of a full-source bootstrap chain rests on a single question:

> **Can a human verify, from scratch and without trusting any pre-existing binary, that the final self-hosting C compiler (`c1_stage3.bin`) comes strictly from the readable source files in this repository?**

## 1. Auditing the Only Binary Seed (`stage0/hex0.bin` — 124 bytes)

`stage0/hex0.bin` is the **only** binary file committed to this repository (31 instructions, 124 bytes). Everything else is plain text built exclusively inside `vm.py` or `vm.c`.

1. Read `vm.py` (~150 lines of standard-library Python) or `vm.c` (~150 lines of ANSI C) and verify it implements the 16-opcode spec in [ISA.md](ISA.md) with no hidden backdoors.
2. Disassemble `stage0/hex0.bin` (31 instructions):
   ```bash
   python tools/disasm.py stage0/hex0.bin
   ```
3. Compare every single 4-byte word against `stage0/hex0.hex0` and `docs/ISA.md`:
   - `0x00`–`0x14`: Loads 6 ASCII constants (`'#'`, `'\n'`, `'0'`, `':'`, `'a'`, `'g'`).
   - `0x18`–`0x30`: Reads bytes from `stdin`, halts on EOF, skips `#...\n` comments.
   - `0x34`–`0x54`: Folds `'A'..'F'` to `'a'..'f'` via `ori r1, r1, 0x20` (leaving `'0'..'9'` unchanged), maps digits to `0..15`, ignores everything else.
   - `0x58`–`0x74`: Packs pairs of nibbles into bytes and writes them to `stdout`.
   - `0x78`: `halt r0`.
4. Confirm self-reproduction:
   ```bash
   python vm.py stage0/hex0.bin < stage0/hex0.hex0 > build/hex0_check.bin
   ```
   `build/hex0_check.bin` must match `stage0/hex0.bin` bit-for-bit (`sha256: 678fdc171a35c36faf8073773ab14ed1023ea02a65d7e46538405cf83d243266`).

## 2. Auditing the Rest of the Chain

Every higher stage is plain-text source compiled strictly by the previous stage:

| Stage | Source File | Compiled By | Purpose |
| :--- | :--- | :--- | :--- |
| `0.5` | `stage0/hex1.hex0` | `hex0.bin` | Two-pass arbitrary-length labels (`:`, `@`, `^`, `_`, `$`) |
| `1.0` | `stage1/asm0.hex1` | `hex1.bin` | Full symbolic two-pass assembler with hash symbol table and `.bss` |
| `2.0` | `stage2/c0.asm` | `asm0.bin` | Minimal C-subset compiler (MiniC-0) |
| `3.x` | `stage3/c1.c` | `c0.bin` → `c1_s1` → `c1_s2` | Self-hosting optimizing MiniC-1 compiler |

## 3. Verifying the 3-Stage Fixed Point & Dual-VM Independence

Run both VMs and compare hashes:

```bash
python bootstrap.py
cc -O2 vm.c -o build/vm
python bootstrap.py --vm ./build/vm
```

Verify:
- `c1_stage1.bin != c1_stage2.bin` (because `c1` optimizes constants, immediate ALU/comparisons, power-of-2 shifts, and exact stack frames).
- `SHA256(c1_stage2.asm) == SHA256(c1_stage3.asm)` and `SHA256(c1_stage2.bin) == SHA256(c1_stage3.bin)`.
- Both `vm.py` and `vm.c` produce identical SHA-256 digests at every stage.
