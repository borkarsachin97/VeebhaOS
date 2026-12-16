# Desktop Simulator Quickstart Guide

This guide covers building, running, and testing **VeebhaOS v2.0** on desktop environments using the native SDL2 Direct-RGB565 simulator (`boards/simulator/sim_ui_main.c`).

---

## 1. Prerequisites

The VeebhaOS desktop simulator requires GCC/Clang, `make`, and the SDL2 development libraries.

### Debian / Ubuntu / Linux Mint / WSL
```bash
sudo apt update
sudo apt install -y build-essential libsdl2-dev python3
```

### Fedora / RHEL
```bash
sudo dnf install -y gcc make SDL2-devel python3
```

### Arch Linux / Manjaro
```bash
sudo pacman -S --needed base-devel sdl2 python
```

### macOS (Homebrew)
```bash
brew install sdl2 python3
```

---

## 2. Building & Launching the Simulator

```bash
# Build native SDL2 binary (build/veebha_ui_sim)
make build

# Build and launch SDL2 simulator window + TCP Agent Shell on 127.0.0.1:2323
make sim

# Run headless server mode (no SDL window, TCP 2323 shell only)
./build/veebha_ui_sim --server
```

---

## 3. Simulator Keypad Controls

The simulator opens a 2x-scaled 176x220 portrait window and maps PC keyboard keys directly to `key_event_t` values (`map_sdl_key` in `boards/simulator/sim_ui_main.c`):

| Feature Phone Key | PC Key | Description |
| :--- | :--- | :--- |
| **D-Pad Up / Down / Left / Right** | Arrow Keys | Directional focus & game controls |
| **OK / Center (`KEY_CENTER`)** | `Enter` / `Space` / Numpad `Enter` | Select item / primary confirm |
| **Left Softkey (`KEY_LSOFT`)** | `Left Alt` / `F1` / `[` | Action above Left Softkey |
| **Right Softkey (`KEY_RSOFT`)** | `Right Alt` / `F2` / `]` / `Backspace` / `Delete` | Action above Right Softkey (Back / Exit) |
| **Dial Key (`KEY_DIAL`)** | `C` | Call / Dialer / Long-press Quick Settings |
| **End / Power Key (`KEY_END`)** | `E` / `P` / `Escape` / `End` | Return Home / Pause overlay in J2ME |
| **Numeric `0`–`9`** | Top row `0`–`9` or Numpad `0`–`9` | Digit entry, T9 input, game controls |
| **Star (`*`) / Hash (`#`)** | `*` / `#` | Hold `*`: lock/switcher; `#`: T9 input mode |

---

## 4. Automated Test & Sanitizer Verification

VeebhaOS includes an automated headless UI & Agent Shell verification mode (`--test`):

```bash
# Build & run automated test suite (Home, 3x3 Launcher, Quick Panel, Games, Monitor, DB, Shell shot)
make test

# Build & run with AddressSanitizer + UndefinedBehaviorSanitizer
make asan
```

### Connecting the Remote Shell Client
While `make sim` or `./build/veebha_ui_sim --server` is running:
```bash
python3 tools/veebha-shell.py shot /tmp/frame.png
python3 tools/veebha-shell.py key down center
python3 tools/veebha-shell.py cmd ps
```
