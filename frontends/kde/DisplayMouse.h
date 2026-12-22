/*
 * The Mouse 602 from the host pointer over the picture, shared by the GPU
 * and the software display: the pointer in the PMD's pixels and the buttons
 * held go to the session (as GPMD85Emulator hands its screen's pointer to
 * the mouse); off the picture is "left the screen". The host pointer is
 * hidden over the picture while the machine has the mouse (setting
 * "mouse_hide_pointer", on): the PMD software draws its own.
 *
 * As the GNOME frontend's display.c.
 *
 * Copyright (C) 2026 FujiNet Go contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#pragma once

#include <QPointF>
#include <QRectF>

#include "pmd85session.h"

class QMouseEvent;
class QWidget;

class DisplayMouse {
public:
    DisplayMouse(pmd85session *session, QWidget *widget);

    /* Where the picture is now, in the widget's coordinates, and the frame's
     * size in the PMD's pixels. */
    void setPicture(const QRectF &pic, int fbW, int fbH);
    void move(const QPointF &p);
    void press(const QMouseEvent *e);
    void release(const QMouseEvent *e);
    void leave();

private:
    void update();

    pmd85session *m_session;
    QWidget *m_widget;
    QRectF m_pic;
    int m_fbW = 0, m_fbH = 0;
    QPointF m_ptr;
    bool m_in = false;
    unsigned m_buttons = 0;
    bool m_hidden = false;
};
