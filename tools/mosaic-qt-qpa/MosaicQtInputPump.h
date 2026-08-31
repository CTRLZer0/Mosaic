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
