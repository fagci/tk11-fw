#!/usr/bin/env python3
"""
K7 radio firmware flasher — boot >= 6.0.0.1
Supports both "new" (DES-encrypted) and "old" (XOR-obfuscated) .bin formats.

Usage:
    python k7_flash.py -p PORT -f firmware.bin [--baud 38400] [--timeout 10] [--retries 5]

Dependencies:
    pip install pyserial pycryptodome
"""

import argparse
import random
import struct
import sys
import time
from pathlib import Path

try:
    import serial
except ImportError:
    sys.exit("[!] pyserial not installed: pip install pyserial")

try:
    from Crypto.Cipher import AES, DES
except ImportError:
    sys.exit("[!] pycryptodome not installed: pip install pycryptodome")


# ── Frame constants ──────────────────────────────────────────────────────────
FRAME_HEADER = bytes([0xAB, 0xCD])
FRAME_ENDER  = bytes([0xDC, 0xBA])
MAX_FRAME    = 2048

# XOR key applied to frame payload before TX/after RX (protocol_struct.cs)
FRAME_XOR_KEY = bytes([22, 108, 20, 230, 46, 145, 13, 64,
                       33,  53, 213,  64, 19,  3, 233, 128])

# ── Message types ────────────────────────────────────────────────────────────
MSG_FILE_UPDATE_READY    = 504
MSG_UPDATE_CONN_REQ      = 528
MSG_UPDATE_CONN_RSP      = 530
MSG_FILE_UPDATE_DATA     = 505
MSG_FILE_UPDATE_DATA_RSP = 506

BLOCK_SIZE = 256   # firmware bytes per packet

# ── Firmware file crypto ─────────────────────────────────────────────────────
# DES key/IV for "new"-format .bin files (PareUpdataFile)
DES_KEY = bytes([0xCC, 0x1A, 0x41, 0xDD, 0x91, 0x9D, 0x30, 0x44])
DES_IV  = bytes([0x85, 0x7D, 0xCC, 0x6D, 0x32, 0x09, 0x61, 0x62])

# ContentNorOrEx keys (Util.cs)
NOREX_KEY1 = bytes([15,  43, 241, 184, 147,  35, 236,  72,
                    186, 116, 149, 124, 157, 110, 221, 175])
NOREX_KEY2 = bytes([214, 198, 130, 220, 124,  89, 226,  65,
                    184,  31, 150, 231, 138,  25, 128,   2])

# ContentNorOr key for "old"-format files — 128 bytes (wfm_progress.cs)
FILE_XOR_KEY_OLD = bytes([
     71,  34, 192,  82,  93,  87,  72, 148, 177,  96,  96, 219, 111, 227,  76, 124,
    216,  74, 214, 139,  48, 236,  37, 224,  76, 217,   0, 127, 191, 227,  84,   5,
    233,  58, 151, 107, 176, 110,  12, 251, 177,  26, 226, 201, 193,  86,  71, 233,
    186, 241,  66, 182, 103,  95,  15, 150, 247, 201,  60, 132,  27,  38, 225,  78,
     59, 111, 102, 230, 160, 106, 176, 191, 198, 165, 112,  58, 186,  24, 158,  39,
     26,  83,  91, 113, 177, 148,  30,  24, 242, 214, 129,   2,  34, 253,  90,  40,
    145, 219, 186,  93, 100, 198, 254, 134, 131, 156,  80,  28, 115,   3,  17, 214,
    175,  48, 244,  44, 119, 178, 125, 187,  63,  41,  40,  87,  34, 214, 146, 139,
])

