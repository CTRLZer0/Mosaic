/*
 * Mosaic — virtual command runtime C bridge.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: C ABI consumed by the libSystem compatibility facade.
 * Changelog:
 * - 2026-08-29: expose thread-local session broker for spawn/exec interposition.
 * - 2026-08-27: initial system/popen/pclose bridge.
 */
#pragma once

#include <stdio.h>

struct MosaicCommandBrokerV1;
struct MosaicBrokerRequest;

#ifdef __cplusplus
extern "C" {
#endif

int mosaic_command_system(const char* command);
FILE* mosaic_command_popen(const char* command, const char* mode);
int mosaic_command_pclose(FILE* stream);

/// Publishes the active UserlandSession command broker only on the current
/// thread. Returns the previous broker so provider scopes can restore it.
const struct MosaicCommandBrokerV1* mosaic_command_broker_set_current(
    const struct MosaicCommandBrokerV1* broker);
const struct MosaicCommandBrokerV1* mosaic_command_broker_current(void);

/// Runs one argv-style child request through the current session broker.
/// Returns -1 with errno=ENOSYS when no generation/session broker is active.
int mosaic_command_broker_run_current(const struct MosaicBrokerRequest* request);

#ifdef __cplusplus
}
#endif
