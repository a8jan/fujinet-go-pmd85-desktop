/*
 * The Controllers window: the two K20 joysticks, the PMD 85's keyboard, and
 * Map mode (pmd85controls.h).
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include "../window.h"

G_BEGIN_DECLS

/* Shows the window (made on first use), or hides it if it is on screen. */
void pmd85_controllers_toggle(Pmd85Window *main, pmd85session *session);
/* Opens it, or brings it to the front (Preferences' Open Controllers). */
void pmd85_controllers_show(Pmd85Window *main, pmd85session *session);

G_END_DECLS
