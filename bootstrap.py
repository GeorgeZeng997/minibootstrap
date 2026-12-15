#!/usr/bin/env python3
"""
Full-Source Bootstrap Driver for minibootstrap.

Runs the complete, zero-shortcut bootstrap chain inside BootCPU-32 (vm.py):
  Stage 0   : hex0.bin (144B auditable seed) -> self-reproduces hex0.hex0
  Stage 0.5 : hex0.bin  < stage0/hex1.hex0   -> build/hex1.bin
  Stage 1   : hex1.bin  < stage1/asm0.hex1   -> build/asm0.bin
  Stage 2   : asm0.bin  < stage2/c0.asm      -> build/c0.bin
  Stage 3.1 : c0.bin    < stage3/c1.c        -> build/c1_stage1.asm -> build/c1_stage1.bin
  Stage 3.2 : c1_s1.bin < stage3/c1.c        -> build/c1_stage2.asm -> build/c1_stage2.bin
  Stage 3.3 : c1_s2.bin < stage3/c1.c        -> build/c1_stage3.asm -> build/c1_stage3.bin
  Verify    : SHA256(c1_stage2) == SHA256(c1_stage3)  [3-Stage Fixed Point]
  Test      : Compile & run examples/*.c with the bootstrapped c1_stage3 compiler
"""

import hashlib
import pathlib
import sys
import time

from vm import run_vm

ROOT = pathlib.Path(__file__).resolve().parent
BUILD = ROOT / "build"


def sha256_hex(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def run_stage(label: str, prog: bytes, stdin_data: bytes, out_path: pathlib.Path | None = None):
    t0 = time.perf_counter()
    code, out, err, steps = run_vm(prog, stdin_data)
    dt = time.perf_counter() - t0
    if code != 0 or err:
        sys.stderr.write(f"[FAIL] {label}: exit={code} stderr={err.decode(errors='replace')!r}\n")
        sys.exit(1)
    if out_path is not None:
        out_path.write_bytes(out)
    print(f"  {label:<28} | {len(out):7d} B | {sha256_hex(out)[:16]} | {steps:10d} steps | {dt:5.2f}s")
    return out


def main():
    BUILD.mkdir(exist_ok=True)
    total_t0 = time.perf_counter()

    print("=" * 86)
    print("  minibootstrap — Full-Source Bootstrap from 144-Byte Auditable Seed to Self-Hosting C")
    print("=" * 86)
    print(f"  {'Stage':<28} | {'Size':>9} | {'SHA-256 (prefix)':<16} | {'VM Steps':>16} | {'Time':>6}")
    print("-" * 86)

    # Stage 0: Self-verify 144-byte hex0 seed
    hex0_seed = (ROOT / "stage0" / "hex0.bin").read_bytes()
    hex0_src = (ROOT / "stage0" / "hex0.hex0").read_bytes()
    hex0_rebuilt = run_stage("0.0 hex0 -> hex0 (self)", hex0_seed, hex0_src, BUILD / "hex0_rebuilt.bin")
    assert hex0_rebuilt == hex0_seed, "Stage 0 self-reproduction failed!"

    # Stage 0.5: hex0 -> hex1
    hex1_src = (ROOT / "stage0" / "hex1.hex0").read_bytes()
    hex1_bin = run_stage("0.5 hex0 -> hex1", hex0_seed, hex1_src, BUILD / "hex1.bin")

    # Stage 1: hex1 -> asm0
    asm0_src = (ROOT / "stage1" / "asm0.hex1").read_bytes()
    asm0_bin = run_stage("1.0 hex1 -> asm0", hex1_bin, asm0_src, BUILD / "asm0.bin")

    # Stage 2: asm0 -> c0
    c0_src = (ROOT / "stage2" / "c0.asm").read_bytes()
    c0_bin = run_stage("2.0 asm0 -> c0", asm0_bin, c0_src, BUILD / "c0.bin")

    # Stage 3 Pass 1: c0(c1.c) -> c1_stage1
    c1_src = (ROOT / "stage3" / "c1.c").read_bytes()
    c1_s1_asm = run_stage("3.1a c0 -> c1_stage1.asm", c0_bin, c1_src, BUILD / "c1_stage1.asm")
    c1_s1_bin = run_stage("3.1b asm0 -> c1_stage1.bin", asm0_bin, c1_s1_asm, BUILD / "c1_stage1.bin")

    # Stage 3 Pass 2: c1_stage1(c1.c) -> c1_stage2
    c1_s2_asm = run_stage("3.2a c1_s1 -> c1_stage2.asm", c1_s1_bin, c1_src, BUILD / "c1_stage2.asm")
    c1_s2_bin = run_stage("3.2b asm0 -> c1_stage2.bin", asm0_bin, c1_s2_asm, BUILD / "c1_stage2.bin")

    # Stage 3 Pass 3: c1_stage2(c1.c) -> c1_stage3
    c1_s3_asm = run_stage("3.3a c1_s2 -> c1_stage3.asm", c1_s2_bin, c1_src, BUILD / "c1_stage3.asm")
    c1_s3_bin = run_stage("3.3b asm0 -> c1_stage3.bin", asm0_bin, c1_s3_asm, BUILD / "c1_stage3.bin")

    print("-" * 86)

    # 3-Stage Fixed Point Verification
    assert c1_s1_bin != c1_s2_bin, "Expected c1_stage2 to differ from c1_stage1 (codegen upgrade)"
    assert c1_s2_asm == c1_s3_asm, "3-stage verification FAILED: stage2.asm != stage3.asm"
    assert c1_s2_bin == c1_s3_bin, "3-stage verification FAILED: stage2.bin != stage3.bin"

    saved_bytes = len(c1_s1_bin) - len(c1_s2_bin)
    print(f"  [OK] Stage 0 self-reproduction : {sha256_hex(hex0_seed)}")
    print(f"  [OK] Stage 1 -> Stage 2 shrink : {len(c1_s1_bin)} B -> {len(c1_s2_bin)} B (-{saved_bytes} B via ldi & exact frames)")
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
        code, asm_out, err, _ = run_vm(c1_s3_bin, src_bytes)
        assert code == 0 and not err, f"c1 failed on {rel_path}: {code} {err!r}"
        code, bin_out, err, _ = run_vm(asm0_bin, asm_out)
        assert code == 0 and not err, f"asm0 failed on {rel_path}: {code} {err!r}"
        code, run_out, err, run_steps = run_vm(bin_out, b"")
        assert code == exp_exit and run_out == exp_out and not err, (
            f"{rel_path} mismatch: exit={code} (exp {exp_exit}), out={run_out!r} (exp {exp_out!r}), err={err!r}"
        )
        print(f"  [PASS] {rel_path:<26} | bin={len(bin_out):5d} B | exit={code:3d} | out={run_out.decode().strip()}")

    print("=" * 86)
    print(f"  ALL STAGES & TESTS PASSED in {time.perf_counter() - total_t0:.2f}s!")
    print("=" * 86)


if __name__ == "__main__":
    main()
