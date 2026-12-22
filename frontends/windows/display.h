/*
 * The emulator picture -- see display.c.
 *
 * Copyright (C) 2026 Thomas Cherryhomes, FujiNet Go contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef PMD85_WIN_DISPLAY_H
#define PMD85_WIN_DISPLAY_H

#include <windows.h>

#include "pmd85session.h"

/* Creates the picture as a child of parent (size it with MoveWindow) and
 * starts its render thread. One per process. Clicks fall through to the
 * parent (the Mouse 602 is the main window's). */
HWND pmd85_display_create(HWND parent, pmd85session *session);
/* Stops the render thread; call before the parent is destroyed. */
void pmd85_display_destroy(void);
/* aspect: 0 TV (4:3), 1 square pixels, 2 integer scale (the shared
 * "aspect_mode"); scaling: 0 sharp, 1 nearest, 2 smooth ("scaling"). Safe
 * from any thread. */
void pmd85_display_set_options(int aspect, int scaling);
/* Where the picture is in the display's client, and the frame's size in the
 * PMD's pixels; 0 before the first frame. */
int pmd85_display_picture(RECT *pic, int *fbw, int *fbh);
/* "Direct3D 11", "Direct3D 11 (WARP)" or "GDI": what is drawing. */
const char *pmd85_display_renderer(void);

#endif
