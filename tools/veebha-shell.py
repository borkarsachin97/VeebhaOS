#!/usr/bin/env python3
"""VeebhaOS v2.0 — PC & AI Agent Remote Shell Client (USB CDC / UART / TCP).

Ported & adapted from SM-B310E OS (os/tools/b310e-shell.py).
Connects automatically to:
  1. Hardware OBTEL B10 over USB CDC-ACM (/dev/ttyACM0, /dev/ttyACM1) or UART (/dev/ttyUSB0)
  2. PC Simulator over TCP 127.0.0.1:2323

Examples:
  tools/veebha-shell.py                          Interactive shell (Ctrl-C to exit)
  tools/veebha-shell.py shot [screen.png]        Capture 176x220 RGB565 framebuffer as PNG
  tools/veebha-shell.py cmd ps                   Dump live CPU, heap, USB & UI stack telemetry
  tools/veebha-shell.py key center down center   Inject remote keypresses into phone UI
  tools/veebha-shell.py open music               Launch native app remotely
  tools/veebha-shell.py peek 0x01a00000 8        Read hardware registers / RAM live
  tools/veebha-shell.py poke 0x01a00000 0x1234   Modify hardware register / RAM live
  tools/veebha-shell.py cmd "torch toggle"       Toggle hardware flashlight LED live
  tools/veebha-shell.py cmd "bl 255"             Set LCD backlight PWM live
  tools/veebha-shell.py cmd "freq 312"           Set RDA8809 XCPU clock frequency live

Only uses the Python 3 standard library.
SPDX-License-Identifier: MIT
"""

import argparse
import os
from pathlib import Path
import select
import socket
import struct
import sys
import threading
import time
import zlib

PROMPT = b'veebha> '
LCD_WIDTH = 176
LCD_HEIGHT = 220


class ShellError(Exception):
    pass


class SerialTransport:
    """Standard-library raw POSIX tty transport (no pyserial dependency needed)."""

    def __init__(self, dev_path, baud=115200, timeout=10.0):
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
        # Raw 8N1 mode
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

    def settimeout(self, timeout):
        self.timeout = timeout

    def close(self):
        if self.fd >= 0:
            os.close(self.fd)
            self.fd = -1


