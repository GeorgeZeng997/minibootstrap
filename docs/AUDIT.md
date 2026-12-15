# Human Audit Guide for `minibootstrap`

The entire security property of a full-source bootstrap chain rests on a single question:

> **Can a human verify, from scratch and without trusting any pre-existing binary, that the final self-hosting C compiler (`c1_stage3.bin`) comes strictly from the readable source files in this repository?**

## 1. Auditing the Only Binary Seed (`stage0/hex0.bin` — 144 bytes)

`stage0/hex0.bin` is the **only** binary file committed to this repository. Everything else is plain text built exclusively inside `vm.py`.

1. Read `vm.py` (~150 lines of standard-library Python) and verify it implements the 16-opcode spec in [ISA.md](ISA.md) with no hidden backdoors.
2. Disassemble `stage0/hex0.bin` (36 instructions):
   ```bash
   python tools/disasm.py stage0/hex0.bin
   ```
3. Compare every single 4-byte word against `stage0/hex0.hex0` and the opcode table in `docs/ISA.md`.
   - `0x00`–`0x1C`: Loads 8 ASCII constants (`'#'`, `'\n'`, `'0'`, `':'`, `'A'`, `'G'`, `'a'`, `'g'`).
   - `0x20`–`0x38`: Reads bytes from `stdin`, halts on EOF, skips `#...\n` comments.
   - `0x3C`–`0x68`: Maps `'0'..'9'`, `'A'..'F'`, `'a'..'f'` to `0..15`, ignores everything else.
   - `0x6C`–`0x88`: Packs pairs of nibbles into bytes and writes them to `stdout`.
   - `0x8C`: `halt r0`.
4. Confirm self-reproduction:
   ```bash
   python vm.py stage0/hex0.bin < stage0/hex0.hex0 > build/hex0_check.bin
   ```
   `build/hex0_check.bin` must match `stage0/hex0.bin` bit-for-bit (`sha256: 850573a73015e58d00cdd6dfcbc4d28a1eac7b2b944d8bb44927ace2dedc8651`).

## 2. Auditing the Rest of the Chain

Every higher stage is plain-text source compiled strictly by the previous stage:

| Stage | Source File | Compiled By | Purpose |
| :--- | :--- | :--- | :--- |
| `0.5` | `stage0/hex1.hex0` | `hex0.bin` | Adds two-pass arbitrary-length labels (`:`, `@`, `^`, `_`, `$`) |
| `1.0` | `stage1/asm0.hex1` | `hex1.bin` | Full symbolic two-pass assembler with hash symbol table |
| `2.0` | `stage2/c0.asm` | `asm0.bin` | Minimal C-subset compiler (MiniC-0) |
| `3.x` | `stage3/c1.c` | `c0.bin` → `c1_s1` → `c1_s2` | Self-hosting optimizing MiniC-1 compiler |

## 3. Verifying the 3-Stage Fixed Point

Run `python bootstrap.py` and verify:
- `c1_stage1.bin != c1_stage2.bin` (because `c1` emits tighter 1-instruction `ldi` constants and exact local stack frames than `c0`).
- `SHA256(c1_stage2.asm) == SHA256(c1_stage3.asm)`
- `SHA256(c1_stage2.bin) == SHA256(c1_stage3.bin)`

Bit-for-bit equality between Stage 2 and Stage 3 proves `c1` has reached a deterministic fixed point completely independent of `c0`'s code generation.
