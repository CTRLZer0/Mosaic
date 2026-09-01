/*
 * Mosaic — installed native executable launcher.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: Factory for generation-isolated execution of VFS-installed Mach-O CLIs.
 */
#pragma once

#ifdef __cplusplus
#include <memory>

namespace mosaic::process { class ExecutableLauncher; }

std::shared_ptr<mosaic::process::ExecutableLauncher>
MOSAICCreateInstalledExecutableLauncher();
#endif
