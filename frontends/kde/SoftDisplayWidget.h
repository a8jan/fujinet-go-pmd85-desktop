/*
 * The software display: the fallback for a machine with no usable GPU
 * device. A QWidget that scales with QPainter, fed by FrameFeed like the GPU
 * one.
 *
 * From fujinet-go-coco-desktop's frontends/kde.
 *
 * Copyright (C) 2026 Thomas Cherryhomes, FujiNet Go contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#pragma once

#include <QImage>
#include <QWidget>
#include <cstdint>
#include <vector>

#include "DisplayMouse.h"
#include "DisplayView.h"
#include "FrameFeed.h"
#include "pmd85session.h"

class SoftDisplayWidget : public QWidget, public DisplayView {
    Q_OBJECT
public:
    explicit SoftDisplayWidget(pmd85session *session, QWidget *parent = nullptr);
    ~SoftDisplayWidget() override;

    QWidget *widget() override { return this; }
    void setAspectMode(int mode) override;
    void setScaling(int scaling) override;

protected:
    void paintEvent(QPaintEvent *) override;
    void keyPressEvent(QKeyEvent *event) override;
    void keyReleaseEvent(QKeyEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void leaveEvent(QEvent *event) override;
    void showEvent(QShowEvent *) override;
    void hideEvent(QHideEvent *) override;
    bool event(QEvent *e) override;
    bool eventFilter(QObject *watched, QEvent *e) override;
    bool focusNextPrevChild(bool) override { return false; }

private:
    void onFrame();
    void updateActive();

    pmd85session *m_session;
    FrameFeed *m_feed;
    DisplayMouse m_mouse;
    std::vector<uint32_t> m_frame;   /* as copy_frame wrote it */
    QImage m_image;                  /* Format_RGB32, alpha forced on */
    QImage m_big;                    /* the sharp filter's whole-number blow-up */
    uint64_t m_serial = 0;
    int m_aspectMode = Pmd85AspectTv43;
    int m_scaling = Pmd85ScalingSharp;
};
