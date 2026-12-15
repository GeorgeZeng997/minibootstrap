#!/usr/bin/env python3
"""
BootCPU-32: A minimal, transparent, fixed-width 32-bit RISC virtual CPU
designed specifically for human-auditable full-source compiler bootstrapping.

Architecture summary (~100 lines of core execution logic):
  - Memory: 1 MiB flat byte-addressed RAM (big-endian words & instructions)
  - Registers: 16 x 32-bit unsigned registers r0..r15
      r0  = hardwired zero
      r1  = return value / accumulator
      r13 = fp (frame pointer, software convention)
      r14 = lr (link register)
      r15 = sp (stack pointer, initialized to 0x000F0000)
  - Instruction encoding (fixed 32-bit big-endian):
      Byte 0: op   (0x00 .. 0x0F, 16 opcodes total)
      Byte 1: (rd << 4) | rs
      Byte 2..3: imm16 (big-endian; signed for ADDI/LD/ST/Branch/JAL,
                        unsigned for LUI/ORI/ANDI/SHLI/SHRI;
                        for ALU: rt = byte2 & 0xF, func = byte3)
"""

import sys
import struct

MEM_SIZE = 1024 * 1024  # 1 MiB RAM
INIT_SP = 0x000F0000
MASK32 = 0xFFFFFFFF


def s32(v: int) -> int:
    v &= MASK32
    return v - 0x100000000 if v >= 0x80000000 else v


