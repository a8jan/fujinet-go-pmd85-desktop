/*
 * The Controllers window (View > Controllers, Cmd+J; Option+F9 in the main
 * window): the PMD 85's two Irisa K20 joysticks and, behind a Keyboard check,
 * its keyboard, drawn from the core's display list; the gamepad on each
 * joystick; Map mode for binding keys and pad buttons. The GNOME app's
 * frontends/gnome/controllers/controllers_window.c in AppKit.
 *
 * Copyright (C) 2026 Thomas Cherryhomes, FujiNet Go contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#pragma once

#import <Cocoa/Cocoa.h>

#include "pmd85session.h"

@class PmdAppDelegate;

@interface PmdControllersWindow : NSObject <NSWindowDelegate>
- (instancetype)initWithSession:(pmd85session *)session app:(PmdAppDelegate *)app;
/* Show, or hide when shown. */
- (void)toggle;
- (void)show;
- (void)hide;
- (BOOL)isVisible;
@end
