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
detaches the image in a `finally` path. On iOS, where Apple does not expose a
public DMG mounting API, the same boundary uses the dependency-free VFS
unpacker for UDIF containers with HFS+/HFSX or unencrypted APFS volumes. It
streams decoded files into a private staging directory, enforces output/path
limits and then returns the same validated `.app` bundles to the library.

Encrypted APFS and unsupported filesystem variants fail explicitly with a
diagnostic; they are not copied or executed as partially decoded bundles.

This boundary is intentional: the parser is isolated in `src/vfs`, while the
mobile host only coordinates staging, bundle discovery and normal library
validation. This keeps future filesystem backends out of the UI and import
model.
