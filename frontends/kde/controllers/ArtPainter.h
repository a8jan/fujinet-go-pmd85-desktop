/*
 * Paints the core's Controllers display list (pmd85controls.h) with QPainter,
 * in millimetres scaled to the widget: the same picture as the GNOME (cairo)
 * and macOS (CoreGraphics) windows.
 *
 * Copyright (C) 2026 FujiNet Go contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#pragma once

#include <QColor>

#include "pmd85session.h"

class QPainter;

/* Pixels per millimetre, as on GNOME and macOS. */
constexpr double PMD85_ART_SCALE = 1.7;

/* n primitives of art onto p (already scaled to millimetres); fg is the
 * theme's text colour, for PMD85_ART_THEME_FG. */
void pmdPaintArt(QPainter &p, const pmd85_art *art, int n, const QColor &fg);
