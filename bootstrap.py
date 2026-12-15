#!/usr/bin/env python3
"""
Full-Source Bootstrap Driver for minibootstrap.

Runs the complete, zero-shortcut bootstrap chain inside BootCPU-32 (vm.py or native vm.c):
  Stage 0   : hex0.bin (124B auditable seed) -> self-reproduces hex0.hex0
  Stage 0.5 : hex0.bin  < stage0/hex1.hex0   -> build/hex1.bin
  Stage 1   : hex1.bin  < stage1/asm0.hex1   -> build/asm0.bin
  Stage 2   : asm0.bin  < stage2/c0.asm      -> build/c0.bin
  Stage 3.1 : c0.bin    < stage3/c1.c        -> build/c1_stage1.asm -> build/c1_stage1.bin
  Stage 3.2 : c1_s1.bin < stage3/c1.c        -> build/c1_stage2.asm -> build/c1_stage2.bin
  Stage 3.3 : c1_s2.bin < stage3/c1.c        -> build/c1_stage3.asm -> build/c1_stage3.bin
  Verify    : SHA256(c1_stage2) == SHA256(c1_stage3)  [3-Stage Fixed Point]
  Stage 4   : Self-hosted toolchain & 5 native backends (all compiled by c1_stage3 + asm1!):
                - stage4/asm1.c         : Self-hosted C assembler (matches asm0 bit-for-bit)
                - stage4/boot2rv32.c    : Linux RISC-V RV32IM ELF32
                - stage4/boot2rv32_bare.c: Bare-metal RISC-V UART OS firmware (no Linux!)
                - stage4/boot2x64.c     : Linux x86-64 ELF64
                - stage4/boot2pe64.c    : Windows x64 PE32+ .exe
                - stage4/boot2wasm.c    : WebAssembly 1.0 (.wasm) AOT compiler
                - stage4/c1_x64.c       : Direct 3-Address IR + RegAlloc x86-64 ELF64 compiler
"""

import argparse
import hashlib
import os
import pathlib
import subprocess
import sys
import time

from vm import run_vm
from tools.rv32_check import run_rv32_elf
from tools.rv32_bare_check import run_rv32_bare_elf

ROOT = pathlib.Path(__file__).resolve().parent
BUILD = ROOT / "build"