# AES key table: 16 seeds × 32 bytes (Util.cs updatakey, row-major)
UPDATA_KEY_TABLE = [
    [225,110, 13, 41,224,200, 52, 24,152,127,148, 51,245,255, 98, 14,
      20,183,162,190,  2, 35,226, 89,178,  6,109,136,134,151,126, 54],
    [168,239, 79,145,118,136,197,193, 72,127, 42,106,129, 30, 85, 77,
      50,200, 96,223,206,101,202, 48, 46,197, 52,170, 95,136,136, 75],
    [ 19, 87,204, 36,209, 56,165,119,153,221, 14,236, 91,154, 24,249,
     251, 20,157, 76, 69,231,215,169, 90,166, 75,194, 39,101,168,192],
    [103,236,124, 56,206,250,158,219, 56,187,137,181,137,134,235, 26,
      47,154, 52,188,236, 48, 43,198,197,182,188, 85, 44, 22,109,201],
    [115, 77,216,172,132,192,196, 34,203,202, 40,254,200,133,100,115,
      75,254, 53, 88, 36, 54, 87,128, 20,233,112,237,141,171,158,160],
    [151,163,135, 86,123, 35, 75, 85,201, 33,205,130,246, 95,  0,135,
     232,171, 78, 14, 52, 76,181,160,177,231,219,122,  5,212,104,195],
    [  8,234, 58,125,200,166,233, 97,183,  6, 31,126, 82,236,142,109,
      95,111, 46,205,131, 93,118, 11, 92, 30,120,240,190, 26,135,135],
    [ 79,217,215, 36, 57, 22, 84, 60, 35,173,153, 89, 55,228,187,124,
     161, 11,231,  3, 41, 96,198,213,220,189,198,180,236,251,227, 26],
    [127,103, 72,  5,112,186, 82, 84,215,206,229,156,162,164,131,181,
     150,133,140,223, 89, 69, 74, 95,168, 79,170, 54, 99,116,139,141],
    [ 78, 50, 76, 86, 94, 50,190,138,106,175, 38,217,255, 55,238,135,
      61,104, 11, 21,166, 39, 76,114,188, 51, 19,161,131,241, 55, 43],
    [161,214,198, 28,140, 92, 34,129,220,126, 55, 28,163,195,241,104,
     146, 94,183,120, 35, 46,139, 75, 31,  6,165,130, 73,139, 33, 73],
    [ 17,224,101,237, 63,158,139,150,186,230, 31,121,167,216,163, 23,
     139,103,151,132,113,251,211,113,220,244, 78,217, 47, 86, 86, 45],
    [240, 36, 14,  2,237, 93,169,101, 83,157,129, 83,  6,242,211, 75,
     198, 17,107,213,190,163,134,115,116, 98,  5,238, 83, 77, 88,159],
    [196, 99,105, 88,225,131, 15, 35,198,217,206, 21,178,221,195, 90,
      91,114, 55,221,185,197, 41, 14, 21, 81,144, 24,206,172,186,118],
    [191,152, 98,214,128,249, 72, 25, 95, 92,144, 84, 94, 29,133,120,
     129,114,234, 20,145,107, 96,104, 85,255, 42,171,229, 46,153, 60],
    [176,217, 58,247,118, 26, 80,202,203,150,110,184,168,  5,188,187,
     145,108, 80,251,158, 72,  6,147,177, 85,178,229, 85,203,120, 10],
]

