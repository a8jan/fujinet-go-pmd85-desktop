/*
 * SoftDisplayWidget -- see SoftDisplayWidget.h.
 *
 * The sharp filter as the GNOME frontend does it: the frame blown up by the
 * largest whole factor per axis that fits (capped at 6), then a linear
 * stretch over only the remaining fraction.
 *
 * Copyright (C) 2026 Thomas Cherryhomes, FujiNet Go contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "SoftDisplayWidget.h"

#include "DisplayGeometry.h"
#include "KeyForward.h"

#include <QEvent>
#include <QMouseEvent>
#include <QPainter>

SoftDisplayWidget::SoftDisplayWidget(pmd85session *session, QWidget *parent)
    : QWidget(parent), m_session(session), m_feed(new FrameFeed(session, this)),
      m_mouse(session, this),
      m_frame((size_t)PMD85SESSION_FB_MAX_WIDTH * PMD85SESSION_FB_MAX_HEIGHT, 0)
{
    setMinimumSize(PMD85SESSION_FB_MAX_WIDTH / 2, PMD85SESSION_FB_MAX_HEIGHT / 2);
    setFocusPolicy(Qt::StrongFocus);
    setAutoFillBackground(false);
    connect(m_feed, &FrameFeed::frameReady, this, &SoftDisplayWidget::onFrame);
}

SoftDisplayWidget::~SoftDisplayWidget()
{
    m_feed->setActive(false);
}

void SoftDisplayWidget::setAspectMode(int mode) { m_aspectMode = mode; update(); }
void SoftDisplayWidget::setScaling(int scaling) { m_scaling = scaling; update(); }

void SoftDisplayWidget::updateActive()
{
    m_feed->setActive(isVisible() && window() && !window()->isMinimized());
}

void SoftDisplayWidget::showEvent(QShowEvent *e)
{
    QWidget::showEvent(e);
    if (window())
        window()->installEventFilter(this);
    updateActive();
}

void SoftDisplayWidget::hideEvent(QHideEvent *e)
{
    QWidget::hideEvent(e);
    if (window())
        window()->removeEventFilter(this);
    updateActive();
}

bool SoftDisplayWidget::eventFilter(QObject *watched, QEvent *e)
{
    if (e->type() == QEvent::WindowStateChange || e->type() == QEvent::Show ||
        e->type() == QEvent::Hide)
        updateActive();
    return QWidget::eventFilter(watched, e);
}

bool SoftDisplayWidget::event(QEvent *e)
{
    if (pmdClaimShortcut(e))
        return true;
    return QWidget::event(e);
}

void SoftDisplayWidget::keyPressEvent(QKeyEvent *event) { pmdRouteKey(event, true); }
void SoftDisplayWidget::keyReleaseEvent(QKeyEvent *event) { pmdRouteKey(event, false); }

void SoftDisplayWidget::mouseMoveEvent(QMouseEvent *event) { m_mouse.move(event->position()); }
void SoftDisplayWidget::mousePressEvent(QMouseEvent *event)
{
    setFocus();
    m_mouse.press(event);
}
void SoftDisplayWidget::mouseReleaseEvent(QMouseEvent *event) { m_mouse.release(event); }
void SoftDisplayWidget::leaveEvent(QEvent *event)
{
    QWidget::leaveEvent(event);
    m_mouse.leave();
}

void SoftDisplayWidget::onFrame()
{
    int w = 0, h = 0;
    if (!pmd85session_copy_frame(m_session, m_frame.data(), &m_serial, &w, &h))
        return;
    if (w <= 0 || h <= 0)
        return;
    /* The pixels are 0x00RRGGBB; Format_RGB32 needs 0xFFRRGGBB, or KWin
     * composites the zero alpha as see-through, so force alpha on. */
    if (m_image.width() != w || m_image.height() != h)
        m_image = QImage(w, h, QImage::Format_RGB32);
    const size_t n = (size_t)w * h;
    quint32 *dst = reinterpret_cast<quint32 *>(m_image.bits());
    for (size_t i = 0; i < n; i++)
        dst[i] = m_frame[i] | 0xFF000000u;
    m_big = QImage();
    update();
}

void SoftDisplayWidget::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.fillRect(rect(), Qt::black);
    if (m_image.isNull())
        return;

    const QRectF r = displayRect(QSizeF(size()), m_image.width(), m_image.height(), m_aspectMode);
    m_mouse.setPicture(r, m_image.width(), m_image.height());
    const int scaling = m_aspectMode == Pmd85AspectInteger ? Pmd85ScalingNearest : m_scaling;
    const qreal dpr = devicePixelRatioF();
    if (scaling == Pmd85ScalingSharp) {
        const int kx = qBound(1, (int)(r.width() * dpr / m_image.width()), 6);
        const int ky = qBound(1, (int)(r.height() * dpr / m_image.height()), 6);
        if (m_big.width() != m_image.width() * kx || m_big.height() != m_image.height() * ky)
            m_big = m_image.scaled(m_image.width() * kx, m_image.height() * ky,
                                   Qt::IgnoreAspectRatio, Qt::FastTransformation);
        p.setRenderHint(QPainter::SmoothPixmapTransform, true);
        p.drawImage(r, m_big);
        return;
    }
    p.setRenderHint(QPainter::SmoothPixmapTransform, scaling == Pmd85ScalingSmooth);
    p.drawImage(r, m_image);
}