class Shell:
    def __init__(self, transport):
        self.tp = transport
        self.buf = b''
        # Discard any stale partial line on target (Ctrl-U) and request fresh prompt
        self.tp.sendall(b'\x15\n')
        self.read_until(PROMPT)

    def _fill(self):
        chunk = self.tp.recv(65536)
        if not chunk:
            raise ShellError('connection closed by device')
        self.buf += chunk

    def read_until(self, marker):
        while marker not in self.buf:
            self._fill()
        i = self.buf.index(marker) + len(marker)
        out, self.buf = self.buf[:i], self.buf[i:]
        return out

    def read_exact(self, n):
        while len(self.buf) < n:
            self._fill()
        out, self.buf = self.buf[:n], self.buf[n:]
        return out

    def send(self, data):
        self.tp.sendall(data)

    def cmd(self, line):
        self.send(line.encode() + b'\n')
        return self.read_until(PROMPT)[:-len(PROMPT)].decode(errors='replace')

    def _blob(self):
        while True:
            raw_line = self.read_until(b'\n')
            if not raw_line:
                raise ShellError("Timeout waiting for data header")
            head = raw_line.decode(errors='replace').strip()
            while head.startswith('veebha>'):
                head = head[len('veebha>'):].strip()
            if not head:
                continue
            if head.startswith('DATA '):
                break
            if head.startswith('ERR '):
                self.read_until(PROMPT)
                raise ShellError(head)
            # Print diagnostic/log messages from device
            print(f"[device] {head}")

        size = int(head.split()[1])
        data = self.read_exact(size)
        end = self.read_until(PROMPT)[:-len(PROMPT)].decode(errors='replace').strip()
        want_crc = f'END {zlib.crc32(data):08x}'
        if end != want_crc:
            raise ShellError(f'CRC mismatch: got "{end}", expected "{want_crc}"')
        return data

    def shot(self):
        self.send(b'shot\n')
        return self._blob()

    def cam_shot(self):
        self.send(b'cam shot\n')
        return self._blob()

    def _wait_for_reboot_prompt(self, timeout=60.0):
        """Reopen USB CDC after kexec and wait until the new shell is ready."""
        if not isinstance(self.tp, SerialTransport):
            time.sleep(1.0)
            return

        old_transport = self.tp
        candidates = [old_transport.dev_path, '/dev/ttyACM0', '/dev/ttyACM1']
        old_transport.close()
        # Give host USB hub and kernel stack 1.0s to detect disconnect & re-enumerate cleanly
        time.sleep(1.0)
        deadline = time.monotonic() + timeout
        last_error = None

        while time.monotonic() < deadline:
            for dev_path in dict.fromkeys(candidates):
                if not os.path.exists(dev_path):
                    continue
                tp = None
                try:
                    tp = SerialTransport(dev_path, baud=115200, timeout=2.0)
                    new_shell = Shell(tp)
                    self.tp = tp
                    self.buf = new_shell.buf
                    print(f'[hotload] Reconnected to {dev_path}; new shell prompt is ready.')
                    return
                except Exception as exc:
                    last_error = exc
                    if tp is not None:
                        tp.close()
            time.sleep(0.5)

        raise ShellError(
            f'Firmware loaded, but USB shell did not return within {timeout:.0f}s. '
            f'Last reconnect error: {last_error}. Try reconnecting the USB cable.'
        )

    def hot_reload(self, bin_path):
        p = Path(bin_path)
        if not p.exists():
            raise ShellError(f"Binary not found: {p}")
        data = p.read_bytes()
        size = len(data)
        if size == 0 or size % 4 != 0 or size > 1536 * 1024:
            raise ShellError('Binary size must be 4-byte aligned and <= 1536 KiB')
        crc = zlib.crc32(data)
        print(f"[hotload] Preparing in-system reload of {p.name} ({size} bytes, CRC32: 0x{crc:08x})...")

        # 1. Send kload command
        self.send(f"kload {size}\n".encode())
        resp = self.read_until(b'\n').decode(errors='replace').strip()
        while resp.startswith('veebha>'):
            resp = resp[len('veebha>'):].strip()
        if not resp.startswith("READY"):
            raise ShellError(f"Device rejected kload: {resp}")

        # 2. Stream binary in 256-byte paced chunks to avoid hardware ring buffer overflow (16ms phone tick)
        chunk_size = 256
        sent = 0
        t0 = time.time()
        try:
            while sent < size:
                chunk = data[sent:sent + chunk_size]
                if hasattr(self.tp, 'write'):
                    self.tp.write(chunk)
                else:
                    self.tp.sendall(chunk)
                sent += len(chunk)
                time.sleep(0.016)
                pct = sent * 100 // size
                speed = (sent / 1024) / max(0.001, (time.time() - t0))
                print(f"\r[hotload] Streaming: {pct:3d}% ({sent}/{size} bytes) @ {speed:.1f} KB/s", end='', flush=True)
            print()

            # 3. Wait for CRC verification from device
            resp = ""
            for _ in range(20):
                line = self.read_until(b'\n').decode(errors='replace').strip()
                while line.startswith('veebha>'):
                    line = line[len('veebha>'):].strip()
                if "OK CRC" in line or "ERR" in line:
                    resp = line
                    break
            expected_crc = f"OK CRC {crc:08x}"
            if expected_crc.lower() not in resp.lower():
                raise ShellError(f"CRC verification failed: got '{resp}', expected '{expected_crc}'")
            print(f"[hotload] Staged image verified by target hardware CRC32!")
        except BaseException as e:
            # Abort any active kload on target immediately so device shell never gets stuck
            try:
                self.send(b"\x03\x03\x1b\n")
                time.sleep(0.1)
                self.read_until(b'veebha> ')
            except Exception:
                pass
            raise e

        # 4. Trigger in-system kexec hot-boot
        print(f"[hotload] Dispatching kexec RAM-to-RAM jump...")
        self.send(b"kexec\n")
        self._wait_for_reboot_prompt()
        print("[hotload] Hot reload complete; the device shell is responsive.")

    def put(self, local_path, remote_path):
        p = Path(local_path)
        if not p.is_file():
            raise FileNotFoundError(f"File not found: {local_path}")
        data = p.read_bytes()
        size = len(data)
        if size == 0:
            raise ShellError("Cannot upload 0-byte file")
        crc = zlib.crc32(data) & 0xffffffff
        print(f"[put] Uploading {p.name} ({size} bytes, CRC32: 0x{crc:08x}) -> '{remote_path}'...")

        self.send(f'put "{remote_path}" {size}\n'.encode())
        resp = self.read_until(b'\n').decode(errors='replace').strip()
        while resp.startswith('veebha>'):
            resp = resp[len('veebha>'):].strip()
        if not resp.startswith("READY"):
            raise ShellError(f"Device rejected put: {resp}")

        chunk_size = 256
        sent = 0
        t0 = time.time()
        try:
            while sent < size:
                n = min(chunk_size, size - sent)
                self.send(data[sent:sent+n])
                sent += n
                elapsed = time.time() - t0
                speed = (sent / 1024.0 / elapsed) if elapsed > 0 else 0
                pct = int(sent * 100 / size)
                sys.stdout.write(f"\r[put] Streaming: {pct:3d}% ({sent}/{size} bytes) @ {speed:.1f} KB/s")
                sys.stdout.flush()
                time.sleep(0.020)
            sys.stdout.write("\n")
            sys.stdout.flush()

            resp = self.read_until(b'\n').decode(errors='replace').strip()
            while resp.startswith('veebha>'):
                resp = resp[len('veebha>'):].strip()
            expected_crc = f"OK CRC {crc:08x}"
            if expected_crc.lower() not in resp.lower():
                raise ShellError(f"CRC verification failed: got '{resp}', expected '{expected_crc}'")
            print(f"[put] File successfully uploaded and verified on SD card!")
            self.read_until(b'veebha> ')
        except BaseException as e:
            try:
                self.send(b"\x03\x03\x1b\n")
                time.sleep(0.1)
                self.read_until(b'veebha> ')
            except Exception:
                pass
            raise e

    def dump_memory(self, addr_str, size_str, out_path=None):
        """Dump memory region to SD card file or stream raw binary to PC."""
        if out_path and (out_path.startswith('/') or out_path.startswith('sd:')):
            cmd_str = f"dump {addr_str} {size_str} {out_path}"
            res = self.cmd(cmd_str)
            sys.stdout.write(res)
            return res

        # Streaming mode over serial / USB CDC
        self.send(f"dump {addr_str} {size_str}\n".encode())
        while True:
            raw_line = self.read_until(b'\n')
            if not raw_line:
                raise ShellError("Timeout waiting for dump header")
            head = raw_line.decode(errors='replace').strip()
            while head.startswith('veebha>'):
                head = head[len('veebha>'):].strip()
            if not head:
                continue
            if head.startswith('DATA '):
                break
            if head.startswith('ERR '):
                self.read_until(PROMPT)
                raise ShellError(head)
            print(f"[device] {head}")

        size = int(head.split()[1])
        print(f"[dump] Initiating transfer of {size} bytes from {addr_str}...")

        data = bytearray()
        if self.buf:
            take = min(len(self.buf), size)
            data.extend(self.buf[:take])
            self.buf = self.buf[take:]

        t0 = time.time()
        last_print = 0
        while len(data) < size:
            want = min(4096, size - len(data))
            chunk = self.tp.recv(want)
            if not chunk:
                raise ShellError('EOF during memory dump stream')
            data.extend(chunk)
            now = time.time()
            if now - last_print > 0.05 or len(data) == size:
                last_print = now
                elapsed = max(0.001, now - t0)
                speed = (len(data) / 1024.0 / elapsed)
                pct = int(len(data) * 100 / size)
                sys.stdout.write(f"\r[dump] Progress: {pct:3d}% ({len(data)}/{size} bytes) @ {speed:.1f} KB/s")
                sys.stdout.flush()

        if size > 0:
            sys.stdout.write("\n")
            sys.stdout.flush()

        end = self.read_until(PROMPT)[:-len(PROMPT)].decode(errors='replace').strip()
        crc = zlib.crc32(data) & 0xffffffff
        import re
        m = re.search(r'END\s+([0-9a-fA-F]{8})', end)
        if not m:
            if 'ERR memory fault' in end:
                raise ShellError(f"Target encountered memory fault during dump: {end}")
            raise ShellError(f'Expected "END <crc32>", received: "{end}"')

        dev_crc = int(m.group(1), 16)
        if dev_crc != crc:
            raise ShellError(f'CRC mismatch: host=0x{crc:08x}, device=0x{dev_crc:08x}')

        print(f"[dump] Data integrity verified (CRC32: 0x{crc:08x})")

        if not out_path:
            clean_addr = addr_str.lower().replace('0x', '')
            out_path = f"dump_{clean_addr}_{size_str}.bin"

        p = Path(out_path)
        p.write_bytes(data)
        elapsed = max(0.001, time.time() - t0)
        speed = (size / 1024.0 / elapsed)
        print(f"[dump] Saved {size} bytes to {p.resolve()} ({speed:.1f} KB/s in {elapsed:.2f}s)")
        return str(p)

    def close(self):
        self.tp.close()


