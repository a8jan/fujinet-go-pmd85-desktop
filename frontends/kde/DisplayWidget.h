/*
 * The emulator display on the GPU: a QRhiWidget that keeps one texture the
 * size of the frame and draws one textured quad, only when the session has
 * published a new frame (see FrameFeed). Qt picks Vulkan, Metal, D3D or
 * OpenGL for it; scaling, aspect and filtering all happen on the GPU (the
 * sharp filter in shaders/display.frag). The frame size changes with the
 * model, and the texture is rebuilt to match.
 *
 * If no GPU device can be had it emits renderFailed() and the main window
 * swaps in the software SoftDisplayWidget.
 *
 * From fujinet-go-coco-desktop's frontends/kde.
 *
 * Copyright (C) 2026 Thomas Cherryhomes, FujiNet Go contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#pragma once

#include <QRhiWidget>
#include <memory>
#include <rhi/qrhi.h>
#include <vector>

#include "DisplayMouse.h"
#include "DisplayView.h"
#include "FrameFeed.h"
#include "pmd85session.h"

class DisplayWidget : public QRhiWidget, public DisplayView {
    Q_OBJECT
public:
    explicit DisplayWidget(pmd85session *session, QWidget *parent = nullptr);
    ~DisplayWidget() override;

    QWidget *widget() override { return this; }
    void setAspectMode(int mode) override;
    void setScaling(int scaling) override;

protected:
    void initialize(QRhiCommandBuffer *cb) override;
    void render(QRhiCommandBuffer *cb) override;
    void releaseResources() override;
    void keyPressEvent(QKeyEvent *event) override;
    void keyReleaseEvent(QKeyEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void leaveEvent(QEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void showEvent(QShowEvent *) override;
    void hideEvent(QHideEvent *) override;
    bool event(QEvent *e) override;
    bool eventFilter(QObject *watched, QEvent *e) override;
    /* Tab is a key like any other here (the PMD's C-D) */
    bool focusNextPrevChild(bool) override { return false; }

private:
    void onFrame();
    void updateActive();
    void updatePicture();
    void rebuildTexture(int w, int h);
    void rebuildBindings();

    pmd85session *m_session;
    FrameFeed *m_feed;
    DisplayMouse m_mouse;
    std::vector<uint32_t> m_frame;   /* XRGB8888 as the session writes it */
    uint64_t m_serial = 0;
    int m_fbW = 0;                   /* size of the newest frame */
    int m_fbH = 0;
    bool m_dirty = false;            /* m_frame holds a frame not yet uploaded */
    int m_aspectMode = Pmd85AspectTv43;
    int m_scaling = Pmd85ScalingSharp;
    bool m_linearApplied = false;

    QRhi *m_rhi = nullptr;
    std::unique_ptr<QRhiBuffer> m_ubuf;
    std::unique_ptr<QRhiTexture> m_tex;
    std::unique_ptr<QRhiSampler> m_nearest, m_linear;
    std::unique_ptr<QRhiShaderResourceBindings> m_srb;
    std::unique_ptr<QRhiGraphicsPipeline> m_pipeline;
    int m_texW = 0;
    int m_texH = 0;
};
