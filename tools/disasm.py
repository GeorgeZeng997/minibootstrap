#!/usr/bin/env python3
"""
Human-audit disassembler for BootCPU-32 binaries.
(Audit/inspection tool only — NOT part of the bootstrap pipeline.)
"""

import sys
import struct

ALU_NAMES = {
    0x00: "add", 0x01: "sub", 0x02: "mul", 0x03: "div", 0x04: "mod",
    0x05: "and", 0x06: "or",  0x07: "xor", 0x08: "shl", 0x09: "shr",
    0x0A: "sar", 0x0B: "eq",  0x0C: "ne",  0x0D: "lt",  0x0E: "le",
    0x0F: "gt",  0x10: "ge",
}


def disasm_insn(pc: int, insn: int) -> str:
    op = (insn >> 24) & 0xFF
    rd = (insn >> 20) & 0xF
    rs = (insn >> 16) & 0xF
    imm16 = insn & 0xFFFF
    simm = imm16 - 0x10000 if imm16 >= 0x8000 else imm16

    if op == 0x00:
        if imm16 == 0:
            return f"halt r{rs}"
        if imm16 == 1:
            return f"getc r{rd}"
        if imm16 == 2:
            return f"putc r{rs}"
        if imm16 == 3:
            return f"puterr r{rs}"
        return f"sys r{rd}, r{rs}, {imm16}"
    if op == 0x01:
        rt = (imm16 >> 8) & 0xF
        func = imm16 & 0xFF
        name = ALU_NAMES.get(func, f"alu_{func:02x}")
        return f"{name} r{rd}, r{rs}, r{rt}"
    if op == 0x02:
        if rs == 0:
            return f"ldi r{rd}, {simm}"
        if simm == 0:
            return f"mov r{rd}, r{rs}"
        return f"addi r{rd}, r{rs}, {simm}"
    if op == 0x03:
        return f"lui r{rd}, r{rs}, 0x{imm16:04x}"
    if op == 0x04:
        return f"ori r{rd}, r{rs}, 0x{imm16:04x}"
    if op == 0x05:
        return f"andi r{rd}, r{rs}, 0x{imm16:04x}"
    if op == 0x06:
        return f"shli r{rd}, r{rs}, {imm16 & 31}"
    if op == 0x07:
        return f"shri r{rd}, r{rs}, {imm16 & 31}"
    if op == 0x08:
        return f"ldw r{rd}, r{rs}, {simm}"
    if op == 0x09:
        return f"stw r{rd}, r{rs}, {simm}"
    if op == 0x0A:
        return f"ldb r{rd}, r{rs}, {simm}"
    if op == 0x0B:
        return f"stb r{rd}, r{rs}, {simm}"
    if op == 0x0C:
        target = pc + 4 + simm * 4
        return f"beq r{rd}, r{rs}, 0x{target:04x} (off={simm})"
    if op == 0x0D:
        target = pc + 4 + simm * 4
        return f"bne r{rd}, r{rs}, 0x{target:04x} (off={simm})"
    if op == 0x0E:
        target = pc + 4 + simm * 4
        return f"blt r{rd}, r{rs}, 0x{target:04x} (off={simm})"
    if op == 0x0F:
        if rs == 0:
            target = pc + 4 + simm * 4
            if rd == 0:
                return f"jmp 0x{target:04x} (off={simm})"
            if rd == 14:
                return f"call 0x{target:04x} (off={simm})"
            return f"jal r{rd}, 0x{target:04x}"
        if rd == 0 and rs == 14 and simm == 0:
            return "ret"
        return f"jalr r{rd}, r{rs}, {simm}"
    return f".word 0x{insn:08x}"


def main():
    if len(sys.argv) < 2:
        print("Usage: disasm.py <file.bin> [max_bytes]")
        sys.exit(2)
    with open(sys.argv[1], "rb") as f:
        data = f.read()
    limit = int(sys.argv[2]) if len(sys.argv) > 2 else len(data)
    limit = min(limit, len(data))
    for pc in range(0, limit - (limit % 4), 4):
        insn = struct.unpack_from(">I", data, pc)[0]
        print(f"{pc:04x}:  {insn:08x}   {disasm_insn(pc, insn)}")


if __name__ == "__main__":
    main()
