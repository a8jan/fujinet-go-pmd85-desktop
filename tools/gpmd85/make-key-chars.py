#!/usr/bin/env python3
"""Generate core/src/pmd_chars_table.h: per keyboard layout, the PMD key and
Shift that type each ASCII character (the Natural key mode and paste).

Inputs, both from a GPMD85Emulator checkout (--gpmd85 DIR):
  gui/KeyboardLayouts.h  the virtual keyboard's legends (MIT, Martin Borik):
                         per key its matrix column and row mask, the legend
                         and the shifted legend
  src/SystemPIO.cpp      KeyMap / KeyMapMato: which host key (an SDL
                         scancode, which is a USB HID usage) drives which
                         matrix position

A character goes to the first key whose legend (Shift up) or shifted legend
(Shift down) it is; a key no host key reaches is left out. The legends are
checked against the monitors' own keyboard routine by core/tests/paste_test.

  tools/gpmd85/make-key-chars.py --gpmd85 ../GPMD85Emulator \\
      > core/src/pmd_chars_table.h

SPDX-License-Identifier: GPL-3.0-or-later
"""
import argparse
import ast
import re
import subprocess
import sys

# SDL scancode names (SDL_SCANCODE_<name>) -> USB HID usage
HID = {chr(c): 0x04 + c - ord('A') for c in range(ord('A'), ord('Z') + 1)}
HID.update({str(d): 0x1E + d - 1 for d in range(1, 10)})
HID.update({
    '0': 0x27, 'RETURN': 0x28, 'ESCAPE': 0x29, 'BACKSPACE': 0x2A, 'TAB': 0x2B,
    'SPACE': 0x2C, 'MINUS': 0x2D, 'EQUALS': 0x2E, 'LEFTBRACKET': 0x2F,
    'RIGHTBRACKET': 0x30, 'BACKSLASH': 0x31, 'SEMICOLON': 0x33,
    'APOSTROPHE': 0x34, 'GRAVE': 0x35, 'COMMA': 0x36, 'PERIOD': 0x37,
    'SLASH': 0x38, 'INSERT': 0x49, 'HOME': 0x4A, 'PAGEUP': 0x4B,
    'DELETE': 0x4C, 'END': 0x4D, 'PAGEDOWN': 0x4E, 'RIGHT': 0x4F,
    'LEFT': 0x50, 'DOWN': 0x51, 'UP': 0x52, 'KP_ENTER': 0x58,
})
HID.update({'F%d' % n: 0x3A + n - 1 for n in range(1, 13)})

# GPMD85's layouts, and the key map each one's models use
LAYOUTS = [
    ('keymapPMD85_1', 'KeyMap', 'pmd85_1'),
    ('keymapPMD85_2', 'KeyMap', 'pmd85_2'),
    ('keymapPMD85_3', 'KeyMap', 'pmd85_3'),
    ('keymapMato', 'KeyMapMato', 'mato'),
    ('keymapAlfa', 'KeyMap', 'alfa'),
    ('keymapAlfa2', 'KeyMap', 'alfa2'),
    ('keymapC2717', 'KeyMap', 'c2717'),
]

KEYMAP_LINE = re.compile(r'^\s*\{\s*SDL_SCANCODE_(\w+)\s*,\s*(\d+)\s*,\s*(\d+)\s*\}')
VKEY_LINE = re.compile(
    r'^\s*\{\s*KC_(GRAY|BLUE|RED|SPACE)\s*,\s*(\d+)\s*,\s*(\d+)\s*,\s*'
    r'("(?:[^"\\]|\\.)*")\s*,\s*("(?:[^"\\]|\\.)*"|_)')


def block(text, name):
    m = re.search(r'\b' + re.escape(name) + r'\[\]\s*=\s*\{(.*?)\n\};', text, re.S)
    if not m:
        sys.exit('make-key-chars: %s not found' % name)
    return m.group(1)


def keymap(text, name):
    pos = {}
    for line in block(text, name).splitlines():
        m = KEYMAP_LINE.match(line)
        if not m:
            continue
        sc, col, mask = m.group(1), int(m.group(2)), int(m.group(3))
        if sc not in HID:
            sys.exit('make-key-chars: no HID usage for SDL_SCANCODE_%s' % sc)
        pos.setdefault((col, mask), HID[sc])
    return pos


def chars(text, name, pos):
    out = {}
    for line in block(text, name).splitlines():
        m = VKEY_LINE.match(line)
        if not m:
            continue
        col, mask = int(m.group(2)), int(m.group(3))
        usage = pos.get((col, mask))
        if usage is None:
            continue
        legends = [(ast.literal_eval(m.group(4)), 0)]
        if m.group(5) != '_':
            legends.append((ast.literal_eval(m.group(5)), 1))
        for legend, shift in legends:
            if len(legend) == 1 and 0x20 <= ord(legend) < 0x7F:
                out.setdefault(legend, (usage, shift))
    return out


def c_char(ch):
    return {"'": "'\\''", '\\': "'\\\\'"}.get(ch, "'%s'" % ch)


