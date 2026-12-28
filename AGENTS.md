# bw1-native

Native source port of Black & White (BW1W120) built from the reconstructed sources in
`external/bw1-decomp` (submodule; LinusU/bw1-decomp, branch `native-v2`, rebased onto its `equivalent-units`,
which is rebased onto openblack/bw1-decomp).

## Layout

- `external/bw1-decomp/` — the decompilation. Game logic lives there. Only two branches of the fork are
  modified: `equivalent-units` for functionally-correct, non-matching implementations of missing game
  code, `native-v2` for minimal portability fixes guarded by `#ifdef BW1_NATIVE` where an upstream file
  cannot compile natively. Prefer fixing things on this side (compat headers, prelude) over touching
  upstream files.
- `compat/include/` — source-compatible replacements for Win32/CRT/DirectX headers. Types keep Win32
  widths (`DWORD`, `LONG` are 32-bit), handles/pointers are native 64-bit.
  `bw1_native_prelude.h` is force-included into every decomp unit.
- `compat/src/` — implementations of those APIs on SDL3 (window, input, audio, files, timing) and
  SDL GPU (DirectDraw / Direct3D 7).
- `native/skip-units.txt` — upstream units deliberately not compiled, with reasons.
- `tools/` — `dump_units.py` (unit list from upstream configure.py), `gen_units_cmake.py`,
  `census.py` (error summary of a `ninja -k 0` log), trap-stub generator, disassembly helpers.
- `tools/x87_single.py` — launches the compiler for the decomp units, so that floating point has the
  original's precision. `tools/float_orders.json` has the original's order for sums and products by line
  and column. Make it again when lines of the decomp change, or replays drift from the original:
  `.venv/bin/python tools/float_orders.py build` (needs LLVM 22's `opt`, about a minute), then rebuild.

## Build

```
python3 -m venv .venv && .venv/bin/pip install pefile capstone
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug
ninja -C build -k 0 > build/build.log 2>&1; .venv/bin/python tools/census.py build/build.log
```

Parallel agents must use their own build directory (`-B build-<name>`); never run ninja in another
agent's build directory.

## Rules

- Decomp code is compiled with `-fshort-wchar` (wchar_t is UTF-16, as in the game's data) and
  `-fsigned-char`. Wide-string CRT functions come from compat, not libc.
- Original x86 `static_assert` layout checks are compiled out (see `compat/include/assert.h`).
- Preserve on-disk formats. Do not convert `long` wholesale; fix specific width-dependent code.
- Missing functions must fail loudly (generated trap stubs), never silently succeed.
- Do not copy Microsoft SDK headers verbatim; write declarations from API documentation.
