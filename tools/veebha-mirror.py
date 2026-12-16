#!/usr/bin/env python3
"""VeebhaOS v2.0 — Live Desktop Screen Mirror & Remote Keypad Controller.

Connects to hardware (OBTEL B10 / SM-B310E via USB CDC-ACM /dev/ttyACM0 or UART)
or PC Simulator (TCP 127.0.0.1:2323).

Features:
  - Live display mirroring at 1-10 FPS (176x220 RGB565 scaled 2x/3x crisp pixel-art)
  - Remote keypad control using PC keyboard:
      Arrow keys     -> D-pad (Up, Down, Left, Right)
      Enter / Space  -> Center / OK
      F1 / Q / [     -> Left Softkey
      F2 / E / ]     -> Right Softkey / Back
      Esc / Backsp   -> Right Softkey / Back / Close
      0-9            -> Numeric keypad 0-9
      * / #          -> Asterisk and Hash
      C / Insert     -> Call / Green key
      P / Delete     -> Power / End key
  - Interactive on-screen virtual keypad for mouse control
  - Toggleable diagnostic sidebar (auto-updates every 5s with live battery, CPU, heap, tasks)
  - Quick action buttons (Sync RTC, Screenshot, Toggle Torch, App Launcher)

Only uses the Python 3 standard library (tkinter, socket, select, zlib, struct).
SPDX-License-Identifier: MIT
"""

import argparse
import os
from pathlib import Path
import queue
import select
import socket
import struct
import sys
import threading
import time
import tkinter as tk
from tkinter import ttk, messagebox, filedialog
import zlib

PROMPT = b'veebha> '
LCD_WIDTH = 176
LCD_HEIGHT = 220

# Precompute 65536-entry RGB565 to RGB24 lookup table for ultra-fast frame conversion
_LUT_RGB = [
    bytes((
        ((v >> 11) & 0x1F) * 255 // 31,
        ((v >> 5) & 0x3F) * 255 // 63,
        (v & 0x1F) * 255 // 31
    ))
    for v in range(65536)
]
_PPM_HEADER = f'P6\n{LCD_WIDTH} {LCD_HEIGHT}\n255\n'.encode('ascii')


def rgb565_to_ppm(raw_565):
    """Converts 77440 bytes of raw little-endian RGB565 to PPM binary image format."""
    words = struct.unpack(f'<{LCD_WIDTH * LCD_HEIGHT}H', raw_565)
    return _PPM_HEADER + b''.join(_LUT_RGB[w] for w in words)


def rgb565_to_png(rgb565, width=LCD_WIDTH, height=LCD_HEIGHT):
    """Encodes raw RGB565 to standalone PNG file bytes using zlib."""
    rows = []
    for y in range(height):
        row = bytearray(b'\0')
        for x in range(width):
            v = struct.unpack_from('<H', rgb565, (y * width + x) * 2)[0]
            r = ((v >> 11) & 0x1F) * 255 // 31
            g = ((v >> 5) & 0x3F) * 255 // 63
            b = (v & 0x1F) * 255 // 31
            row += bytes((r, g, b))
        rows.append(bytes(row))

    def chunk(kind, data):
        return (struct.pack('>I', len(data)) + kind + data +
                struct.pack('>I', zlib.crc32(kind + data)))

    ihdr = struct.pack('>IIBBBBB', width, height, 8, 2, 0, 0, 0)
    return (b'\x89PNG\r\n\x1a\n' +
            chunk(b'IHDR', ihdr) +
            chunk(b'IDAT', zlib.compress(b''.join(rows))) +
            chunk(b'IEND', b''))


class SerialTransport:
    """Standard-library raw POSIX tty transport (no pyserial dependency)."""
    def __init__(self, dev_path, baud=115200, timeout=5.0):
        import termios
        self.dev_path = dev_path
        self.timeout = timeout
        self.fd = os.open(dev_path, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)

        attrs = termios.tcgetattr(self.fd)
        baud_map = {
            9600: termios.B9600,
            19200: termios.B19200,
            38400: termios.B38400,
            57600: termios.B57600,
            115200: termios.B115200,
            230400: termios.B230400,
            460800: termios.B460800,
            921600: termios.B921600,
        }
        bconst = baud_map.get(baud, termios.B115200)
        attrs[0] = 0  # iflag
        attrs[1] = 0  # oflag
        attrs[2] = termios.CS8 | termios.CREAD | termios.CLOCAL  # cflag
        attrs[3] = 0  # lflag
        attrs[4] = bconst  # ispeed
        attrs[5] = bconst  # ospeed
        termios.tcsetattr(self.fd, termios.TCSANOW, attrs)
        termios.tcflush(self.fd, termios.TCIOFLUSH)

    def recv(self, max_bytes=65536):
        r, _, _ = select.select([self.fd], [], [], self.timeout)
        if not r:
            raise TimeoutError(f'serial read timeout on {self.dev_path}')
        return os.read(self.fd, max_bytes)

    def sendall(self, data):
        view = memoryview(data)
        sent = 0
        while sent < len(data):
            _, w, _ = select.select([], [self.fd], [], self.timeout)
            if not w:
                raise TimeoutError(f'serial write timeout on {self.dev_path}')
            n = os.write(self.fd, view[sent:sent + 4096])
            sent += n

    def close(self):
        if self.fd >= 0:
            try:
                os.close(self.fd)
            except OSError:
                pass
            self.fd = -1


