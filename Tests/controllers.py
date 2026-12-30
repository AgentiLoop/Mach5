# Made-up game controllers for a Raspberry Pi's kernel, by QEMU's usb-redir (Debian's has it, Homebrew's not):
#   controllers.py FOLDER NAME...     each NAME is a device that waits at the socket FOLDER/NAME
# Those of Microsoft and the Switch say nothing until they were asked in their own language, as real ones do.
import os, socket, struct, sys, threading, time

def item(kind, value, size=None):
    if size is None: size = 1 if -128 <= value < 256 else 2 if -32768 <= value < 65536 else 4
    return bytes([kind | {1: 1, 2: 2, 4: 3}[size]]) + (value & (1 << size * 8) - 1).to_bytes(size, 'little')
page, usage, first, last, low, high, bits, count, number, begin = (lambda kind: lambda value, size=None: item(kind, value, size))(0x04), *[(lambda kind: lambda value, size=None: item(kind, value, size))(kind) for kind in (0x08, 0x18, 0x28, 0x14, 0x24, 0x74, 0x94, 0x84, 0xA0)]
end, given, still, turning = b'\xC0', b'\x81\x02', b'\x81\x03', b'\x81\x06'

modern = (page(1) + usage(5) + begin(1) + number(1) + b''.join(usage(one) for one in (0x30, 0x31, 0x32, 0x35, 0x33, 0x34)) + low(0) + high(255, 2) + bits(8) + count(6) + given
    + page(0xFF00, 2) + usage(0x20) + count(1) + given + page(1) + usage(0x39) + low(0) + high(7) + bits(4) + count(1) + b'\x81\x42' + page(9) + first(1) + last(14) + high(1) + bits(1) + count(14) + given
    + page(0xFF00, 2) + usage(0x21) + bits(6) + count(1) + given + end)
lever = lambda which: (page(1) + usage(4) + begin(1) + number(which) + usage(1) + begin(0) + usage(0x30) + usage(0x31) + low(0) + high(255, 2) + bits(8) + count(2) + given + end
    + page(9) + first(1) + last(12) + low(0) + high(1) + bits(1) + count(12) + given + count(4) + still + end)
spinner = (page(1) + usage(2) + begin(1) + usage(1) + begin(0) + page(9) + first(1) + last(3) + low(0) + high(1) + bits(1) + count(3) + given + bits(5) + count(1) + still
    + page(1) + usage(0x30) + usage(0x31) + low(-127) + high(127) + bits(8) + count(2) + turning + end + end)

class Device:
    def __init__(self, name, maker, model, interface, description=None, writes=False, size=64):
        self.name, self.maker, self.model, self.interface, self.description, self.writes, self.size = name, maker, model, interface, description, writes, size
        self.told, self.isAwake = [], not writes
    def configuration(self):
        kind, subkind, protocol = self.interface
        parts = bytes([9, 4, 0, 0, 1 + self.writes, kind, subkind, protocol, 0])
        if self.description: parts += struct.pack('<BBHBBBH', 9, 0x21, 0x111, 0, 1, 0x22, len(self.description))
        if self.writes: parts += struct.pack('<BBBBHB', 7, 5, 2, 3, self.size, 4)
        parts += struct.pack('<BBBBHB', 7, 5, 0x81, 3, self.size, 4)
        return struct.pack('<BBHBBBBB', 9, 2, 9 + len(parts), 1, 1, 0, 0x80, 50) + parts
    def text(self, which): return struct.pack('BB', 4, 3) + b'\x09\x04' if which == 0 else struct.pack('BB', 2 + 2 * len(self.name), 3) + self.name.encode('utf-16le')
    def asked(self, kind, request, value, index, length):
        if request == 6 and kind == 0x80:
            which = value >> 8
            if which == 1: return struct.pack('<BBHBBBBHHHBBBB', 18, 1, 0x200, 0, 0, 0, 64, self.maker, self.model, 0x100, 0, 2, 0, 1)[:length]
            if which == 2: return self.configuration()[:length]
            if which == 3: return self.text(value & 255)[:length]
        if request == 6 and kind == 0x81 and value >> 8 == 0x22 and self.description: return self.description[:length]
        return b'' if not kind & 0x80 else None
    def hears(self, data): pass
    def reports(self): return []        # one after the other, and then the last again and again

class Modern(Device):
    def reports(self): return [bytes([1, 255, 0, 0, 255, 255, 0, 5, 1 | (1 << 1 | 1 << 9) << 4 & 0xF0, (1 << 1 | 1 << 9) >> 4 & 255, 0])]      # cross, options, up and to the right
class Xbox360(Device):
    def hears(self, data): self.told.append(data)
    def reports(self): return [struct.pack('<BBHBBhhhh', 0, 20, 0x1000 | 0x10 | 0x1, 255, 0, -32768, 32767, 100, -200) + bytes(6)]       # A, start, up
class XboxOne(Device):
    def hears(self, data):
        self.told.append(data)
        if data[:2] == b'\x05\x20' and data[3:5] == b'\x01\x00': self.isAwake = True
        if data[:1] == b'\x01' and data[5:6] == b'\x07': self.isAnswered = True
    isAnswered = False
    def reports(self): return [] if not self.isAwake else [bytes([0x20, 0, 1, 14]) + struct.pack('<HHHhhhh', 0x10 | 0x4 | 0x2000, 1023, 0, 32767, 0, 0, -32768)] + ([bytes([0x07, 0x30, 2, 2, 1, 0x5B])] if not self.isAnswered else [])     # A, menu, RB; then the guide, until somebody says it was heard
