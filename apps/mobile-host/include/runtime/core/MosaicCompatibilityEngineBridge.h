/*
 * Mosaic — mobile CompatibilityEngine bridge.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * One process-wide compatibility intelligence state shared by analysis,
 * launch preparation and runtime evidence ingestion.
 */
#pragma once

#import <Foundation/Foundation.h>

#ifdef __cplusplus
#include <mosaic/compatibility/CompatibilityEngine.h>
#endif

NS_ASSUME_NONNULL_BEGIN

FOUNDATION_EXPORT void MOSAICCompatibilityEngineInitialize(void);
FOUNDATION_EXPORT BOOL MOSAICCompatibilityEngineIngestLogLine(NSString* line);
FOUNDATION_EXPORT void MOSAICCompatibilityEngineFlushKnowledge(void);
FOUNDATION_EXPORT void MOSAICCompatibilityEngineReloadSupportPacks(void);

/// Ordered, confidence-ranked missing dependency install names learned from
/// static analysis and previous runtime evidence. The preparation layer treats
/// these as hints only; every candidate is still resolved inside the guest VFS.
FOUNDATION_EXPORT NSArray<NSString*>* MOSAICCompatibilityEngineDependencyHotSet(
    NSString* bundlePath);

#ifdef __cplusplus
mosaic::core::Status MOSAICCompatibilityEngineAnalyze(
    NSString* bundlePath,
    mosaic::compatibility::CompatibilityEngineResult& out);

mosaic::compatibility::ShimRegistry MOSAICCompatibilityEngineRegistrySnapshot(void);
#endif

NS_ASSUME_NONNULL_END