def run_vm(program: bytes, stdin_bytes: bytes = b"", max_steps: int = 2_000_000_000):
    """Execute a BootCPU-32 binary image. Returns (exit_code, stdout_bytes, stderr_bytes, steps)."""
    mem = bytearray(MEM_SIZE)
    if len(program) > INIT_SP:
        raise ValueError(f"Program too large: {len(program)} bytes")
    mem[:len(program)] = program

    regs = [0] * 16
    regs[15] = INIT_SP
    pc = 0

    in_pos = 0
    in_len = len(stdin_bytes)
    out_buf = bytearray()
    err_buf = bytearray()

    unpack_u32 = struct.Struct(">I").unpack_from
    pack_u32 = struct.Struct(">I").pack_into

    steps = 0
    while steps < max_steps:
        if pc < 0 or pc + 4 > MEM_SIZE:
            raise RuntimeError(f"PC out of bounds: 0x{pc:08X} at step {steps}")

        insn = unpack_u32(mem, pc)[0]
        pc += 4
        steps += 1

        op = (insn >> 24) & 0xFF
        rd = (insn >> 20) & 0xF
        rs = (insn >> 16) & 0xF
        imm16 = insn & 0xFFFF
        simm = imm16 - 0x10000 if imm16 >= 0x8000 else imm16

        if op == 0x00:  # SYS
            if imm16 == 0:  # HALT(rs)
                return s32(regs[rs]), bytes(out_buf), bytes(err_buf), steps
            elif imm16 == 1:  # GETC -> rd
                if in_pos < in_len:
                    val = stdin_bytes[in_pos]
                    in_pos += 1
                else:
                    val = MASK32  # -1 on EOF
                if rd:
                    regs[rd] = val
            elif imm16 == 2:  # PUTC(rs)
                out_buf.append(regs[rs] & 0xFF)
            elif imm16 == 3:  # PUTERR(rs)
                err_buf.append(regs[rs] & 0xFF)
            else:
                raise RuntimeError(f"Unknown syscall {imm16} at pc=0x{pc-4:08X}")

        elif op == 0x01:  # ALU rd, rs, rt, func
            rt = (imm16 >> 8) & 0xF
            func = imm16 & 0xFF
            a = regs[rs]
            b = regs[rt]
            if func == 0x00:
                res = (a + b) & MASK32
            elif func == 0x01:
                res = (a - b) & MASK32
            elif func == 0x02:
                res = (s32(a) * s32(b)) & MASK32
            elif func == 0x03:
                sb = s32(b)
                if sb == 0:
                    raise RuntimeError(f"Division by zero at pc=0x{pc-4:08X}")
                sa = s32(a)
                # C99 truncation toward zero
                res = int(sa / sb) & MASK32
            elif func == 0x04:
                sb = s32(b)
                if sb == 0:
                    raise RuntimeError(f"Modulo by zero at pc=0x{pc-4:08X}")
                sa = s32(a)
                q = int(sa / sb)
                res = (sa - q * sb) & MASK32
            elif func == 0x05:
                res = a & b
            elif func == 0x06:
                res = a | b
            elif func == 0x07:
                res = a ^ b
            elif func == 0x08:
                res = (a << (b & 31)) & MASK32
            elif func == 0x09:
                res = a >> (b & 31)
            elif func == 0x0A:
                res = (s32(a) >> (b & 31)) & MASK32
            elif func == 0x0B:
                res = 1 if a == b else 0
            elif func == 0x0C:
                res = 1 if a != b else 0
            elif func == 0x0D:
                res = 1 if s32(a) < s32(b) else 0
            elif func == 0x0E:
                res = 1 if s32(a) <= s32(b) else 0
            elif func == 0x0F:
                res = 1 if s32(a) > s32(b) else 0
            elif func == 0x10:
                res = 1 if s32(a) >= s32(b) else 0
            else:
                raise RuntimeError(f"Unknown ALU func 0x{func:02X} at pc=0x{pc-4:08X}")
            if rd:
                regs[rd] = res

        elif op == 0x02:  # ADDI rd, rs, simm16
            if rd:
                regs[rd] = (regs[rs] + simm) & MASK32

        elif op == 0x03:  # LUI rd, rs, uimm16
            if rd:
                regs[rd] = ((imm16 << 16) | (regs[rs] & 0xFFFF)) & MASK32

        elif op == 0x04:  # ORI rd, rs, uimm16
            if rd:
                regs[rd] = regs[rs] | imm16

        elif op == 0x05:  # ANDI rd, rs, uimm16
            if rd:
                regs[rd] = regs[rs] & imm16

        elif op == 0x06:  # SHLI rd, rs, imm5
            if rd:
                regs[rd] = (regs[rs] << (imm16 & 31)) & MASK32

        elif op == 0x07:  # SHRI rd, rs, imm5
            if rd:
                regs[rd] = regs[rs] >> (imm16 & 31)

        elif op == 0x08:  # LDW rd, rs, simm16
            addr = (regs[rs] + simm) & MASK32
            if rd:
                regs[rd] = unpack_u32(mem, addr)[0]

        elif op == 0x09:  # STW rd, rs, simm16
            addr = (regs[rs] + simm) & MASK32
            pack_u32(mem, addr, regs[rd])

        elif op == 0x0A:  # LDB rd, rs, simm16
            addr = (regs[rs] + simm) & MASK32
            if rd:
                regs[rd] = mem[addr]

        elif op == 0x0B:  # STB rd, rs, simm16
            addr = (regs[rs] + simm) & MASK32
            mem[addr] = regs[rd] & 0xFF

        elif op == 0x0C:  # BEQ rd, rs, simm16
            if regs[rd] == regs[rs]:
                pc = (pc + simm * 4) & MASK32

        elif op == 0x0D:  # BNE rd, rs, simm16
            if regs[rd] != regs[rs]:
                pc = (pc + simm * 4) & MASK32

        elif op == 0x0E:  # BLT rd, rs, simm16
            if s32(regs[rd]) < s32(regs[rs]):
                pc = (pc + simm * 4) & MASK32

        elif op == 0x0F:  # JAL (rs==0) / JALR (rs!=0)
            if rs == 0:
                target = (pc + simm * 4) & MASK32
            else:
                target = (regs[rs] + simm) & MASK32
            if rd:
                regs[rd] = pc
            pc = target

        else:
            raise RuntimeError(f"Unknown opcode 0x{op:02X} at pc=0x{pc-4:08X}")

    raise RuntimeError(f"Exceeded max steps ({max_steps}) at pc=0x{pc:08X}")


def main():
    if len(sys.argv) < 2:
        sys.stderr.write("Usage: vm.py <program.bin> [--stats]\n")
        sys.exit(2)

    prog_path = sys.argv[1]
    show_stats = "--stats" in sys.argv[2:]

    with open(prog_path, "rb") as f:
        program = f.read()

    stdin_bytes = sys.stdin.buffer.read()
    code, out_bytes, err_bytes, steps = run_vm(program, stdin_bytes)

    if out_bytes:
        sys.stdout.buffer.write(out_bytes)
        sys.stdout.buffer.flush()
    if err_bytes:
        sys.stderr.buffer.write(err_bytes)
        sys.stderr.buffer.flush()
    if show_stats:
        sys.stderr.write(f"[vm] exit={code} steps={steps} out={len(out_bytes)}B\n")
    sys.exit(code)


if __name__ == "__main__":
    main()