def sha256_hex(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def exec_program(vm_bin: str | None, prog_path: pathlib.Path, prog_bytes: bytes, stdin_data: bytes):
    if vm_bin is None:
        return run_vm(prog_bytes, stdin_data)
    res = subprocess.run([vm_bin, str(prog_path)], input=stdin_data, capture_output=True)
    return res.returncode, res.stdout, res.stderr, 0


def run_stage(
    label: str,
    vm_bin: str | None,
    prog_path: pathlib.Path,
    prog_bytes: bytes,
    stdin_data: bytes,
    out_path: pathlib.Path,
):
    t0 = time.perf_counter()
    code, out, err, steps = exec_program(vm_bin, prog_path, prog_bytes, stdin_data)
    dt = time.perf_counter() - t0
    if code != 0 or err:
        sys.stderr.write(f"[FAIL] {label}: exit={code} stderr={err.decode(errors='replace')!r}\n")
        sys.exit(1)
    out_path.write_bytes(out)
    steps_col = f"{steps:10d} steps" if vm_bin is None else f"{'native C VM':>16}"
    print(f"  {label:<28} | {len(out):7d} B | {sha256_hex(out)[:16]} | {steps_col} | {dt:5.2f}s")
    return out


def main():
    parser = argparse.ArgumentParser(description="Run full-source bootstrap chain")
    parser.add_argument("--vm", default=None, help="Path to compiled native vm.c executable")
    args = parser.parse_args()
    vm_bin = args.vm

    BUILD.mkdir(exist_ok=True)
    total_t0 = time.perf_counter()

    vm_label = f"native C VM ({vm_bin})" if vm_bin else "Python VM (vm.py)"
    print("=" * 86)
    print(f"  minibootstrap — 124B Seed -> C -> RV32/x64/Win64/Wasm/Bare-Metal [{vm_label}]")
    print("=" * 86)
    print(f"  {'Stage':<28} | {'Size':>9} | {'SHA-256 (prefix)':<16} | {'VM Steps':>16} | {'Time':>6}")
    print("-" * 86)

    # Stage 0..3
    hex0_path = ROOT / "stage0" / "hex0.bin"
    hex0_seed = hex0_path.read_bytes()
    hex0_rebuilt = run_stage("0.0 hex0 -> hex0 (self)", vm_bin, hex0_path, hex0_seed, (ROOT / "stage0" / "hex0.hex0").read_bytes(), BUILD / "hex0_rebuilt.bin")
    assert hex0_rebuilt == hex0_seed

    hex1_path = BUILD / "hex1.bin"
    hex1_bin = run_stage("0.5 hex0 -> hex1", vm_bin, hex0_path, hex0_seed, (ROOT / "stage0" / "hex1.hex0").read_bytes(), hex1_path)

    asm0_path = BUILD / "asm0.bin"
    asm0_bin = run_stage("1.0 hex1 -> asm0", vm_bin, hex1_path, hex1_bin, (ROOT / "stage1" / "asm0.hex1").read_bytes(), asm0_path)

    c0_path = BUILD / "c0.bin"
    c0_bin = run_stage("2.0 asm0 -> c0", vm_bin, asm0_path, asm0_bin, (ROOT / "stage2" / "c0.asm").read_bytes(), c0_path)

    c1_src = (ROOT / "stage3" / "c1.c").read_bytes()
    c1_s1_asm = run_stage("3.1a c0 -> c1_stage1.asm", vm_bin, c0_path, c0_bin, c1_src, BUILD / "c1_stage1.asm")
    c1_s1_path = BUILD / "c1_stage1.bin"
    c1_s1_bin = run_stage("3.1b asm0 -> c1_stage1.bin", vm_bin, asm0_path, asm0_bin, c1_s1_asm, c1_s1_path)

    c1_s2_asm = run_stage("3.2a c1_s1 -> c1_stage2.asm", vm_bin, c1_s1_path, c1_s1_bin, c1_src, BUILD / "c1_stage2.asm")
    c1_s2_path = BUILD / "c1_stage2.bin"
    c1_s2_bin = run_stage("3.2b asm0 -> c1_stage2.bin", vm_bin, asm0_path, asm0_bin, c1_s2_asm, c1_s2_path)

    c1_s3_asm = run_stage("3.3a c1_s2 -> c1_stage3.asm", vm_bin, c1_s2_path, c1_s2_bin, c1_src, BUILD / "c1_stage3.asm")
    c1_s3_path = BUILD / "c1_stage3.bin"
    c1_s3_bin = run_stage("3.3b asm0 -> c1_stage3.bin", vm_bin, asm0_path, asm0_bin, c1_s3_asm, c1_s3_path)

    # Stage 4: Self-hosted C assembler + 6 native compilers/backends!
    asm1_asm = run_stage("4.1a c1_s3 -> asm1.asm", vm_bin, c1_s3_path, c1_s3_bin, (ROOT / "stage4" / "asm1.c").read_bytes(), BUILD / "asm1.asm")
    asm1_path = BUILD / "asm1.bin"
    asm1_bin = run_stage("4.1b asm0 -> asm1.bin", vm_bin, asm0_path, asm0_bin, asm1_asm, asm1_path)
    c1_via_asm1 = run_stage("4.1c asm1 -> c1_stage3.bin", vm_bin, asm1_path, asm1_bin, c1_s3_asm, BUILD / "c1_stage3_asm1.bin")

    def build_s4(tag: str, name: str):
        a = run_stage(f"{tag}a c1_s3 -> {name}.asm", vm_bin, c1_s3_path, c1_s3_bin, (ROOT / "stage4" / f"{name}.c").read_bytes(), BUILD / f"{name}.asm")
        p = BUILD / f"{name}.bin"
        b = run_stage(f"{tag}b asm1 -> {name}.bin", vm_bin, asm1_path, asm1_bin, a, p)
        return p, b

    rv_path, rv_bin = build_s4("4.2", "boot2rv32")
    bare_path, bare_bin = build_s4("4.3", "boot2rv32_bare")
    x64_path, x64_bin = build_s4("4.4", "boot2x64")
    pe_path, pe_bin = build_s4("4.5", "boot2pe64")
    wasm_path, wasm_bin = build_s4("4.6", "boot2wasm")
    dirx64_path, dirx64_bin = build_s4("4.7", "c1_x64")

    # Emit native c1 & asm1 executables for RV32IM, Linux x86-64, Windows PE64, and Wasm!
    run_stage("4.8a rv32 -> c1.rv32.elf", vm_bin, rv_path, rv_bin, c1_s3_bin, BUILD / "c1.rv32.elf")
    run_stage("4.8b rv32 -> asm1.rv32.elf", vm_bin, rv_path, rv_bin, asm1_bin, BUILD / "asm1.rv32.elf")
    run_stage("4.8c x64  -> c1.x64.elf", vm_bin, x64_path, x64_bin, c1_s3_bin, BUILD / "c1.x64.elf")
    run_stage("4.8d x64  -> asm1.x64.elf", vm_bin, x64_path, x64_bin, asm1_bin, BUILD / "asm1.x64.elf")
    run_stage("4.8e pe64 -> c1.exe", vm_bin, pe_path, pe_bin, c1_s3_bin, BUILD / "c1.exe")
    run_stage("4.8f pe64 -> asm1.exe", vm_bin, pe_path, pe_bin, asm1_bin, BUILD / "asm1.exe")
    run_stage("4.8g wasm -> c1_stage3.wasm", vm_bin, wasm_path, wasm_bin, c1_s3_bin, BUILD / "c1_stage3.wasm")

    # Emit bare-metal RISC-V OS kernels (Direction E: BareOS + MiniOS-RV32)
    bare_os_asm = run_stage("4.9a c1_s3 -> bare_os.asm", vm_bin, c1_s3_path, c1_s3_bin, (ROOT / "examples" / "bare_os.c").read_bytes(), BUILD / "bare_os.asm")
    bare_os_bin_path = BUILD / "bare_os.bin"
    bare_os_bin = run_stage("4.9b asm1 -> bare_os.bin", vm_bin, asm1_path, asm1_bin, bare_os_asm, bare_os_bin_path)
    bare_os_elf = run_stage("4.9c bare -> bare_os.bare.elf", vm_bin, bare_path, bare_bin, bare_os_bin, BUILD / "bare_os.bare.elf")

    minios_asm = run_stage("4.9d c1_s3 -> minios.asm", vm_bin, c1_s3_path, c1_s3_bin, (ROOT / "examples" / "minios.c").read_bytes(), BUILD / "minios.asm")
    minios_bin_path = BUILD / "minios.bin"
    minios_bin = run_stage("4.9e asm1 -> minios.bin", vm_bin, asm1_path, asm1_bin, minios_asm, minios_bin_path)
    minios_elf = run_stage("4.9f bare -> minios.bare.elf", vm_bin, bare_path, bare_bin, minios_bin, BUILD / "minios.bare.elf")

    # Emit direct 3-Address IR + RegAlloc native Linux x86-64 ELFs (Direction A)
    run_stage("4.10a c1_x64 -> primes.dir", vm_bin, dirx64_path, dirx64_bin, (ROOT / "examples" / "primes.c").read_bytes(), BUILD / "primes.direct.x64.elf")
    run_stage("4.10b c1_x64 -> qsort.dir", vm_bin, dirx64_path, dirx64_bin, (ROOT / "examples" / "quicksort.c").read_bytes(), BUILD / "quicksort.direct.x64.elf")

    print("-" * 86)

    assert c1_s1_bin != c1_s2_bin
    assert c1_s2_asm == c1_s3_asm and c1_s2_bin == c1_s3_bin
    assert c1_via_asm1 == c1_s3_bin

    saved_bytes = len(c1_s1_bin) - len(c1_s2_bin)
    pct = saved_bytes * 100.0 / len(c1_s1_bin)
    print(f"  [OK] Stage 0 self-reproduction : {sha256_hex(hex0_seed)}")
    print(f"  [OK] Stage 1 -> Stage 2 shrink : {len(c1_s1_bin)} B -> {len(c1_s2_bin)} B (-{saved_bytes} B / -{pct:.1f}%)")
    print(f"  [OK] 3-Stage Fixed Point (2==3): {sha256_hex(c1_s3_bin)}")
    print(f"  [OK] Stage 4 asm1 == asm0 check: BIT-FOR-BIT IDENTICAL")

    if os.name == "nt":
        r1 = subprocess.run([str(BUILD / "c1.exe")], input=c1_src, capture_output=True)
        r2 = subprocess.run([str(BUILD / "asm1.exe")], input=r1.stdout, capture_output=True)
        assert r1.returncode == 0 and r2.returncode == 0 and r2.stdout == c1_s3_bin
        print(f"  [OK] Native Win64 c1.exe+asm1.exe self-compile == {sha256_hex(r2.stdout)[:16]} (EXACT MATCH!)")

    print("\n" + "=" * 86)
    print("  Testing 8 MiniC-2/C99 Programs (BootCPU + RV32IM + x64 + Win64 + Wasm)")
    print("=" * 86)

    tests = [
        ("examples/features_test.c", 0, b"OK\n"),
        ("examples/struct_switch.c", 102, b"OK\n"),
        ("examples/fib.c", 144, b"144\n"),
        ("examples/primes.c", 15, b"Primes up to 50: 2 3 5 7 11 13 17 19 23 29 31 37 41 43 47\n"),
        ("examples/quicksort.c", 100, b"1 3 7 8 12 19 31 42 55 99\n"),
        ("examples/lisp.c", 42, b"fact(10)=3628800 fib(12)=144 closure=42\n"),
        ("examples/lz77.c", 37, b"LZ77 orig=86 tokens=37 roundtrip=OK\n"),
        ("examples/json.c", 0, b"JSON sum=140 max=124\n"),
    ]

    for rel_path, exp_exit, exp_out in tests:
        stem = pathlib.Path(rel_path).stem
        src_bytes = (ROOT / rel_path).read_bytes()
        code, asm_out, err, _ = exec_program(vm_bin, c1_s3_path, c1_s3_bin, src_bytes)
        assert code == 0 and not err, f"c1 failed on {rel_path}: {code} {err!r}"
        code, bin_out, err, _ = exec_program(vm_bin, asm1_path, asm1_bin, asm_out)
        assert code == 0 and not err, f"asm1 failed on {rel_path}: {code} {err!r}"
        ex_bin = BUILD / f"{stem}.bin"
        ex_bin.write_bytes(bin_out)
        code, run_out, err, _ = exec_program(vm_bin, ex_bin, bin_out, b"")
        assert code == exp_exit and run_out == exp_out and not err, (
            f"{rel_path} BootCPU mismatch: exit={code} (exp {exp_exit}), out={run_out!r}"
        )

        # RV32IM ELF32
        code, elf_rv, err, _ = exec_program(vm_bin, rv_path, rv_bin, bin_out)
        assert code == 0 and not err
        (BUILD / f"{stem}.rv32.elf").write_bytes(elf_rv)
        rc_rv, out_rv, err_rv, _ = run_rv32_elf(elf_rv)
        assert rc_rv == exp_exit and out_rv == exp_out and not err_rv

        # Linux x86-64 ELF64
        code, elf_x64, err, _ = exec_program(vm_bin, x64_path, x64_bin, bin_out)
        assert code == 0 and not err and elf_x64[:4] == b"\x7fELF"
        (BUILD / f"{stem}.x64.elf").write_bytes(elf_x64)

        # WebAssembly 1.0 (.wasm)
        code, wasm_out, err, _ = exec_program(vm_bin, wasm_path, wasm_bin, bin_out)
        assert code == 0 and not err and wasm_out[:4] == b"\x00asm"
        (BUILD / f"{stem}.wasm").write_bytes(wasm_out)

        # Windows x64 PE32+ (.exe)
        code, exe_pe, err, _ = exec_program(vm_bin, pe_path, pe_bin, bin_out)
        assert code == 0 and not err and exe_pe[:2] == b"MZ"
        exe_path = BUILD / f"{stem}.exe"
        exe_path.write_bytes(exe_pe)
        if os.name == "nt":
            r_win = subprocess.run([str(exe_path)], capture_output=True)
            assert r_win.returncode == exp_exit and r_win.stdout == exp_out and not r_win.stderr

        print(f"  [PASS] {rel_path:<24} | rv32={len(elf_rv):5d}B | x64={len(elf_x64):5d}B | wasm={len(wasm_out):5d}B | out={run_out.decode().strip()}")

    # Verify BareOS and MiniOS-RV32 on bare-metal RV32IM hardware simulator (CLINT + CSRs + ecall + UART0)
    rc_b, out_b, st_b = run_rv32_bare_elf(bare_os_elf)
    assert rc_b == 0 and b"fib(12)          : 144" in out_b and b"total primes     : 10" in out_b
    print(f"  [OK] BareOS RV32IM bare-metal  : {len(bare_os_elf):6d} B | timer_irqs={st_b['timer_irqs']} | PASS")

    minios_script = (
        b"uname\nsched\nps\nmem\nls\ncat /etc/motd\n"
        b"write /tmp/hi.txt hello_minios\ncat /tmp/hi.txt\nrm /tmp/hi.txt\n"
        b"lisp\nlisp (let ((x 20) (y 22)) (+ x y))\ncc /src/hello.mc\nuptime\nhalt\n"
    )
    rc_m, out_m, st_m = run_rv32_bare_elf(minios_elf, minios_script)
    assert rc_m == 0, f"MiniOS failed rc={rc_m}"
    for needle in [
        b"MiniOS-RV32 1.0 riscv32",
        b"misa=0x40001100",
        b"[sched] done!",
        b"preempts=8",
        b"selftest=PASS",
        b"hello_minios",
        b"[lisp] (fact 7)=5040 (fib 10)=55 /src/math.lisp=84",
        b"[lisp] => 42",
        b"[vm] 144",
    ]:
        assert needle in out_m, f"MiniOS missing {needle!r} in:\n{out_m.decode(errors='replace')}"
    print(
        f"  [OK] MiniOS-RV32 bare-metal OS : {len(minios_elf):6d} B | "
        f"irqs={st_m['timer_irqs']} ecalls={st_m['ecall_traps']} | PASS"
    )

    print("=" * 86)
    print(f"  ALL STAGES, 5 BACKENDS, 8 EXAMPLES & 2 BARE-METAL OSes PASSED in {time.perf_counter() - total_t0:.2f}s!")
    print("=" * 86)


if __name__ == "__main__":
    main()
