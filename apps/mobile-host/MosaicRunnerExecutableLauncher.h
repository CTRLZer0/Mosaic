/*
 * Mosaic — isolated native CLI launcher factory.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Creates the iOS runner-backed ExecutableLauncher used by the system
 *         terminal for PATH-resolved arm64 Mach-O commands.
 * Changelog:
 * - 2026-08-29: initial generation-bound native CLI launcher factory.
 */
#pragma once

#include <memory>

namespace mosaic::process {
class ExecutableLauncher;
}

std::shared_ptr<mosaic::process::ExecutableLauncher>
MOSAICCreateRunnerExecutableLauncher();
