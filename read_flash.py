#!/usr/bin/env python3
"""
Read flash from AP8048 via bootloader protocol (MSG 507/508).

Usage:
    # Enter bootloader (PTT + power on), then:
    python3 read_flash.py -p /dev/ttyUSB0
    python3 read_flash.py -p /dev/ttyUSB0 --no-wait   # if already in bootloader
    python3 read_flash.py -p /dev/ttyUSB0 --offset 0 --length 512
"""

import argparse, struct, sys, time
try:
    import serial
except ImportError:
    sys.exit("pip install pyserial")

FRAME_HEADER  = bytes([0xAB, 0xCD])
FRAME_ENDER   = bytes([0xDC, 0xBA])
FRAME_XOR_KEY = bytes([22,108,20,230,46,145,13,64,33,53,213,64,19,3,233,128])

MSG_READY         = 504
MSG_PARA_READ_REQ = 507
MSG_PARA_READ_RSP = 508

def crc16(data):
    T = [0,4129,8258,12387,16516,20645,24774,28903,33032,37161,41290,45419,
         49548,53677,57806,61935,4657,528,12915,8786,21173,17044,29431,25302,
         37689,33560,45947,41818,54205,50076,62463,58334,9314,13379,1056,5121,
         25830,29895,17572,21637,42346,46411,34088,38153,58862,62927,50604,
         54669,13907,9842,5649,1584,30423,26358,22165,18100,46939,42874,38681,
         34616,63455,59390,55197,51132,18628,22757,26758,30887,2112,6241,10242,
         14371,51660,55789,59790,63919,35144,39273,43274,47403,23285,19156,
         31415,27286,6769,2640,14899,10770,56317,52188,64447,60318,39801,35672,
         47931,43802,27814,31879,19684,23749,11298,15363,3168,7233,60846,64911,
         52716,56781,44330,48395,36200,40265,32407,28342,24277,20212,15891,
         11826,7761,3696,65439,61374,57309,53244,48923,44858,40793,36728,37256,
         33193,45514,41451,53516,49453,61774,57711,4224,161,12482,8419,20484,
         16421,28742,24679,33721,37784,41979,46042,49981,54044,58239,62302,689,
         4752,8947,13010,16949,21012,25207,29270,46570,42443,38312,34185,62830,
         58703,54572,50445,13538,9411,5280,1153,29798,25671,21540,17413,42971,
         47098,34713,38840,59231,63358,50973,55100,9939,14066,1681,5808,26199,
         30326,17941,22068,55628,51565,63758,59695,39368,35305,47498,43435,
         22596,18533,30726,26663,6336,2273,14466,10403,52093,56156,60223,64286,
         35833,39896,43963,48026,19061,23124,27191,31254,2801,6864,10931,14994,
         64814,60687,56684,52557,48554,44427,40424,36297,31782,27655,23652,
         19525,15522,11395,7392,3265,61215,65342,53085,57212,44955,49082,36825,
         40952,28183,32310,20053,24180,11923,16050,3793,7920]
    crc = 0
    for b in data:
        crc = ((crc << 8) ^ T[((crc >> 8) ^ b) & 0xFF]) & 0xFFFF
    return crc

def xor_buf(data):
    return bytes(b ^ FRAME_XOR_KEY[i & 0xF] for i, b in enumerate(data))

def make_frame(payload):
    crc = struct.pack('<H', crc16(payload))
    return FRAME_HEADER + struct.pack('<H', len(payload)) + xor_buf(payload + crc) + FRAME_ENDER

def recv_frame(port, timeout_ms=3000):
    buf = b''
    deadline = time.monotonic() + timeout_ms / 1000
    while time.monotonic() < deadline:
        buf += port.read(port.in_waiting or 1)
        i = buf.find(FRAME_HEADER)
        if i < 0:
            buf = b''; continue
        if len(buf) < i + 8: continue
        n = struct.unpack_from('<H', buf, i+2)[0]
        end = i + 4 + n + 4
        if len(buf) < end: continue
        if buf[i+4+n+2 : i+4+n+4] != FRAME_ENDER:
            buf = buf[i+2:]; continue
        payload = xor_buf(buf[i+4 : i+4+n+2])[:n]
        return payload, buf[end:]
    return None, buf

def wait_ready(port, timeout_ms=20000):
    print("[*] Waiting for bootloader MSG 504...")
    buf = b''
    deadline = time.monotonic() + timeout_ms / 1000
    while time.monotonic() < deadline:
        payload, buf = recv_frame(port, timeout_ms=500)
        if payload is None: continue
        mt = struct.unpack_from('<H', payload, 0)[0]
        if mt == MSG_READY:
            ver = payload[20:36].split(b'\x00')[0].decode('ascii', errors='replace')
            print(f"[+] Bootloader ready, ver={ver!r}")
            return True
        print(f"    got msg {mt}, waiting...")
    return False

def para_read(port, offset, length):
    """Try several possible layouts for PARA_READ_REQ."""
    results = {}

    # Layout A: type(2) len(2) offset(4) length(2) rsv(2)
    p = struct.pack('<HHIHH', MSG_PARA_READ_REQ, 8, offset, length, 0)
    port.write(make_frame(p))
    rsp, _ = recv_frame(port, timeout_ms=2000)
    if rsp:
        mt = struct.unpack_from('<H', rsp, 0)[0]
        results['A'] = (mt, rsp)

    time.sleep(0.1)

    # Layout B: type(2) len(2) offset(4) length(4)
    p = struct.pack('<HHII', MSG_PARA_READ_REQ, 8, offset, length)
    port.write(make_frame(p))
    rsp, _ = recv_frame(port, timeout_ms=2000)
    if rsp:
        mt = struct.unpack_from('<H', rsp, 0)[0]
        results['B'] = (mt, rsp)

    return results

def hexdump(data, base=0):
    for i in range(0, len(data), 16):
        chunk = data[i:i+16]
        h = ' '.join(f'{b:02x}' for b in chunk)
        a = ''.join(chr(b) if 32 <= b < 127 else '.' for b in chunk)
        print(f"  {base+i:04X}: {h:<48}  {a}")

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('-p', '--port', required=True)
    ap.add_argument('--baud', type=int, default=38400)
    ap.add_argument('--no-wait', action='store_true',
                    help="Skip waiting for MSG 504 (already in bootloader)")
    ap.add_argument('--offset', type=lambda x: int(x,0), default=0)
    ap.add_argument('--length', type=int, default=256)
    args = ap.parse_args()

    port = serial.Serial(args.port, baudrate=args.baud,
                         bytesize=8, stopbits=1, parity='N', timeout=1)

    if not args.no_wait:
        if not wait_ready(port, timeout_ms=20000):
            print("[!] Timeout. Try --no-wait if device is already in bootloader.")
            port.close(); return

    print(f"[*] Sending PARA_READ_REQ offset=0x{args.offset:X} length={args.length}")
    results = para_read(port, args.offset, args.length)

    if not results:
        print("[!] No response.")
    else:
        for layout, (mt, rsp) in results.items():
            print(f"\n[Layout {layout}] Response msg_type=0x{mt:X} ({mt}), {len(rsp)} bytes:")
            hexdump(rsp)

    port.close()

if __name__ == '__main__':
    main()
