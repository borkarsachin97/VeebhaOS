# VeebhaOS v2.0 — Release Manifesto & Author Note

### The Philosophy: True Hardware Sovereignty

When we purchase hardware and pay for the device, we own it. Because we own it, we must have the absolute right to inspect, control, and modify the code running on it. This fundamental truth drives the entire free and open-source software movement.

Today, open computing thrives on desktops, servers, and modern smartphones through Linux distributions and open mobile operating systems. Yet, the feature phone ecosystem remains largely locked down—hidden behind proprietary blobs, closed vendor firmware, and intentional obsolescence. Millions of capable, low-power devices end up as electronic waste simply because their software stacks are walled gardens.

Rooted in self-reliance and practical open engineering, I, **Sachin Arunrao Borkar (@vixxkigoli)**, am releasing **VeebhaOS v2.0**.

---

### What VeebhaOS v2.0 Delivers

VeebhaOS is a lightweight, freestanding C99 embedded operating system engineered specifically for feature phones and deeply constrained MIPS/ARM silicon.

I do not claim it is universally perfect or finished. What I do claim is that **it runs smoothly on real silicon with zero external UI toolkit dependencies, and its capability-driven architecture makes porting new hardware straightforward and clean.**

* **Direct RGB565 Native UI Engine (Zero LVGL):** Inspired by [@Flee-Time](https://github.com/Flee-Time)'s [SM-B310E](https://github.com/Flee-Time/SM-B310E/) UI architecture, VeebhaOS v2.0 replaces LVGL with a sleek, warm, pure-integer RGB565 framebuffer renderer (`sdk/ui/`), eliminating toolkit bloat and frame drops on low-clock targets.
* **Dual-Kernel Portability:** Architected to run natively on top of FreeRTOS for bare-metal targets while supporting Linux kernel/userspace targets (such as Reliance JioPhone F320B) and an SDL2 desktop simulator.
* **Capability-Driven Out-of-Tree BSPs:** Hardware-specific vendor headers and proprietary blobs stay outside the core repository via `BSP_DIR=<path>` and clean `BOARD_HAS_*` capability flags in `boards/board_config.h`.
* **Clean Third-Party Patch Model:** External emulator and Java ME cores (`gnuboy`, `InfoNES`, `nano_j2me`) are maintained as clean integration patches in `ports/` rather than bundled vendor forks.
* **Multi-Target Verified:** VeebhaOS v2.0 is verified and running across:
  1. Physical bare-metal silicon via out-of-tree BSP integration (e.g., RDA8809 MIPS32).
  2. Linux ARMv7 feature phone userspace (`boards/jio_f320b/`).
  3. Native SDL2 desktop simulator + ASan/UBSan automated test suite (`boards/simulator/`).

---

### Continuing Focus

1. **Broad Device Coverage:** Expand hardware HAL implementations cleanly through `BOARD_HAS_*` capabilities across additional MIPS/ARM feature phones.
2. **Resolution & Localization:** Scale layouts cleanly via display macros (`LCD_WIDTH`, `LCD_HEIGHT`, `UI_TOP`, `UI_BOTTOM`) and expand multilingual glyph support alongside Latin and Devanagari.
3. **Deterministic Performance:** Continue squeezing maximum throughput out of integer blitters, DMA transfers, and on-chip SRAM without floating-point dependencies.

---

With this resolution and commitment to open engineering, I hereby release **VeebhaOS v2.0**.

**Sachin Arunrao Borkar**  
*Alias: @vixxkigoli*
