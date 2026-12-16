# Remote Agent & Hardware Debug Shell (`veebha_shell.c` & `veebha-shell.py`)

VeebhaOS v2.0 ships an interactive command-line and binary transfer shell ([`sdk/ui/src/veebha_shell.c`](../../sdk/ui/src/veebha_shell.c)) paired with a zero-dependency Python 3 host client ([`tools/veebha-shell.py`](../../tools/veebha-shell.py)). It operates identically over **USB CDC-ACM** (`/dev/ttyACM*`), **Hardware UART** (`/dev/ttyUSB*`), or **Desktop Simulator TCP (`127.0.0.1:2323`)**.

---

## 1. Connecting to the Shell

`tools/veebha-shell.py` auto-detects connected USB serial devices or falls back to the desktop simulator TCP socket:

```bash
# Open interactive 'veebha> ' console
python3 tools/veebha-shell.py

# Capture live 176x220 RGB565 framebuffer (IEEE CRC32 verified) to PNG
python3 tools/veebha-shell.py shot screen.png

# Inject UI navigation keys remotely
python3 tools/veebha-shell.py key down center

# Launch a native app directly
python3 tools/veebha-shell.py open music

# Print live system telemetry, heap, USB & screen stack state
python3 tools/veebha-shell.py cmd ps
```

---

## 2. Standard Built-in Commands

Every target (Simulator, Linux, and RTOS) exposes these core shell commands:

| Command | Arguments | Description |
| :--- | :--- | :--- |
| **`help`** | — | List registered commands |
| **`shot`** | — | Stream `DATA <bytes>` + raw RGB565 framebuffer + `END <crc32_hex>` |
| **`key`** | `<name>...` | Inject key presses (`up`, `down`, `left`, `right`, `center`, `lsoft`, `rsoft`, `0..9`, `*`, `#`, `dial`, `end`) |
| **`open`** | `<app>` | Open a built-in screen (e.g., `music`, `files`, `snake`, `monitor`, `graphs`, `chip8`) |
| **`close`** | — | Pop screens back to the Home screen |
| **`ps` / `info` / `sys`** | — | Display CPU, heap, audio, USB, and UI stack telemetry |
| **`db`** | `[list\|get\|set]` | Inspect or update `VDB1` configuration database entries |
| **`echo`** | `<text>` | Echo text back to console |

---

## 3. Optional Hardware Diagnostics (`BOARD_HAS_SHELL_HW_DEBUG`)

When an external hardware BSP enables `BOARD_HAS_HAL_PMD`, `BOARD_HAS_HAL_SYS_STATS`, or `BOARD_HAS_SHELL_HW_DEBUG=1`, additional bare-metal inspection commands become available:

* **`peek <ADDR> [N] [b|h|w]` / `poke <ADDR> <VAL> [b|h|w]`**: Live RAM and hardware register read/write.
* **`torch [on|off|toggle|level 0..7]`**: Hardware flashlight control.
* **`bl <0..255>`**: Live LCD backlight PWM adjustment.
* **`freq <MHz>`**: Live SoC CPU clock scaling (e.g., `26`, `52`, `104`, `208`, `312` on RDA8809).
* **`reboot`**: Trigger hardware watchdog soft reset.

---

## 4. Registering Custom App Shell Commands

Boards or subsystems can attach domain-specific commands via [`sdk/ui/include/veebha_shell.h`](../../sdk/ui/include/veebha_shell.h):

```c
static void cmd_hello(int argc, char **argv, veebha_shell_out_fn out_fn, void *ctx) {
    (void)argc; (void)argv;
    const char *msg = "Hello from VeebhaOS v2.0!\n";
    out_fn((const uint8_t *)msg, strlen(msg), ctx);
}

/* During init: */
veebha_shell_register_cmd("hello", cmd_hello);
```