def rgb565_to_png(rgb565, width=LCD_WIDTH, height=LCD_HEIGHT):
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


def camera_yuyv_to_rgb565(frame, width=320, height=240):
    """Convert camera packed Y0, U0, Y1, V0 to little-endian RGB565."""
    expected = width * height * 2
    if len(frame) != expected:
        raise ShellError(f'camera frame has {len(frame)} bytes; expected {expected}')

    output = bytearray(expected)
    for i in range(0, expected, 4):
        y0, u, y1, v = frame[i:i + 4]
        for offset, y in ((i, y0), (i + 2, y1)):
            d = u - 128
            e = v - 128
            red = max(0, min(255, int(y + 1.402 * e)))
            green = max(0, min(255, int(y - 0.344136 * d - 0.714136 * e)))
            blue = max(0, min(255, int(y + 1.772 * d)))
            pixel = ((red >> 3) << 11) | ((green >> 2) << 5) | (blue >> 3)
            output[offset] = pixel & 0xff
            output[offset + 1] = pixel >> 8
    return bytes(output)


def decode_camera_frame(raw):
    """
    Decode raw camera capture buffer to (rgb565, width, height).
    Handles both:
      1. RDA8809 / BYD BF30A2 serial SPI stream with packet headers (0xFFFFFF02 line start,
         0xFFFFFF40 data payload) - depacketizes lines, aligns line indices, doubles rows to 240x320 portrait.
      2. Flat YUYV / RGB565 frames.
    """
    # Check for RDA / BF30A2 serial SPI packet markers
    if b'\xff\xff\xff\x40\x01\xe0' in raw:
        lines = {}
        pos = 0
        prev_ln = -1
        while True:
            idx_ls = raw.find(b'\xff\xff\xff\x02', pos)
            if idx_ls == -1:
                break
            if idx_ls + 6 <= len(raw):
                ln_raw = (raw[idx_ls + 4] << 8) | raw[idx_ls + 5]
                line_num = ln_raw >> 1
                # If a new frame starts and we already have a complete frame (150+ lines), finish
                if line_num < prev_ln and len(lines) >= 150:
                    break
                prev_ln = line_num

                idx_data = raw.find(b'\xff\xff\xff\x40\x01\xe0', idx_ls, idx_ls + 120)
                if idx_data != -1:
                    # BF30A2 serial SPI scanlines have a 52-byte (26-pixel) dummy/OB margin
                    # before the active 240-pixel payload. Skipping 52 bytes eliminates the
                    # left-edge overlap and restores the complete 240-pixel frame.
                    payload = raw[idx_data + 6 + 52 : idx_data + 6 + 52 + 480]
                    if len(payload) == 480:
                        lines[line_num] = payload
            pos = idx_ls + 1

        if lines:
            num_lines = max(lines.keys()) + 1
            width = 240
            # BF30A2 sub-samples 320 sensor lines to 160 odd lines (0..159).
            # Always line-double vertically to 240x320 so the portrait 4:3 aspect is geometrically correct.
            height = 320 if num_lines <= 160 else num_lines
            output = bytearray(width * height * 2)

            for line_idx in range(min(160, num_lines)):
                payload = lines.get(line_idx)
                if not payload:
                    payload = lines.get(line_idx - 1) or lines.get(line_idx + 1)
                if not payload:
                    continue
                row_rgb = bytearray(width * 2)
                for i in range(0, 480, 4):
                    y0, u, y1, v = payload[i : i + 4]
                    d = u - 128
                    e = v - 128
                    for offset_px, luma in ((i, y0), (i + 2, y1)):
                        red = max(0, min(255, int(luma + 1.402 * e)))
                        green = max(0, min(255, int(luma - 0.344136 * d - 0.714136 * e)))
                        blue = max(0, min(255, int(luma + 1.772 * d)))
                        pixel = ((red >> 3) << 11) | ((green >> 2) << 5) | (blue >> 3)
                        row_rgb[offset_px] = pixel & 0xFF
                        row_rgb[offset_px + 1] = pixel >> 8

                if height == 320:
                    # Line double: row 2*y and row 2*y+1
                    r1 = (line_idx * 2) * width * 2
                    r2 = (line_idx * 2 + 1) * width * 2
                    output[r1 : r1 + width * 2] = row_rgb
                    output[r2 : r2 + width * 2] = row_rgb
                else:
                    r1 = line_idx * width * 2
                    output[r1 : r1 + width * 2] = row_rgb

            return bytes(output), width, height

    # Fallback: assume flat YUYV 320x240
    width, height = 320, 240
    rgb = camera_yuyv_to_rgb565(raw, width, height)
    return rgb, width, height