# CRC-16/XMODEM lookup table (Iparse.cs)
_CRC16_TABLE = [
       0,  4129,  8258, 12387, 16516, 20645, 24774, 28903, 33032, 37161,
   41290, 45419, 49548, 53677, 57806, 61935,  4657,   528, 12915,  8786,
   21173, 17044, 29431, 25302, 37689, 33560, 45947, 41818, 54205, 50076,
   62463, 58334,  9314, 13379,  1056,  5121, 25830, 29895, 17572, 21637,
   42346, 46411, 34088, 38153, 58862, 62927, 50604, 54669, 13907,  9842,
    5649,  1584, 30423, 26358, 22165, 18100, 46939, 42874, 38681, 34616,
   63455, 59390, 55197, 51132, 18628, 22757, 26758, 30887,  2112,  6241,
   10242, 14371, 51660, 55789, 59790, 63919, 35144, 39273, 43274, 47403,
   23285, 19156, 31415, 27286,  6769,  2640, 14899, 10770, 56317, 52188,
   64447, 60318, 39801, 35672, 47931, 43802, 27814, 31879, 19684, 23749,
   11298, 15363,  3168,  7233, 60846, 64911, 52716, 56781, 44330, 48395,
   36200, 40265, 32407, 28342, 24277, 20212, 15891, 11826,  7761,  3696,
   65439, 61374, 57309, 53244, 48923, 44858, 40793, 36728, 37256, 33193,
   45514, 41451, 53516, 49453, 61774, 57711,  4224,   161, 12482,  8419,
   20484, 16421, 28742, 24679, 33721, 37784, 41979, 46042, 49981, 54044,
   58239, 62302,   689,  4752,  8947, 13010, 16949, 21012, 25207, 29270,
   46570, 42443, 38312, 34185, 62830, 58703, 54572, 50445, 13538,  9411,
    5280,  1153, 29798, 25671, 21540, 17413, 42971, 47098, 34713, 38840,
   59231, 63358, 50973, 55100,  9939, 14066,  1681,  5808, 26199, 30326,
   17941, 22068, 55628, 51565, 63758, 59695, 39368, 35305, 47498, 43435,
   22596, 18533, 30726, 26663,  6336,  2273, 14466, 10403, 52093, 56156,
   60223, 64286, 35833, 39896, 43963, 48026, 19061, 23124, 27191, 31254,
    2801,  6864, 10931, 14994, 64814, 60687, 56684, 52557, 48554, 44427,
   40424, 36297, 31782, 27655, 23652, 19525, 15522, 11395,  7392,  3265,
   61215, 65342, 53085, 57212, 44955, 49082, 36825, 40952, 28183, 32310,
   20053, 24180, 11923, 16050,  3793,  7920,
]


# ── CRC ──────────────────────────────────────────────────────────────────────

def crc16xmodem(data: bytes) -> int:
    crc = 0
    for b in data:
        crc = ((crc << 8) ^ _CRC16_TABLE[((crc >> 8) ^ b) & 0xFF]) & 0xFFFF
    return crc


# ── Frame helpers ─────────────────────────────────────────────────────────────

def _xor_payload(data: bytes) -> bytes:
    """XOR bytes with FRAME_XOR_KEY, index from 0."""
    buf = bytearray(data)
    key = FRAME_XOR_KEY
    for i in range(len(buf)):
        buf[i] ^= key[i & 0xF]
    return bytes(buf)


def make_frame(payload: bytes) -> bytes:
    """Build a complete frame: [AB CD | len | XOR(payload+crc) | DC BA]."""
    length = len(payload)
    crc = crc16xmodem(payload)
    crc_bytes = struct.pack('<H', crc)
    # XOR payload + crc bytes together
    obfuscated = _xor_payload(payload + crc_bytes)
    return FRAME_HEADER + struct.pack('<H', length) + obfuscated + FRAME_ENDER


def _find_frame(buf: bytes):
    """Return (payload_bytes, remainder) if a complete frame is found, else (None, buf)."""
    i = buf.find(FRAME_HEADER)
    if i < 0:
        return None, buf
    if len(buf) < i + 8:           # min frame: 4 header + 0 payload + 4 ender
        return None, buf[i:]
    length = struct.unpack_from('<H', buf, i + 2)[0]
    frame_end = i + 4 + length + 4
    if len(buf) < frame_end:
        return None, buf[i:]
    # check ender magic (after CRC)
    ender_pos = i + 4 + length + 2
    if buf[ender_pos:ender_pos + 2] != FRAME_ENDER:
        # corrupt frame — skip past this header and retry
        return None, buf[i + 2:]
    raw_payload_and_crc = buf[i + 4: i + 4 + length + 2]
    decoded = _xor_payload(raw_payload_and_crc)
    payload = decoded[:length]     # CRC bytes decoded but not verified
    return payload, buf[frame_end:]


