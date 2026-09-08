/*
 * Mosaic — Qt QPA native input pump.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Consumes Mosaic's existing mmap input ring directly into Qt's window-system
 * interface. No NSEvent/AppKit translation participates in this path.
 */
#pragma once

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <memory>

#include <QtGui/QWindow>

// QPlatformWindow grab hooks. Qt popups and menus rely on these semantics;
// the native input pump routes events to the grab owner before normal hit testing.
void MosaicQtSetKeyboardGrabWindow(QWindow* window);
void MosaicQtSetMouseGrabWindow(QWindow* window);
void MosaicQtReleaseKeyboardGrab(QWindow* window);
void MosaicQtReleaseMouseGrab(QWindow* window);
void MosaicQtReleaseWindowGrabs(QWindow* window);

// Canonical QPA stacking queries. MosaicQtQPA owns top-level ordering, so the
// input pump must resolve targets from that same stack instead of Qt's
// topLevelWindows() container order (which is not a z-order contract).
QWindow* MosaicQtTopStackWindow();
QWindow* MosaicQtStackWindowAt(const QPointF& globalPosition);

class MosaicQtInputPump final {
public:
    MosaicQtInputPump();
    ~MosaicQtInputPump();

    MosaicQtInputPump(const MosaicQtInputPump&) = delete;
    MosaicQtInputPump& operator=(const MosaicQtInputPump&) = delete;

    void start();
    void stop();

private:
    struct Impl;
    std::shared_ptr<Impl> impl_;
};