class ConnectionWorker(threading.Thread):
    """Background worker managing connection, frame streaming, and commands."""
    def __init__(self, target_config, on_frame, on_telemetry, on_status):
        super().__init__(daemon=True)
        self.config = target_config  # dict: tty, baud, host, port
        self.on_frame = on_frame
        self.on_telemetry = on_telemetry
        self.on_status = on_status

        self.running = True
        self.cmd_queue = queue.Queue()
        self.tp = None
        self.buf = b''
        self.target_fps = 5.0
        self.latest_raw_fb = None
        self.lock = threading.Lock()

    def _connect(self):
        tty = self.config.get('tty')
        host = self.config.get('host')
        port = self.config.get('port', 2323)
        baud = self.config.get('baud', 115200)

        # 1. Specified tty
        if tty:
            self.on_status(f'Connecting to {tty}...')
            return SerialTransport(tty, baud=baud, timeout=4.0), f'Serial: {tty}'

        # 2. Specified host
        if host:
            self.on_status(f'Connecting to {host}:{port}...')
            sock = socket.create_connection((host, port), timeout=4.0)
            sock.settimeout(5.0)
            return sock, f'TCP: {host}:{port}'

        # 3. Auto-detect: check /dev/ttyACM0, /dev/ttyACM1 first
        for candidate in ('/dev/ttyACM0', '/dev/ttyACM1'):
            if os.path.exists(candidate):
                try:
                    self.on_status(f'Checking {candidate}...')
                    tp = SerialTransport(candidate, baud=baud, timeout=3.0)
                    return tp, f'USB: {candidate}'
                except Exception:
                    pass

        # 4. Auto-detect: check TCP 127.0.0.1:2323 (Simulator)
        try:
            sock = socket.create_connection(('127.0.0.1', port), timeout=1.5)
            sock.settimeout(5.0)
            return sock, f'Simulator (TCP 127.0.0.1:{port})'
        except OSError:
            pass

        raise ConnectionError('No device detected on /dev/ttyACM0 or TCP 127.0.0.1:2323')

    def _fill(self):
        chunk = self.tp.recv(65536)
        if not chunk:
            raise ConnectionError('Connection closed by device')
        self.buf += chunk

    def _read_until(self, marker, timeout=4.0):
        start = time.time()
        while marker not in self.buf:
            if time.time() - start > timeout:
                raise TimeoutError(f'Timed out waiting for {marker}')
            self._fill()
        i = self.buf.index(marker) + len(marker)
        out, self.buf = self.buf[:i], self.buf[i:]
        return out

    def _read_exact(self, n, timeout=6.0):
        start = time.time()
        while len(self.buf) < n:
            if time.time() - start > timeout:
                raise TimeoutError(f'Timed out waiting for {n} bytes (got {len(self.buf)})')
            self._fill()
        out, self.buf = self.buf[:n], self.buf[n:]
        return out

    def _exec_command(self, cmd_line):
        """Executes a command and returns the text before veebha> prompt."""
        self.tp.sendall(cmd_line.encode() + b'\n')
        res = self._read_until(PROMPT, timeout=4.0)
        return res[:-len(PROMPT)].decode(errors='replace').strip()

    def _fetch_frame(self):
        """Requests shot and reads the 77440 bytes RGB565 framebuffer."""
        self.tp.sendall(b'shot\n')
        head = self._read_until(b'\n', timeout=4.0).decode(errors='replace').strip()
        while head.startswith('veebha>'):
            head = head[len('veebha>'):].strip()
        if not head.startswith('DATA '):
            self._read_until(PROMPT, timeout=2.0)
            return None
        size = int(head.split()[1])
        raw = self._read_exact(size, timeout=5.0)
        end = self._read_until(PROMPT, timeout=3.0)[:-len(PROMPT)].decode(errors='replace').strip()
        want_crc = f'END {zlib.crc32(raw):08x}'
        if end != want_crc:
            return None
        return raw

    def run(self):
        while self.running:
            # Connect loop
            transport = None
            info_str = ''
            try:
                transport, info_str = self._connect()
                self.tp = transport
                self.buf = b''
                # Send newline to sync prompt
                self.tp.sendall(b'\n')
                self._read_until(PROMPT, timeout=3.0)
                self.on_status(f'Connected: {info_str}')
            except Exception as e:
                self.on_status(f'Waiting for device ({e})...')
                time.sleep(2.0)
                continue

            last_telemetry_time = 0.0
            last_frame_time = 0.0

            while self.running:
                now = time.time()

                # 1. Process all pending user commands / keypresses immediately
                cmd_handled = False
                while not self.cmd_queue.empty():
                    item = self.cmd_queue.get_nowait()
                    cmd_type, payload, callback = item
                    try:
                        res = self._exec_command(payload)
                        cmd_handled = True
                        if callback:
                            callback(res)
                    except Exception as e:
                        self.on_status(f'Cmd error: {e}')
                        break

                if not self.running:
                    break

                # 2. Check 5-second telemetry timer
                if now - last_telemetry_time >= 5.0:
                    last_telemetry_time = now
                    try:
                        ps_out = self._exec_command('ps')
                        top_out = self._exec_command('top')
                        tasks_out = self._exec_command('tasks')
                        self.on_telemetry({
                            'ps': ps_out,
                            'top': top_out,
                            'tasks': tasks_out,
                            'time': now
                        })
                    except Exception as e:
                        self.on_status(f'Telemetry read failed: {e}')
                        break

                # 3. Stream next screen frame
                frame_interval = 1.0 / max(0.5, self.target_fps)
                if now - last_frame_time >= frame_interval:
                    try:
                        t0 = time.perf_counter()
                        raw_fb = self._fetch_frame()
                        t1 = time.perf_counter()
                        if raw_fb and len(raw_fb) == LCD_WIDTH * LCD_HEIGHT * 2:
                            self.latest_raw_fb = raw_fb
                            ppm_data = rgb565_to_ppm(raw_fb)
                            transfer_ms = (t1 - t0) * 1000.0
                            self.on_frame(ppm_data, transfer_ms)
                            last_frame_time = time.time()
                    except Exception as e:
                        self.on_status(f'Frame capture failed: {e}')
                        break
                else:
                    # Brief sleep to keep CPU idle
                    time.sleep(0.010)

            # Cleanup broken transport
            if self.tp:
                try:
                    self.tp.close()
                except Exception:
                    pass
                self.tp = None
            time.sleep(1.0)

    def inject_key(self, key_name):
        """Enqueues high-priority key command."""
        self.cmd_queue.put(('key', f'key {key_name}', None))

    def send_cmd(self, cmd_line, callback=None):
        """Enqueues arbitrary shell command."""
        self.cmd_queue.put(('cmd', cmd_line, callback))

    def stop(self):
        self.running = False
        if self.tp:
            try:
                self.tp.close()
            except Exception:
                pass


