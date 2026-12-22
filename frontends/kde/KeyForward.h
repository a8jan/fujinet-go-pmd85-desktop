/*
 * Qt key events to the session's key contract: the key's position (its USB
 * HID usage, from the hardware scan code), the character it typed, and an
 * X11 keysym for the rare key with no position.
 *
 * Every key goes to one handler, the main window's (MainWindow::key), from
 * whichever window has the keyboard -- the displays, the Controllers window
 * -- so the PMD and the Alt hotkeys behave the same everywhere.
 *
 * Copyright (C) 2026 Thomas Cherryhomes, FujiNet Go contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#pragma once

#include <cstdint>

class QEvent;
class QKeyEvent;

/* The key's position: X11 and Wayland report the evdev code plus 8 as the
 * native scan code. 0 when the table has none. */
uint32_t pmdKeyUsage(const QKeyEvent *e);
/* The keysym of a key with no usage (the session then maps it). */
uint32_t pmdKeyKeysym(const QKeyEvent *e);
/* The character it typed; 0 for none or a control character. */
uint32_t pmdKeyUnicode(const QKeyEvent *e);

/* ShortcutOverride: every key is claimed, so no menu accelerator (or a
 * mnemonic) takes one from the PMD; the app's own Alt keys are the main
 * window's to act on (MainWindow::key). */
bool pmdClaimShortcut(QEvent *e);

/* Hands a key press or release to the main window. */
void pmdRouteKey(QKeyEvent *e, bool down);
