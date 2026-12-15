#!/usr/bin/env python3
"""Generate docs/bundle.js containing the 124-byte hex0 seed and plain-text stage/example sources
so docs/index.html works 100% standalone on GitHub Pages or file:// with zero CORS issues."""

import base64
import json
import pathlib

ROOT = pathlib.Path(__file__).resolve().parent.parent

FILES = [
    "stage0/hex0.hex0",
    "stage0/hex1.hex0",
    "stage1/asm0.hex1",
    "stage2/c0.asm",
    "stage3/c1.c",
    "stage4/asm1.c",
    "stage4/boot2wasm.c",
    "examples/primes.c",
    "examples/quicksort.c",
    "examples/fib.c",
    "examples/struct_switch.c",
    "examples/lisp.c",
    "examples/lz77.c",
    "examples/json.c",
    "experiments/login.c",
]

data = {
    "hex0_b64": base64.b64encode((ROOT / "stage0" / "hex0.bin").read_bytes()).decode("ascii"),
    "files": {rel: (ROOT / rel).read_text(encoding="utf-8") for rel in FILES},
}

out = ROOT / "docs" / "bundle.js"
out.write_text("window.MINIBOOTSTRAP_BUNDLE = " + json.dumps(data) + ";\n", encoding="utf-8")
print(f"Wrote {out} ({out.stat().st_size} bytes)")
