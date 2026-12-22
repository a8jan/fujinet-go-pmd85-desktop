/*
 * What the main window needs from its display, so the GPU display and the
 * software fallback are interchangeable.
 *
 * From fujinet-go-coco-desktop's frontends/kde.
 *
 * Copyright (C) 2026 Thomas Cherryhomes, FujiNet Go contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#pragma once

class QWidget;

/* The shared settings "aspect_mode" and "scaling", in the GNOME frontend's
 * order (display.h): every frontend reads the same values. */
enum Pmd85Aspect {
    Pmd85AspectTv43 = 0,
    Pmd85AspectSquarePixels = 1,
    Pmd85AspectInteger = 2,
};
enum Pmd85Scaling {
    Pmd85ScalingSharp = 0,
    Pmd85ScalingNearest = 1,
    Pmd85ScalingSmooth = 2,
};

class DisplayView {
public:
    virtual ~DisplayView() = default;
    virtual QWidget *widget() = 0;
    virtual void setAspectMode(int mode) = 0;
    virtual void setScaling(int scaling) = 0;
};