def read_frame(port: serial.Serial, timeout_ms: int = 3000) -> bytes | None:
    """Read and return decoded payload of the next frame, or None on timeout."""
    buf = b''
    deadline = time.monotonic() + timeout_ms / 1000.0
    while time.monotonic() < deadline:
        chunk = port.read(port.in_waiting or 1)
        if chunk:
            buf += chunk
            if len(buf) > MAX_FRAME * 4:
                buf = buf[-MAX_FRAME * 4:]   # prevent unbounded growth
        payload, buf = _find_frame(buf)
        if payload is not None:
            return payload
        time.sleep(0.005)
    return None


def parse_msg_type(payload: bytes) -> int:
    """Extract u16MsgType from decoded payload."""
    if len(payload) < 2:
        return -1
    return struct.unpack_from('<H', payload, 0)[0]


# ── Boot version check ────────────────────────────────────────────────────────

def is_new_protocol(boot_ver: str) -> bool:
    """True if boot version requires encrypted update protocol (>4.x.3)."""
    parts = boot_ver.strip('\x00').split('.')
    try:
        major = int(parts[0])
        patch = int(parts[2]) if len(parts) > 2 else 0
        return major > 4 or patch > 3
    except (ValueError, IndexError):
        return False


# ── Firmware file parsing ─────────────────────────────────────────────────────

def _content_norex(data: bytearray, flag: int) -> None:
    """ContentNorOrEx in-place (Util.cs)."""
    key = NOREX_KEY1 if flag == 1 else NOREX_KEY2
    for i in range(len(data)):
        data[i] ^= key[i % len(key)]


def _content_nor_old(data: bytearray) -> None:
    """ContentNorOr for old-format files — 128-byte key (wfm_progress.cs)."""
    key = FILE_XOR_KEY_OLD
    for i in range(len(data)):
        data[i] ^= key[i % len(key)]


def parse_fw_new(path: str, version_high_no: int):
    """
    Parse "new" DES-encrypted .bin file.
    Returns (firmware_bytes, version_char) or (None, None).
    """
    raw = Path(path).read_bytes()
    if len(raw) % 8 != 0:
        return None, None
    # DES-CBC decrypt; C# strips PKCS7 padding automatically
    try:
        cipher = DES.new(DES_KEY, DES.MODE_CBC, DES_IV)
        dec_raw = cipher.decrypt(raw)
        from Crypto.Util.Padding import unpad
        dec = bytearray(unpad(dec_raw, 8))
    except Exception:
        return None, None

    # CRC check on decrypted data
    if len(dec) < 274:   # minimum: 256 offset + 16 ver + 2 CRC
        return None, None
    calc = crc16xmodem(bytes(dec[:-2]))
    stored = struct.unpack_from('<H', dec, len(dec) - 2)[0]
    if calc != stored:
        return None, None

    # Version string at offset 256
    ver_buf = bytearray(dec[256:272])
    _content_norex(ver_buf, 2)
    ver_str = ver_buf.decode('ascii', errors='replace').rstrip('\x00 ')

    ver_char = ver_str[0] if ver_str else '\x00'
    if ver_char != '*':
        parts = ver_str.split('.')
        try:
            major = int(parts[0])
        except ValueError:
            return None, None
        if major <= 0:
            return None, None
        # major must match boot version major (or be 2 if no boot version)
        if version_high_no != -1:
            if not (major == 2 and version_high_no == -1) and major != version_high_no:
                return None, None

    # Strip metadata regions (same offsets as PareUpdataFile):
    # result = dec[0:128] + dec[160:256] + dec[272:len-2]
    result = bytes(dec[0:128]) + bytes(dec[160:256]) + bytes(dec[272:len(dec) - 2])
    return result, ver_char


