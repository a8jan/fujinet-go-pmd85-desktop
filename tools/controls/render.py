#!/usr/bin/env python3
"""Paint the Controllers window's display list (controls-dump's JSON) to a
PNG with cairo, the way the GNOME frontend paints it -- to look at the art
without a window.

  build/core/controls-dump keyboard --model 0 > kb.json
  tools/controls/render.py kb.json kb.png [--scale 2] [--dark]

SPDX-License-Identifier: GPL-3.0-or-later
"""
import argparse
import json
import math

import cairo

THEME_FG = 0x01000000


def rgba(cr, c, fg):
    if c == THEME_FG:
        cr.set_source_rgba(*fg)
        return True
    a = (c >> 24) & 0xFF
    if not a:
        return False
    cr.set_source_rgba(((c >> 16) & 0xFF) / 255, ((c >> 8) & 0xFF) / 255,
                       (c & 0xFF) / 255, a / 255)
    return True


def rounded(cr, x, y, w, h, r):
    r = max(0.0, min(r, w / 2, h / 2))
    cr.new_sub_path()
    cr.arc(x + w - r, y + r, r, -math.pi / 2, 0)
    cr.arc(x + w - r, y + h - r, r, 0, math.pi / 2)
    cr.arc(x + r, y + h - r, r, math.pi / 2, math.pi)
    cr.arc(x + r, y + r, r, math.pi, 3 * math.pi / 2)
    cr.close_path()


def fill_stroke(cr, a, fg):
    if rgba(cr, a['fill'], fg):
        cr.fill_preserve()
    if a['lw'] > 0 and rgba(cr, a['stroke'], fg):
        cr.set_line_width(a['lw'])
        cr.stroke_preserve()
    cr.new_path()


def paint(cr, art, fg):
    cr.set_line_join(cairo.LINE_JOIN_ROUND)
    for a in art:
        op = a['op']
        if op == 0:
            rounded(cr, a['x'], a['y'], a['w'], a['h'], a['r'])
            fill_stroke(cr, a, fg)
        elif op == 1:
            cr.arc(a['x'], a['y'], a['w'], 0, 2 * math.pi)
            fill_stroke(cr, a, fg)
        elif op in (2, 3):
            p = a['pts']
            cr.move_to(p[0], p[1])
            for i in range(2, len(p), 2):
                cr.line_to(p[i], p[i + 1])
            if op == 2:
                cr.close_path()
                fill_stroke(cr, a, fg)
            else:
                cr.set_line_cap(cairo.LINE_CAP_ROUND)
                if rgba(cr, a['stroke'], fg):
                    cr.set_line_width(a['lw'])
                    cr.stroke()
                cr.new_path()
        elif op == 4:
            if not rgba(cr, a['fill'], fg):
                continue
            cr.select_font_face('DejaVu Sans', cairo.FONT_SLANT_NORMAL,
                                cairo.FONT_WEIGHT_BOLD if a['bold'] else cairo.FONT_WEIGHT_NORMAL)
            cr.set_font_size(a['h'])
            ext = cr.text_extents(a['text'])
            stretch = a['w'] or 1.0
            width = ext.x_advance * stretch
            x = a['x'] - (width / 2 if a['align'] == 1 else width if a['align'] == 2 else 0)
            cr.save()
            cr.translate(x, a['y'])
            cr.scale(stretch, 1.0)
            cr.move_to(0, 0)
            cr.show_text(a['text'])
            cr.restore()


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('json')
    ap.add_argument('png')
    ap.add_argument('--scale', type=float, default=2.0, help='pixels per millimetre')
    ap.add_argument('--dark', action='store_true', help='a dark theme background')
    args = ap.parse_args()
    with open(args.json) as f:
        d = json.load(f)
    s = args.scale
    surf = cairo.ImageSurface(cairo.FORMAT_ARGB32, int(d['w'] * s + 0.5), int(d['h'] * s + 0.5))
    cr = cairo.Context(surf)
    bg = (0.14, 0.14, 0.15) if args.dark else (0.98, 0.98, 0.98)
    fg = (0.92, 0.92, 0.92, 1) if args.dark else (0.15, 0.15, 0.15, 1)
    cr.set_source_rgb(*bg)
    cr.paint()
    cr.scale(s, s)
    paint(cr, d['art'], fg)
    surf.write_to_png(args.png)


if __name__ == '__main__':
    main()
