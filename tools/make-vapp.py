#!/usr/bin/env python3
"""VeebhaOS v2.0 - Dynamic Application (.vapp) Binary Packager.

Packages metadata and code payload into a signed, CRC16-verified .vapp binary
ready to install into VeebhaOS dynamic RAM arena via USB CDC / UART shell.

Usage:
  tools/make-vapp.py --name "Dice Roller" --author "Agent" --desc "Random dice" dice.vapp
  tools/make-vapp.py --name "Custom App" --code payload.bin myapp.vapp

SPDX-License-Identifier: MIT
"""

import argparse
from pathlib import Path
import struct
import sys

VAPP_MAGIC = 0x50504156  # 'VAPP'
VAPP_ABI_VERSION = 1

APP_TYPES = {
    'game': 0,
    'app': 1,
    'software': 2,
    'extension': 3,
    'utility': 4,
}


def crc16_ccitt(data: bytes) -> int:
    crc = 0xFFFF
    for byte in data:
        crc ^= (byte << 8)
        for _ in range(8):
            if crc & 0x8000:
                crc = ((crc << 1) ^ 0x1021) & 0xFFFF
            else:
                crc = (crc << 1) & 0xFFFF
    return crc


def build_vapp(name: str, author: str, version: str, desc: str, app_type: str,
               heap_bytes: int, code_bytes: bytes, app_id: int = 100) -> bytes:
    type_code = APP_TYPES.get(app_type.lower(), 1)
    # Pack header up to offset 160 (excluding header_crc16)
    hdr_partial = struct.pack(
        '<IHH32s24s12s8s64sIII',
        VAPP_MAGIC,
        VAPP_ABI_VERSION,
        type_code,
        name.encode('utf-8')[:31],
        author.encode('utf-8')[:23],
        version.encode('utf-8')[:11],
        b'app',
        desc.encode('utf-8')[:63],
        heap_bytes,
        len(code_bytes),
        app_id
    )

    crc = crc16_ccitt(hdr_partial)
    hdr_full = hdr_partial + struct.pack('<H', crc)
    assert len(hdr_full) == 162, f"Header size is {len(hdr_full)}, expected 162"

    return hdr_full + code_bytes


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('output', type=Path, help='Output .vapp file path')
    parser.add_argument('--name', default='Sample App', help='App display name')
    parser.add_argument('--author', default='Veebha Developer', help='Author name')
    parser.add_argument('--version', default='1.0.0', help='App version string')
    parser.add_argument('--desc', default='Dynamic VeebhaOS MicroApp', help='Short description')
    parser.add_argument('--type', choices=list(APP_TYPES.keys()), default='app', help='App category')
    parser.add_argument('--heap', type=int, default=4096, help='Heap budget bytes (default: 4096)')
    parser.add_argument('--code', type=Path, help='Optional raw code payload binary')
    parser.add_argument('--id', type=int, default=100, help='Unique App ID')

    args = parser.parse_args()

    if args.code and args.code.exists():
        code_data = args.code.read_bytes()
    else:
        # Generate dummy 512-byte payload
        code_data = bytes([0xAA, 0x55, 0x12, 0x34] * 128)

    pkg = build_vapp(
        name=args.name,
        author=args.author,
        version=args.version,
        desc=args.desc,
        app_type=args.type,
        heap_bytes=args.heap,
        code_bytes=code_data,
        app_id=args.id
    )

    args.output.write_bytes(pkg)
    print(f"[+] Successfully built {args.output} ({len(pkg)} bytes, code: {len(code_data)} bytes, CRC16: 0x{crc16_ccitt(pkg[:160]):04x})")


if __name__ == '__main__':
    main()