def parse_fw_old(path: str, version_high_no: int):
    """
    Parse "old" XOR-obfuscated .bin file.
    Returns (firmware_bytes, version_char) or (None, None).
    """
    VER_POS = 8192
    VER_LEN = 16

    raw = bytearray(Path(path).read_bytes())
    if len(raw) < VER_POS + VER_LEN + 2:
        return None, None

    # Version check before XOR decode
    ver_buf = bytearray(raw[VER_POS:VER_POS + VER_LEN])
    _content_nor_old(ver_buf)
    ver_str = ver_buf.decode('ascii', errors='replace').rstrip('\x00 ')
    ver_char = ver_str[0] if ver_str else '\x00'

    flag = ver_char == '*'
    if not flag:
        parts = ver_str.split('.')
        try:
            major = int(parts[0])
        except ValueError:
            return None, None
        if major <= 0:
            return None, None
        if version_high_no != -1 and major != version_high_no:
            return None, None

    # CRC check on raw file
    calc = crc16xmodem(bytes(raw[:-2]))
    stored = struct.unpack_from('<H', raw, len(raw) - 2)[0]
    if calc != stored:
        return None, None

    # XOR decode entire file
    _content_nor_old(raw)

    # Strip version string and trailing CRC
    result = bytes(raw[:VER_POS]) + bytes(raw[VER_POS + VER_LEN:len(raw) - 2])
    return result, ver_char


def parse_fw_raw(path: str, ver_char: str = '\x00'):
    """
    Truly raw binary — no format detection, no stripping.
    Use when the file is already stripped and ready to send block-by-block.
    ver_char is passed through to the block header as-is.
    """
    data = Path(path).read_bytes()
    return data, ver_char


def parse_fw_predecrypted(path: str, version_high_no: int = -1):
    """
    File is already DES-decrypted (e.g. via openssl enc -d).
    Skips DES step, but applies the same PKCS7 unpad, CRC check,
    version extraction, and metadata strip as parse_fw_new.
    Returns (firmware_bytes, version_char) or (None, None).
    """
    from Crypto.Util.Padding import unpad as _unpad

    raw = Path(path).read_bytes()
    # OpenSSL -d already unpads, but try anyway in case it didn't
    try:
        dec = bytearray(_unpad(raw, 8))
    except Exception:
        dec = bytearray(raw)

    if len(dec) < 274:
        return None, None

    calc = crc16xmodem(bytes(dec[:-2]))
    stored = struct.unpack_from('<H', dec, len(dec) - 2)[0]
    if calc != stored:
        print(f"[!] CRC mismatch in pre-decrypted file "
              f"(calc={calc:#06x} stored={stored:#06x}). "
              f"Try --raw if the file is already stripped.")
        return None, None

    ver_buf = bytearray(dec[256:272])
    _content_norex(ver_buf, 2)
    ver_str = ver_buf.decode('ascii', errors='replace').rstrip('\x00 ')
    ver_char = ver_str[0] if ver_str else '\x00'

    if ver_char != '*':
        parts = ver_str.split('.')
        try:
            major = int(parts[0])
        except ValueError:
            return None, None
        if major <= 0:
            return None, None
        if version_high_no != -1 and major != version_high_no:
            return None, None

    # same strip as parse_fw_new
    result = bytes(dec[0:128]) + bytes(dec[160:256]) + bytes(dec[272:len(dec) - 2])
    return result, ver_char


def parse_firmware(path: str, version_high_no: int = -1,
                   force_raw: bool = False, raw_ver_char: str = '\x00',
                   pre_decrypted: bool = False):
    """Try new format, fall back to old. Returns (data, version_char, fmt)."""
    if force_raw:
        data, ver_char = parse_fw_raw(path, raw_ver_char)
        return data, ver_char, 'raw'
    if pre_decrypted:
        data, ver_char = parse_fw_predecrypted(path, version_high_no)
        if data is not None:
            return data, ver_char, 'pre-decrypted'
        return None, None, None
    data, ver_char = parse_fw_new(path, version_high_no)
    if data is not None:
        return data, ver_char, 'new'
    data, ver_char = parse_fw_old(path, version_high_no)
    if data is not None:
        return data, ver_char, 'old'
    return None, None, None