def interactive(sh):
    sys.stdout.write(PROMPT.decode())
    sys.stdout.flush()
    sh.tp.settimeout(None)
    done = threading.Event()

    def reader():
        try:
            while True:
                chunk = sh.tp.recv(4096)
                if not chunk:
                    break
                sys.stdout.write(chunk.decode(errors='replace'))
                sys.stdout.flush()
        except OSError:
            pass
        done.set()

    threading.Thread(target=reader, daemon=True).start()
    try:
        for line in sys.stdin:
            if done.is_set():
                break
            line_str = line.strip()
            if line_str in ('sync', 'timesync'):
                from datetime import datetime
                dt_str = datetime.now().strftime('%Y-%m-%d %H:%M:%S')
                print(f'[PC] Synchronizing RTC to host time: {dt_str}...')
                sh.send(f'rtc {dt_str}\n'.encode())
                continue
            sh.send(line.rstrip('\r\n').encode() + b'\n')
            if line.strip() in ('exit', 'quit'):
                break
    except KeyboardInterrupt:
        pass


def connect_shell(args):
    if args.tty:
        tp = SerialTransport(args.tty, baud=args.baud, timeout=10.0)
        try:
            return Shell(tp)
        except Exception:
            tp.close()
            raise

    if args.host:
        sock = socket.create_connection((args.host, args.port), timeout=10.0)
        try:
            return Shell(sock)
        except Exception:
            sock.close()
            raise

    # Auto-detect: check Simulator TCP 127.0.0.1:2323 or USB CDC /dev/ttyACM*
    last_tty_err = None
    for candidate in ('/dev/ttyACM0', '/dev/ttyACM1'):
        if os.path.exists(candidate):
            tp = None
            try:
                tp = SerialTransport(candidate, baud=args.baud, timeout=10.0)
                return Shell(tp)
            except Exception as e:
                if tp is not None:
                    tp.close()
                last_tty_err = (candidate, e)

    for host in ('127.0.0.1', '192.168.7.1'):
        try:
            sock = socket.create_connection((host, args.port), timeout=2.0)
            sock.settimeout(10.0)
            return Shell(sock)
        except OSError:
            pass

    if last_tty_err is not None:
        dev, err = last_tty_err
        raise ShellError(
            f'Found {dev}, but device did not respond to shell prompt ({err}).\n'
            f'If the phone crashed or has old firmware, reflash your board firmware binary and reboot.'
        )

    raise ShellError(
        'Could not find VeebhaOS device on /dev/ttyACM0 or TCP 127.0.0.1:2323.\n'
        'Specify --tty /dev/ttyUSB0 for UART or --host <IP> for network.'
    )


