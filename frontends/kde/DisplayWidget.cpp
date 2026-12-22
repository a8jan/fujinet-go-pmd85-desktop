/*
 * DisplayWidget -- see DisplayWidget.h.
 *
 * A new frame arrives as a FrameFeed signal and is copied once, straight into
 * m_frame; render() uploads it to a texture exactly the frame's size. The PMD
 * runs at 50 Hz, which no desktop display does, so nothing here feeds the
 * session's vsync: it paces on the wall clock.
 *
 * Copyright (C) 2026 Thomas Cherryhomes, FujiNet Go contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "DisplayWidget.h"

#include "DisplayGeometry.h"
#include "KeyForward.h"

#include <QEvent>
#include <QFile>
#include <QMouseEvent>
#include <QVector4D>

static QShader loadShader(const char *path)
{
    QFile f(QString::fromLatin1(path));
    return f.open(QIODevice::ReadOnly) ? QShader::fromSerialized(f.readAll()) : QShader();
}

/* the uniform block: rect, sizes, mode (shaders/display.vert) */
static const int UBUF_SIZE = 48;

DisplayWidget::DisplayWidget(pmd85session *session, QWidget *parent)
    : QRhiWidget(parent), m_session(session), m_feed(new FrameFeed(session, this)),
      m_mouse(session, this),
      m_frame((size_t)PMD85SESSION_FB_MAX_WIDTH * PMD85SESSION_FB_MAX_HEIGHT, 0)
{
    setFocusPolicy(Qt::StrongFocus);
    setMinimumSize(PMD85SESSION_FB_MAX_WIDTH / 2, PMD85SESSION_FB_MAX_HEIGHT / 2);
    connect(m_feed, &FrameFeed::frameReady, this, &DisplayWidget::onFrame);
}

DisplayWidget::~DisplayWidget()
{
    m_feed->setActive(false);
}

void DisplayWidget::setAspectMode(int mode)
{
    m_aspectMode = mode;
    updatePicture();
    update();
}

void DisplayWidget::setScaling(int scaling)
{
    m_scaling = scaling;
    update();
}

/* ---- idle ------------------------------------------------------------------
 * A hidden or minimised window has nobody to draw for: the feed unregisters
 * from the session, so the GUI thread gets no wakeups at all until it is
 * shown again. The machine itself keeps running. */

void DisplayWidget::updateActive()
{
    QWidget *w = window();
    m_feed->setActive(isVisible() && w && !w->isMinimized());
}

void DisplayWidget::showEvent(QShowEvent *e)
{
    QRhiWidget::showEvent(e);
    if (window())
        window()->installEventFilter(this);
    updateActive();
}

void DisplayWidget::hideEvent(QHideEvent *e)
{
    QRhiWidget::hideEvent(e);
    if (window())
        window()->removeEventFilter(this);
    updateActive();
}

bool DisplayWidget::eventFilter(QObject *watched, QEvent *e)
{
    if (e->type() == QEvent::WindowStateChange || e->type() == QEvent::Show ||
        e->type() == QEvent::Hide)
        updateActive();
    return QRhiWidget::eventFilter(watched, e);
}

bool DisplayWidget::event(QEvent *e)
{
    if (pmdClaimShortcut(e))
        return true;
    if (e->type() == QEvent::WindowActivate)
        updateActive();
    return QRhiWidget::event(e);
}

void DisplayWidget::keyPressEvent(QKeyEvent *event) { pmdRouteKey(event, true); }
void DisplayWidget::keyReleaseEvent(QKeyEvent *event) { pmdRouteKey(event, false); }

/* ---- the Mouse 602 ----------------------------------------------------------- */

void DisplayWidget::updatePicture()
{
    m_mouse.setPicture(displayRect(QSizeF(size()), m_fbW, m_fbH, m_aspectMode), m_fbW, m_fbH);
}

void DisplayWidget::resizeEvent(QResizeEvent *event)
{
    QRhiWidget::resizeEvent(event);
    updatePicture();
}

void DisplayWidget::mouseMoveEvent(QMouseEvent *event) { m_mouse.move(event->position()); }
void DisplayWidget::mousePressEvent(QMouseEvent *event)
{
    setFocus();
    m_mouse.press(event);
}
void DisplayWidget::mouseReleaseEvent(QMouseEvent *event) { m_mouse.release(event); }
void DisplayWidget::leaveEvent(QEvent *event)
{
    QRhiWidget::leaveEvent(event);
    m_mouse.leave();
}

/* ---- frames ---------------------------------------------------------------- */

void DisplayWidget::onFrame()
{
    int w = 0, h = 0;
    /* straight into the frame buffer: one copy, and no alpha pass -- the
     * shader ignores the X byte */
    if (!pmd85session_copy_frame(m_session, m_frame.data(), &m_serial, &w, &h))
        return;
    if (w <= 0 || h <= 0)
        return;
    if (w != m_fbW || h != m_fbH) {
        m_fbW = w;
        m_fbH = h;
        updatePicture();
    }
    m_dirty = true;
    update();
}

/* ---- GPU ------------------------------------------------------------------- */

void DisplayWidget::releaseResources()
{
    m_pipeline.reset();
    m_srb.reset();
    m_linear.reset();
    m_nearest.reset();
    m_tex.reset();
    m_ubuf.reset();
    m_texW = m_texH = 0;
}

void DisplayWidget::rebuildTexture(int w, int h)
{
    m_tex.reset(m_rhi->newTexture(QRhiTexture::BGRA8, QSize(w, h)));
    m_tex->create();
    m_texW = w;
    m_texH = h;
    m_srb.reset();   /* it names the old texture */
    /* A new texture is empty. A still picture publishes nothing more, so
     * re-upload what the frame buffer already holds. */
    if (m_fbW > 0)
        m_dirty = true;
}