class MirrorApp:
    def __init__(self, root, args):
        self.root = root
        self.args = args
        self.scale = args.scale
        self.sidebar_visible = True

        self.root.title("VeebhaOS v2.0 — Screen Mirror & Remote Control")
        self.root.configure(bg="#181825")
        self.root.minsize(420, 600)

        # Telemetry storage
        self.telemetry = {}
        self.frame_count = 0
        self.fps_start = time.time()
        self.fps_val = 0.0
        self.cur_img = None
        self.cur_zoomed_img = None

        # Build UI layout
        self._build_toolbar()
        self._build_main_area()
        self._build_statusbar()

        # Keyboard event binding
        self._bind_keys()

        # Start worker thread
        config = {
            'tty': args.tty,
            'baud': args.baud,
            'host': args.host,
            'port': args.port,
        }
        self.worker = ConnectionWorker(
            config,
            on_frame=self._on_frame_thread,
            on_telemetry=self._on_telemetry_thread,
            on_status=self._on_status_thread
        )
        self.worker.start()

        # Window closing handler
        self.root.protocol("WM_DELETE_WINDOW", self._on_close)

        # Periodic UI update ticker (100 ms)
        self.root.after(100, self._ui_tick)

    def _build_toolbar(self):
        tb = tk.Frame(self.root, bg="#1e1e2e", height=42, padx=8, pady=4)
        tb.pack(fill=tk.X, side=tk.TOP)

        title_lbl = tk.Label(
            tb, text="📱 VeebhaOS Remote",
            font=("DejaVu Sans", 11, "bold"),
            fg="#89b4fa", bg="#1e1e2e"
        )
        title_lbl.pack(side=tk.LEFT, padx=4)

        # Scale selector
        scale_lbl = tk.Label(tb, text="Scale:", font=("DejaVu Sans", 9), fg="#a6adc8", bg="#1e1e2e")
        scale_lbl.pack(side=tk.LEFT, padx=(12, 2))

        self.scale_var = tk.IntVar(value=self.scale)
        for s in (2, 3):
            rb = tk.Radiobutton(
                tb, text=f"{s}x", value=s, variable=self.scale_var,
                command=self._change_scale,
                bg="#1e1e2e", fg="#cdd6f4", selectcolor="#313244",
                activebackground="#1e1e2e", activeforeground="#89b4fa",
                font=("DejaVu Sans", 9)
            )
            rb.pack(side=tk.LEFT, padx=2)

        # Target FPS selector
        fps_lbl = tk.Label(tb, text="Target FPS:", font=("DejaVu Sans", 9), fg="#a6adc8", bg="#1e1e2e")
        fps_lbl.pack(side=tk.LEFT, padx=(12, 2))

        self.fps_var = tk.StringVar(value="5")
        fps_combo = ttk.Combobox(tb, textvariable=self.fps_var, values=["1", "2", "5", "8", "10"], width=3, state="readonly")
        fps_combo.pack(side=tk.LEFT, padx=2)
        fps_combo.bind("<<ComboboxSelected>>", self._on_fps_change)

        # Toggle sidebar button
        self.btn_sidebar = tk.Button(
            tb, text="⊞ Sidebar (Tab)", font=("DejaVu Sans", 9, "bold"),
            bg="#313244", fg="#cdd6f4", activebackground="#45475a", activeforeground="#89b4fa",
            relief=tk.FLAT, padx=8, pady=2, command=self.toggle_sidebar
        )
        self.btn_sidebar.pack(side=tk.RIGHT, padx=4)

        # Screenshot button
        btn_shot = tk.Button(
            tb, text="📷 Save PNG", font=("DejaVu Sans", 9),
            bg="#313244", fg="#cdd6f4", activebackground="#45475a", activeforeground="#a6e3a1",
            relief=tk.FLAT, padx=6, pady=2, command=self.save_screenshot
        )
        btn_shot.pack(side=tk.RIGHT, padx=4)

        # RTC Sync button
        btn_sync = tk.Button(
            tb, text="🕒 Sync Clock", font=("DejaVu Sans", 9),
            bg="#313244", fg="#cdd6f4", activebackground="#45475a", activeforeground="#fab387",
            relief=tk.FLAT, padx=6, pady=2, command=self.sync_rtc
        )
        btn_sync.pack(side=tk.RIGHT, padx=4)

    def _build_main_area(self):
        self.main_container = tk.Frame(self.root, bg="#181825")
        self.main_container.pack(fill=tk.BOTH, expand=True, padx=8, pady=6)

        # Left: Phone screen container & Keypad
        self.phone_frame = tk.Frame(self.main_container, bg="#11111b", padx=8, pady=8, relief=tk.RIDGE, bd=2)
        self.phone_frame.pack(side=tk.LEFT, fill=tk.BOTH, expand=False)

        # Canvas for display
        w = LCD_WIDTH * self.scale
        h = LCD_HEIGHT * self.scale
        self.canvas = tk.Canvas(
            self.phone_frame, width=w, height=h,
            bg="#000000", highlightthickness=2, highlightbackground="#313244"
        )
        self.canvas.pack(side=tk.TOP, pady=(0, 8))
        self.canvas_img_id = None

        # Focus canvas on click for keyboard inputs
        self.canvas.bind("<Button-1>", lambda e: self.root.focus_set())

        # Virtual Keypad Frame
        self.kp_buttons = {}
        self._build_keypad(self.phone_frame)

        # Right: Sidebar (collapsible)
        self._build_sidebar(self.main_container)

    def _build_keypad(self, parent):
        kp_outer = tk.Frame(parent, bg="#181825", padx=4, pady=4)
        kp_outer.pack(side=tk.TOP, fill=tk.X)

        lbl = tk.Label(
            kp_outer, text="Virtual Keypad (PC Keyboard Active)",
            font=("DejaVu Sans", 8), fg="#6c7086", bg="#181825"
        )
        lbl.pack(side=tk.TOP, pady=(0, 4))

        kp_grid = tk.Frame(kp_outer, bg="#181825")
        kp_grid.pack(side=tk.TOP)

        def make_btn(text, key, r, c, bg="#313244", fg="#cdd6f4"):
            b = tk.Button(
                kp_grid, text=text,
                font=("DejaVu Sans", 8, "bold"),
                bg=bg, fg=fg,
                activebackground="#585b70", activeforeground="#ffffff",
                relief=tk.RAISED, bd=1, width=7, height=1,
                command=lambda: (self.root.focus_set(), self._press_key(key))
            )
            b.grid(row=r, column=c, padx=2, pady=2)
            self.kp_buttons[key] = (b, bg)
            return b

        # Row 0: Softkeys & Up
        make_btn("L.Soft\n[Q/F1]", "lsoft", 0, 0, bg="#45475a")
        make_btn("▲\n[Up]", "up", 0, 1)
        make_btn("R.Soft\n[E/F2]", "rsoft", 0, 2, bg="#45475a")

        # Row 1: Left, Center, Right
        make_btn("◀\n[Left]", "left", 1, 0)
        make_btn("OK\n[Enter]", "center", 1, 1, bg="#89b4fa", fg="#11111b")
        make_btn("▶\n[Right]", "right", 1, 2)

        # Row 2: Call, Down, Power
        make_btn("CALL\n[C]", "call", 2, 0, bg="#a6e3a1", fg="#11111b")
        make_btn("▼\n[Down]", "down", 2, 1)
        make_btn("POWER\n[P]", "power", 2, 2, bg="#f38ba8", fg="#11111b")

        # Numpad rows
        numpad_keys = [
            ("1", "1", 3, 0), ("2\nabc", "2", 3, 1), ("3\ndef", "3", 3, 2),
            ("4\nghi", "4", 4, 0), ("5\njkl", "5", 4, 1), ("6\nmno", "6", 4, 2),
            ("7\npqrs", "7", 5, 0), ("8\ntuv", "8", 5, 1), ("9\nwxyz", "9", 5, 2),
            ("*", "*", 6, 0), ("0\n+", "0", 6, 1), ("#", "#", 6, 2),
        ]
        for label, val, r, c in numpad_keys:
            make_btn(label, val, r, c, bg="#24273a")

    def _build_sidebar(self, parent):
        self.sidebar_frame = tk.Frame(parent, bg="#1e1e2e", padx=10, pady=8, relief=tk.GROOVE, bd=1)
        self.sidebar_frame.pack(side=tk.LEFT, fill=tk.BOTH, expand=True, padx=(8, 0))

        # Title & Countdown
        top_row = tk.Frame(self.sidebar_frame, bg="#1e1e2e")
        top_row.pack(fill=tk.X, pady=(0, 6))

        tk.Label(
            top_row, text="📊 Live Telemetry (5s)",
            font=("DejaVu Sans", 10, "bold"), fg="#cba6f7", bg="#1e1e2e"
        ).pack(side=tk.LEFT)

        self.lbl_telemetry_status = tk.Label(
            top_row, text="polling...", font=("DejaVu Sans", 8), fg="#6c7086", bg="#1e1e2e"
        )
        self.lbl_telemetry_status.pack(side=tk.RIGHT)

        # System & Battery Card
        self.card_sys = tk.LabelFrame(
            self.sidebar_frame, text=" Battery & CPU ",
            font=("DejaVu Sans", 8, "bold"), fg="#89b4fa", bg="#181825", bd=1, padx=6, pady=4
        )
        self.card_sys.pack(fill=tk.X, pady=4)

        self.lbl_battery = tk.Label(self.card_sys, text="Battery: -- mV (--%)", font=("DejaVu Sans", 8), fg="#cdd6f4", bg="#181825", anchor="w")
        self.lbl_battery.pack(fill=tk.X)

        self.lbl_cpu = tk.Label(self.card_sys, text="CPU: 312 MHz | Load: --%", font=("DejaVu Sans", 8), fg="#cdd6f4", bg="#181825", anchor="w")
        self.lbl_cpu.pack(fill=tk.X)

        self.lbl_heap = tk.Label(self.card_sys, text="Heap Free: -- KB", font=("DejaVu Sans", 8), fg="#cdd6f4", bg="#181825", anchor="w")
        self.lbl_heap.pack(fill=tk.X)

        self.lbl_ui_stack = tk.Label(self.card_sys, text="Active Screen: -- (depth=--)", font=("DejaVu Sans", 8), fg="#cdd6f4", bg="#181825", anchor="w")
        self.lbl_ui_stack.pack(fill=tk.X)

        # FreeRTOS Tasks Card
        self.card_tasks = tk.LabelFrame(
            self.sidebar_frame, text=" FreeRTOS Tasks & Stacks ",
            font=("DejaVu Sans", 8, "bold"), fg="#a6e3a1", bg="#181825", bd=1, padx=4, pady=4
        )
        self.card_tasks.pack(fill=tk.BOTH, expand=True, pady=4)

        self.txt_tasks = tk.Text(
            self.card_tasks, font=("DejaVu Sans Mono", 8),
            bg="#11111b", fg="#a6e3a1", relief=tk.FLAT, height=8, wrap=tk.NONE
        )
        self.txt_tasks.pack(fill=tk.BOTH, expand=True)
        self.txt_tasks.insert(tk.END, "Waiting for tasks telemetry...")
        self.txt_tasks.config(state=tk.DISABLED)

        # Quick Actions Card
        card_actions = tk.LabelFrame(
            self.sidebar_frame, text=" Quick Remote Actions ",
            font=("DejaVu Sans", 8, "bold"), fg="#fab387", bg="#181825", bd=1, padx=6, pady=6
        )
        card_actions.pack(fill=tk.X, pady=4)

        # App Launcher Row
        app_row = tk.Frame(card_actions, bg="#181825")
        app_row.pack(fill=tk.X, pady=2)
        tk.Label(app_row, text="Launch:", font=("DejaVu Sans", 8), fg="#a6adc8", bg="#181825").pack(side=tk.LEFT)

        self.app_choice = tk.StringVar(value="music")
        app_combo = ttk.Combobox(
            app_row, textvariable=self.app_choice,
            values=["home", "menu", "music", "radio", "recorder", "notes", "snake", "alarm", "settings", "stopwatch", "counter", "usb"],
            width=10, state="readonly"
        )
        app_combo.pack(side=tk.LEFT, padx=4)

        tk.Button(
            app_row, text="Open", font=("DejaVu Sans", 8, "bold"),
            bg="#89b4fa", fg="#11111b", padx=6, pady=1, relief=tk.FLAT,
            command=self._launch_selected_app
        ).pack(side=tk.LEFT, padx=2)

        # Flashlight & Reboot Buttons
        btn_row2 = tk.Frame(card_actions, bg="#181825")
        btn_row2.pack(fill=tk.X, pady=4)

        tk.Button(
            btn_row2, text="🔦 Torch", font=("DejaVu Sans", 8),
            bg="#313244", fg="#cdd6f4", padx=6, pady=1, relief=tk.FLAT,
            command=lambda: self.worker.send_cmd("torch toggle")
        ).pack(side=tk.LEFT, padx=2)

        tk.Button(
            btn_row2, text="🔄 Refresh Stats", font=("DejaVu Sans", 8),
            bg="#313244", fg="#cdd6f4", padx=6, pady=1, relief=tk.FLAT,
            command=self._refresh_stats_now
        ).pack(side=tk.LEFT, padx=2)

        tk.Button(
            btn_row2, text="⚠️ Reboot", font=("DejaVu Sans", 8),
            bg="#f38ba8", fg="#11111b", padx=6, pady=1, relief=tk.FLAT,
            command=lambda: self.worker.send_cmd("reboot")
        ).pack(side=tk.RIGHT, padx=2)

    def _build_statusbar(self):
        self.statusbar = tk.Frame(self.root, bg="#11111b", height=24, padx=8, pady=2)
        self.statusbar.pack(fill=tk.X, side=tk.BOTTOM)

        self.lbl_status = tk.Label(
            self.statusbar, text="Initializing...",
            font=("DejaVu Sans", 8), fg="#a6adc8", bg="#11111b"
        )
        self.lbl_status.pack(side=tk.LEFT)

        self.lbl_fps = tk.Label(
            self.statusbar, text="FPS: 0.0 | Latency: -- ms",
            font=("DejaVu Sans", 8), fg="#a6e3a1", bg="#11111b"
        )
        self.lbl_fps.pack(side=tk.RIGHT)

    def _bind_keys(self):
        # PC Keyboard mapping to phone buttons
        key_mappings = {
            # D-pad navigation
            "Up": "up",
            "Down": "down",
            "Left": "left",
            "Right": "right",
            # Select / Confirm
            "Return": "center",
            "space": "center",
            "KP_Enter": "center",
            # Softkeys
            "F1": "lsoft",
            "q": "lsoft",
            "Q": "lsoft",
            "bracketleft": "lsoft",
            "F2": "rsoft",
            "e": "rsoft",
            "E": "rsoft",
            "bracketright": "rsoft",
            "Escape": "rsoft",
            "BackSpace": "rsoft",
            # Numeric keypad
            "0": "0", "1": "1", "2": "2", "3": "3", "4": "4",
            "5": "5", "6": "6", "7": "7", "8": "8", "9": "9",
            "KP_0": "0", "KP_1": "1", "KP_2": "2", "KP_3": "3", "KP_4": "4",
            "KP_5": "5", "KP_6": "6", "KP_7": "7", "KP_8": "8", "KP_9": "9",
            "asterisk": "*", "KP_Multiply": "*",
            "numbersign": "#",
            # Call & Power
            "c": "call", "C": "call", "Insert": "call",
            "p": "power", "P": "power", "Delete": "power", "End": "power"
        }

        def on_key_press(event):
            # Special hotkeys
            if event.keysym in ("Tab", "s", "S") and not event.state & 0x4: # no ctrl
                if event.keysym == "Tab":
                    self.toggle_sidebar()
                    return "break"
            if event.keysym in ("F5", "r", "R") and not event.state & 0x4:
                self._refresh_stats_now()
                return "break"
            if event.keysym in ("s", "S") and event.state & 0x4: # Ctrl+S
                self.save_screenshot()
                return "break"

            target_phone_key = key_mappings.get(event.keysym)
            if target_phone_key:
                self._press_key(target_phone_key)
                return "break"

        self.root.bind("<KeyPress>", on_key_press)

    def _press_key(self, key_name):
        self.lbl_status.config(text=f"Key: {key_name.upper()}")
        self.worker.inject_key(key_name)
        # Visual feedback: flash virtual button if it exists
        if hasattr(self, 'kp_buttons') and key_name in self.kp_buttons:
            btn, orig_bg = self.kp_buttons[key_name]
            btn.config(bg="#f9e2af")
            self.root.after(120, lambda b=btn, ob=orig_bg: b.config(bg=ob))

    def toggle_sidebar(self):
        self.sidebar_visible = not self.sidebar_visible
        if self.sidebar_visible:
            self.sidebar_frame.pack(side=tk.LEFT, fill=tk.BOTH, expand=True, padx=(8, 0))
            self.btn_sidebar.config(text="⊞ Sidebar (Tab)", bg="#313244", fg="#cdd6f4")
        else:
            self.sidebar_frame.pack_forget()
            self.btn_sidebar.config(text="⊟ Sidebar (Tab)", bg="#1e1e2e", fg="#6c7086")

    def _change_scale(self):
        new_scale = self.scale_var.get()
        if new_scale != self.scale:
            self.scale = new_scale
            w = LCD_WIDTH * self.scale
            h = LCD_HEIGHT * self.scale
            self.canvas.config(width=w, height=h)
            self.canvas_img_id = None
            if hasattr(self, '_latest_ppm'):
                self._display_ppm(self._latest_ppm)

    def _on_fps_change(self, event=None):
        try:
            val = float(self.fps_var.get())
            self.worker.target_fps = val
        except ValueError:
            pass

    def _launch_selected_app(self):
        app = self.app_choice.get().strip()
        if app:
            self.worker.send_cmd(f"open {app}")

    def _refresh_stats_now(self):
        self.lbl_telemetry_status.config(text="updating...")
        self.worker.send_cmd("ps", lambda out: self._handle_direct_ps(out))
        self.worker.send_cmd("top", lambda out: self._handle_direct_top(out))
        self.worker.send_cmd("tasks", lambda out: self._handle_direct_tasks(out))

    def _handle_direct_ps(self, out):
        self._parse_ps(out)

    def _handle_direct_top(self, out):
        self._parse_top(out)

    def _handle_direct_tasks(self, out):
        self._update_tasks_widget(out)

    def sync_rtc(self):
        from datetime import datetime
        now_str = datetime.now().strftime("%Y-%m-%d %H:%M:%S")
        self.worker.send_cmd(f"rtc {now_str}", lambda res: self.lbl_status.config(text=f"Clock synced: {now_str}"))

    def save_screenshot(self):
        if not self.worker.latest_raw_fb:
            messagebox.showinfo("VeebhaOS", "No frame captured yet.")
            return

        from datetime import datetime
        default_name = f"veebha_screen_{datetime.now().strftime('%Y%m%d_%H%M%S')}.png"
        path = filedialog.asksaveasfilename(
            defaultextension=".png",
            filetypes=[("PNG Image", "*.png")],
            initialfile=default_name
        )
        if path:
            png_bytes = rgb565_to_png(self.worker.latest_raw_fb)
            Path(path).write_bytes(png_bytes)
            self.lbl_status.config(text=f"Saved screenshot: {Path(path).name}")

    def _on_frame_thread(self, ppm_bytes, transfer_ms):
        """Called from worker thread with new frame."""
        self._latest_ppm = ppm_bytes
        self._latest_transfer_ms = transfer_ms
        self.frame_count += 1
        # Post to Tk main thread
        self.root.after_idle(self._render_frame)

    def _render_frame(self):
        if not hasattr(self, '_latest_ppm'):
            return
        self._display_ppm(self._latest_ppm)

    def _display_ppm(self, ppm_bytes):
        try:
            base_img = tk.PhotoImage(data=ppm_bytes)
            if self.scale > 1:
                zoomed = base_img.zoom(self.scale, self.scale)
            else:
                zoomed = base_img
            self.cur_img = base_img
            self.cur_zoomed_img = zoomed
            if self.canvas_img_id is None:
                self.canvas_img_id = self.canvas.create_image(0, 0, image=zoomed, anchor=tk.NW)
            else:
                self.canvas.itemconfig(self.canvas_img_id, image=zoomed)
        except Exception:
            pass

    def _on_telemetry_thread(self, telem):
        """Called from worker thread when 5s telemetry arrived."""
        self.root.after_idle(lambda: self._apply_telemetry(telem))

    def _on_status_thread(self, text):
        """Called from worker thread on connection status change."""
        self.root.after_idle(lambda: self.lbl_status.config(text=text))

    def _apply_telemetry(self, telem):
        self.lbl_telemetry_status.config(text=time.strftime("%H:%M:%S"))
        self._parse_ps(telem.get('ps', ''))
        self._parse_top(telem.get('top', ''))
        self._update_tasks_widget(telem.get('tasks', ''))

    def _parse_ps(self, text):
        has_battery = False
        for line in text.splitlines():
            line = line.strip()
            if line.startswith("Board"):
                parts = line.split(":", 1)
                if len(parts) == 2 and "Simulator" in parts[1]:
                    self.lbl_cpu.config(text="CPU: Host Sim (SDL2) | Load: 0%")
                    if not has_battery:
                        self.lbl_battery.config(text="Power: USB Host Powered (Sim)")
            elif line.startswith("Battery"):
                has_battery = True
                parts = line.split(":", 1)
                if len(parts) == 2:
                    self.lbl_battery.config(text=f"Battery: {parts[1].strip()}")
            elif line.startswith("Heap Free"):
                parts = line.split(":", 1)
                if len(parts) == 2:
                    try:
                        b = int(parts[1].strip().split()[0])
                        self.lbl_heap.config(text=f"Heap Free: {b // 1024} KB ({b} B)")
                    except Exception:
                        self.lbl_heap.config(text=f"Heap: {parts[1].strip()}")
            elif line.startswith("UI Stack"):
                parts = line.split(":", 1)
                if len(parts) == 2:
                    self.lbl_ui_stack.config(text=parts[1].strip())
            elif line.startswith("CPU Clock"):
                parts = line.split(":", 1)
                if len(parts) == 2:
                    self.lbl_cpu.config(text=f"CPU: {parts[1].strip()}")

    def _parse_top(self, text):
        for line in text.splitlines():
            line = line.strip()
            if "CPU Load" in line or "Load" in line:
                cur = self.lbl_cpu.cget("text").split("|")[0].strip()
                self.lbl_cpu.config(text=f"{cur} | {line}")

    def _update_tasks_widget(self, text):
        self.txt_tasks.config(state=tk.NORMAL)
        self.txt_tasks.delete("1.0", tk.END)
        self.txt_tasks.insert(tk.END, text if text else "No tasks reported")
        self.txt_tasks.config(state=tk.DISABLED)

        # Also extract heap if present in tasks footer line (e.g. Heap: 786432 B free)
        if "Heap Free: -- KB" in self.lbl_heap.cget("text"):
            for line in text.splitlines():
                if "Heap:" in line and "free" in line:
                    try:
                        parts = line.split("Heap:")[1].split("free")[0].strip()
                        b = int(parts.replace("B", "").strip())
                        self.lbl_heap.config(text=f"Heap Free: {b // 1024} KB ({b} B)")
                    except Exception:
                        pass

    def _ui_tick(self):
        # Calculate real-time FPS
        now = time.time()
        elapsed = now - self.fps_start
        if elapsed >= 1.0:
            self.fps_val = self.frame_count / elapsed
            self.frame_count = 0
            self.fps_start = now
            lat = getattr(self, '_latest_transfer_ms', 0.0)
            self.lbl_fps.config(text=f"Mirror FPS: {self.fps_val:.1f} | Link: {lat:.0f} ms")

        self.root.after(200, self._ui_tick)

    def _on_close(self):
        self.worker.stop()
        self.root.destroy()


def main():
    parser = argparse.ArgumentParser(
        description=__doc__,
        formatter_class=argparse.RawDescriptionHelpFormatter
    )
    parser.add_argument('--tty', help='Serial port device (e.g. /dev/ttyACM0 or /dev/ttyUSB0)')
    parser.add_argument('--baud', type=int, default=115200, help='UART baud rate (default: 115200)')
    parser.add_argument('--host', help='TCP host (e.g. 127.0.0.1 for simulator)')
    parser.add_argument('--port', type=int, default=2323, help='TCP port (default: 2323)')
    parser.add_argument('--scale', type=int, choices=[1, 2, 3], default=2, help='Screen scale factor (default: 2x)')
    args = parser.parse_args()

    root = tk.Tk()
    app = MirrorApp(root, args)
    try:
        root.mainloop()
    except KeyboardInterrupt:
        pass


if __name__ == '__main__':
    main()
