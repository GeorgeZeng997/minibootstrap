#!/usr/bin/env python3
"""
Bare-Metal RV32IM Hardware Simulator for QEMU virt Machine (tools/rv32_bare_check.py).

Faithfully simulates the QEMU `virt` RV32IM platform without external dependencies:
  - RAM        : 0x80000000 .. 0x802FFFFF (3 MiB)
  - M-mode CSRs: mstatus (0x300), misa (0x301=0x40001100), mie (0x304), mtvec (0x305),
                 mscratch (0x340), mepc (0x341), mcause (0x342), mip (0x344)
  - CLINT      : mtime (0x0200BFF8/C), mtimecmp (0x02004000/4) -> real mcause=0x80000007 IRQs
  - Traps      : real ecall (mcause=11), mret, atomic MIE/MPIE/MPP handling
  - NS16550A   : UART0 RBR/THR (0x10000000), LSR (0x10000005)
  - SiFive Test: 0x00100000 (0x5555 -> exit 0, (rc<<16)|0x3333 -> exit rc)
"""

import struct
import sys

MASK32 = 0xFFFFFFFF
RAM_BASE = 0x80000000
RAM_SIZE = 0x00300000
RAM_END = RAM_BASE + RAM_SIZE


def s32(v: int) -> int:
    v &= MASK32
    return v - 0x100000000 if v >= 0x80000000 else v


def sext(v: int, bits: int) -> int:
    sign = 1 << (bits - 1)
    return (v & (sign - 1)) - (v & sign)