class Switch(Device):
    def hears(self, data):
        self.told.append(data[:12])
        if [one[1] for one in self.told if one[0] == 0x80] == [2, 3, 2, 4] and data[0] == 1 and data[10:12] == b'\x03\x30': self.isAwake = True
    def reports(self): return [] if not self.isAwake else [bytes([0x30, 1, 0x91, 0x08 | 0x80, 0x02, 0x02, 2048 + 1400 & 255, (2048 + 1400) >> 8 | (2048 & 15) << 4, 2048 >> 4, 0, 8, 128]) + bytes(52)]   # A, ZR, plus, up; the left stick to the right
class Board(Device):
    def reports(self): return [bytes([1, 0, 128, 1, 0]), bytes([2, 128, 255, 2, 8])]      # one to the left with the first button, two down with the second and twelfth
class Spinner(Device):
    turns = 0
    def reports(self):
        self.turns += 1
        return [bytes([1, 5, 0])] if self.turns <= 100 else [bytes([1, 0, 0])]

devices = {
    'modern': lambda: Modern('Wireless Controller', 0x054C, 0x0CE6, (3, 0, 0), modern),
    'xbox360': lambda: Xbox360('Fight Stick', 0x045E, 0x028E, (0xFF, 0x5D, 1), writes=True, size=32),
    'xboxone': lambda: XboxOne('Controller', 0x045E, 0x0B12, (0xFF, 0x47, 0xD0), writes=True),
    'switch': lambda: Switch('Pro Controller', 0x057E, 0x2009, (3, 0, 0), modern, writes=True),
    'board': lambda: Board('Two players', 0x16C0, 0x05E1, (3, 0, 0), lever(1) + lever(2)),
    'spinner': lambda: Spinner('SpinTrak', 0xD209, 0x15A1, (3, 1, 2), spinner, size=8)}

def serve(folder, name):
    device, server = devices[name](), socket.socket(socket.AF_UNIX)
    server.bind(f'{folder}/{name}'); server.listen()
    link, lock, polls = server.accept()[0], threading.Lock(), {}
    def say(kind, body, number=0):
        with lock: link.sendall(struct.pack('<IIQ' if kind else '<III', kind, len(body), number) + body)
    def take(length):
        data = b''
        while len(data) < length:
            more = link.recv(length - len(data))
            if not more: raise EOFError
            data += more
        return data
    def ends():
        kinds, intervals, interfaces, sizes = [255] * 32, [0] * 32, [0] * 32, [0] * 32
        for at, size in [(0, 64), (16, 64), (17, device.size)] + ([(2, device.size)] if device.writes else []): kinds[at], intervals[at], sizes[at] = 0 if at % 16 == 0 else 3, 4, size
        say(4, struct.pack('<I', 1) + bytes([0] * 32) + b''.join(bytes([one] + [0] * 31) for one in device.interface))
        say(5, bytes(kinds) + bytes(intervals) + bytes(interfaces) + struct.pack('<32H', *sizes))
    def talk():
        number = 0
        while polls.get('on'):
            for report in device.reports() or []:
                if polls.get('on'): number += 1; say(103, struct.pack('<BBH', 0x81, 0, len(report)) + report, number); time.sleep(0.008)
            time.sleep(0.004)
    say(0, b'made-up controller'.ljust(64, b'\0') + struct.pack('<I', 1 << 4 | 1 << 5 | 1 << 6))      # what QEMU wants of all it plugs into a fast controller
    try:
        kind, length, number = struct.unpack('<III', take(12)); take(length)         # its hello
        ends(); say(1, struct.pack('<BBBBHH', 1, 0, 0, 0, device.maker, device.model))
        while True:
            kind, length, number = struct.unpack('<IIQ', take(16))
            body = take(length)
            if kind == 6: ends(); say(8, bytes([0, body[0]]), number)
            elif kind == 7: say(8, bytes([0, 1]), number)
            elif kind == 9: say(11, bytes([0, body[0], body[1]]), number)
            elif kind == 15: polls['on'] = True; say(17, bytes([0, body[0]]), number); threading.Thread(target=talk, daemon=True).start()
            elif kind == 16: polls['on'] = False; say(17, bytes([0, body[0]]), number)
            elif kind == 100:
                end, request, how, _, value, index, size = struct.unpack('<BBBBHHH', body[:10])
                answer = device.asked(how, request, value, index, size)
                say(100, struct.pack('<BBBBHHH', end, request, how, 4 if answer is None else 0, value, index, len(answer or b'') if how & 0x80 else size) + (answer or b''), number)
            elif kind == 103:
                device.hears(body[4:]); say(103, body[:1] + b'\0' + body[2:4], number)
    except (EOFError, OSError): pass
    print(name, 'was told', [one.hex() for one in device.told], flush=True)

if __name__ == '__main__':
    if os.environ.get("UNPLUG"): threading.Timer(float(os.environ["UNPLUG"]), lambda: os._exit(0)).start()      # all of them, after so many seconds
    threads = [threading.Thread(target=serve, args=(sys.argv[1], name)) for name in sys.argv[2:]]
    for thread in threads: thread.start()
    for thread in threads: thread.join()
