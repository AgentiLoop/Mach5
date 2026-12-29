#!/usr/bin/env python3
"""Original silent 4 KB cartridges for VCS: Lane Catch and Lane Dodge.

No imported game code, graphics, sound, or assembler macros. CC0-1.0.
Usage: python3 Tests/vcs-games.py OUTPUT_DIRECTORY
"""
import pathlib
import sys


def cartridge(dodge):
    code = bytearray()
    labels = {}
    fixups = []

    def emit(*values):
        code.extend(values)

    def label(name):
        labels[name] = len(code)

    def jump(opcode, name):
        emit(opcode, 0, 0)
        fixups.append((len(code) - 2, name, False))

    def branch(opcode, name):
        emit(opcode, 0)
        fixups.append((len(code) - 1, name, True))

    def immediate(value):
        emit(0xA9, value)

    def store(address):
        emit(0x85, address)

    def load(address):
        emit(0xA5, address)

    def lines(count, name):
        emit(0xA2, count)
        label(name)
        store(2)  # WSYNC
        emit(0xCA)
        branch(0xD0, name)

    # RAM: player lane, target lane, target row, clock, score, misses,
    # last horizontal input, background, target bits, player bits.
    player, target, row, clock, score, misses, previous, background, falling, paddle = range(0x80, 0x8A)
    emit(0x78, 0xD8, 0xA2, 0xFF, 0x9A)  # SEI CLD LDX TXS
    immediate(0)
    emit(0xA2, 0x7F)
    label('clear_tia')
    emit(0x95, 0, 0xCA)
    branch(0x10, 'clear_tia')
    label('reset')
    immediate(0)
    for address in (target, row, clock, score, misses, previous, background):
        store(address)
    immediate(1)
    store(player)
    label('frame')
    immediate(2)
    store(1)  # VBLANK
    store(0)  # VSYNC
    lines(3, 'sync')
    immediate(0)
    store(0)
    # Keep the update inside a fixed 37-line blanking interval using RIOT.
    immediate(43)
    emit(0x8D, 0x96, 2)  # TIM64T
    emit(0xAD, 0x82, 2, 0x29, 1)  # Reset switch
    branch(0xD0, 'fire')
    jump(0x4C, 'reset')
    label('fire')
    load(0x0C)  # INPT4
    branch(0x30, 'input')
    jump(0x4C, 'reset')
    label('input')
    emit(0xAD, 0x80, 2, 0x29, 0xC0, 0xC5, previous)
    branch(0xF0, 'advance')
    store(previous)
    emit(0xC9, 0x80)  # Left only
    branch(0xD0, 'right')
    load(player)
    branch(0xF0, 'advance')
    emit(0xC6, player)
    jump(0x4C, 'advance')
    label('right')
    emit(0xC9, 0x40)
    branch(0xD0, 'advance')
    load(player)
    emit(0xC9, 2)
    branch(0xF0, 'advance')
    emit(0xE6, player)
    label('advance')
    emit(0xE6, clock)
    load(clock)
    emit(0x29, 3)
    branch(0xD0, 'colors')
    emit(0xE6, row)
    load(row)
    emit(0xC9, 160)
    branch(0x90, 'colors')
    immediate(0)
    store(row)
    load(player)
    emit(0xC5, target)
    branch(0xF0 if dodge else 0xD0, 'miss')
    emit(0xE6, score)
    immediate(0xC4)
    jump(0x4C, 'result')
    label('miss')
    emit(0xE6, misses)
    immediate(0x44)
    label('result')
    store(background)
    emit(0xE6, target)
    load(target)
    emit(0xC9, 3)
    branch(0x90, 'colors')
    immediate(0)
    store(target)
    label('colors')
    load(background)
    store(9)  # COLUBK: last result, green success / red miss.
    immediate(0x0E)
    store(8)  # COLUPF
    immediate(0)
    store(0x0A)  # Repeated playfield, no reflection.
    emit(0xA6, player)
    jump(0xBD, 'lanes')
    store(paddle)
    emit(0xA6, target)
    jump(0xBD, 'lanes')
    store(falling)
    label('timer')
    emit(0xAD, 0x84, 2)  # INTIM
    branch(0xD0, 'timer')
    store(2)
    immediate(0)
    store(1)
    emit(0xA2, 0)
    label('visible')
    store(2)
    immediate(0)
    store(0x0E)  # PF1
    emit(0x8A, 0x38, 0xE5, row, 0xC9, 6)
    branch(0xB0, 'player_row')
    load(falling)
    store(0x0E)
    label('player_row')
    emit(0xE0, 160)
    branch(0x90, 'next_row')
    emit(0xE0, 168)
    branch(0xB0, 'next_row')
    load(paddle)
    store(0x0E)
    label('next_row')
    emit(0xE8, 0xE0, 192)
    branch(0xD0, 'visible')
    immediate(0)
    store(0x0E)
    immediate(2)
    store(1)
    lines(30, 'overscan')
    jump(0x4C, 'frame')
    label('lanes')
    emit(0x40, 0x08, 0x01)
    for offset, name, relative in fixups:
        address = labels[name]
        if relative:
            distance = address - offset - 1
            assert -128 <= distance <= 127, name
            code[offset] = distance & 255
        else:
            address += 0xF000
            code[offset:offset + 2] = address.to_bytes(2, 'little')
    assert len(code) <= 4090
    code.extend(bytes(4090 - len(code)))
    code.extend(bytes((0, 0xF0)) * 3)
    return code


if __name__ == '__main__':
    output = pathlib.Path(sys.argv[1])
    output.mkdir(parents=True, exist_ok=True)
    for name, dodge in [('Lane Catch', False), ('Lane Dodge', True)]:
        path = output / (name + '.bin')
        path.write_bytes(cartridge(dodge))
        print(f'{path}: {path.stat().st_size} bytes')
