# Third-Party Libraries

This directory contains permissively licensed, standalone embedded libraries shipped directly with VeebhaOS.

## 1. `tjpgdec/` — ChaN TJpgDec R0.03
- **Upstream**: http://elm-chan.org/fsw/tjpgd/00index.html (`tjpgd3.zip`)
- **License**: ChaN open-source license (permissive free software; copyright notice retained in `tjpgd.c` / `tjpgd.h`).
- **Role**: Primary streaming Baseline (`SOF0`) JPEG decoder outputting native RGB565 with `1/1`..`1/8` IDCT prescaling (~8 KB temporary pool RAM).
- **Local Config**: `tjpgdcnf.h` tuned for `JD_SZBUF=2048`, `JD_FORMAT=1` (RGB565), `JD_USE_SCALE=1`, `JD_TBLCLIP=1`, `JD_FASTDECODE=1`.

## 2. `stb/` — `stb_image.h` v2.34
- **Upstream**: https://github.com/nothings/stb (`stb_image.h`)
- **License**: Dual Public Domain / MIT (see bottom of `stb_image.h`).
- **Role**: Fallback Progressive (`SOF2`) and extended JPEG decoder wrapped cleanly in `stbi_jpg.c` / `stbi_jpg.h` with `STBI_ONLY_JPEG`, `STBI_NO_HDR`, `STBI_NO_LINEAR`, `STBI_NO_STDIO`, `STBI_NO_SIMD`, `STBI_NO_THREAD_LOCALS`, and `STBI_MAX_DIMENSIONS=1600`.
- **Local Patches to `stb_image.h`**:
  1. `stbi__jpeg_finish()`: frees `z->img_comp[n].raw_coeff` immediately after component IDCT finishes, before RGB conversion allocates the output buffer.
  2. `stbi__decode_jpeg_header()` / component alloc loop: allocates all `raw_data[0..img_n-1]` first and all `raw_coeff[0..img_n-1]` second so freeing `raw_coeff` coalesces cleanly into a single contiguous block in FreeRTOS `heap_4`.
