/*
 * DisplayMouse -- see DisplayMouse.h.
 *
 * Copyright (C) 2026 FujiNet Go contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "DisplayMouse.h"

#include <QMouseEvent>
#include <QWidget>

DisplayMouse::DisplayMouse(pmd85session *session, QWidget *widget)
    : m_session(session), m_widget(widget)
{
    widget->setMouseTracking(true);
}

void DisplayMouse::setPicture(const QRectF &pic, int fbW, int fbH)
{
    m_pic = pic;
    m_fbW = fbW;
    m_fbH = fbH;
}

static unsigned mouseBits(Qt::MouseButtons b)
{
    unsigned bits = 0;
    if (b & Qt::LeftButton) bits |= PMD85SESSION_MOUSE_LEFT;
    if (b & Qt::RightButton) bits |= PMD85SESSION_MOUSE_RIGHT;
    if (b & Qt::MiddleButton) bits |= PMD85SESSION_MOUSE_MIDDLE;
    return bits;
}

void DisplayMouse::move(const QPointF &p)
{
    m_ptr = p;
    m_in = true;
    update();
}

void DisplayMouse::press(const QMouseEvent *e)
{
    m_ptr = e->position();
    m_in = true;
    m_buttons = mouseBits(e->buttons());
    update();
}

void DisplayMouse::release(const QMouseEvent *e)
{
    m_ptr = e->position();
    m_buttons = mouseBits(e->buttons());
    update();
}

void DisplayMouse::leave()
{
    m_in = false;
    m_buttons = 0;
    update();
}

void DisplayMouse::update()
{
    const bool on = m_session && pmd85session_mouse_on(m_session);
    bool inside = false;
    int x = 0, y = 0;

    if (on && m_in && m_pic.width() > 0 && m_pic.height() > 0 && m_fbW > 0) {
        const double u = (m_ptr.x() - m_pic.x()) / m_pic.width();
        const double v = (m_ptr.y() - m_pic.y()) / m_pic.height();
        if (u >= 0 && u < 1 && v >= 0 && v < 1) {
            inside = true;
            x = (int)(u * m_fbW);
            y = (int)(v * m_fbH);
        }
    }
    if (on)
        pmd85session_mouse(m_session, x, y, inside ? m_buttons : 0, inside ? 1 : 0);

    const bool hide = inside && pmd85session_get_int(m_session, "mouse_hide_pointer", 1);
    if (hide != m_hidden) {
        if (hide)
            m_widget->setCursor(Qt::BlankCursor);
        else
            m_widget->unsetCursor();
        m_hidden = hide;
    }
}