# ---- --keycaps: the Controllers window's PMD 85 keyboard ----------------------
#
# The drawing is always the one PMD 85 keyboard, for every model: the
# 85-2/2A/3's legends ({ } where the 85-1 has a blank cap, ` over @) and the
# 85-1's wide space bar; every model presses through it. Positions are GPMD85's rows (one key a unit, DUMMY a
# tenth of a key per count), plus what its virtual keyboard leaves out and
# the photos show: RST at the end of the top row (the hardware reset, not in
# the matrix) and each set's own space bar.

VKEY_ANY = re.compile(
    r'^\s*\{\s*KC_(GRAY|BLUE|RED|SPACE|DUMMY|NEWLINE|END)\s*'
    r'(?:,\s*(\w+)\s*(?:,\s*(\d+)\s*,\s*("(?:[^"\\]|\\.)*")\s*,\s*'
    r'("(?:[^"\\]|\\.)*"|_))?)?')

CTL = 16
# the CTL keys: SystemPIO::ScanKeyboard's Shift and STOP (not in KeyMap)
CTL_USAGE = {32: 0xE1, 64: 0x29}            # LSHIFT, ESCAPE
LABELS = {'STP': 'STOP', '\u23b9\u2190': '\u21e4', '\u2192\u23b8': '\u21e5'}
# the space bar's left edge and width: the 85-1's (the 85-2/3's is 7.0, 4.0)
SPACE = (5.9, 6.1)
# the Mato's legend for a PMD cap whose legend differs (or means another key)
MATO_LEGEND = {'\u2191': 'SHF', 'STOP': 'STP'}
COLOUR = {'GRAY': 0, 'BLUE': 1, 'RED': 2, 'SPACE': 0}


def vkeys(text, name):
    """GPMD85's rows: per key (kind, column, mask, label, shifted, x, y)."""
    out = []
    x, y = 0.0, 0
    for line in block(text, name).splitlines():
        m = VKEY_ANY.match(line)
        if not m:
            continue
        kind = m.group(1)
        if kind == 'END':
            break
        if kind == 'NEWLINE':
            x, y = 0.0, y + 1
            continue
        if kind == 'DUMMY':
            x += int(m.group(2)) / 10.0
            continue
        col = CTL if m.group(2) == 'CTL' else int(m.group(2))
        label = ast.literal_eval(m.group(4))
        shifted = None if m.group(5) == '_' else ast.literal_eval(m.group(5))
        out.append((kind, col, int(m.group(3)), label, shifted, x, y))
        x += 1.0
    return out


def mato_keys(text, pio):
    """The Mato's keys by legend: legend -> (usage, column, mask)."""
    pos = keymap(pio, 'KeyMapMato')
    special = {(CTL, 16): 0x29, (CTL, 32): 0xE1, (CTL, 64): 0xE0, (7, 128): 0x28}
    out = {}
    for kind, col, mask, label, _sh, _x, _y in vkeys(text, 'keymapMato'):
        usage = special.get((col, mask), pos.get((col, mask)))
        if usage:
            out.setdefault(label, (usage, col, mask))
    return out


def keycaps(text, pio, layout):
    pos = keymap(pio, 'KeyMap')
    mato = mato_keys(text, pio)
    caps = []
    for kind, col, mask, label, shifted, x, y in vkeys(text, layout):
        label = LABELS.get(label, label)
        colour = COLOUR[kind]
        if label == 'K12':                   # the 85-1's blank cap
            label, colour = '', 0
        if shifted is not None and (shifted == '' or shifted == label.lower()):
            shifted = None                   # the caps show capitals only
        if label == 'INS':                   # printed PTL over INS
            shifted = 'PTL'
        if (label, shifted) in (('{', '}'), ('}', '{'), ('[', ']'), (']', '[')):
            label, shifted = label if label in '}]' else shifted, label if label in '{[' else shifted
            # printed opening bracket above: { over }, [ over ]
        capkind = 0
        if col == CTL:
            capkind = 1                      # Shift, STOP: they latch
            usage = CTL_USAGE[mask]
        else:
            usage = pos.get((col, mask), 0)
        if kind == 'SPACE':
            capkind = 2
            x, w = SPACE
            y = 5
        else:
            w = 1.0
        mu, mcol, mmask = mato.get(MATO_LEGEND.get(label, label), (0, 0, 0))
        if label == '' or capkind == 2:
            mu, mcol, mmask = mato.get(' ', (0, 0, 0)) if capkind == 2 else (0, 0, 0)
        caps.append(dict(label=label, shifted=shifted, x=x, y=y, w=w, colour=colour,
                         kind=capkind, usage=usage, col=col, mask=mask,
                         usage_mato=mu, col_mato=mcol, mask_mato=mmask))
    # RST, the top row's 16th key: the machine's RESET, not a matrix key
    caps.insert(15, dict(label='RST', shifted=None, x=15.0, y=0, w=1.0, colour=2, kind=3,
                         usage=0, col=0, mask=0, usage_mato=0, col_mato=0, mask_mato=0))
    return caps


