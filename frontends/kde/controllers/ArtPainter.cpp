/*
 * ArtPainter -- see ArtPainter.h.
 *
 * Text: the font is sized at 100 pixels and the painter scaled down to the
 * em in millimetres (QFont's pixel size is whole pixels, far too coarse at a
 * couple of millimetres), with the badges' horizontal stretch on top; y is
 * the baseline, as the core gives it.
 *
 * Copyright (C) 2026 FujiNet Go contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "ArtPainter.h"

#include <QFont>
#include <QFontMetricsF>
#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <QPolygonF>
#include <algorithm>

static bool colour(uint32_t c, const QColor &fg, QColor *out)
{
    if (c == PMD85_ART_THEME_FG) {
        *out = fg;
        return true;
    }
    if (!(c >> 24))
        return false;
    *out = QColor((c >> 16) & 0xFF, (c >> 8) & 0xFF, c & 0xFF, c >> 24);
    return true;
}

static void fillStroke(QPainter &p, const QPainterPath &path, const pmd85_art *a, const QColor &fg)
{
    QColor c;
    if (colour(a->fill, fg, &c))
        p.fillPath(path, c);
    if (a->lw > 0 && colour(a->stroke, fg, &c)) {
        QPen pen(c, a->lw);
        pen.setJoinStyle(Qt::RoundJoin);
        p.strokePath(path, pen);
    }
}

static void paintText(QPainter &p, const pmd85_art *a, const QColor &fg)
{
    static const qreal BASE = 100.0;
    QColor c;
    if (!colour(a->fill, fg, &c) || a->h <= 0)
        return;
    QFont f;
    f.setStyleHint(QFont::SansSerif);
    f.setFamily(QStringLiteral("Sans Serif"));
    f.setPixelSize((int)BASE);
    f.setBold(a->bold != 0);
    f.setKerning(true);
    const QString text = QString::fromUtf8(a->text);
    const qreal stretch = a->w > 0 ? a->w : 1.0;
    const qreal k = a->h / BASE;
    const qreal width = QFontMetricsF(f).horizontalAdvance(text) * k * stretch;
    const qreal x = a->x - (a->align == 1 ? width / 2.0 : a->align == 2 ? width : 0.0);

    p.save();
    p.translate(x, a->y);
    p.scale(k * stretch, k);
    p.setFont(f);
    p.setPen(c);
    p.drawText(QPointF(0, 0), text);
    p.restore();
}

void pmdPaintArt(QPainter &p, const pmd85_art *art, int n, const QColor &fg)
{
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setRenderHint(QPainter::TextAntialiasing, true);
    for (int i = 0; i < n; i++) {
        const pmd85_art *a = &art[i];
        switch (a->op) {
        case PMD85_ART_RECT: {
            QPainterPath path;
            const qreal r = std::max<qreal>(0, std::min<qreal>(a->r, std::min(a->w, a->h) / 2.0));
            path.addRoundedRect(QRectF(a->x, a->y, a->w, a->h), r, r);
            fillStroke(p, path, a, fg);
            break;
        }
        case PMD85_ART_CIRCLE: {
            QPainterPath path;
            path.addEllipse(QPointF(a->x, a->y), a->w, a->w);
            fillStroke(p, path, a, fg);
            break;
        }
        case PMD85_ART_POLY:
        case PMD85_ART_LINE: {
            if (!a->npts)
                break;
            QPolygonF poly;
            for (int k = 0; k < a->npts; k++)
                poly << QPointF(a->pts[2 * k], a->pts[2 * k + 1]);
            if (a->op == PMD85_ART_POLY) {
                QPainterPath path;
                path.addPolygon(poly);
                path.closeSubpath();
                fillStroke(p, path, a, fg);
            } else {
                QColor c;
                if (colour(a->stroke, fg, &c)) {
                    QPen pen(c, a->lw);
                    pen.setCapStyle(Qt::RoundCap);
                    pen.setJoinStyle(Qt::RoundJoin);
                    p.setPen(pen);
                    p.setBrush(Qt::NoBrush);
                    p.drawPolyline(poly);
                }
            }
            break;
        }
        case PMD85_ART_TEXT:
            paintText(p, a, fg);
            break;
        }
    }
}