# ── Protocol messages ─────────────────────────────────────────────────────────

def send_update_conn_req(port: serial.Serial, boot_ver: str,
                         seed: int, magic: int) -> dict | None:
    """
    Send MSG_CALMS_UpdateConnReq (528), return parsed UpdateConnRsp or None.
    MSG_CALMS_UpdateConnReq layout (28 bytes):
      u16MsgType(2) u16MsgLen(2) u32MagicCode(4) versionString(16)
      u8SeedIndex(1) rsv(3)
    """
    ver_bytes = boot_ver.encode('ascii')[:16].ljust(16, b'\x00')
    payload = struct.pack('<HHI', MSG_UPDATE_CONN_REQ, 24, magic)
    payload += ver_bytes
    payload += struct.pack('BBBB', seed, 0, 0, 0)

    port.reset_input_buffer()
    port.write(make_frame(payload))

    rsp = read_frame(port, timeout_ms=2000)
    if rsp is None:
        return None
    if parse_msg_type(rsp) != MSG_UPDATE_CONN_RSP:
        return None

    # MSG_MSCAL_UpdateConnRsp layout (56 bytes):
    # u16MsgType(2) u16MsgLen(2) versionString(16) u8ParamsVersion(1)
    # rsv(3) u8RandCode(16) u32UUID(16)
    if len(rsp) < 56:
        return None
    rand_code = bytes(rsp[24:40])
    return {'rand_code': rand_code}


def send_update_conn_old_req(port: serial.Serial, boot_ver: str, magic: int) -> None:
    """Send legacy MSG_CALMS_UpdateConnOldReq (no rand_code response expected)."""
    ver_bytes = boot_ver.encode('ascii')[:16].ljust(16, b'\x00')
    payload = struct.pack('<HHI', MSG_UPDATE_CONN_REQ, 24, magic)
    payload += ver_bytes
    payload += b'\x00' * 4   # no seed field in old struct
    port.write(make_frame(payload))
    time.sleep(0.1)


def wait_for_ready(port: serial.Serial, timeout_ms: int = 10000) -> tuple[str, int] | tuple[None, None]:
    """
    Wait for MSG_MSCAL_FileUpdateReady (504) from bootloader.
    Returns (boot_version_string, version_high_no) or (None, None).

    MSG_MSCAL_FileUpdateReady layout (36 bytes):
      u16MsgType(2) u16MsgLen(2) u32UUID(16) versionString(16)
    """
    print("[*] Waiting for device in bootloader mode …")
    deadline = time.monotonic() + timeout_ms / 1000.0
    while time.monotonic() < deadline:
        rsp = read_frame(port, timeout_ms=500)
        if rsp is None:
            continue
        if parse_msg_type(rsp) != MSG_FILE_UPDATE_READY:
            continue
        if len(rsp) < 36:
            continue
        ver_raw = rsp[20:36]
        # stop at first null byte (ConvertByteToString behaviour)
        null_pos = ver_raw.find(b'\x00')
        ver_raw = ver_raw[:null_pos] if null_pos >= 0 else ver_raw
        boot_ver = ver_raw.decode('ascii', errors='replace').strip()
        try:
            ver_high = int(boot_ver.split('.')[0])
        except (ValueError, IndexError):
            ver_high = -1
        print(f"[+] Bootloader ready, boot version: {boot_ver!r}")
        return boot_ver, ver_high

    return None, None


