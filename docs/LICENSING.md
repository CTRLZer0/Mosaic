# Licensing & Provenance

Mosaic follows the principle *forward what already exists*: many dependencies are either Apple system components or existing open-source projects. Every component must have its provenance and license verified **before** it is introduced into the repository.

Matrix (keep this up to date; the `Status` column uses `verified` / `to-verify`):

| Component | Origin | License (SPDX) | Integration model | Status |
|---|---|---|---|---|
| Darwin / libSystem / ObjC runtime | Host iOS system (native forwarding) | Apple (system runtime) | runtime forwarding | verified |
| Foundation / CoreFoundation | Host iOS system + in-repo overlay | Apple (system runtime) | forwarding + project-owned overlay | verified |
| Metal / CoreGraphics / QuartzCore | Host iOS system | Apple (system runtime) | runtime forwarding | verified |
| ANGLE | https://github.com/google/angle | BSD-3-Clause (see `third_party/licenses/ANGLE-LICENSE`) | submodule `third_party/ANGLE`, pinned to `8076064` (main, 2026-08-22) | verified |
| MoltenVK | https://github.com/KhronosGroup/MoltenVK | Apache-2.0 (see `third_party/licenses/MoltenVK-LICENSE`) | submodule `third_party/MoltenVK`, pinned to `1484e7f` (main, 2026-08-22) | verified |
| StikJIT (StikDebug) | https://github.com/StikDebug/StikJIT | MPL-2.0 (see `third_party/licenses/StikJIT-LICENSE`) | submodule `third_party/StikJIT`, pinned to `acaa0af` (main, 2026-08-22); XCFramework generated through `scripts/build_stikjit.sh` and not committed (`third_party/staged/`) | verified* |
| Python tooling (`tools/*`) | developed in-repo | TBD (root placeholder) | in-repo source | verified |

\* The framework's MPL-2.0 license has been verified. Bundled components (jkcoxson's idevice FFI, `universal.js`, and `legacy.js`) retain their original licenses and must be documented individually before the first binary distribution.

Mosaic-owned source is licensed under **AGPL-3.0-only**; see the repository
root `LICENSE`. Third-party code keeps its original license and provenance.

## Rules

1. No code copied from Apple SDKs or obtained through reverse engineering may be added to `src/`.
2. Vendored dependencies must live exclusively under `third_party/`, be pinned to a specific revision, and include their complete license text under `third_party/licenses/`.
3. The top-level Mosaic license is AGPL-3.0-only; third-party components are never relicensed by inclusion.
4. New dependencies require an ADR when they introduce licensing constraints such as copyleft terms, patent grants, or non-assertion clauses.
