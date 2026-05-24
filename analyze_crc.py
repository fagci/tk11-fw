#!/usr/bin/env python3
"""
Анализирует расшифрованную прошивку:
  1. Стрипит метаданные как делает parse_fw_new
  2. Читает image_size и code_crc из флеш-образа
  3. Перебирает CRC-алгоритмы, пытаясь воспроизвести сохранённый code_crc

Использование: python3 analyze_crc.py fw_orig_dec.bin
"""

import struct
import sys
from pathlib import Path

# Те же ключи, что в flash.py
NOREX_KEY2 = bytes([214, 198, 130, 220, 124, 89, 226, 65,
                    184,  31, 150, 231, 138,  25, 128,  2])

OFF_IMAGE_SIZE = 0x80
OFF_CODE_CRC   = 0x98


def _content_norex(data: bytearray, key: bytes) -> None:
    for i in range(len(data)):
        data[i] ^= key[i % len(key)]


def _unpad_pkcs7(data: bytes, block: int = 8) -> bytes:
    pad = data[-1]
    if 1 <= pad <= block and data[-pad:] == bytes([pad] * pad):
        return data[:-pad]
    return data


def strip_new_format(raw: bytes):
    """
    Повторяет логику parse_fw_new без DES-шага.
    Возвращает (flash_image, ver_str) или None.
    """
    dec = bytearray(_unpad_pkcs7(raw))

    if len(dec) < 274:
        return None, None

    # Версия в dec[256:272]
    ver_buf = bytearray(dec[256:272])
    _content_norex(ver_buf, NOREX_KEY2)
    ver_str = ver_buf.decode('ascii', errors='replace').rstrip('\x00 ')

    # Стрип: [0:128] + [160:256] + [272:end-2]
    image = bytes(dec[0:128]) + bytes(dec[160:256]) + bytes(dec[272:len(dec) - 2])
    return image, ver_str


# ── CRC алгоритмы ─────────────────────────────────────────────────────────────

def crc32_variants(data: bytes) -> dict:
    """Возвращает {name: value} для распространённых CRC-32 вариантов."""
    results = {}

    def _crc32(data, poly, init, ref_in, ref_out, xor_out):
        if ref_in:
            poly_r = int(f'{poly:032b}'[::-1], 2)
            crc = init
            for b in data:
                crc ^= b
                for _ in range(8):
                    if crc & 1:
                        crc = (crc >> 1) ^ poly_r
                    else:
                        crc >>= 1
            if ref_out:
                crc = int(f'{crc:032b}'[::-1], 2)
        else:
            crc = init
            for b in data:
                crc ^= b << 24
                for _ in range(8):
                    if crc & 0x80000000:
                        crc = ((crc << 1) ^ poly) & 0xFFFFFFFF
                    else:
                        crc = (crc << 1) & 0xFFFFFFFF
            if ref_out:
                crc = int(f'{crc:032b}'[::-1], 2)
        return (crc ^ xor_out) & 0xFFFFFFFF

    specs = {
        'CRC-32/ISO-HDLC (zlib)': (0x04C11DB7, 0xFFFFFFFF, True,  True,  0xFFFFFFFF),
        'CRC-32/BZIP2':           (0x04C11DB7, 0xFFFFFFFF, False, False, 0xFFFFFFFF),
        'CRC-32/MPEG-2':          (0x04C11DB7, 0xFFFFFFFF, False, False, 0x00000000),
        'CRC-32/POSIX':           (0x04C11DB7, 0x00000000, False, False, 0xFFFFFFFF),
        'CRC-32/JAMCRC':          (0x04C11DB7, 0xFFFFFFFF, True,  True,  0x00000000),
        'CRC-32/AIXM':            (0x814141AB, 0x00000000, False, False, 0x00000000),
        'CRC-32/BASE91-D':        (0xA833982B, 0xFFFFFFFF, True,  True,  0xFFFFFFFF),
        'CRC-32/CD-ROM-EDC':      (0x8001801B, 0x00000000, True,  True,  0x00000000),
        'CRC-32/CKSUM':           (0x04C11DB7, 0x00000000, False, False, 0xFFFFFFFF),
        'CRC-32/MEF':             (0x741B8CD7, 0xFFFFFFFF, True,  True,  0x00000000),
        'CRC-32/XFER':            (0x000000AF, 0x00000000, False, False, 0x00000000),
    }

    for name, (poly, init, ri, ro, xo) in specs.items():
        results[name] = _crc32(data, poly, init, ri, ro, xo)

    return results


def analyze(path: str) -> None:
    raw = Path(path).read_bytes()
    print(f"Файл: {path}  ({len(raw)} bytes)\n")

    image, ver_str = strip_new_format(raw)
    if image is None:
        sys.exit("[!] Не удалось распарсить файл (слишком мал или неверный формат)")

    print(f"Версия прошивки: {ver_str!r}")
    print(f"Flash-образ после стрипа: {len(image)} bytes\n")

    if len(image) <= OFF_CODE_CRC + 4:
        sys.exit("[!] Образ слишком мал для чтения метаданных")

    image_size = struct.unpack_from('<I', image, OFF_IMAGE_SIZE)[0]
    code_crc   = struct.unpack_from('<I', image, OFF_CODE_CRC)[0]

    print(f"image_size @ 0x{OFF_IMAGE_SIZE:02X} = {image_size:#010x}  ({image_size})")
    print(f"code_crc   @ 0x{OFF_CODE_CRC:02X} = {code_crc:#010x}\n")

    if image_size == 0xFFFFFFFF:
        print("[!] image_size не заполнен — возможно другой offset или другая структура")
    if code_crc == 0xFFFFFFFF:
        print("[!] code_crc не заполнен")
        return

    # Считаем CRC с полем code_crc = 0
    patched = bytearray(image)
    struct.pack_into('<I', patched, OFF_CODE_CRC, 0)

    print("─" * 60)
    print(f"{'Алгоритм':<35} {'Результат':<12}  Совпадение?")
    print("─" * 60)

    found = False
    for name, val in crc32_variants(bytes(patched)).items():
        match = "✓  ←" if val == code_crc else ""
        if val == code_crc:
            found = True
        print(f"  {name:<33} {val:#010x}  {match}")

    print("─" * 60)
    if not found:
        print(f"\n[?] Ни один из стандартных алгоритмов не дал {code_crc:#010x}")
        print("    Возможно: другая область для CRC, или алгоритм нестандартный.")
        print(f"\n    Попробуем CRC по всему образу (включая само поле):")
        for name, val in crc32_variants(bytes(image)).items():
            match = "✓  ←" if val == code_crc else ""
            if val == code_crc:
                found = True
            if match:
                print(f"      {name:<33} {val:#010x}  {match}")
        if not found:
            print("    Тоже не совпало. Нужен SDK или дизассемблер бутлоадера.")


if __name__ == '__main__':
    if len(sys.argv) != 2:
        sys.exit(f"Usage: {sys.argv[0]} fw_orig_dec.bin")
    analyze(sys.argv[1])
