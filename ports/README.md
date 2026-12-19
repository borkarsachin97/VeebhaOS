# External Emulator & Runtime Port Patches

VeebhaOS does not vendor third-party emulator/JVM source trees in Git. Instead, this directory stores pinned upstream references and unified patches for:

1. **gnuboy** (GPL-2.0) — Game Boy / Game Boy Color emulator (`ports/gnuboy.patch`)
   - Upstream: `https://github.com/rofl0r/gnuboy/archive/c367bb4ba96fb07cd62f72f5ecb43aeff7012564.zip`
   - SHA-256: `ba23d18746d339e5b04c38cc2b3a6fce9c0889298f2f64dc5efd1bbd3d60084e`
   - Includes: rotated scanline hook (`VEEBHA_GB_ROTATE`), fast file loader (`fseek`/`ftell`), and demand-paged 16 KB LRU ROM bank cache for 2–8 MB `.gbc` ROMs.

2. **InfoNES** (Apache-2.0 upstream `jay-kumogata/InfoNES`; `InfoNES.cpp` ISRAM/scanline patches) — NES emulator (`ports/infones.patch`)
   - Upstream: `https://github.com/jay-kumogata/InfoNES/archive/363bac8bbb030c3d3708ab32cd719ae6b2919971.zip`
   - SHA-256: `7422ce19b1bd085298a6d6b22cc4ba862030c5a01ae665ff02799155d5af9a8a`
   - Includes: line-buffer + ISRAM pinning (`K6502_REGS`, `PPURAM`, `SPRRAM`, `.isram_text`), fast `K6502_Fetch`, 32-bit scanline writes, APU bugfixes, and `InfoNES_LineDone` hook.

3. **nano_j2me** (MIT, plus `Terminus-OFL.txt` OFL-1.1 console bitmap font) — J2ME / MIDP 2.0 runtime (`ports/nano_j2me.patch`)
   - Upstream: `https://github.com/lucinhu/nano_j2me` @ commit `d79e9f4` (upstream absorbed VeebhaOS core/graphics optimizations and MIPS32 JIT in `6a6156d`)
   - Includes: `NJ_VEEBHA_LITE` optional-module exclusion guards (`nj_builtins.c`, `nj_lib_system.c`, `nj_native.c`), Terminus console font (`nj_font_data_console.h`), and optional `CONFIG_BOARD_OBTEL_B10` profiling counters.

## Applying Patches

```sh
mkdir -p build/ports_src

# 1. gnuboy
curl -fL -o build/ports_src/gnuboy.zip \
  https://github.com/rofl0r/gnuboy/archive/c367bb4ba96fb07cd62f72f5ecb43aeff7012564.zip
echo "ba23d18746d339e5b04c38cc2b3a6fce9c0889298f2f64dc5efd1bbd3d60084e  build/ports_src/gnuboy.zip" | sha256sum -c -
unzip -q build/ports_src/gnuboy.zip -d build/ports_src
mv build/ports_src/gnuboy-c367bb4ba96fb07cd62f72f5ecb43aeff7012564 build/ports_src/gnuboy
patch -d build/ports_src/gnuboy -p1 < ports/gnuboy.patch

# 2. InfoNES
curl -fL -o build/ports_src/infones.zip \
  https://github.com/jay-kumogata/InfoNES/archive/363bac8bbb030c3d3708ab32cd719ae6b2919971.zip
echo "7422ce19b1bd085298a6d6b22cc4ba862030c5a01ae665ff02799155d5af9a8a  build/ports_src/infones.zip" | sha256sum -c -
unzip -q build/ports_src/infones.zip -d build/ports_src
mv build/ports_src/InfoNES-363bac8bbb030c3d3708ab32cd719ae6b2919971 build/ports_src/infones
cp -a build/ports_src/infones/src build/ports_src/infones_prep
rm -rf build/ports_src/infones_prep/{doc,linux,win32,ppc2002,ppc2003,sdl,zaurus}
find build/ports_src/infones_prep -type f -exec sed -i 's/\r$//' {} +
patch -d build/ports_src/infones_prep -p1 < ports/infones.patch

# 3. nano_j2me
git clone https://github.com/lucinhu/nano_j2me build/ports_src/nano_j2me
git -C build/ports_src/nano_j2me checkout d79e9f4
rm -rf build/ports_src/nano_j2me/.git build/ports_src/nano_j2me/src/gfx/nj_font_cjk*.h
patch -d build/ports_src/nano_j2me -p1 < ports/nano_j2me.patch
```