def main():
    parser = argparse.ArgumentParser(
        description=__doc__,
        formatter_class=argparse.RawDescriptionHelpFormatter
    )
    parser.add_argument('--board', default='obtel_b10', help='Target board name for build metadata lookup (default: obtel_b10)')
    parser.add_argument('--tty', help='Serial port device (e.g. /dev/ttyACM0 or /dev/ttyUSB0)')
    parser.add_argument('--baud', type=int, default=115200, help='UART baud rate (default: 115200)')
    parser.add_argument('--host', help='TCP host (e.g. 127.0.0.1 for simulator)')
    parser.add_argument('--port', type=int, default=2323, help='TCP port (default: 2323)')

    sub = parser.add_subparsers(dest='action')
    sub.add_parser('shell', help='Interactive shell session')
    sub.add_parser('ver', help='Query firmware build version and compare against host build')
    sub.add_parser('version', help='Alias for ver')
    sub.add_parser('build', help='Alias for ver')

    p_cmd = sub.add_parser('cmd', help='Execute a raw command string')
    p_cmd.add_argument('words', nargs='+')

    p_load = sub.add_parser('load', help='In-system RAM-to-RAM hot reload of firmware binary without rebooting')
    p_load.add_argument('binary', help='Path to firmware binary (e.g. build/<board>/veebha_os_v2.bin)')

    p_shot = sub.add_parser('shot', help='Capture live 176x220 RGB565 framebuffer as PNG')
    p_shot.add_argument('png', type=Path, nargs='?', default=Path('screen.png'))

    p_key = sub.add_parser('key', help='Inject keypresses (up down left right center lsoft rsoft 0-9 * #)')
    p_key.add_argument('keys', nargs='+')

    p_open = sub.add_parser('open', help='Launch native app by name')
    p_open.add_argument('app')

    p_peek = sub.add_parser('peek', help='Read hardware register / memory')
    p_peek.add_argument('addr')
    p_peek.add_argument('count', nargs='?', default='1')

    p_poke = sub.add_parser('poke', help='Write hardware register / memory')
    p_poke.add_argument('addr')
    p_poke.add_argument('val')

    p_hd = sub.add_parser('hd', aliases=['hexdump'], help='Hexdump memory region with ASCII representation')
    p_hd.add_argument('addr', help='Start address (e.g. 0x01e80000 or 0x08000000)')
    p_hd.add_argument('count', nargs='?', default='64', help='Number of bytes to dump (e.g. 64, 256, 1k, max 4k)')

    p_dump = sub.add_parser('dump', aliases=['mdump', 'dumpmem'], help='Dump arbitrary memory region to local file or SD card')
    p_dump.add_argument('addr', help='Start address (e.g. 0x01e80000, 0x08000000)')
    p_dump.add_argument('size', help='Size to dump (e.g. 64, 128k, 4m, 0x1000)')
    p_dump.add_argument('output', nargs='?', help='Local file path to save binary, or SD card path (starts with /)')

    p_sync = sub.add_parser('sync', help='Synchronize phone RTC date & time from host PC in one command')
    p_sync.add_argument('datetime', nargs='?', help='Custom timestamp YYYY-MM-DD HH:MM:SS (default: PC system time)')

    sub.add_parser('tasks', help='List FreeRTOS tasks, states, priorities, and stack margins')

    p_gpadc = sub.add_parser('gpadc', help='Read PMU 10-bit SAR GPADC channels (battery, VBUS, aux)')
    p_gpadc.add_argument('channel', nargs='?', help='Optional channel 0..7 (default: dump all)')

    sub.add_parser('sdinfo', help='Read SD/MMC card CID/CSD, capacity, bus width, speed')
    sub.add_parser('flash', help='Read SPI NOR Flash JEDEC ID, status registers, geometry')

    p_i2c = sub.add_parser('i2c', help='Scan I2C bus for responsive slave addresses')
    p_i2c.add_argument('bus', nargs='?', default='1', help='I2C bus 1, 2, or 3 (default: 1)')

    p_ls = sub.add_parser('ls', help='List files and directories on storage')
    p_ls.add_argument('path', nargs='?', default='', help='Directory path (default: root)')

    p_cat = sub.add_parser('cat', help='Read and display file contents from storage')
    p_cat.add_argument('path', help='File path to read')
    p_cat.add_argument('max_bytes', nargs='?', default='1024', help='Maximum bytes to read (default: 1024)')

    sub.add_parser('df', help='Show filesystem disk space and cluster usage')
    sub.add_parser('lcd', help='Query LCD controller ID (ILI9225G) and GOUDA 2D engine')
    sub.add_parser('keypad', help='Inspect hardware 5x5 keypad matrix scan & events')
    sub.add_parser('voc', help='Inspect Audio Player and VoC DSP coprocessor state')

    p_app = sub.add_parser('app', help='Dynamic Application & RAM Manager (list, info, ram, run, stop, install, uninstall)')
    p_app.add_argument('subcmd', choices=['list', 'info', 'ram', 'mem', 'run', 'stop', 'uninstall', 'install', 'gui'],
                       help='Action: list, info, ram, run, stop, uninstall, install, gui')
    p_app.add_argument('target', nargs='?', help='Target app name, slot, or .vapp file path')

    p_mirror = sub.add_parser('mirror', help='Launch live Desktop Screen Mirror & Remote Control GUI')
    p_mirror.add_argument('--scale', type=int, choices=[1, 2, 3], default=2, help='Screen scale factor (default: 2x)')

    p_torch = sub.add_parser('torch', help='Control or scan hardware flashlight / torch LED')
    p_torch.add_argument('args', nargs='*', default=['toggle'], help='Action: on, off, toggle, scan, or pin <type> <num>')

    p_charge = sub.add_parser('charge', help='Battery charger suspend, resume, and current limiting')
    p_charge.add_argument('subcmd', nargs='?', default='status', help='Action: status, on, off, suspend, limit <mA>')
    p_charge.add_argument('val', nargs='?', help='Parameter (e.g. current in mA)')

    p_bt = sub.add_parser('bt', help='Inspect and control Bluetooth subsystem (status, on, off, scan, dev, name, dump)')
    p_bt.add_argument('args', nargs='*', default=['status'], help='Subcommand: status, on, off, scan, dev, name, dump')

    p_put = sub.add_parser('put', help='Upload a file from PC to phone storage (SD card)')
    p_put.add_argument('local_path', help='Path to local file on PC')
    p_put.add_argument('remote_path', help='Target path on phone (e.g. "/My Music/song.mp3")')

    p_rom = sub.add_parser('rom', help='Stream a ROM/JAR to RAM staging (without touching SD) and launch emulator')
    p_rom.add_argument('emu', choices=['gb', 'nes', 'chip8', 'ch8', 'j2me', 'java'], help='Emulator: gb, nes, chip8, or j2me')
    p_rom.add_argument('local_path', help='Path to .gb/.gbc/.nes/.ch8/.jar file on PC')

    p_cam = sub.add_parser('cam', help='Inspect RDA8809 camera controller & sensor specs')
    p_cam.add_argument('subcmd', nargs='?', default='info', help='Subcommand (info, probe, reg, shot)')
    p_cam.add_argument('cam_args', nargs='*', help='Arguments for cam subcommand (e.g. output filename or reg address/value)')

    args = parser.parse_args()

    if args.action == 'mirror':
        import subprocess
        mirror_tool = Path(__file__).parent / 'veebha-mirror.py'
        cmd = [sys.executable, str(mirror_tool), '--scale', str(args.scale)]
        if args.tty:
            cmd += ['--tty', args.tty]
        if args.baud:
            cmd += ['--baud', str(args.baud)]
        if args.host:
            cmd += ['--host', args.host]
        if args.port:
            cmd += ['--port', str(args.port)]
        sys.exit(subprocess.call(cmd))

    try:
        sh = connect_shell(args)
    except Exception as e:
        sys.exit(f'error: {e}')

    try:
        if args.action in (None, 'shell'):
            interactive(sh)
        elif args.action in ('ver', 'version', 'build'):
            dev_ver_raw = sh.cmd('ver')
            sys.stdout.write(dev_ver_raw)
            import subprocess
            repo_root = Path(__file__).resolve().parent.parent
            import re
            def git_cmd(cmd):
                try:
                    return subprocess.check_output(cmd, cwd=repo_root, stderr=subprocess.DEVNULL).decode().strip()
                except Exception:
                    return None

            board_name = getattr(args, 'board', 'obtel_b10')
            hdr_file = repo_root / 'build' / board_name / 'build_version.h'
            bn_file = repo_root / 'boards' / board_name / '.build_number'
            host_build_num = None
            host_git_hash = None
            host_git_desc = None

            if hdr_file.exists():
                try:
                    content = hdr_file.read_text()
                    m_bn = re.search(r'#define\s+VEEBHA_BUILD_NUM\s+(\d+)', content)
                    if m_bn: host_build_num = m_bn.group(1)
                    m_hash = re.search(r'#define\s+VEEBHA_GIT_HASH\s+"([^"]+)"', content)
                    if m_hash: host_git_hash = m_hash.group(1)
                    m_desc = re.search(r'#define\s+VEEBHA_GIT_DESC\s+"([^"]+)"', content)
                    if m_desc: host_git_desc = m_desc.group(1)
                except Exception:
                    pass

            if not host_build_num and bn_file.exists():
                try:
                    host_build_num = bn_file.read_text().strip()
                except Exception:
                    pass

            if not host_build_num:
                host_build_num = git_cmd(['git', 'rev-list', '--count', 'HEAD'])
            if not host_git_hash:
                host_git_hash = git_cmd(['git', 'rev-parse', '--short', 'HEAD'])
            if not host_git_desc:
                host_git_desc = git_cmd(['git', 'describe', '--always', '--dirty'])

            print("--- Comparison ---")
            print(f"Host build : #{host_build_num} ({host_git_hash}) [{host_git_desc}]")
            m = re.search(r'Build\s*:\s*#(\d+)', dev_ver_raw)
            dev_build_num = m.group(1) if m else None
            m_commit = re.search(r'Commit\s*:\s*([0-9a-fA-F]+)', dev_ver_raw)
            dev_commit = m_commit.group(1) if m_commit else None
            if dev_build_num and host_build_num:
                if dev_build_num == host_build_num and (not dev_commit or dev_commit == host_git_hash):
                    print("Status     : [MATCH] Phone is running the exact host build.")
                elif int(dev_build_num) < int(host_build_num):
                    diff = int(host_build_num) - int(dev_build_num)
                    print(f"Status     : [OUTDATED] Phone is {diff} build(s) behind host. Run 'load' to update.")
                else:
                    print(f"Status     : [DIFFERENT] Phone build #{dev_build_num} vs Host build #{host_build_num}.")
            else:
                print("Status     : [UNKNOWN] Target did not return build metadata (older firmware running).")
        elif args.action == 'cmd':
            sys.stdout.write(sh.cmd(' '.join(args.words)))
        elif args.action == 'load':
            sh.hot_reload(args.binary)
        elif args.action == 'shot':
            raw = sh.shot()
            args.png.write_bytes(rgb565_to_png(raw))
            print(f'{args.png}: {LCD_WIDTH} x {LCD_HEIGHT} RGB565 ({len(raw)} bytes, CRC32 OK)')
        elif args.action == 'key':
            sys.stdout.write(sh.cmd('key ' + ' '.join(args.keys)))
        elif args.action == 'open':
            sys.stdout.write(sh.cmd(f'open {args.app}'))
        elif args.action == 'peek':
            sys.stdout.write(sh.cmd(f'peek {args.addr} {args.count}'))
        elif args.action == 'poke':
            sys.stdout.write(sh.cmd(f'poke {args.addr} {args.val}'))
        elif args.action in ('hd', 'hexdump'):
            sys.stdout.write(sh.cmd(f'hd {args.addr} {args.count}'))
        elif args.action in ('dump', 'mdump', 'dumpmem'):
            sh.dump_memory(args.addr, args.size, args.output)
        elif args.action == 'tasks':
            sys.stdout.write(sh.cmd('tasks'))
        elif args.action == 'gpadc':
            cmd = f'gpadc {args.channel}' if args.channel else 'gpadc'
            sys.stdout.write(sh.cmd(cmd))
        elif args.action == 'sdinfo':
            sys.stdout.write(sh.cmd('sdinfo'))
        elif args.action == 'flash':
            sys.stdout.write(sh.cmd('flash'))
        elif args.action == 'i2c':
            sys.stdout.write(sh.cmd(f'i2cscan {args.bus}'))
        elif args.action == 'ls':
            p = f'"{args.path}"' if ' ' in args.path else args.path
            sys.stdout.write(sh.cmd(f'ls {p}'.strip()))
        elif args.action == 'cat':
            p = f'"{args.path}"' if ' ' in args.path else args.path
            sys.stdout.write(sh.cmd(f'cat {p} {args.max_bytes}'))
        elif args.action == 'df':
            sys.stdout.write(sh.cmd('df'))
        elif args.action == 'lcd':
            sys.stdout.write(sh.cmd('lcd'))
        elif args.action == 'keypad':
            sys.stdout.write(sh.cmd('keypad'))
        elif args.action == 'voc':
            sys.stdout.write(sh.cmd('voc'))
        elif args.action == 'sync':
            if args.datetime:
                dt_str = args.datetime
            else:
                from datetime import datetime
                dt_str = datetime.now().strftime('%Y-%m-%d %H:%M:%S')
            print(f'Syncing phone RTC to PC local time: {dt_str}...')
            sys.stdout.write(sh.cmd(f'rtc {dt_str}'))
        elif args.action == 'torch':
            sys.stdout.write(sh.cmd('torch ' + ' '.join(args.args)))
        elif args.action == 'charge':
            cmd = f'charge {args.subcmd} {args.val}' if args.val else f'charge {args.subcmd}'
            sys.stdout.write(sh.cmd(cmd))
        elif args.action == 'bt':
            sys.stdout.write(sh.cmd('bt ' + ' '.join(args.args)))
        elif args.action == 'put':
            sh.put(args.local_path, args.remote_path)
        elif args.action == 'rom':
            p = Path(args.local_path)
            if not p.exists():
                sys.exit(f'error: file not found: {p}')
            data = p.read_bytes()
            pad = (-len(data)) & 3
            if pad:
                data = data + b'\x00' * pad
            size = len(data)
            crc = zlib.crc32(data) & 0xFFFFFFFF
            sh.send(f"kload {size}\n".encode())
            resp = sh.read_until(b'\n').decode(errors='replace').strip()
            while resp.startswith('veebha>'):
                resp = resp[len('veebha>'):].strip()
            if not resp.startswith("READY"):
                sys.exit(f"error: Device rejected kload: {resp}")
            for i in range(0, size, 256):
                chunk = data[i:i + 256]
                if hasattr(sh.tp, 'write'):
                    sh.tp.write(chunk)
                else:
                    sh.tp.sendall(chunk)
                time.sleep(0.016)
            resp = ""
            for _ in range(20):
                line = sh.read_until(b'\n').decode(errors='replace').strip()
                while line.startswith('veebha>'):
                    line = line[len('veebha>'):].strip()
                if "OK CRC" in line or "ERR" in line:
                    resp = line
                    break
            if f"ok crc {crc:08x}" not in resp.lower():
                sys.exit(f"error: CRC failed: {resp}")
            sys.stdout.write(sh.cmd(f"open {args.emu} mem:staging"))
        elif args.action == 'cam':
            if args.subcmd in ('shot', 'capture'):
                out_path = Path(args.cam_args[0]) if args.cam_args else Path('camera.png')
                raw = sh.cam_shot()
                rgb565, width, height = decode_camera_frame(raw)
                png = rgb565_to_png(rgb565, width=width, height=height)
                out_path.write_bytes(png)
                print(f'Wrote {width}x{height} camera capture to {out_path} ({len(png)} bytes)')
            elif args.subcmd == 'reg':
                cmd = 'cam reg ' + ' '.join(args.cam_args)
                sys.stdout.write(sh.cmd(cmd))
            elif args.subcmd == 'info':
                sys.stdout.write(sh.cmd('cam'))
            else:
                cmd = f'cam {args.subcmd} ' + ' '.join(args.cam_args)
                sys.stdout.write(sh.cmd(cmd.strip()))
        elif args.action == 'app':
            if args.subcmd == 'install':
                if not args.target:
                    sys.exit('error: specify path to .vapp file to install')
                pkg_path = Path(args.target)
                if not pkg_path.exists():
                    sys.exit(f'error: file not found: {pkg_path}')
                data = pkg_path.read_bytes()
                # 1. Try direct device file install first
                res = sh.cmd(f'app install {args.target}')
                if 'OK app installed from file' in res:
                    sys.stdout.write(res)
                else:
                    # 2. Chunked stream over CDC/UART/TCP in 64-byte chunks
                    print(f'[PC] Streaming {pkg_path.name} ({len(data)} bytes) to VeebhaOS dynamic arena...')
                    sh.cmd('app load clear')
                    chunk_size = 64
                    for offset in range(0, len(data), chunk_size):
                        chunk = data[offset:offset + chunk_size]
                        chunk_hex = chunk.hex()
                        sh.cmd(f'app load chunk {offset} {chunk_hex}')
                    res = sh.cmd(f'app load finish {len(data)}')
                    sys.stdout.write(res)
            elif args.target:
                sys.stdout.write(sh.cmd(f'app {args.subcmd} {args.target}'))
            else:
                sys.stdout.write(sh.cmd(f'app {args.subcmd}'))
    except ShellError as e:
        sys.exit(f'error: {e}')
    finally:
        sh.close()


if __name__ == '__main__':
    main()
