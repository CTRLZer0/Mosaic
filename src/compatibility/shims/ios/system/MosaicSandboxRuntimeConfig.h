/*
 * Mosaic — immutable runtime sandbox configuration.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#ifndef MOSAIC_SANDBOX_RUNTIME_CONFIG_H
#define MOSAIC_SANDBOX_RUNTIME_CONFIG_H

#ifdef __cplusplus
extern "C" {
#endif

/// Snapshots security-sensitive environment values exactly once, before guest
/// constructors or entry points execute. Later guest setenv/environ mutations
/// cannot alter the sandbox authority derived from these values.
int mosaicSandboxFreezeEnvironment(void);

/// Returns the frozen value for a security-sensitive key. Before the explicit
/// freeze, trusted runner setup may still observe the process environment.
const char* mosaicSandboxConfigValue(const char* key);

int mosaicSandboxEnvironmentFrozen(void);

#ifdef __cplusplus
}
#endif

#endif  // MOSAIC_SANDBOX_RUNTIME_CONFIG_H
