# Licensing & Provenance

Mosaic follows the principle *forward what already exists*: many dependencies are either Apple system components or existing open-source projects. Every component must have its provenance and license verified **before** it is introduced into the repository.

Matrix (keep this up to date; the `Status` column uses `verified` / `to-verify`):

| Component | Origin | License (SPDX) | Integration model | Status |
|---|---|---|---|---|
| Darwin / libSystem / ObjC runtime | Host iOS system (native forwarding) | Apple (system runtime) | runtime forwarding | verified |
| Foundation / CoreFoundation | Host iOS system + in-repo overlay | Apple (system runtime) | forwarding + project-owned overlay | verified |
| Metal / CoreGraphics / QuartzCore | Host iOS system | Apple (system runtime) | runtime forwarding | verified |
| iXsystems / jceel `libxpc` Mach transport | https://github.com/jceel/libxpc | BSD-2-Clause (see `third_party/licenses/libxpc-BSD-2-Clause`) | small adapted transport excerpt in `src/xpc/src/MachTransport.cpp`, pinned reference `c70dc7d15ae429ae62522e7566aa25772a09b0aa`; native Apple libxpc remains the XPC object/message engine | verified |
| PureDarwin/XPC | https://github.com/PureDarwin/XPC | BSD-2-Clause portions | architecture/endpoint reference only; no PureDarwin runtime vendored | verified |
| Apple launchd / libbootstrap | https://github.com/apple-oss-distributions/launchd | Apache-2.0 portions + host system API | bootstrap ABI/return-code reference and native SDK API use; no launchd source vendored | verified |
| FreeBSD openlaunchd | https://github.com/freebsd/openlaunchd | Apache-2.0 | independent bootstrap namespace reference only; daemon not embedded | verified |
| qpagbm | https://github.com/uwerat/qpagbm | BSD-3-Clause (see `third_party/licenses/qpagbm-LICENSE`) | architecture/QPA implementation reference for `tools/mosaic-qt-qpa`; no qpagbm source vendored | verified |
| ANGLE | https://github.com/google/angle | BSD-3-Clause (see `third_party/licenses/ANGLE-LICENSE`) | submodule `third_party/ANGLE`, pinned to `8076064` (main, 2026-08-22) | verified |
| MoltenVK | https://github.com/KhronosGroup/MoltenVK | Apache-2.0 (see `third_party/licenses/MoltenVK-LICENSE`) | submodule `third_party/MoltenVK`, pinned to `1484e7f` (main, 2026-08-22) | verified |
| StikJIT (StikDebug) | https://github.com/StikDebug/StikJIT | MPL-2.0 (see `third_party/licenses/StikJIT-LICENSE`) | submodule `third_party/StikJIT`, pinned to `3623e72` (main, 2026-08-25); XCFramework generated through `scripts/build_stikjit.sh` and not committed (`third_party/staged/`) | verified* |
| SwiftTerm | https://github.com/migueldeicaza/SwiftTerm | MIT (see `third_party/licenses/SwiftTerm-LICENSE`) | submodule `third_party/SwiftTerm`, pinned to `11f173c91ff6dff7c8365798ac7d8e79a9e5e810`; terminal emulation/rendering frontend integrated through Mosaic-owned adapters while PTY/process transport remains Mosaic-owned | verified |
| Python tooling (`tools/*`) | developed in-repo | AGPL-3.0-only | in-repo source | verified |

\* The framework's MPL-2.0 license has been verified. Bundled components (jkcoxson's idevice FFI, `universal.js`, and `legacy.js`) retain their original licenses and must be documented individually before the first binary distribution.

## Mosaic-owned code

Mosaic-owned Community source is licensed under **AGPL-3.0-only**; see the repository root `LICENSE`.

Where an authorized Licensor owns or controls the necessary rights, the same Mosaic-owned material may also be offered under a separate commercial, enterprise, evaluation, or Private Preview license. The proprietary grant applies only to the code covered by that Licensor's rights and never overrides the independent license of third-party material.

See `docs/DUAL_LICENSING.md`, `LICENSE-COMMERCIAL.md`, and `LICENSE-PRIVATE-PREVIEW.md` for the project model.

## Third-party software

Third-party code keeps its original license and provenance regardless of Mosaic distribution channel. Commercial and Private Preview builds must preserve the same upstream notices required for the components actually shipped.

`THIRD_PARTY_NOTICES.md` is the distribution-facing index. Component-specific license text belongs under `third_party/licenses/` when required.

## Rules

1. No code copied from Apple SDK implementation source or obtained from confidential/proprietary source material may be added to `src/`.
2. Vendored source trees must live under `third_party/`, be pinned to a specific revision, and include their complete license text under `third_party/licenses/`. A small adapted excerpt may live beside the subsystem that integrates it only when the original copyright/license header is retained in that file, the exact upstream revision/path is recorded in this matrix, and the complete upstream license is stored under `third_party/licenses/`.
3. Mosaic-owned Community source is AGPL-3.0-only. Separate commercial/private licenses may be granted only by a rights holder with authority to do so. Third-party components and adapted excerpts are never made proprietary merely by inclusion.
4. A file containing adapted third-party source must retain every notice required by the upstream license and must carry a prominent modification notice when the upstream license requires one.
5. New dependencies require an ADR when they introduce licensing constraints such as copyleft terms, patent grants, non-assertion clauses, unusual redistribution obligations, or source-availability requirements.
6. External contributions require sufficient relicensing rights for the project's dual-licensing model. See `CONTRIBUTING.md` and `docs/legal/CONTRIBUTOR_LICENSE_AGREEMENT.md`.
7. Before any external binary distribution, audit the exact build dependency set against this matrix and package all required license/NOTICE material.

## Adding adapted permissive code

When a subsystem directly incorporates or heavily adapts third-party permissively licensed source, record:

- upstream repository;
- exact commit or release;
- original file path(s);
- SPDX license identifier;
- whether source is vendored, adapted, or used only as an architecture/reference source;
- files in Mosaic containing the adaptation;
- required attribution/NOTICE material; and
- a short description of Mosaic's modifications.

Do not add a third-party project to this matrix as "incorporated" until code from it is actually present. Reference-only research should be identified as such.