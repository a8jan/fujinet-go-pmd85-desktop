/*
 * Where the picture goes inside the display, shared by the GPU and the
 * software display and the Mouse 602's pointer. The frame size changes with
 * the model (the Consul 2717's extended mode is 384 wide), so the caller
 * passes the frame's own width and height.
 *
 * From fujinet-go-coco-desktop's frontends/kde.
 *
 * Copyright (C) 2026 Thomas Cherryhomes, FujiNet Go contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#pragma once

#include <QRectF>
#include <QSizeF>
#include <QtGlobal>
#include <cmath>

#include "DisplayView.h"

inline QRectF displayRect(QSizeF avail, int fbW, int fbH, int mode)
{
    const qreal w = avail.width(), h = avail.height();
    qreal dw, dh;

    if (fbW <= 0 || fbH <= 0 || w <= 0 || h <= 0)
        return QRectF();
    if (mode == Pmd85AspectInteger) {
        int scale = (int)qMin(w / fbW, h / fbH);
        if (scale < 1) scale = 1;
        dw = scale * fbW;
        dh = scale * fbH;
    } else {
        const qreal aspect = mode == Pmd85AspectTv43 ? 4.0 / 3.0
                                                     : (qreal)fbW / fbH;
        if (w / h > aspect) {
            dh = std::floor(h);
            dw = std::round(dh * aspect);
        } else {
            dw = std::floor(w);
            dh = std::round(dw / aspect);
        }
    }
    /* centred, on whole pixels */
    return QRectF(std::round((w - dw) / 2.0), std::round((h - dh) / 2.0), dw, dh);
}
