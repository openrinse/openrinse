#!/usr/bin/env python3
"""stubby development client: RAM load and protocol commands (docs/installer.md, section stubby).

Requires pyserial; load also esptool 5.x (environment ESPTOOL, default: python -m esptool of this interpreter).
Port: --port or environment STUBBY_PORT, default /dev/ttyACM0.
"""
import argparse
import binascii
import hashlib
import os
import random
import shlex
import subprocess
import sys
import time
import zlib

PROTO_VERSION = 2
FLASH_DATA_MAX = 1024
PAYLOAD_MAX = 4 + FLASH_DATA_MAX

HELLO, SCREEN, ESP_RESET, BAUD = 0x01, 0x02, 0x03, 0x04
STM_ENTER, STM_READ, STM_WRITE, STM_ERASE, STM_OPTIONS, STM_RUN = 0x10, 0x11, 0x12, 0x13, 0x14, 0x15
FLASH_INFO, FLASH_READ, FLASH_ERASE, FLASH_WRITE, FLASH_MD5 = 0x20, 0x21, 0x22, 0x23, 0x24
FLASH_DATA, FLASH_ERASED, FLASH_DIGEST, FLASH_ACK, FLASH_END = 0x30, 0x31, 0x32, 0x33, 0x34
READY, RESPONSE = 0x7F, 0x80

STATUS = ['OK', 'BAD_REQUEST', 'TIMEOUT', 'NACK', 'UNSUPPORTED', 'FLASH', 'DATA']
STYLES = {'normal': 0, 'done': 1, 'error': 2}
TIMEOUT = {HELLO: 1, SCREEN: 1, ESP_RESET: 1, BAUD: 1, STM_ENTER: 3, STM_READ: 2, STM_WRITE: 2, STM_ERASE: 30,
           STM_OPTIONS: 5, STM_RUN: 1, FLASH_INFO: 2, FLASH_READ: 2, FLASH_ERASE: 60, FLASH_WRITE: 5,
           FLASH_MD5: 120}
BAUD_DEFAULT = 115200
SECTOR = 0x1000
ERASE_CHUNK = 0x100000
READ_WINDOW = 32
READ_RETRIES = 3
STREAM_TIMEOUT = 3
WRITE_TIMEOUT = 60
VERIFY_TIMEOUT = 120
ACK_RESEND = 0x01

HERE = os.path.dirname(os.path.abspath(__file__))
IMAGE = os.path.normpath(os.path.join(HERE, '..', 'build', 'stubby.bin'))


def crc16(data, crc=0xFFFF):
    return binascii.crc_hqx(data, crc)


def u32(v):
    return v.to_bytes(4, 'little')


def status_name(st):
    return STATUS[st] if st < len(STATUS) else f'status {st}'


class StreamError(Exception):
    pass


def cobs_encode(data):
    out = bytearray([0])
    code_pos, code = 0, 1
    for b in data:
        if b == 0:
            out[code_pos] = code
            code_pos, code = len(out), 1
            out.append(0)
            continue
        out.append(b)
        code += 1
        if code == 0xFF:
            out[code_pos] = code
            code_pos, code = len(out), 1
            out.append(0)
    out[code_pos] = code
    return bytes(out)


def cobs_decode(data):
    out = bytearray()
    i = 0
    while i < len(data):
        code = data[i]
        i += 1
        if code == 0 or i + code - 1 > len(data):
            return None
        out += data[i:i + code - 1]
        i += code - 1
        if code != 0xFF and i < len(data):
            out.append(0)
    return bytes(out)


def encode(type_, seq, payload=b''):
    raw = bytes([type_, seq]) + payload
    raw += crc16(raw).to_bytes(2, 'little')
    return b'\x00' + cobs_encode(raw) + b'\x00'


def decode(cobs):
    raw = cobs_decode(cobs)
    if raw is None or len(raw) < 4 or crc16(raw[:-2]) != int.from_bytes(raw[-2:], 'little'):
        return None
    return raw[0], raw[1], raw[2:-2]