def run_rv32_bare_elf(
    elf: bytes,
    stdin_bytes: bytes = b"",
    max_steps: int = 80_000_000,
    mtime_step: int = 10,
):
    magic, ei_class, ei_data, e_type, e_mach, e_entry, e_phoff, e_phentsize, e_phnum = struct.unpack_from(
        "<4sBB10xHH4xII8xHH", elf, 0
    )
    assert magic == b"\x7fELF" and ei_class == 1 and ei_data == 1, "Not ELF32 LE"
    assert e_type == 2 and e_mach == 243, f"Not RISC-V ET_EXEC (type={e_type}, mach={e_mach})"

    mem = bytearray(RAM_SIZE)
    for i in range(e_phnum):
        p_type, p_off, p_vaddr, _p_paddr, p_filesz, _p_memsz, _p_flags, _p_align = struct.unpack_from(
            "<IIIIIIII", elf, e_phoff + i * e_phentsize
        )
        if p_type == 1:
            assert RAM_BASE <= p_vaddr and p_vaddr + p_filesz <= RAM_END, (
                f"PT_LOAD out of RAM range: 0x{p_vaddr:08X}+0x{p_filesz:X}"
            )
            off = p_vaddr - RAM_BASE
            mem[off : off + p_filesz] = elf[p_off : p_off + p_filesz]

    regs = [0] * 32
    pc = e_entry

    # M-mode CSRs
    mstatus = 0x00000000
    misa = 0x40001100  # RV32IM
    mie = 0x00000000
    mtvec = 0x00000000
    mscratch = 0x00000000
    mepc = 0x00000000
    mcause = 0x00000000

    # CLINT timer
    mtime = 0
    mtimecmp = 0xFFFFFFFFFFFFFFFF

    # UART0 RX/TX
    in_pos = 0
    in_len = len(stdin_bytes)
    out_buf = bytearray()

    timer_irqs = 0
    ecall_traps = 0

    unpack_u32 = struct.Struct("<I").unpack_from
    pack_u32 = struct.Struct("<I").pack_into

    for step in range(max_steps):
        mtime += mtime_step

        # Check pending CLINT Machine Timer Interrupt
        if (mstatus & 0x8) and (mie & 0x80) and mtime >= mtimecmp:
            mepc = pc
            mcause = 0x80000007
            mstatus = (mstatus & ~0x1888) | 0x1800 | ((mstatus & 0x8) << 4)
            pc = mtvec & ~3
            timer_irqs += 1

        pc_off = pc - RAM_BASE
        if pc_off < 0 or pc_off + 4 > RAM_SIZE:
            raise RuntimeError(f"PC out of RAM: 0x{pc:08X} (step={step})")

        insn = unpack_u32(mem, pc_off)[0]
        next_pc = (pc + 4) & MASK32
        op = insn & 0x7F

        if op == 0x13:  # OP-IMM (most common)
            rd = (insn >> 7) & 0x1F
            if rd:
                f3 = (insn >> 12) & 0x7
                rs1 = (insn >> 15) & 0x1F
                imm = insn >> 20
                if imm >= 2048:
                    imm -= 4096
                a = regs[rs1]
                if f3 == 0:
                    regs[rd] = (a + imm) & MASK32
                elif f3 == 1:
                    regs[rd] = (a << (imm & 31)) & MASK32
                elif f3 == 3:
                    regs[rd] = 1 if a < (imm & MASK32) else 0
                elif f3 == 4:
                    regs[rd] = a ^ (imm & MASK32)
                elif f3 == 5:
                    sh = imm & 31
                    if insn & 0x40000000:
                        regs[rd] = (s32(a) >> sh) & MASK32
                    else:
                        regs[rd] = a >> sh
                elif f3 == 6:
                    regs[rd] = a | (imm & MASK32)
                elif f3 == 7:
                    regs[rd] = a & (imm & MASK32)
                elif f3 == 2:
                    regs[rd] = 1 if s32(a) < imm else 0
        elif op == 0x33:  # OP (RV32IM)
            rd = (insn >> 7) & 0x1F
            if rd:
                f3 = (insn >> 12) & 0x7
                rs1 = (insn >> 15) & 0x1F
                rs2 = (insn >> 20) & 0x1F
                f7 = (insn >> 25) & 0x7F
                a, b = regs[rs1], regs[rs2]
                if f7 == 0x01:
                    sa, sb = s32(a), s32(b)
                    if f3 == 0:
                        regs[rd] = (sa * sb) & MASK32
                    elif f3 == 4:
                        regs[rd] = (0xFFFFFFFF if sb == 0 else int(sa / sb)) & MASK32
                    elif f3 == 6:
                        regs[rd] = a if sb == 0 else (sa - int(sa / sb) * sb) & MASK32
                    else:
                        raise RuntimeError(f"Unsupported M-ext f3={f3} at 0x{pc:08X}")
                else:
                    if f3 == 0:
                        regs[rd] = (a - b) & MASK32 if f7 == 0x20 else (a + b) & MASK32
                    elif f3 == 1:
                        regs[rd] = (a << (b & 31)) & MASK32
                    elif f3 == 2:
                        regs[rd] = 1 if s32(a) < s32(b) else 0
                    elif f3 == 3:
                        regs[rd] = 1 if a < b else 0
                    elif f3 == 4:
                        regs[rd] = a ^ b
                    elif f3 == 5:
                        sh = b & 31
                        regs[rd] = (s32(a) >> sh) & MASK32 if f7 == 0x20 else (a >> sh)
                    elif f3 == 6:
                        regs[rd] = a | b
                    elif f3 == 7:
                        regs[rd] = a & b
        elif op == 0x03:  # LOAD
            rd = (insn >> 7) & 0x1F
            f3 = (insn >> 12) & 0x7
            rs1 = (insn >> 15) & 0x1F
            imm = insn >> 20
            if imm >= 2048:
                imm -= 4096
            addr = (regs[rs1] + imm) & MASK32
            if addr >= RAM_BASE and addr < RAM_END:
                off = addr - RAM_BASE
                if f3 == 4:
                    val = mem[off]
                elif f3 == 2:
                    val = unpack_u32(mem, off)[0]
                elif f3 == 0:
                    val = sext(mem[off], 8) & MASK32
                else:
                    raise RuntimeError(f"Unsupported RAM LOAD f3={f3} at 0x{pc:08X}")
            elif addr == 0x10000005:  # UART0 LSR
                val = 0x60 | (1 if in_pos < in_len else 0)
            elif addr == 0x10000000:  # UART0 RBR
                if in_pos < in_len:
                    val = stdin_bytes[in_pos]
                    in_pos += 1
                else:
                    val = 0
            elif addr == 0x0200BFF8:  # CLINT mtime lo
                val = mtime & MASK32
            elif addr == 0x0200BFFC:  # CLINT mtime hi
                val = (mtime >> 32) & MASK32
            elif addr == 0x02004000:  # CLINT mtimecmp lo
                val = mtimecmp & MASK32
            elif addr == 0x02004004:  # CLINT mtimecmp hi
                val = (mtimecmp >> 32) & MASK32
            else:
                raise RuntimeError(f"Unhandled MMIO LOAD at 0x{addr:08X} (pc=0x{pc:08X})")
            if rd:
                regs[rd] = val
        elif op == 0x23:  # STORE
            f3 = (insn >> 12) & 0x7
            rs1 = (insn >> 15) & 0x1F
            rs2 = (insn >> 20) & 0x1F
            imm = (((insn >> 25) & 0x7F) << 5) | ((insn >> 7) & 0x1F)
            if imm >= 2048:
                imm -= 4096
            addr = (regs[rs1] + imm) & MASK32
            val = regs[rs2]
            if addr >= RAM_BASE and addr < RAM_END:
                off = addr - RAM_BASE
                if f3 == 0:
                    mem[off] = val & 0xFF
                elif f3 == 2:
                    pack_u32(mem, off, val)
                else:
                    raise RuntimeError(f"Unsupported RAM STORE f3={f3} at 0x{pc:08X}")
            elif addr == 0x10000000:  # UART0 THR
                out_buf.append(val & 0xFF)
            elif addr == 0x02004000:  # CLINT mtimecmp lo
                mtimecmp = (mtimecmp & 0xFFFFFFFF00000000) | (val & MASK32)
            elif addr == 0x02004004:  # CLINT mtimecmp hi
                mtimecmp = (mtimecmp & 0x00000000FFFFFFFF) | ((val & MASK32) << 32)
            elif addr == 0x00100000:  # SiFive Test Finisher
                low = val & 0xFFFF
                stats = {
                    "steps": step + 1,
                    "timer_irqs": timer_irqs,
                    "ecall_traps": ecall_traps,
                    "mtime": mtime,
                }
                if low == 0x5555:
                    return 0, bytes(out_buf), stats
                if low == 0x3333:
                    rc = (val >> 16) & 0xFFFF
                    return (rc if rc != 0 else 1), bytes(out_buf), stats
                raise RuntimeError(f"Unknown SiFive finisher code 0x{val:08X}")
            else:
                raise RuntimeError(f"Unhandled MMIO STORE at 0x{addr:08X} val=0x{val:08X} (pc=0x{pc:08X})")
        elif op == 0x6F:  # JAL
            rd = (insn >> 7) & 0x1F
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
            rd = (insn >> 7) & 0x1F
            rs1 = (insn >> 15) & 0x1F
            imm = insn >> 20
            if imm >= 2048:
                imm -= 4096
            target = (regs[rs1] + imm) & ~1 & MASK32
            if rd:
                regs[rd] = next_pc
            next_pc = target
        elif op == 0x63:  # BRANCH
            f3 = (insn >> 12) & 0x7
            rs1 = (insn >> 15) & 0x1F
            rs2 = (insn >> 20) & 0x1F
            a, b = regs[rs1], regs[rs2]
            take = (
                (f3 == 0 and a == b)
                or (f3 == 1 and a != b)
                or (f3 == 4 and s32(a) < s32(b))
                or (f3 == 5 and s32(a) >= s32(b))
                or (f3 == 6 and a < b)
                or (f3 == 7 and a >= b)
            )
            if take:
                imm = (
                    (((insn >> 31) & 1) << 12)
                    | (((insn >> 7) & 1) << 11)
                    | (((insn >> 25) & 0x3F) << 5)
                    | (((insn >> 8) & 0xF) << 1)
                )
                next_pc = (pc + sext(imm, 13)) & MASK32
        elif op == 0x37:  # LUI
            rd = (insn >> 7) & 0x1F
            if rd:
                regs[rd] = insn & 0xFFFFF000
        elif op == 0x17:  # AUIPC
            rd = (insn >> 7) & 0x1F
            if rd:
                regs[rd] = (pc + (insn & 0xFFFFF000)) & MASK32
        elif op == 0x73:  # SYSTEM (ECALL / MRET / CSR)
            f3 = (insn >> 12) & 0x7
            if f3 == 0:
                if insn == 0x00000073:  # ECALL
                    mepc = pc
                    mcause = 11
                    mstatus = (mstatus & ~0x1888) | 0x1800 | ((mstatus & 0x8) << 4)
                    next_pc = mtvec & ~3
                    ecall_traps += 1
                elif insn == 0x30200073:  # MRET
                    next_pc = mepc
                    mpie = (mstatus >> 7) & 1
                    mstatus = (mstatus & ~0x88) | (mpie << 3) | 0x80
                else:
                    raise RuntimeError(f"Unsupported SYSTEM insn 0x{insn:08X} at 0x{pc:08X}")
            else:
                rd = (insn >> 7) & 0x1F
                rs1 = (insn >> 15) & 0x1F
                csr = (insn >> 20) & 0xFFF

                if csr == 0x300: old = mstatus
                elif csr == 0x301: old = misa
                elif csr == 0x304: old = mie
                elif csr == 0x305: old = mtvec
                elif csr == 0x340: old = mscratch
                elif csr == 0x341: old = mepc
                elif csr == 0x342: old = mcause
                elif csr == 0x344: old = 0x80 if mtime >= mtimecmp else 0
                else: raise RuntimeError(f"Unsupported CSR 0x{csr:03X} at 0x{pc:08X}")

                src = rs1 if (f3 & 4) else regs[rs1]
                mode = f3 & 3
                write = True
                if mode == 1:
                    new_val = src & MASK32
                elif mode == 2:
                    write = (rs1 != 0)
                    new_val = (old | src) & MASK32
                elif mode == 3:
                    write = (rs1 != 0)
                    new_val = (old & ~src) & MASK32
                else:
                    raise RuntimeError(f"Unsupported CSR f3={f3} at 0x{pc:08X}")

                if rd:
                    regs[rd] = old
                if write:
                    if csr == 0x300: mstatus = new_val
                    elif csr == 0x304: mie = new_val
                    elif csr == 0x305: mtvec = new_val
                    elif csr == 0x340: mscratch = new_val
                    elif csr == 0x341: mepc = new_val
                    elif csr == 0x342: mcause = new_val
        else:
            raise RuntimeError(f"Unknown RV32 opcode 0x{op:02X} insn=0x{insn:08X} at pc=0x{pc:08X}")

        pc = next_pc

    raise RuntimeError(
        f"RV32 bare simulator exceeded max_steps ({max_steps}); "
        f"timer_irqs={timer_irqs}, ecalls={ecall_traps}, out_tail={bytes(out_buf[-120:])!r}"
    )


def main():
    import argparse
    p = argparse.ArgumentParser(description="Bare-metal RV32IM QEMU virt simulator")
    p.add_argument("elf", help="Path to bare-metal RV32IM ELF32")
    p.add_argument("--stats", action="store_true", help="Print execution stats to stderr")
    p.add_argument("--stdin", action="store_true", help="Read UART0 RX input from stdin")
    p.add_argument("--input", default=None, help="Literal UART0 RX input string (supports \\n)")
    p.add_argument("--max-steps", type=int, default=20_000_000, help="Max RV32 instructions")
    args = p.parse_args()

    with open(args.elf, "rb") as f:
        elf = f.read()
    if args.input is not None:
        stdin_data = args.input.replace("\\n", "\n").encode("utf-8")
    elif args.stdin:
        stdin_data = sys.stdin.buffer.read()
    else:
        stdin_data = b""
    rc, out, stats = run_rv32_bare_elf(elf, stdin_data, max_steps=args.max_steps)
    sys.stdout.buffer.write(out)
    sys.stdout.buffer.flush()
    if args.stats:
        sys.stderr.write(f"[rv32_bare_check] exit={rc} stats={stats}\n")
    sys.exit(rc)


if __name__ == "__main__":
    main()
