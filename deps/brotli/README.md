# Bundled Brotli decoder (WOFF2)

`brotlidec.dll` is dynamically loaded by `src/WicFont.cpp` to decode WOFF2
fonts (the bundled FFmpeg DLLs export no Brotli symbols). It must sit beside
`StarPlayer.exe` / `StarPlayerShellExt.dll` in the install dir and in the
portable zip (`x64/` and `x86/`), matching the FFmpeg DLL placement.
`STARPLAYER_BROTLI_DLL` overrides the path. Without it, WOFF2 fonts fail to
load cleanly; everything else is unaffected.

## Provenance

- Upstream: google/brotli **v1.1.0** (MIT, see `LICENSE` in this directory
  and `../brotli_x86/LICENSE`), matching the system libbrotli 1.1.0.
- No mingw brotli package exists in apt and the project mingw toolchain
  ships none, so these were built from source on 2026-12-22.
- Source tarball: `https://github.com/google/brotli/archive/refs/tags/v1.1.0.tar.gz`
  SHA-256 `e720a6ca29428b803f4ad165371771f5398faba397edf6778837a18599ea13ff`.
  The extracted tree was diffed identical against Ubuntu's
  `brotli_1.1.0.orig.tar.gz` (archive.ubuntu.com pool, SHA-256
  `10973f4b4199eafa1d5735ef661ddb2ec2f97319ee9fd1824d4aabe08cff5265`).
- Single self-contained DLL (upstream splits common/dec into two DLLs;
  WicFont loads only `brotlidec.dll`, so common+dec are linked together).
  Imports only KERNEL32.dll + msvcrt.dll; exports the full decoder API
  including `BrotliDecoderDecompress`.

## Build

```sh
SRC=<brotli-1.1.0>/c
# x64 (use i686-w64-mingw32-gcc-posix + deps/brotli_x86/bin for x86)
x86_64-w64-mingw32-gcc-posix -O2 -shared -static-libgcc \
  -DBROTLI_SHARED_COMPILATION -DBROTLIDEC_SHARED_COMPILATION \
  -DBROTLICOMMON_SHARED_COMPILATION -I$SRC/include \
  $SRC/common/*.c $SRC/dec/*.c -o deps/brotli/bin/brotlidec.dll
x86_64-w64-mingw32-strip deps/brotli/bin/brotlidec.dll
```

## Artifacts (2026-12-22 build)

| File | Size | SHA-256 |
|---|---|---|
| `deps/brotli/bin/brotlidec.dll` (x64) | 180224 | `281501f8e75229aa2fa9687211cd9577301164e1e0e2f080d251c39761ca0fc4` |
| `deps/brotli_x86/bin/brotlidec.dll` (x86) | 181774 | `20f36e0cff7e48562295054ef6292c069beb987f9e1c4146c03e063b8fc66377` |

Installers: `installer/StarPlayer.iss` (x64), `StarPlayer_x86.iss` and
`StarPlayer_XP.iss` (x86) copy the DLL + `LICENSE-brotli.txt` into `{app}`.
Portable packaging must copy the same two files beside each exe.
