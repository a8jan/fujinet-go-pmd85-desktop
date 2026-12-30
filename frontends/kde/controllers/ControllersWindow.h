/*
 * The Controllers window: the two Irisa K20 joysticks (GPIO A and B) and,
 * with the Keyboard check, the PMD 85's keyboard -- the core's pictures
 * (pmd85controls.h), live and clickable -- with a gamepad picker under each
 * K20 and Map mode to bind keys and pad buttons. The same window as the
 * GNOME and macOS apps'.
 *
 * Copyright (C) 2026 Thomas Cherryhomes, FujiNet Go contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#pragma once

#include "pmd85session.h"

class MainWindow;

/* Shows the one Controllers window (made on first use), or hides it. */
void pmdControllersToggle(MainWindow *main, pmd85session *session);
/* Shows it, or brings it to the front (Preferences' Open Controllers). */
void pmdControllersShow(MainWindow *main, pmd85session *session);
/* The session restarted or the model changed: let go and repaint. */
void pmdControllersRefresh();
