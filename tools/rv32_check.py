#!/usr/bin/env python3
"""
Minimal RV32IM Linux ELF32 verifier (audit/test helper for stage4/boot2rv32.c).
Allows verifying generated Linux RISC-V ELF32 executables locally even without QEMU.
"""

import struct
import sys

MASK32 = 0xFFFFFFFF


def s32(v: int) -> int:
    v &= MASK32
    return v - 0x100000000 if v >= 0x80000000 else v


def sext(v: int, bits: int) -> int:
    sign = 1 << (bits - 1)
    return (v & (sign - 1)) - (v & sign)


def run_rv32_elf(elf: bytes, stdin_bytes: bytes = b"", max_steps: int = 50_000_000):
    magic, ei_class, ei_data, e_type, e_mach, e_entry, e_phoff, e_phentsize, e_phnum = struct.unpack_from(
        "<4sBB10xHH4xII8xHH", elf, 0
    )
    assert magic == b"\x7fELF" and ei_class == 1 and ei_data == 1, "Not ELF32 LE"
    assert e_type == 2 and e_mach == 243, f"Not RISC-V ET_EXEC (type={e_type}, mach={e_mach})"

    # Load PT_LOAD segments into a flat 3 MiB address space
    mem = bytearray(0x00300000)
    for i in range(e_phnum):
        p_type, p_off, p_vaddr, _p_paddr, p_filesz, p_memsz, _p_flags, _p_align = struct.unpack_from(
            "<IIIIIIII", elf, e_phoff + i * e_phentsize
        )
        if p_type == 1:
            mem[p_vaddr : p_vaddr + p_filesz] = elf[p_off : p_off + p_filesz]

    regs = [0] * 32
    regs[2] = 0x002F0000  # host Linux sp
    pc = e_entry
    in_pos = 0
    out_buf = bytearray()
    err_buf = bytearray()

    unpack_u32 = struct.Struct("<I").unpack_from
    pack_u32 = struct.Struct("<I").pack_into

    for step in range(max_steps):
        insn = unpack_u32(mem, pc)[0]
        next_pc = (pc + 4) & MASK32
        op = insn & 0x7F
        rd = (insn >> 7) & 0x1F
        f3 = (insn >> 12) & 0x7
        rs1 = (insn >> 15) & 0x1F
        rs2 = (insn >> 20) & 0x1F
        f7 = (insn >> 25) & 0x7F

        if op == 0x37:  # LUI
            if rd:
                regs[rd] = insn & 0xFFFFF000
        elif op == 0x6F:  # JAL
            imm = (
                (((insn >> 31) & 1) << 20)
                | (((insn >> 12) & 0xFF) << 12)
                | (((insn >> 20) & 1) << 11)
                | (((insn >> 21) & 0x3FF) << 1)
            )
            off = sext(imm, 21)
            if rd:
                regs[rd] = next_pc
            next_pc = (pc + off) & MASK32
        elif op == 0x67:  # JALR
            off = sext(insn >> 20, 12)
            target = (regs[rs1] + off) & ~1 & MASK32
            if rd:
                regs[rd] = next_pc
            next_pc = target
        elif op == 0x63:  # BRANCH
            imm = (
                (((insn >> 31) & 1) << 12)
                | (((insn >> 7) & 1) << 11)
                | (((insn >> 25) & 0x3F) << 5)
                | (((insn >> 8) & 0xF) << 1)
            )
            off = sext(imm, 13)
            a, b = regs[rs1], regs[rs2]
            take = (
                (f3 == 0 and a == b)
                or (f3 == 1 and a != b)
                or (f3 == 4 and s32(a) < s32(b))
                or (f3 == 5 and s32(a) >= s32(b))
            )
            if take:
                next_pc = (pc + off) & MASK32
        elif op == 0x03:  # LOAD
            addr = (regs[rs1] + sext(insn >> 20, 12)) & MASK32
            if f3 == 4:  # lbu
                val = mem[addr]
            elif f3 == 2:  # lw
                val = unpack_u32(mem, addr)[0]
            else:
                raise RuntimeError(f"Unsupported LOAD f3={f3}")
            if rd:
                regs[rd] = val
        elif op == 0x23:  # STORE
            imm = (((insn >> 25) & 0x7F) << 5) | ((insn >> 7) & 0x1F)
            addr = (regs[rs1] + sext(imm, 12)) & MASK32
            if f3 == 0:  # sb
                mem[addr] = regs[rs2] & 0xFF
            elif f3 == 2:  # sw
                pack_u32(mem, addr, regs[rs2])
            else:
                raise RuntimeError(f"Unsupported STORE f3={f3}")
        elif op == 0x13:  # OP-IMM
            imm = sext(insn >> 20, 12)
            sh = (insn >> 20) & 0x1F
            a = regs[rs1]
            if f3 == 0: res = (a + imm) & MASK32
            elif f3 == 1: res = (a << sh) & MASK32
            elif f3 == 3: res = 1 if a < (imm & MASK32) else 0
            elif f3 == 4: res = a ^ (imm & MASK32)
            elif f3 == 5: res = (s32(a) >> sh) & MASK32 if (f7 & 0x20) else (a >> sh)
            elif f3 == 6: res = a | (imm & MASK32)
            elif f3 == 7: res = a & (imm & MASK32)
            else: raise RuntimeError(f"Unsupported OP-IMM f3={f3}")
            if rd:
                regs[rd] = res
        elif op == 0x33:  # OP (RV32IM)
            a, b = regs[rs1], regs[rs2]
            sa, sb = s32(a), s32(b)
            if f7 == 0x01:  # M-extension
                if f3 == 0: res = (sa * sb) & MASK32
                elif f3 == 4: res = int(sa / sb) & MASK32
                elif f3 == 6: q = int(sa / sb); res = (sa - q * sb) & MASK32
                else: raise RuntimeError(f"Unsupported M-ext f3={f3}")
            else:
                if f3 == 0: res = (a - b) & MASK32 if f7 == 0x20 else (a + b) & MASK32
                elif f3 == 1: res = (a << (b & 31)) & MASK32
                elif f3 == 2: res = 1 if sa < sb else 0
                elif f3 == 3: res = 1 if a < b else 0
                elif f3 == 4: res = a ^ b
                elif f3 == 5: res = (sa >> (b & 31)) & MASK32 if f7 == 0x20 else (a >> (b & 31))
                elif f3 == 6: res = a | b
                elif f3 == 7: res = a & b
                else: raise RuntimeError(f"Unsupported OP f3={f3}")
            if rd:
                regs[rd] = res
        elif op == 0x73:  # ECALL (Linux RV32 ABI)
            sysno = regs[17]
            if sysno == 93:  # exit
                return s32(regs[10]), bytes(out_buf), bytes(err_buf), step + 1
            elif sysno == 63:  # read(fd, buf, count)
                buf_addr, cnt = regs[11], regs[12]
                n = min(cnt, len(stdin_bytes) - in_pos)
                if n > 0:
                    mem[buf_addr : buf_addr + n] = stdin_bytes[in_pos : in_pos + n]
                    in_pos += n
                regs[10] = n
            elif sysno == 64:  # write(fd, buf, count)
                fd, buf_addr, cnt = regs[10], regs[11], regs[12]
                chunk = bytes(mem[buf_addr : buf_addr + cnt])
                if fd == 1: out_buf.extend(chunk)
                elif fd == 2: err_buf.extend(chunk)
                regs[10] = cnt
            else:
                raise RuntimeError(f"Unknown Linux RV32 syscall {sysno}")
        else:
            raise RuntimeError(f"Unknown RV32 opcode 0x{op:02X} insn=0x{insn:08X} at pc=0x{pc:08X}")

        pc = next_pc

    raise RuntimeError("RV32 verifier exceeded max_steps")


def main():
    if len(sys.argv) < 2:
        print("Usage: rv32_check.py <prog.rv32.elf>")
        sys.exit(2)
    with open(sys.argv[1], "rb") as f:
        elf = f.read()
    code, out, err, steps = run_rv32_elf(elf, sys.stdin.buffer.read())
    sys.stdout.buffer.write(out)
    sys.stderr.buffer.write(err)
    sys.exit(code)


if __name__ == "__main__":
    main()