class Stubby:
    def __init__(self, port, baud=BAUD_DEFAULT):
        import serial
        self.ser = serial.Serial(port, baud, timeout=0.05)
        self.buf = bytearray()
        self.seq = 0

    def frame(self, deadline):
        while True:
            if 0 in self.buf:
                end = self.buf.index(0)
                cobs, self.buf = bytes(self.buf[:end]), self.buf[end + 1:]
                if cobs:
                    f = decode(cobs)
                    if f:
                        return f
                    print(f'dropped {len(cobs)} B', file=sys.stderr)
                continue
            if self.ser.in_waiting:
                self.buf += self.ser.read(self.ser.in_waiting)
            elif time.monotonic() >= deadline:
                return None
            else:
                self.buf += self.ser.read(1)

    def ready(self, wait):
        f = self.frame(time.monotonic() + wait)
        while f and f[0] != READY:
            f = self.frame(time.monotonic() + wait)
        return f[2] if f else None

    def send(self, type_, payload=b'', seq=0):
        self.ser.write(encode(type_, seq, payload))

    def request(self, type_, payload=b'', timeout=None):
        self.seq = self.seq % 255 + 1
        self.send(type_, payload, self.seq)
        deadline = time.monotonic() + (timeout or TIMEOUT[type_])
        while True:
            f = self.frame(deadline)
            if f is None:
                sys.exit(f'request {type_:#04x}: no response')
            t, s, p = f
            if t == type_ | RESPONSE and s == self.seq:
                break
        if not p or p[0]:
            sys.exit(f'request {type_:#04x}: {status_name(p[0]) if p else "empty response"}')
        return p[1:]

    def set_baud(self, baud):
        self.request(BAUD, u32(baud))
        time.sleep(0.05)
        self.ser.baudrate = baud
        self.ser.reset_input_buffer()
        self.buf.clear()
        self.request(HELLO)
        self.request(HELLO)

    def flash_info(self):
        p = self.request(FLASH_INFO)
        return int.from_bytes(p[:4], 'little'), int.from_bytes(p[4:8], 'little')

    def flash_erase(self, addr, length, progress=lambda done: None):
        for off in range(0, length, ERASE_CHUNK):
            n = min(ERASE_CHUNK, length - off)
            bar = bytes([100 * off // length, 100 * (off + n) // length])
            self.request(FLASH_ERASE, u32(addr + off) + u32(n) + bar)
            progress(off + n)

    def flash_md5(self, addr, length):
        return self.request(FLASH_MD5, u32(addr) + u32(length))

    # One stream from `start`; data[] is filled up to the returned offset, which is the end of the last block
    # with a matching digest
    def read_stream(self, data, base, start, end, stats, progress):
        bar = bytes([100 * (start - base) // (end - base), 100])
        self.request(FLASH_READ, u32(start) + u32(end - start) + bytes([READ_WINDOW]) + bar)
        verified = pos = start
        frames = 0
        while verified < end:
            f = self.frame(time.monotonic() + STREAM_TIMEOUT)
            if f is None:
                raise StreamError(f'no frame within {STREAM_TIMEOUT} s', verified)
            t, seq, p = f
            if t == FLASH_END:
                raise StreamError(f'stream ended at {pos:#x}: {status_name(p[0])}', verified)
            if t not in (FLASH_DATA, FLASH_ERASED, FLASH_DIGEST):
                continue
            if seq != frames & 0xFF:
                raise StreamError(f'frame {seq} instead of {frames & 0xFF}', verified)
            frames += 1
            if frames % (READ_WINDOW // 4) == 0:
                self.send(FLASH_ACK, u32(frames))
            off = int.from_bytes(p[:4], 'little')
            if t == FLASH_DIGEST:
                n = int.from_bytes(p[4:8], 'little')
                if off != verified or off + n != pos:
                    raise StreamError(f'digest for {off:#x}+{n:#x} at {verified:#x}..{pos:#x}', verified)
                if hashlib.md5(data[off - base:pos - base]).digest() != p[8:]:
                    raise StreamError(f'MD5 mismatch in {off:#x}+{n:#x}', verified)
                verified = pos
                progress(verified - base)
                continue
            if off != pos:
                raise StreamError(f'offset {off:#x} instead of {pos:#x}', verified)
            if t == FLASH_ERASED:
                n = int.from_bytes(p[4:8], 'little')
                if n == 0 or n % SECTOR or n > end - pos:
                    raise StreamError(f'erased run of {n:#x} at {pos:#x}', verified)
                data[pos - base:pos - base + n] = b'\xff' * n
                stats['erased'] += n
            else:
                n = len(p) - 4
                if n == 0 or n > end - pos:
                    raise StreamError(f'{n} B of data at {pos:#x}', verified)
                data[pos - base:pos - base + n] = p[4:]
                stats['data'] += n
            pos += n
        f = self.frame(time.monotonic() + STREAM_TIMEOUT)
        while f and f[0] != FLASH_END:
            f = self.frame(time.monotonic() + STREAM_TIMEOUT)
        if not f or f[2][0]:
            raise StreamError('no end frame' if not f else f'end: {status_name(f[2][0])}', verified)
        return verified

    def flash_read(self, addr, length, progress=lambda done: None):
        data = bytearray(length)
        stats = {'data': 0, 'erased': 0, 'retries': 0}
        pos = addr
        while pos < addr + length:
            try:
                pos = self.read_stream(data, addr, pos, addr + length, stats, progress)
            except StreamError as e:
                stats['retries'] += 1
                print(f'\nread: {e.args[0]}; again from {e.args[1]:#x}', file=sys.stderr)
                if stats['retries'] > READ_RETRIES:
                    sys.exit('read: too many retries')
                pos = e.args[1]
        return bytes(data), stats

    # stop_after: test of an interrupted transfer, returns None after that many compressed bytes
    def flash_write(self, addr, data, progress=lambda done, total: None, stop_after=None, bar=(0, 100)):
        comp = zlib.compress(data, 9)
        p = self.request(FLASH_WRITE, u32(addr) + u32(len(data)) + u32(len(comp)) + bytes(bar))
        window = int.from_bytes(p[:2], 'little')
        sent = acked = 0
        end_sent = False
        stats = {'compressed': len(comp), 'resent': 0}
        deadline = time.monotonic() + WRITE_TIMEOUT
        while True:
            while sent < len(comp) and sent - acked + min(FLASH_DATA_MAX, len(comp) - sent) <= window:
                chunk = comp[sent:sent + FLASH_DATA_MAX]
                self.send(FLASH_DATA, u32(sent) + chunk)
                sent += len(chunk)
                if stop_after is not None and sent >= stop_after:
                    self.ser.flush()
                    return None
            if acked == len(comp) and not end_sent:
                self.send(FLASH_END)
                end_sent = True
                deadline = time.monotonic() + VERIFY_TIMEOUT
            f = self.frame(deadline)
            if f is None:
                sys.exit(f'write: no answer, {acked} of {len(comp)} B acknowledged')
            # All frames received so far before the next data frame: an acknowledge can be a window old
            while f:
                t, _, p = f
                if t == FLASH_ACK and len(p) == 5:
                    off = int.from_bytes(p[:4], 'little')
                    if off > acked:
                        acked = off
                        sent = max(sent, off)
                        deadline = time.monotonic() + WRITE_TIMEOUT
                        progress(acked, len(comp))
                    if p[4] & ACK_RESEND and acked <= off < sent:
                        stats['resent'] += sent - off
                        sent = off
                    elif p[4] & ACK_RESEND and end_sent:
                        self.send(FLASH_END)
                elif t == FLASH_END:
                    if p[0]:
                        sys.exit(f'write: {status_name(p[0])}')
                    if p[1:] != hashlib.md5(data).digest():
                        sys.exit('write: MD5 of the flash differs from the data')
                    return stats
                f = self.frame(0)


def show_version(p):
    if p[0] != PROTO_VERSION:
        sys.exit(f'protocol version {p[0]}, expected {PROTO_VERSION}')
    print(f'stubby {p[1:].decode(errors="replace")}, protocol {p[0]}')


def cmd_load(a):
    esptool = shlex.split(os.environ.get('ESPTOOL', f'{shlex.quote(sys.executable)} -m esptool'))
    r = subprocess.run(esptool + ['--chip', 'esp32', '--port', a.port, '--baud', str(a.baud), '--before',
                                  'no-reset', '--after', 'no-reset', '--no-stub', 'load-ram', a.image])
    if r.returncode:
        sys.exit(f'esptool failed ({r.returncode})')
    st = Stubby(a.port)
    p = st.ready(1.5)
    if p is None:
        p = st.request(HELLO)
    show_version(p)


def cmd_hello(a):
    show_version(Stubby(a.port, a.stubby_baud).request(HELLO))


def cmd_screen(a):
    text = '\n'.join([a.heading] + a.body).encode('ascii')
    Stubby(a.port, a.stubby_baud).request(SCREEN, bytes([STYLES[a.style], a.progress]) + text)


def cmd_stm_enter(a):
    p = Stubby(a.port, a.stubby_baud).request(STM_ENTER)
    pid = int.from_bytes(p[1:3], 'little')
    print(f'bootloader {p[0] >> 4}.{p[0] & 0xF}, product id {pid:#05x}, commands {p[3:].hex(" ")}')


def cmd_stm_read(a):
    st = Stubby(a.port, a.stubby_baud)
    data = bytearray()
    while len(data) < a.length:
        n = min(256, a.length - len(data))
        data += st.request(STM_READ, (a.addr + len(data)).to_bytes(4, 'little') + n.to_bytes(2, 'little'))
        print(f'\r{len(data)}/{a.length} B', end='', file=sys.stderr)
    print(file=sys.stderr)
    with open(a.out, 'wb') as f:
        f.write(data)


def cmd_stm_run(a):
    Stubby(a.port, a.stubby_baud).request(STM_RUN)


def cmd_esp_reset(a):
    Stubby(a.port, a.stubby_baud).request(ESP_RESET)


def cmd_baud(a):
    Stubby(a.port, a.stubby_baud).set_baud(a.rate)
    print(f'stubby at {a.rate} Bd')


def meter(label):
    def show(done, total=None):
        print(f'\r{label} {done}' + (f'/{total}' if total else '') + ' B', end='', file=sys.stderr)
    return show


def rate(n, seconds, baud):
    return f'{seconds:.1f} s, {n / seconds / 1024:.2f} KB/s ({100 * n * 10 / seconds / baud:.0f} % of the line rate)'


def cmd_flash_info(a):
    fid, size = Stubby(a.port, a.stubby_baud).flash_info()
    print(f'manufacturer {fid & 0xFF:#04x}, device {fid >> 8 & 0xFF:02x}{fid >> 16:02x}, {size // 0x100000} MB')


def cmd_flash_read(a):
    st = Stubby(a.port, a.stubby_baud)
    length = a.length if a.length is not None else st.flash_info()[1] - a.addr
    start = time.monotonic()
    data, stats = st.flash_read(a.addr, length, meter('read'))
    seconds = time.monotonic() - start
    print(file=sys.stderr)
    with open(a.out, 'wb') as f:
        f.write(data)
    print(f'read {length} B: {stats["data"]} B data, {stats["erased"]} B erased, {stats["retries"]} retries')
    print(f'flash content: {rate(length, seconds, a.stubby_baud)}')
    print(f'data frames: {rate(stats["data"], seconds, a.stubby_baud)}')
    if a.verify:
        start = time.monotonic()
        if st.flash_md5(a.addr, length) != hashlib.md5(data).digest():
            sys.exit('flash MD5 differs from the data read')
        print(f'flash MD5 matches ({time.monotonic() - start:.1f} s)')


def cmd_flash_erase(a):
    st = Stubby(a.port, a.stubby_baud)
    length = a.length if a.length is not None else st.flash_info()[1] - a.addr
    start = time.monotonic()
    st.flash_erase(a.addr, length, meter('erased'))
    print(f'\nerased {length} B in {time.monotonic() - start:.1f} s')


def cmd_flash_write(a):
    st = Stubby(a.port, a.stubby_baud)
    with open(a.file, 'rb') as f:
        data = f.read()
    start = time.monotonic()
    stats = st.flash_write(a.addr, data, meter('sent'), a.stop_after)
    seconds = time.monotonic() - start
    print(file=sys.stderr)
    if stats is None:
        print(f'stopped after {a.stop_after} B of compressed data')
        return
    print(f'wrote {len(data)} B ({stats["compressed"]} B compressed, {stats["resent"]} B resent), MD5 verified')
    print(f'flash content: {rate(len(data), seconds, a.stubby_baud)}')
    print(f'compressed data: {rate(stats["compressed"], seconds, a.stubby_baud)}')


def cmd_flash_md5(a):
    st = Stubby(a.port, a.stubby_baud)
    length = a.length if a.length is not None else st.flash_info()[1] - a.addr
    start = time.monotonic()
    print(f'{st.flash_md5(a.addr, length).hex()} ({time.monotonic() - start:.1f} s)')


def num(s):
    return int(s, 0)


def selftest():
    rnd = random.Random(1)
    assert crc16(b'123456789') == 0x29B1
    for n in list(range(0, 600)) + [253, 254, 255, 508, 509, 510]:
        data = bytes(rnd.choice([0, 1, 0xFF, rnd.randrange(256)]) for _ in range(n))
        enc = cobs_encode(data)
        assert 0 not in enc and len(enc) <= n + n // 254 + 1 and cobs_decode(enc) == data, n
    for n in (0, 1, PAYLOAD_MAX):
        payload = bytes(rnd.randrange(256) for _ in range(n))
        wire = encode(0x11, n & 0xFF, payload)
        assert wire[0] == 0 and wire[-1] == 0 and 0 not in wire[1:-1]
        assert decode(wire[1:-1]) == (0x11, n & 0xFF, payload)
        bad = bytearray(wire[1:-1])
        bad[len(bad) // 2] ^= 0x01
        assert decode(bytes(bad)) is None or decode(bytes(bad))[2] != payload
    print('selftest ok')


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--port', default=os.environ.get('STUBBY_PORT', '/dev/ttyACM0'))
    ap.add_argument('--stubby-baud', type=int, default=BAUD_DEFAULT, help='protocol baud rate (after `baud`)')
    ap.add_argument('--selftest', action='store_true', help='codec check, no device')
    sub = ap.add_subparsers(dest='cmd')
    p = sub.add_parser('load', help='RAM download through the ESP32 ROM, then wait for READY')
    p.add_argument('--baud', type=int, default=115200, help='ROM download baud rate')
    p.add_argument('image', nargs='?', default=IMAGE)
    p.set_defaults(fn=cmd_load)
    sub.add_parser('hello').set_defaults(fn=cmd_hello)
    p = sub.add_parser('screen')
    p.add_argument('--style', choices=STYLES, default='normal')
    p.add_argument('--progress', type=int, default=255, help='0..100, 255 none')
    p.add_argument('heading')
    p.add_argument('body', nargs='*', help='up to 4 lines')
    p.set_defaults(fn=cmd_screen)
    sub.add_parser('stm-enter').set_defaults(fn=cmd_stm_enter)
    p = sub.add_parser('stm-read')
    p.add_argument('--addr', type=num, default=0x08000000)
    p.add_argument('--length', type=num, default=0x10000)
    p.add_argument('out')
    p.set_defaults(fn=cmd_stm_read)
    sub.add_parser('stm-run').set_defaults(fn=cmd_stm_run)
    sub.add_parser('esp-reset').set_defaults(fn=cmd_esp_reset)
    p = sub.add_parser('baud', help='change the protocol baud rate; later calls need --stubby-baud')
    p.add_argument('rate', type=int, choices=(115200, 230400, 460800, 921600))
    p.set_defaults(fn=cmd_baud)
    sub.add_parser('flash-info').set_defaults(fn=cmd_flash_info)
    p = sub.add_parser('flash-read', help='stream read with per-block MD5; erased sectors are not transferred')
    p.add_argument('--addr', type=num, default=0)
    p.add_argument('--length', type=num, help='default: up to the end of the flash')
    p.add_argument('--verify', action='store_true', help='FLASH_MD5 over the range against the data read')
    p.add_argument('out')
    p.set_defaults(fn=cmd_flash_read)
    p = sub.add_parser('flash-erase')
    p.add_argument('--addr', type=num, default=0)
    p.add_argument('--length', type=num, help='default: up to the end of the flash')
    p.set_defaults(fn=cmd_flash_erase)
    p = sub.add_parser('flash-write', help='erase, compressed stream write, MD5 verify')
    p.add_argument('--addr', type=num, required=True)
    p.add_argument('--stop-after', type=num, help='stop after this many compressed bytes (interruption test)')
    p.add_argument('file')
    p.set_defaults(fn=cmd_flash_write)
    p = sub.add_parser('flash-md5')
    p.add_argument('--addr', type=num, default=0)
    p.add_argument('--length', type=num, help='default: up to the end of the flash')
    p.set_defaults(fn=cmd_flash_md5)
    a = ap.parse_args()
    if a.selftest:
        selftest()
    elif a.cmd:
        a.fn(a)
    else:
        ap.print_help()


if __name__ == '__main__':
    main()
