/*
 * The FujiNet web UI, opened in the system browser (not embedded: its Google
 * Drive and OneDrive Authorize buttons open the provider's consent page in a
 * new tab, which an embedded view drops, and both providers refuse OAuth from
 * an embedded web view), and the console log window.
 *
 * Copyright (C) 2026 Thomas Cherryhomes, FujiNet Go contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#pragma once

#include "pmd85session.h"

class QWidget;

void pmdFujinetConfigShow(pmd85session *session);
void pmdFujinetLogShow(QWidget *parent, pmd85session *session);