def send_firmware_block(port: serial.Serial, block: bytes, index: int,
                        total: int, seq_no: int, magic: int,
                        ver_char: str) -> bool:
    """
    Send one 256-byte firmware block via MSG_CALMS_FileUpdateData (505).
    Returns True if device ACKs with result == 0.

    Header layout (20 bytes):
      u16MsgType(2) u16MsgLen(2) u32SeqNo(4) u16BlockIndex(2)
      u16BlockSumNum(2) u16ByteCount(2) u8Version(1) u8Rsv(1) u32MagicCode(4)
    """
    hdr = struct.pack('<HH', MSG_FILE_UPDATE_DATA, 272)
    hdr += struct.pack('<IHHH', seq_no, index, total, len(block))
    hdr += struct.pack('BB', ord(ver_char) & 0xFF, 0)
    hdr += struct.pack('<I', magic)
    frame = make_frame(hdr + block)
    port.write(frame)

    rsp_raw = read_frame(port, timeout_ms=2000)
    if rsp_raw is None:
        return False

    # MSG_MSCAL_FileUpdateDataRsp: type(2) len(2) seqno(4) idx(2) result(1) rsv(1)
    if len(rsp_raw) < 12:
        return False
    msg_type = struct.unpack_from('<H', rsp_raw, 0)[0]
    result   = rsp_raw[10]
    return msg_type == MSG_FILE_UPDATE_DATA_RSP and result == 0


# ── Main flash procedure ──────────────────────────────────────────────────────

