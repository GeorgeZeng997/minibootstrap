# BootCPU-32 ISA Specification

BootCPU-32 is a minimal, fixed-width 32-bit big-endian RISC virtual CPU designed for **human-auditable compiler bootstrapping**.

## Machine Model

- **Memory**: 1 MiB flat byte-addressed RAM (`0x000000` – `0x0FFFFF`), big-endian for both instructions and 32-bit words.
- **Registers**: 16 × 32-bit registers `r0`–`r15`.
  - `r0` is hardwired to `0` (writes are ignored).
  - `r1` is the accumulator / return value (software convention).
  - `r13` is the frame pointer `fp` (software convention).
  - `r14` is the link register `lr` (written by `call`).
  - `r15` is the stack pointer `sp` (initialized by the VM to `0x000F0000`).
- **Execution**: Program image is loaded at address `0x000000`, execution begins at `pc = 0x000000`.

## Instruction Encoding

Every instruction is **4 bytes (32 bits), big-endian**, making hex dumps directly human-readable from left to right:

```text
+-----------+-------+-------+-------------------+
|  Byte 0   | Byte1 | Byte1 |   Byte 2..3       |
|  op (8b)  | rd(4) | rs(4) |   imm16 (16b)     |
+-----------+-------+-------+-------------------+
```

For `ALU` (`op = 0x01`), `Byte 2 = rt` (low 4 bits) and `Byte 3 = func` (8 bits).

## Complete Opcode Table (16 Opcodes)

| Op | Name | Semantics |
| :--- | :--- | :--- |
| `0x00` | `SYS` | `imm=0`: `halt(rs)`; `imm=1`: `rd = getc()`; `imm=2`: `putc(rs)`; `imm=3`: `puterr(rs)` |
| `0x01` | `ALU` | `rd = rs OP rt` (see ALU table below) |
| `0x02` | `ADDI` | `rd = rs + sext(imm16)` (`rs=0` is `ldi`; `imm=0` is `mov`) |
| `0x03` | `LUI` | `rd = (imm16 << 16) \| (rs & 0xFFFF)` |
| `0x04` | `ORI` | `rd = rs \| zext(imm16)` |
| `0x05` | `ANDI` | `rd = rs & zext(imm16)` |
| `0x06` | `SHLI` | `rd = rs << (imm16 & 31)` |
| `0x07` | `SHRI` | `rd = rs >>> (imm16 & 31)` (logical right shift) |
| `0x08` | `LDW` | `rd = mem32[rs + sext(imm16)]` |
| `0x09` | `STW` | `mem32[rs + sext(imm16)] = rd` |
| `0x0A` | `LDB` | `rd = mem8[rs + sext(imm16)]` (zero-extended) |
| `0x0B` | `STB` | `mem8[rs + sext(imm16)] = rd & 0xFF` |
| `0x0C` | `BEQ` | if `rd == rs`: `pc += sext(imm16) * 4` |
| `0x0D` | `BNE` | if `rd != rs`: `pc += sext(imm16) * 4` |
| `0x0E` | `BLT` | if `s32(rd) < s32(rs)`: `pc += sext(imm16) * 4` |
| `0x0F` | `JAL/JALR` | if `rs == 0`: `rd = pc; pc += sext(imm16) * 4`; else: `t = rs + sext(imm16); rd = pc; pc = t` |

### ALU Function Codes (`op = 0x01`)

| Func | Mnemonic | Operation |
| :--- | :--- | :--- |
| `0x00` | `add` | `rs + rt` |
| `0x01` | `sub` | `rs - rt` |
| `0x02` | `mul` | `s32(rs) * s32(rt)` |
| `0x03` | `div` | `s32(rs) / s32(rt)` (C99 truncate toward zero) |
| `0x04` | `mod` | `s32(rs) % s32(rt)` (C99 remainder) |
| `0x05` | `and` | `rs & rt` |
| `0x06` | `or` | `rs \| rt` |
| `0x07` | `xor` | `rs ^ rt` |
| `0x08` | `shl` | `rs << (rt & 31)` |
| `0x09` | `shr` | `rs >>> (rt & 31)` (logical) |
| `0x0A` | `sar` | `s32(rs) >> (rt & 31)` (arithmetic) |
| `0x0B` | `eq` | `rs == rt ? 1 : 0` |
| `0x0C` | `ne` | `rs != rt ? 1 : 0` |
| `0x0D` | `lt` | `s32(rs) < s32(rt) ? 1 : 0` |
| `0x0E` | `le` | `s32(rs) <= s32(rt) ? 1 : 0` |
| `0x0F` | `gt` | `s32(rs) > s32(rt) ? 1 : 0` |
| `0x10` | `ge` | `s32(rs) >= s32(rt) ? 1 : 0` |