def c_str(s):
    if s is None:
        return 'NULL'
    return '"' + ''.join('\\%03o' % b if b >= 0x80 or b in (0x22, 0x5C) else chr(b)
                         for b in s.encode('utf-8')) + '"'


def emit_keycaps(layouts, pio, rev):
    print('/*')
    print(' * The Controllers window\'s PMD 85 keyboard -- GENERATED by')
    print(' * tools/gpmd85/make-key-chars.py --keycaps from GPMD85Emulator %s' % rev)
    print(' * (gui/KeyboardLayouts.h: rows, colours, legends; src/SystemPIO.cpp: the')
    print(' * key maps); do not edit. One PMD 85 keyboard for every model; x, y, w')
    print(' * in keys from the top row\'s left. usage: the host key (USB HID')
    print(' * usage = SDL scancode) that presses the cap on a PMD 85, an Alfa or the')
    print(' * C2717 (KeyMap, before its Z/Y swap), usage_mato on the Mato (KeyMapMato,')
    print(' * matched by legend), 0 none; col/mask: where the matrix shows it held')
    print(' * (col 16: the Shift/STOP/Ctrl byte).')
    print(' *')
    print(' * SPDX-License-Identifier: GPL-3.0-or-later')
    print(' */')
    print()
    print('#ifndef PMD_KEYCAPS_TABLE_H')
    print('#define PMD_KEYCAPS_TABLE_H')
    print()
    print('#include <stdint.h>')
    print()
    print('enum { PMD_CAP_DARK = 0, PMD_CAP_FUNCTION, PMD_CAP_RED };')
    print('enum { PMD_CAP_NORMAL = 0, PMD_CAP_LATCH, PMD_CAP_SPACE, PMD_CAP_RESET };')
    print()
    print('typedef struct pmd_keycap {')
    print('    const char *label;      /* UTF-8; "" a blank cap */')
    print('    const char *shifted;    /* the small legend above, or NULL */')
    print('    float x, y, w;')
    print('    uint8_t colour, kind;')
    print('    uint8_t usage, col, mask;')
    print('    uint8_t usage_mato, col_mato, mask_mato;')
    print('} pmd_keycap;')
    for layout in ('keymapPMD85_3',):
        caps = keycaps(layouts, pio, layout)
        print()
        print('static const pmd_keycap k_caps[] = {')
        for c in caps:
            print('    { %s, %s, %.2ff, %d.0f, %.2ff, %d, %d, 0x%02X, %d, %d, 0x%02X, %d, %d },' % (
                c_str(c['label']), c_str(c['shifted']), c['x'], c['y'], c['w'],
                c['colour'], c['kind'], c['usage'], c['col'], c['mask'],
                c['usage_mato'], c['col_mato'], c['mask_mato']))
        print('};')
    print()
    print('#endif')


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--gpmd85', required=True, help='GPMD85Emulator checkout')
    ap.add_argument('--keycaps', action='store_true',
                    help='emit core/src/pmd_keycaps_table.h instead')
    args = ap.parse_args()
    with open(args.gpmd85 + '/gui/KeyboardLayouts.h', encoding='utf-8') as f:
        layouts = f.read()
    with open(args.gpmd85 + '/src/SystemPIO.cpp', encoding='utf-8', errors='replace') as f:
        pio = f.read()
    try:
        rev = subprocess.run(['git', '-C', args.gpmd85, 'rev-parse', '--short', 'HEAD'],
                             capture_output=True, text=True, check=True).stdout.strip()
    except (OSError, subprocess.CalledProcessError):
        rev = 'unknown'

    if args.keycaps:
        emit_keycaps(layouts, pio, rev)
        return

    print('/*')
    print(' * The PMD key and Shift that type each ASCII character, per keyboard')
    print(' * layout -- GENERATED by tools/gpmd85/make-key-chars.py from')
    print(' * GPMD85Emulator %s (gui/KeyboardLayouts.h, src/SystemPIO.cpp); do not' % rev)
    print(' * edit. usage is the host key (USB HID usage = SDL scancode) of')
    print(' * GPMD85Emulator\'s key map that drives the PMD key, before its Z/Y swap.')
    print(' *')
    print(' * SPDX-License-Identifier: GPL-3.0-or-later')
    print(' */')
    print()
    print('#ifndef PMD_CHARS_TABLE_H')
    print('#define PMD_CHARS_TABLE_H')
    print()
    print('#include <stdint.h>')
    print()
    print('typedef struct pmd_char_entry {')
    print('    char ch;')
    print('    uint8_t usage;')
    print('    uint8_t shift;')
    print('} pmd_char_entry;')
    for arr, kmap, cname in LAYOUTS:
        table = chars(layouts, arr, keymap(pio, kmap))
        print()
        print('static const pmd_char_entry k_chars_%s[] = {' % cname)
        for ch in sorted(table):
            usage, shift = table[ch]
            print('    { %s, 0x%02X, %d },' % (c_char(ch), usage, shift))
        print('    { 0, 0, 0 }')
        print('};')
    print()
    print('#endif')


if __name__ == '__main__':
    main()