def flash(port_name: str, fw_path: str, baud: int = 38400,
          ready_timeout: int = 10, block_retries: int = 3,
          force_raw: bool = False, raw_ver_char: str = '\x00',
          pre_decrypted: bool = False) -> bool:

    port = serial.Serial(
        port_name,
        baudrate=baud,
        bytesize=8,
        stopbits=serial.STOPBITS_ONE,
        parity=serial.PARITY_NONE,
        timeout=1,
        write_timeout=10,
        rtscts=False,
    )

    try:
        # 1. Wait for bootloader ready signal
        boot_ver, ver_high = wait_for_ready(port, timeout_ms=ready_timeout * 1000)
        if boot_ver is None:
            print("[!] Timed out waiting for bootloader. "
                  "Hold the PTT/boot button while powering on.")
            return False

        # 2. Parse firmware file
        print(f"[*] Parsing firmware: {fw_path}")
        fw_data, ver_char, fmt = parse_firmware(fw_path, ver_high,
                                                force_raw=force_raw,
                                                raw_ver_char=raw_ver_char,
                                                pre_decrypted=pre_decrypted)
        if fw_data is None:
            print("[!] Cannot parse firmware file "
                  "(wrong format or version mismatch).")
            return False
        print(f"[+] Firmware format: {fmt!r}, version char: {ver_char!r}, "
              f"size: {len(fw_data)} bytes")

        magic = random.randint(1, 0x7FFFFFFF)
        use_new = is_new_protocol(boot_ver)

        # 3. Connection handshake
        rand_code = None
        if use_new:
            seed = random.randint(0, 15)
            print(f"[*] Sending UpdateConnReq (seed={seed}) …")
            connected = False
            for attempt in range(5):
                result = send_update_conn_req(port, boot_ver, seed, magic)
                if result:
                    rand_code = result['rand_code']
                    connected = True
                    break
                print(f"    retry {attempt + 1}/5")
                time.sleep(0.2)

            if not connected:
                # Some 4.00.03 devices don't respond but still work; proceed anyway
                print("[!] No UpdateConnRsp received — proceeding anyway.")
            else:
                print("[+] Connected, got rand_code.")
        else:
            send_update_conn_old_req(port, boot_ver, magic)
            seed = 0

        time.sleep(0.5)

        # 4. Encrypt firmware if new protocol
        num_blocks = (len(fw_data) + BLOCK_SIZE - 1) // BLOCK_SIZE
        padded = fw_data.ljust(num_blocks * BLOCK_SIZE, b'\x00')

        if use_new:
            aes_key = bytes(UPDATA_KEY_TABLE[seed][:16])
            aes_iv  = bytearray(UPDATA_KEY_TABLE[seed][16:32])
            if rand_code:
                for i in range(len(aes_iv)):
                    aes_iv[i] ^= rand_code[i]
            cipher = AES.new(aes_key, AES.MODE_CBC, bytes(aes_iv))
            encrypted = cipher.encrypt(padded)   # padded is already 16-aligned
            send_buf = encrypted[:len(padded)]    # drop AES padding block
        else:
            send_buf = padded

        # 5. Send blocks
        seq_no = random.randint(1, 0x7FFFFFFF)
        print(f"[*] Flashing {num_blocks} blocks × {BLOCK_SIZE} bytes …")

        for idx in range(num_blocks):
            block = send_buf[idx * BLOCK_SIZE:(idx + 1) * BLOCK_SIZE]
            ok = False
            for retry in range(block_retries):
                ok = send_firmware_block(port, block, idx, num_blocks,
                                         seq_no, magic, ver_char)
                if ok:
                    break
                print(f"    block {idx}/{num_blocks}: retry {retry + 1}")
                time.sleep(0.1)

            if not ok:
                print(f"[!] Block {idx}/{num_blocks} failed after "
                      f"{block_retries} retries.")
                return False

            pct = (idx + 1) * 100 // num_blocks
            bar = '#' * (pct // 2) + '.' * (50 - pct // 2)
            print(f"\r    [{bar}] {pct:3d}%  block {idx+1}/{num_blocks}",
                  end='', flush=True)

        print()
        print("[+] All blocks sent successfully.")

        # Финальная команда Reboot (MSG 1501): без неё бутлоадер остаётся
        # в режиме обновления и не запускает приложение (ни после прошивки,
        # ни на холодную). Так делает официальный флешер (wfm_progress.cs).
        print("[*] Sending Reboot (1501) …")
        port.reset_input_buffer()
        port.write(make_frame(struct.pack('<HH', 1501, 0)))
        time.sleep(1.0)
        return True

    finally:
        port.close()


# ── CLI ───────────────────────────────────────────────────────────────────────

def main():
    ap = argparse.ArgumentParser(
        description="K7 radio firmware flasher (boot >= 6.0.0.1)"
    )
    ap.add_argument('-p', '--port',     required=True,
                    help="Serial port, e.g. COM3 or /dev/ttyUSB0")
    ap.add_argument('-f', '--firmware', required=True,
                    help="Firmware .bin file path")
    ap.add_argument('--baud',           type=int, default=38400,
                    help="Baud rate (default: 38400)")
    ap.add_argument('--timeout',        type=int, default=30,
                    help="Seconds to wait for bootloader ready (default: 30)")
    ap.add_argument('--retries',        type=int, default=3,
                    help="Per-block retry count (default: 3)")
    ap.add_argument('--raw',            action='store_true',
                    help="Treat firmware as raw binary (no decryption, no stripping)")
    ap.add_argument('--pre-decrypted',  action='store_true',
                    help="File is already DES-decrypted (e.g. via openssl enc -d); "
                         "applies metadata strip + CRC check without DES step")
    ap.add_argument('--ver-char',       default='\x00', metavar='CHAR',
                    help="Version char sent in block header when using --raw (default: NUL)")
    args = ap.parse_args()

    if not Path(args.firmware).is_file():
        sys.exit(f"[!] File not found: {args.firmware}")

    print(f"[*] Port: {args.port}  Baud: {args.baud}")
    print(f"[*] Firmware: {args.firmware}")
    print()

    success = flash(
        port_name=args.port,
        fw_path=args.firmware,
        baud=args.baud,
        ready_timeout=args.timeout,
        block_retries=args.retries,
        force_raw=args.raw,
        raw_ver_char=args.ver_char,
        pre_decrypted=args.pre_decrypted,
    )
    sys.exit(0 if success else 1)


if __name__ == '__main__':
    main()
