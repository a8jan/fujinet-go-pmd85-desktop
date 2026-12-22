/*
 * art_d2d -- see art_d2d.h.
 *
 * One Direct2D DC render target, bound to the window's paint DC each time
 * (Direct2D draws into a bitmap of its own and copies it at EndDraw, so
 * nothing flickers). The transform scales millimetres to pixels; rounded
 * rectangles, ellipses and path geometries carry the shapes, strokes with
 * round joins (and round caps on lines). Text is DirectWrite: the font's em
 * is the primitive's h in millimetres, a bold or regular sans (Segoe UI,
 * which every Windows since Vista has), y the baseline, the badges' stretch
 * a horizontal scale.
 *
 * Copyright (C) 2026 FujiNet Go contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "art_d2d.h"

#include <d2d1.h>
#include <dwrite.h>

#include <algorithm>
#include <cstring>

namespace {

ID2D1Factory *g_d2d;
IDWriteFactory *g_dwrite;
ID2D1DCRenderTarget *g_target;
ID2D1StrokeStyle *g_join, *g_line;
bool g_failed;

template <class T> void release(T *&p)
{
    if (p) {
        p->Release();
        p = nullptr;
    }
}

bool init()
{
    if (g_target)
        return true;
    if (g_failed)
        return false;
    D2D1_FACTORY_OPTIONS fo = {};
    if ((!g_d2d && FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory), &fo,
                                            reinterpret_cast<void **>(&g_d2d)))) ||
        (!g_dwrite && FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                                 reinterpret_cast<IUnknown **>(&g_dwrite))))) {
        g_failed = true;
        return false;
    }
    D2D1_RENDER_TARGET_PROPERTIES rp = {};
    rp.type = D2D1_RENDER_TARGET_TYPE_DEFAULT;
    rp.pixelFormat.format = DXGI_FORMAT_B8G8R8A8_UNORM;
    rp.pixelFormat.alphaMode = D2D1_ALPHA_MODE_IGNORE;
    rp.dpiX = rp.dpiY = 96.0f;   /* one DIP a pixel: the caller scales */
    rp.usage = D2D1_RENDER_TARGET_USAGE_NONE;
    rp.minLevel = D2D1_FEATURE_LEVEL_DEFAULT;
    D2D1_STROKE_STYLE_PROPERTIES sp = {};
    sp.lineJoin = D2D1_LINE_JOIN_ROUND;
    sp.miterLimit = 10.0f;
    if (FAILED(g_d2d->CreateDCRenderTarget(&rp, &g_target)) ||
        (!g_join && FAILED(g_d2d->CreateStrokeStyle(&sp, nullptr, 0, &g_join)))) {
        g_failed = true;
        return false;
    }
    sp.startCap = sp.endCap = D2D1_CAP_STYLE_ROUND;
    if (!g_line && FAILED(g_d2d->CreateStrokeStyle(&sp, nullptr, 0, &g_line))) {
        g_failed = true;
        return false;
    }
    return true;
}

D2D1_COLOR_F colour_of(COLORREF c)
{
    return D2D1_COLOR_F{ GetRValue(c) / 255.0f, GetGValue(c) / 255.0f, GetBValue(c) / 255.0f, 1.0f };
}

bool colour(uint32_t c, COLORREF fg, D2D1_COLOR_F *out)
{
    if (c == PMD85_ART_THEME_FG) {
        *out = colour_of(fg);
        return true;
    }
    if (!(c >> 24))
        return false;
    *out = D2D1_COLOR_F{ ((c >> 16) & 0xFF) / 255.0f, ((c >> 8) & 0xFF) / 255.0f, (c & 0xFF) / 255.0f,
                         (c >> 24) / 255.0f };
    return true;
}

ID2D1PathGeometry *path(const pmd85_art *a, bool closed)
{
    ID2D1PathGeometry *g = nullptr;
    ID2D1GeometrySink *sink = nullptr;
    if (FAILED(g_d2d->CreatePathGeometry(&g)) || FAILED(g->Open(&sink))) {
        release(g);
        return nullptr;
    }
    sink->BeginFigure(D2D1_POINT_2F{ a->pts[0], a->pts[1] },
                      closed ? D2D1_FIGURE_BEGIN_FILLED : D2D1_FIGURE_BEGIN_HOLLOW);
    for (int k = 1; k < a->npts; k++)
        sink->AddLine(D2D1_POINT_2F{ a->pts[2 * k], a->pts[2 * k + 1] });
    sink->EndFigure(closed ? D2D1_FIGURE_END_CLOSED : D2D1_FIGURE_END_OPEN);
    sink->Close();
    sink->Release();
    return g;
}

