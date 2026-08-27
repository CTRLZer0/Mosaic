<!--
  Mosaic — modular compatibility and disk-image import.
  Copyright (C) 2026 Mosaic contributors.
  License: GNU Affero General Public License v3.0
  SPDX-License-Identifier: AGPL-3.0-only
  Module: architecture decision record.
  Changelog: 2026-08-27 — document shared shim and DMG boundaries.
-->

# ADR 0008: modular compatibility backends and DMG import

## Decision

Compatibility code belongs under `src/compatibility`. iOS shim sources are
organized by SDK category, while `ShimRegistry` records the simulated SDK,
category, runtime install name and implementation state. Native forwarding and
Mosaic-owned implementations are distinct from compatibility fallbacks.

Application imports use a format-specific backend. ZIP extraction remains a
pure Foundation/zlib path; DMG extraction is isolated behind
`MOSAICDiskImage` and returns validated `.app` bundles to the existing library
import path, so copying, indexing and lifecycle metadata stay shared.

## Platform boundary

On macOS, the DMG backend mounts read-only through the system `hdiutil`
utility, copies valid application bundles to a private staging directory and
detaches the image in a `finally` path. On iOS, Apple does not expose a public
DMG mounting API. The iOS adapter therefore fails explicitly without copying
or executing the input; a future pure UDIF plus HFS+/APFS reader can be added
behind the same boundary without changing the library or UI.

This boundary is intentional: it avoids shipping a partial filesystem parser
that could silently install corrupt or unsafe application bundles.
