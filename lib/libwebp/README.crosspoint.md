# Vendored libwebp (decoder only)

Trimmed copy of libwebp 1.6.0 (https://storage.googleapis.com/downloads.webmproject.org/releases/webp/libwebp-1.6.0.tar.gz,
sha256 e4ab7009bf0629fd11982d4c2aa83964cf244cffba7347ecd39019a9e38c4564),
BSD-3-Clause plus the patent grant in `PATENTS`; see `COPYING` and `AUTHORS`.

Kept, matching upstream's `libwebpdecoder` source lists plus the demuxer:

- `src/dec/` — all 10 decoder sources and their headers.
- `src/dsp/` — the 9 scalar (non-SIMD) decode sources; no NEON/SSE/MIPS/MSA
  variants, no encoder DSP (`cost`, `enc`, `lossless_enc`, `ssim`).
- `src/utils/` — the 10 decoder utility sources; no bit-writer, Huffman-encode
  or quant-levels encoder utilities.
- `src/demux/demux.c` — frame iteration for animated WebP first frames.
  `anim_decode.c` (full-canvas compositing) is not included.
- `src/webp/` — public headers `decode.h`, `demux.h`, `types.h`,
  `format_constants.h`, `mux_types.h`, plus `encode.h` and `mux.h`, which
  three decoder sources include for declarations only; no encoder or muxer
  code is compiled.

Build notes:

- No `HAVE_CONFIG_H`, so `src/dsp/cpu.c` uses its portable CPU detection and
  every DSP function resolves to the scalar implementation.
- `WEBP_REDUCE_SIZE` must stay undefined: it removes the rescaler that scaled
  decoding (`use_scaling`) depends on.
- Threading stays off (`WEBP_USE_THREAD` undefined); `thread_utils.c` compiles
  to stubs.
- The library is only referenced from code gated on `BOARD_HAS_PSRAM`
  (`CROSSPOINT_WEBP`). PlatformIO's dependency finder does not evaluate the
  gate, so no-PSRAM builds still compile these sources, but nothing
  references them and the linker drops them: zero flash/RAM cost there,
  at the price of compile time (same trade-off as FreeInkFont/FreeType).

Local patches to upstream sources (re-apply on update; each is marked
"CrossPoint patch" in the source):

- `src/dec/frame_dec.c`: do not reserve an alpha plane in the frame memory
  block. `AllocateAlphaPlane` allocates its own plane and replaces
  `dec->alpha_plane` before decoding, so the reservation (width x height
  bytes) stayed live but unused.
- `src/dsp/rescaler.c`: `fy_scale == 0` in the vertical-expansion export
  means unity scale. `WEBP_RESCALER_FRAC(1, x_add)` truncates 2^32 to 0
  when `x_add == 1` (one-pixel-wide source enlarged vertically), which
  exported every channel, alpha included, as 0.
- `src/utils/huffman_utils.c`: exact-fit Huffman tables reuse the current
  segment (`>` instead of `>=` in the capacity check).

To update, re-copy the same file set from the new release tarball, re-apply
the patches above, and bump `version` in `library.json`.
