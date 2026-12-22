/*
 * Paints the core's Controllers display list (pmd85controls.h) with Direct2D
 * and DirectWrite: antialiased, as cairo, CoreGraphics and QPainter paint it
 * in the other frontends. See art_d2d.cpp.
 *
 * Copyright (C) 2026 FujiNet Go contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef PMD85_WIN_ART_D2D_H
#define PMD85_WIN_ART_D2D_H

#include <windows.h>

#include "pmd85session.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Pixels per millimetre at 96 dpi, as on GNOME, macOS and KDE. */
#define PMD85_ART_SCALE 1.7

/* Fills rc of dc with bg, then paints n primitives at scale pixels per
 * millimetre; fg is the theme's text colour (PMD85_ART_THEME_FG). 0, or -1
 * when Direct2D cannot be had (the area is then just filled). */
int pmd_art_paint(HDC dc, const RECT *rc, const pmd85_art *art, int n, double scale, COLORREF bg,
                  COLORREF fg);

#ifdef __cplusplus
}
#endif

#endif
