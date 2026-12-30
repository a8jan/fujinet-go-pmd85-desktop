/*
 * PmdSettingsWindow -- the Settings window (Command+,): Machine, Video,
 * Audio, Input and FujiNet, as the GNOME app's Preferences
 * (frontends/gnome/prefs.c), over the same settings. See SettingsWindow.m,
 * and settings/ for what every FujiNet Go desktop shares.
 *
 * Copyright (C) 2026 Thomas Cherryhomes, FujiNet Go contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#pragma once

#import "settings/SettingsPanes.h"

#include "pmd85session.h"

/* The identifier of a hint's info icon, whose tooltip has the whole hint. */
extern NSString *const PmdInfoIcon;

@interface PmdSettingsWindow : FujiSettingsPanes
- (instancetype)initWithSession:(pmd85session *)session;

/* Choose... beside the module file: asks for a ROM module file over parent
 * and switches to it; done(YES) when one was taken. */
@property (nonatomic, copy) void (^onChooseModule)(NSWindow *parent, void (^done)(BOOL chosen));
@end
