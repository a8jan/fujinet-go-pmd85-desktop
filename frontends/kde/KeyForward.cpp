/*
 * KeyForward -- see KeyForward.h. The position route after
 * fujinet-go-spectrum-desktop's KeyForward.cpp.
 *
 * Copyright (C) 2026 Thomas Cherryhomes, FujiNet Go contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "KeyForward.h"

#include <QKeyEvent>

#include "MainWindow.h"
#include "pmd85session.h"

uint32_t pmdKeyUsage(const QKeyEvent *e)
{
    const quint32 sc = e->nativeScanCode();
    return sc >= 8 ? pmd85session_hid_from_evdev(sc - 8) : 0;
}

uint32_t pmdKeyKeysym(const QKeyEvent *e)
{
    const int k = e->key();
    if (k >= Qt::Key_F1 && k <= Qt::Key_F12)
        return 0xFFBE + (uint32_t)(k - Qt::Key_F1);
    switch (k) {
    case Qt::Key_Return:    return 0xFF0D;
    case Qt::Key_Enter:     return 0xFF8D;
    case Qt::Key_Escape:    return 0xFF1B;
    case Qt::Key_Tab:       return 0xFF09;
    case Qt::Key_Backspace: return 0xFF08;
    case Qt::Key_Delete:    return 0xFFFF;
    case Qt::Key_Insert:    return 0xFF63;
    case Qt::Key_Home:      return 0xFF50;
    case Qt::Key_End:       return 0xFF57;
    case Qt::Key_PageUp:    return 0xFF55;
    case Qt::Key_PageDown:  return 0xFF56;
    case Qt::Key_Left:      return 0xFF51;
    case Qt::Key_Up:        return 0xFF52;
    case Qt::Key_Right:     return 0xFF53;
    case Qt::Key_Down:      return 0xFF54;
    case Qt::Key_Shift:     return 0xFFE1;
    case Qt::Key_Control:   return 0xFFE3;
    case Qt::Key_Alt:       return 0xFFE9;
    case Qt::Key_Meta:      return 0xFFEB;
    default: break;
    }
    if (k >= Qt::Key_A && k <= Qt::Key_Z)
        return (uint32_t)('a' + (k - Qt::Key_A));
    if (k >= 0x20 && k <= 0x7e)
        return (uint32_t)k;
    return 0;
}

uint32_t pmdKeyUnicode(const QKeyEvent *e)
{
    const QString text = e->text();
    if (text.isEmpty())
        return 0;
    const char32_t ch = text.toUcs4().value(0);
    return (ch < 0x20 || ch == 0x7f) ? 0 : (uint32_t)ch;
}

bool pmdClaimShortcut(QEvent *e)
{
    if (e->type() != QEvent::ShortcutOverride)
        return false;
    e->accept();
    return true;
}

void pmdRouteKey(QKeyEvent *e, bool down)
{
    if (MainWindow *w = MainWindow::instance())
        w->key(e, down);
    e->accept();
}