/* Sharp and smooth sample linearly (sharp's shader keeps the pixels whole);
 * nearest, and the integer scale, sample the nearest texel. */
static bool wantLinear(int aspect, int scaling)
{
    return aspect != Pmd85AspectInteger && scaling != Pmd85ScalingNearest;
}

void DisplayWidget::rebuildBindings()
{
    m_linearApplied = wantLinear(m_aspectMode, m_scaling);
    m_srb.reset(m_rhi->newShaderResourceBindings());
    m_srb->setBindings({
        QRhiShaderResourceBinding::uniformBuffer(
            0, QRhiShaderResourceBinding::VertexStage | QRhiShaderResourceBinding::FragmentStage,
            m_ubuf.get()),
        QRhiShaderResourceBinding::sampledTexture(1, QRhiShaderResourceBinding::FragmentStage,
                                                  m_tex.get(),
                                                  m_linearApplied ? m_linear.get() : m_nearest.get()),
    });
    m_srb->create();
}

void DisplayWidget::initialize(QRhiCommandBuffer *)
{
    if (m_rhi != rhi()) {
        releaseResources();
        m_rhi = rhi();
    }
    if (m_pipeline)
        return;

    m_ubuf.reset(m_rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, UBUF_SIZE));
    m_ubuf->create();
    m_nearest.reset(m_rhi->newSampler(QRhiSampler::Nearest, QRhiSampler::Nearest,
                                      QRhiSampler::None, QRhiSampler::ClampToEdge,
                                      QRhiSampler::ClampToEdge));
    m_nearest->create();
    m_linear.reset(m_rhi->newSampler(QRhiSampler::Linear, QRhiSampler::Linear,
                                     QRhiSampler::None, QRhiSampler::ClampToEdge,
                                     QRhiSampler::ClampToEdge));
    m_linear->create();
    if (!m_tex)
        rebuildTexture(m_fbW > 0 ? m_fbW : 288, m_fbH > 0 ? m_fbH : 256);
    rebuildBindings();

    m_pipeline.reset(m_rhi->newGraphicsPipeline());
    m_pipeline->setTopology(QRhiGraphicsPipeline::TriangleStrip);
    m_pipeline->setShaderStages({
        { QRhiShaderStage::Vertex, loadShader(":/shaders/display.vert.qsb") },
        { QRhiShaderStage::Fragment, loadShader(":/shaders/display.frag.qsb") },
    });
    m_pipeline->setVertexInputLayout({});
    m_pipeline->setShaderResourceBindings(m_srb.get());
    m_pipeline->setRenderPassDescriptor(renderTarget()->renderPassDescriptor());
    if (!m_pipeline->create()) {
        m_pipeline.reset();
        emit renderFailed();
    }
}

void DisplayWidget::render(QRhiCommandBuffer *cb)
{
    if (!m_pipeline)
        return;
    QRhiResourceUpdateBatch *u = m_rhi->nextResourceUpdateBatch();

    /* A model change alters the frame's size: the texture is exactly the
     * frame's size so the sampler never blends in a stale row or column. */
    bool rebind = false;
    if (m_fbW > 0 && (m_fbW != m_texW || m_fbH != m_texH)) {
        rebuildTexture(m_fbW, m_fbH);
        rebind = true;
    }
    if (wantLinear(m_aspectMode, m_scaling) != m_linearApplied)
        rebind = true;
    if (rebind || !m_srb)
        rebuildBindings();

    if (m_dirty && m_fbW > 0) {
        QRhiTextureSubresourceUploadDescription sub;
        const qsizetype bytes = (qsizetype)m_fbW * m_fbH * 4;
        sub.setData(QByteArray::fromRawData(reinterpret_cast<const char *>(m_frame.data()), bytes));
        sub.setDataStride(m_fbW * 4);
        sub.setSourceSize(QSize(m_fbW, m_fbH));
        u->uploadTexture(m_tex.get(), QRhiTextureUploadDescription({ QRhiTextureUploadEntry(0, 0, sub) }));
        m_dirty = false;
    }

    const QSize px = renderTarget()->pixelSize();
    const QRectF r = displayRect(QSizeF(px), m_texW, m_texH, m_aspectMode);

    /* pixel rect -> clip space (y up), then through the backend's correction
     * so Vulkan's flipped y comes out the right way up */
    auto clip = [&](double x, double y) {
        return m_rhi->clipSpaceCorrMatrix() *
               QVector4D(float(x / px.width() * 2.0 - 1.0), float(1.0 - y / px.height() * 2.0), 0.f, 1.f);
    };
    const QVector4D tl = clip(r.left(), r.top());
    const QVector4D br = clip(r.right(), r.bottom());
    const bool sharp = m_aspectMode != Pmd85AspectInteger && m_scaling == Pmd85ScalingSharp;
    const float params[12] = {
        tl.x(), tl.y(), br.x(), br.y(),
        float(m_texW), float(m_texH), float(r.width()), float(r.height()),
        sharp ? 1.f : 0.f, 0.f, 0.f, 0.f,
    };
    u->updateDynamicBuffer(m_ubuf.get(), 0, sizeof params, params);

    cb->beginPass(renderTarget(), Qt::black, { 1.0f, 0 }, u);
    cb->setGraphicsPipeline(m_pipeline.get());
    cb->setViewport(QRhiViewport(0, 0, px.width(), px.height()));
    cb->setShaderResources(m_srb.get());
    cb->draw(4);
    cb->endPass();
}