void text(const pmd85_art *a, COLORREF fg, const D2D1_MATRIX_3X2_F &base, ID2D1SolidColorBrush *brush)
{
    D2D1_COLOR_F c;
    if (!colour(a->fill, fg, &c) || a->h <= 0)
        return;
    wchar_t w[64];
    const int len = MultiByteToWideChar(CP_UTF8, 0, a->text, -1, w, 64) - 1;
    if (len <= 0)
        return;
    IDWriteTextFormat *fmt = nullptr;
    IDWriteTextLayout *lay = nullptr;
    if (FAILED(g_dwrite->CreateTextFormat(L"Segoe UI", nullptr,
                                          a->bold ? DWRITE_FONT_WEIGHT_BOLD : DWRITE_FONT_WEIGHT_NORMAL,
                                          DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, a->h, L"",
                                          &fmt)) ||
        FAILED(g_dwrite->CreateTextLayout(w, (UINT32)len, fmt, 10000.0f, 1000.0f, &lay))) {
        release(fmt);
        return;
    }
    lay->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    DWRITE_TEXT_METRICS tm = {};
    DWRITE_LINE_METRICS lm = {};
    UINT32 lines = 0;
    lay->GetMetrics(&tm);
    lay->GetLineMetrics(&lm, 1, &lines);
    const float stretch = a->w > 0 ? a->w : 1.0f;
    const float width = tm.widthIncludingTrailingWhitespace * stretch;
    const float x = a->x - (a->align == 1 ? width / 2.0f : a->align == 2 ? width : 0.0f);
    /* stretch about x, then the baseline on y */
    D2D1_MATRIX_3X2_F m = { stretch, 0, 0, 1, x, a->y - lm.baseline };
    D2D1_MATRIX_3X2_F both = {
        m._11 * base._11 + m._12 * base._21, m._11 * base._12 + m._12 * base._22,
        m._21 * base._11 + m._22 * base._21, m._21 * base._12 + m._22 * base._22,
        m._31 * base._11 + m._32 * base._21 + base._31, m._31 * base._12 + m._32 * base._22 + base._32,
    };
    brush->SetColor(c);
    g_target->SetTransform(both);
    g_target->DrawTextLayout(D2D1_POINT_2F{ 0, 0 }, lay, brush, D2D1_DRAW_TEXT_OPTIONS_NONE);
    g_target->SetTransform(base);
    lay->Release();
    fmt->Release();
}

}  // namespace

extern "C" int pmd_art_paint(HDC dc, const RECT *rc, const pmd85_art *art, int n, double scale, COLORREF bg,
                             COLORREF fg)
{
    if (!init()) {
        HBRUSH b = CreateSolidBrush(bg);
        FillRect(dc, rc, b);
        DeleteObject(b);
        return -1;
    }
    if (FAILED(g_target->BindDC(dc, rc)))
        return -1;
    ID2D1SolidColorBrush *brush = nullptr;
    g_target->BeginDraw();
    g_target->SetTransform(D2D1_MATRIX_3X2_F{ 1, 0, 0, 1, 0, 0 });
    g_target->Clear(colour_of(bg));
    if (SUCCEEDED(g_target->CreateSolidColorBrush(colour_of(fg), &brush))) {
        const D2D1_MATRIX_3X2_F base = { (float)scale, 0, 0, (float)scale, 0, 0 };
        g_target->SetTransform(base);
        for (int i = 0; i < n; i++) {
            const pmd85_art *a = &art[i];
            D2D1_COLOR_F c;
            switch (a->op) {
            case PMD85_ART_RECT: {
                const float r = std::max(0.0f, std::min(a->r, std::min(a->w, a->h) / 2.0f));
                const D2D1_ROUNDED_RECT rr = { D2D1_RECT_F{ a->x, a->y, a->x + a->w, a->y + a->h }, r, r };
                if (colour(a->fill, fg, &c)) {
                    brush->SetColor(c);
                    g_target->FillRoundedRectangle(&rr, brush);
                }
                if (a->lw > 0 && colour(a->stroke, fg, &c)) {
                    brush->SetColor(c);
                    g_target->DrawRoundedRectangle(&rr, brush, a->lw, g_join);
                }
                break;
            }
            case PMD85_ART_CIRCLE: {
                const D2D1_ELLIPSE e = { D2D1_POINT_2F{ a->x, a->y }, a->w, a->w };
                if (colour(a->fill, fg, &c)) {
                    brush->SetColor(c);
                    g_target->FillEllipse(&e, brush);
                }
                if (a->lw > 0 && colour(a->stroke, fg, &c)) {
                    brush->SetColor(c);
                    g_target->DrawEllipse(&e, brush, a->lw, g_join);
                }
                break;
            }
            case PMD85_ART_POLY:
            case PMD85_ART_LINE: {
                if (!a->npts)
                    break;
                const bool closed = a->op == PMD85_ART_POLY;
                ID2D1PathGeometry *g = path(a, closed);
                if (!g)
                    break;
                if (closed && colour(a->fill, fg, &c)) {
                    brush->SetColor(c);
                    g_target->FillGeometry(g, brush);
                }
                if (a->lw > 0 && colour(a->stroke, fg, &c)) {
                    brush->SetColor(c);
                    g_target->DrawGeometry(g, brush, a->lw, closed ? g_join : g_line);
                }
                g->Release();
                break;
            }
            case PMD85_ART_TEXT:
                text(a, fg, base, brush);
                break;
            }
        }
        brush->Release();
    }
    if (g_target->EndDraw() == (HRESULT)D2DERR_RECREATE_TARGET)
        release(g_target);   /* made again on the next paint */
    return 0;
}
