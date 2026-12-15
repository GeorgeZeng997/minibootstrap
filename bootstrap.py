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
  Test      : Compile & run examples/*.c with the bootstrapped c1_stage3 compiler

Usage:
  python bootstrap.py                  # run using built-in vm.py
  python bootstrap.py --vm ./build/vm  # run using compiled native vm.c (~100x faster)
"""

import argparse
import hashlib
import pathlib
import subprocess
import sys
import time

from vm import run_vm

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
    print(f"  minibootstrap — 124-Byte Auditable Seed to Self-Hosting C [{vm_label}]")
    print("=" * 86)
    print(f"  {'Stage':<28} | {'Size':>9} | {'SHA-256 (prefix)':<16} | {'VM Steps':>16} | {'Time':>6}")
    print("-" * 86)

    # Stage 0: Self-verify 124-byte hex0 seed
    hex0_path = ROOT / "stage0" / "hex0.bin"
    hex0_seed = hex0_path.read_bytes()
    hex0_src = (ROOT / "stage0" / "hex0.hex0").read_bytes()
    hex0_rebuilt = run_stage("0.0 hex0 -> hex0 (self)", vm_bin, hex0_path, hex0_seed, hex0_src, BUILD / "hex0_rebuilt.bin")
    assert hex0_rebuilt == hex0_seed, "Stage 0 self-reproduction failed!"

    # Stage 0.5: hex0 -> hex1
    hex1_path = BUILD / "hex1.bin"
    hex1_bin = run_stage("0.5 hex0 -> hex1", vm_bin, hex0_path, hex0_seed, (ROOT / "stage0" / "hex1.hex0").read_bytes(), hex1_path)

    # Stage 1: hex1 -> asm0
    asm0_path = BUILD / "asm0.bin"
    asm0_bin = run_stage("1.0 hex1 -> asm0", vm_bin, hex1_path, hex1_bin, (ROOT / "stage1" / "asm0.hex1").read_bytes(), asm0_path)

    # Stage 2: asm0 -> c0
    c0_path = BUILD / "c0.bin"
    c0_bin = run_stage("2.0 asm0 -> c0", vm_bin, asm0_path, asm0_bin, (ROOT / "stage2" / "c0.asm").read_bytes(), c0_path)

    # Stage 3 Pass 1: c0(c1.c) -> c1_stage1
    c1_src = (ROOT / "stage3" / "c1.c").read_bytes()
    c1_s1_asm = run_stage("3.1a c0 -> c1_stage1.asm", vm_bin, c0_path, c0_bin, c1_src, BUILD / "c1_stage1.asm")
    c1_s1_path = BUILD / "c1_stage1.bin"
    c1_s1_bin = run_stage("3.1b asm0 -> c1_stage1.bin", vm_bin, asm0_path, asm0_bin, c1_s1_asm, c1_s1_path)

    # Stage 3 Pass 2: c1_stage1(c1.c) -> c1_stage2
    c1_s2_asm = run_stage("3.2a c1_s1 -> c1_stage2.asm", vm_bin, c1_s1_path, c1_s1_bin, c1_src, BUILD / "c1_stage2.asm")
    c1_s2_path = BUILD / "c1_stage2.bin"
    c1_s2_bin = run_stage("3.2b asm0 -> c1_stage2.bin", vm_bin, asm0_path, asm0_bin, c1_s2_asm, c1_s2_path)

    # Stage 3 Pass 3: c1_stage2(c1.c) -> c1_stage3
    c1_s3_asm = run_stage("3.3a c1_s2 -> c1_stage3.asm", vm_bin, c1_s2_path, c1_s2_bin, c1_src, BUILD / "c1_stage3.asm")
    c1_s3_path = BUILD / "c1_stage3.bin"
    c1_s3_bin = run_stage("3.3b asm0 -> c1_stage3.bin", vm_bin, asm0_path, asm0_bin, c1_s3_asm, c1_s3_path)

    print("-" * 86)

    # 3-Stage Fixed Point Verification
    assert c1_s1_bin != c1_s2_bin, "Expected c1_stage2 to differ from c1_stage1 (codegen upgrade)"
    assert c1_s2_asm == c1_s3_asm, "3-stage verification FAILED: stage2.asm != stage3.asm"
    assert c1_s2_bin == c1_s3_bin, "3-stage verification FAILED: stage2.bin != stage3.bin"

    saved_bytes = len(c1_s1_bin) - len(c1_s2_bin)
    pct = saved_bytes * 100.0 / len(c1_s1_bin)
    print(f"  [OK] Stage 0 self-reproduction : {sha256_hex(hex0_seed)}")
    print(f"  [OK] Stage 1 -> Stage 2 shrink : {len(c1_s1_bin)} B -> {len(c1_s2_bin)} B (-{saved_bytes} B / -{pct:.1f}%)")
    print(f"  [OK] 3-Stage Fixed Point (2==3): {sha256_hex(c1_s3_bin)}")

    # Compile & run MiniC-1 example suite using bootstrapped c1_stage3
    print("\n" + "=" * 86)
    print("  Testing Bootstrapped c1_stage3 Compiler on MiniC-1 Programs")
    print("=" * 86)

    tests = [
        ("examples/features_test.c", 0, b"OK\n"),
        ("examples/fib.c", 144, b"144\n"),
        ("examples/primes.c", 15, b"Primes up to 50: 2 3 5 7 11 13 17 19 23 29 31 37 41 43 47\n"),
        ("examples/quicksort.c", 100, b"1 3 7 8 12 19 31 42 55 99\n"),
    ]

    for rel_path, exp_exit, exp_out in tests:
        src_bytes = (ROOT / rel_path).read_bytes()
        code, asm_out, err, _ = exec_program(vm_bin, c1_s3_path, c1_s3_bin, src_bytes)
        assert code == 0 and not err, f"c1 failed on {rel_path}: {code} {err!r}"
        code, bin_out, err, _ = exec_program(vm_bin, asm0_path, asm0_bin, asm_out)
        assert code == 0 and not err, f"asm0 failed on {rel_path}: {code} {err!r}"
        ex_bin = BUILD / (pathlib.Path(rel_path).stem + ".bin")
        ex_bin.write_bytes(bin_out)
        code, run_out, err, _ = exec_program(vm_bin, ex_bin, bin_out, b"")
        assert code == exp_exit and run_out == exp_out and not err, (
            f"{rel_path} mismatch: exit={code} (exp {exp_exit}), out={run_out!r} (exp {exp_out!r}), err={err!r}"
        )
        print(f"  [PASS] {rel_path:<26} | bin={len(bin_out):5d} B | exit={code:3d} | out={run_out.decode().strip()}")

    print("=" * 86)
    print(f"  ALL STAGES & TESTS PASSED in {time.perf_counter() - total_t0:.2f}s!")
    print("=" * 86)


if __name__ == "__main__":
    main()
