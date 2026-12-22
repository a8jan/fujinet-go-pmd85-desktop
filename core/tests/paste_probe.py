#!/usr/bin/env python3
"""The character table against the monitors' own keyboard routine.

For each model, pmd85-headless runs a loop that calls the monitor's KLAV
(wait for a key, its code in A) and stores each code, while every character
of the model's table (core/src/pmd_chars_table.h) is pasted. The codes the
ROM returned must be the characters pasted, in order: the table's key and
Shift for each character are the ones the machine reads as it.

The Mato's monitor is another program (no KLAV); its table is GPMD85's
legends alone.

  paste_probe.py PMD85_HEADLESS TABLE_H

SPDX-License-Identifier: GPL-3.0-or-later
"""
import concurrent.futures
import os
import re
import subprocess
import sys
import tempfile

# model -> (its table, KLAV's address)
MODELS = {
    '1': ('pmd85_1', 0x84A1),
    '2': ('pmd85_2', 0x84A1),
    '2A': ('pmd85_2', 0x84A1),
    '3': ('pmd85_3', 0xE4A1),
    'alfa': ('alfa', 0x84A1),
    'alfa2': ('alfa2', 0x84A1),
    'c2717': ('c2717', 0x84A1),
}
BUF = 0x2000
FRAMES_PER_CHAR = 7   # a tap (3) and its gap (3, 6 before the same key)


def table_chars(header, name):
    m = re.search(r'k_chars_%s\[\] = \{(.*?)\n\};' % name, header, re.S)
    out = []
    for lit in re.findall(r"^\s*\{ ('(?:\\.|[^'\\])'), 0x", m.group(1), re.M):
        out.append(lit[1:-1].encode().decode('unicode_escape'))
    return ''.join(out)


def probe(headless, model, chars, klav, tmp):
    prog = bytes([0x21, BUF & 0xFF, BUF >> 8,            # LXI H,BUF
                  0xCD, klav & 0xFF, klav >> 8,          # CALL KLAV
                  0x77, 0x23,                            # MOV M,A ; INX H
                  0xC3, 0x03, 0x10])                     # JMP 1003h
    path = os.path.join(tmp, 'klav-%s.bin' % model)
    with open(path, 'wb') as f:
        f.write(prog)
    zeros = os.path.join(tmp, 'zeros-%s.bin' % model)
    with open(zeros, 'wb') as f:
        f.write(bytes(len(chars) + 16))   # not every machine clears its RAM
    end = 40 + FRAMES_PER_CHAR * len(chars) + 150
    text = chars.replace('\\', '\\\\')
    r = subprocess.run(EMULATOR + [headless, '--no-fujinet', '--model', model,
                        '--set', 'exchange_zy=1',
                        '--load', path + '@1000', '--load', zeros + '@%04X' % BUF,
                        '--pc', '1000', '--sp', '1F00',
                        '--paste', '20:' + text, '--frames', str(end),
                        '--cmd', '%d:mem 0x%04X %d' % (end - 5, BUF, len(chars) + 16)],
                       capture_output=True, text=True, timeout=end / 50 + 60)
    got = bytearray()
    for line in r.stdout.splitlines():
        m = re.match(r'^([0-9A-F]{4})  ((?:[0-9A-F]{2} ?)+)', line)
        if m:
            got += bytes.fromhex(m.group(2).replace(' ', ''))
    return got[:len(chars) + 1], r


# A cross build's pmd85-headless runs through its emulator (Wine for the
# Windows one), as ctest runs the other tests: CMake passes it here.
EMULATOR = os.environ.get('PMD85_TEST_EMULATOR', '').split(';') \
    if os.environ.get('PMD85_TEST_EMULATOR') else []


def main():
    headless, table_h = sys.argv[1], sys.argv[2]
    with open(table_h, encoding='utf-8') as f:
        header = f.read()
    failures = 0
    with tempfile.TemporaryDirectory() as tmp, \
            concurrent.futures.ThreadPoolExecutor(min(len(MODELS), os.cpu_count() or 1)) as ex:
        jobs = {}
        for model, (name, klav) in MODELS.items():
            chars = table_chars(header, name)
            jobs[model] = (chars, ex.submit(probe, headless, model, chars, klav, tmp))
        for model, (chars, job) in jobs.items():
            got, r = job.result()
            want = chars.encode('ascii') + b'\0'
            if got != want:
                failures += 1
                print('FAIL model %s:' % model)
                print('  pasted %r' % chars)
                print('  read   %r' % bytes(got).decode('latin-1'))
                for i, (a, b) in enumerate(zip(want, got)):
                    if a != b:
                        print('  first difference at %d: %r read as %r' % (i, chr(a), chr(b)))
                        break
                if r.returncode:
                    print(r.stderr[-2000:])
            else:
                print('model %s: %d characters typed as pasted' % (model, len(chars)))
    sys.exit(1 if failures else 0)


if __name__ == '__main__':
    main()
