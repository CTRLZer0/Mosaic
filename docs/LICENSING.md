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
| unidbg iOS ARM32 runtime | https://github.com/zhkl0228/unidbg | Apache-2.0 (see `third_party/licenses/unidbg-Apache-2.0`) | selected ARMv7 Mach-O loading, Darwin32 syscall-number/calling-convention and ABI behavior adapted into `src/loader/MachO32Inspector.cpp` and `src/legacy32/`; rewritten around Mosaic's C++ loader, VFS, guest memory and lifecycle; pinned reference `3d95b6b7a4032c15d40c251db3e031e6e3cf4c3f` | verified |
| ANGLE | https://github.com/google/angle | BSD-3-Clause (see `third_party/licenses/ANGLE-LICENSE`) | submodule `third_party/ANGLE`, pinned to `8076064` (main, 2026-08-22) | verified |
| MoltenVK | https://github.com/KhronosGroup/MoltenVK | Apache-2.0 (see `third_party/licenses/MoltenVK-LICENSE`) | submodule `third_party/MoltenVK`, pinned to `1484e7f` (main, 2026-08-22) | verified |
| StikJIT (StikDebug) | https://github.com/StikDebug/StikJIT | MPL-2.0 (see `third_party/licenses/StikJIT-LICENSE`) | submodule `third_party/StikJIT`, pinned to `acaa0af` (main, 2026-08-22); XCFramework generated through `scripts/build_stikjit.sh` and not committed (`third_party/staged/`) | verified* |
| Python tooling (`tools/*`) | developed in-repo | AGPL-3.0-only | in-repo source | verified |

\* The framework's MPL-2.0 license has been verified. Bundled components (jkcoxson's idevice FFI, `universal.js`, and `legacy.js`) retain their original licenses and must be documented individually before the first binary distribution.

Mosaic-owned source is licensed under **AGPL-3.0-only**; see the repository
root `LICENSE`. Third-party code keeps its original license and provenance.

## Rules

1. No code copied from Apple SDKs or obtained through reverse engineering may be added to `src/`.
2. Vendored source trees must live under `third_party/`, be pinned to a specific revision, and include their complete license text under `third_party/licenses/`. A small adapted excerpt may live beside the subsystem that integrates it only when the original copyright/license header is retained in that file, the exact upstream revision/path is recorded in this matrix, and the complete upstream license is stored under `third_party/licenses/`.
3. The top-level Mosaic license is AGPL-3.0-only; third-party components and adapted excerpts are never relicensed by inclusion.
4. New dependencies require an ADR when they introduce licensing constraints such as copyleft terms, patent grants, or non-assertion clauses.
