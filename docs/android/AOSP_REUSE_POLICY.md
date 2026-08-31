# AOSP source reuse policy for Mosaic Android

Status: experimental Android runtime policy

Mosaic may directly reuse and adapt Android Open Source Project source code when the exact upstream file/module license permits it. AOSP does not use a single license across the entire tree, so every imported source must be audited at file/module granularity before it enters the repository.

## Project licensing model

Mosaic remains distributed under AGPL-3.0 for Mosaic-owned source.

Directly imported AOSP files do **not** have their upstream license header replaced with the Mosaic AGPL header. Instead:

1. preserve the original copyright and license header;
2. preserve any applicable upstream NOTICE attribution;
3. add a clear Mosaic modification notice with the date and purpose of the adaptation;
4. record the exact upstream repository and revision;
5. keep the imported/adapted file under its original upstream license unless a legal review establishes a different treatment is appropriate;
6. include all required third-party license/NOTICE material in Mosaic distributions.

This avoids obscuring provenance and keeps third-party obligations reviewable.

## Verified high-value AOSP areas

### ART interpreter

Repository: `platform/art`

The ART package declares Apache-2.0 and BSD license kinds. The switch interpreter source/header and ShadowFrame sources inspected for this experiment carry Apache-2.0 headers.

Candidate reuse:

- instruction dispatch organization;
- DEX opcode semantics;
- ShadowFrame/register access design;
- exception dispatch algorithms;
- invoke/result-register behavior;
- selected helpers that do not drag in ART GC/JIT/threading infrastructure.

Do not blindly import the whole ART runtime. The production ART switch interpreter depends heavily on ArtMethod, Thread, GC object references, locks, instrumentation, class linking, JIT state and other Android runtime internals. Mosaic should adapt the reusable interpreter semantics around its own lightweight runtime interfaces.

### libdexfile

Repository: `platform/art/libdexfile`

The inspected libdexfile sources are Apache-2.0 and the parent ART license declaration also includes BSD material.

Strong reuse candidate. Prefer adapting upstream DEX parsing/verifying components over maintaining a parallel Mosaic-only DEX parser where practical.

Candidate reuse:

- DEX structures/types;
- instruction decoder and opcode/format tables;
- code-item accessors;
- standard DEX verification;
- descriptor/type helpers;
- class/method/field accessors;
- LEB128 and related format helpers where license/dependency review permits.

CompactDex and DEX container support should come from the same upstream family rather than being independently reverse engineered.

### Android framework

Repository: `platform/frameworks/base`

Large parts of the framework inspected for this experiment use Apache-2.0, including ActivityThread and Looper. Individual modules must still be checked before reuse.

Preferred strategy:

- execute/adapt actual AOSP Java framework implementation where practical;
- keep Android public behavior and lifecycle logic close to upstream;
- redirect native methods, system-service calls, HAL/device boundaries and Linux-specific operations into Mosaic's semantic runtime / Apple platform backend.

This is preferable to reimplementing every `android.*` class in C++.

### Binder

Repository: `platform/frameworks/native/libs/binder`

Inspected libbinder sources carry Apache-2.0.

Reuse/adaptation target:

- Parcel semantics;
- Binder object/handle concepts;
- transaction constants and interfaces;
- AIDL-facing behavior;
- service-manager abstractions.

Do not require the Linux Binder kernel driver. Mosaic can retain Android Binder semantics while replacing ProcessState/driver transport with an in-process or Mosaic IPC transport.

### Bionic

Repository: `platform/bionic`

Bionic is mixed-license. The libc package currently declares Apache-2.0, BSD, ISC, MIT and additional legacy/permissive notices.

Treat Bionic as a per-file audit zone. Do not vendor whole directories under one assumed license.

Reuse/adaptation target:

- ABI constants/types where appropriate;
- selected libc algorithms/helpers;
- Android-specific libc behavior that has no Darwin equivalent;
- dynamic-linker behavior required by Android ELF objects, after dependency/license review.

Prefer native Darwin libc/pthread/socket primitives behind the Mosaic backend when they already provide the needed semantics.

### libcore / Java core library

Repository: `platform/libcore`

This tree is explicitly mixed-license and includes Apache-2.0, BSD, MIT, OpenSSL, Unicode/W3C material and `GPL-2.0-with-classpath-exception` OpenJDK-derived code.

Do not vendor libcore wholesale. Build a file-level manifest for any subset used by the Mosaic boot class path. OpenJDK/Classpath Exception components need their exact notices and source obligations preserved.

## Components not covered by AOSP openness

Google Mobile Services and Google Play services are not AOSP. AOSP licensing cannot be used as authority to copy or redistribute proprietary Google service packages.

The Android runtime must therefore reach its first milestones without GMS. Later GMS experiments should treat legitimately obtained user-supplied packages separately from Mosaic-distributed AOSP components.

## Kernel code

Android's Linux kernel is GPLv2 territory and must not be treated like Apache-licensed Android userspace.

Mosaic does not need to port the Android kernel for the planned architecture. Kernel-driver behavior (Binder driver, futex details, device/HAL interfaces, etc.) should terminate at Mosaic semantic backends or be independently implemented against public interfaces unless a specific compatible reuse path is established.

## Import layout

Recommended repository layout:

```text
third_party/aosp/
  README.md
  NOTICE
  manifest.json
  art/
    libdexfile/
    interpreter/
  frameworks/
    base/
    native/binder/
```

`manifest.json` should record for every imported file:

- upstream repository;
- upstream revision SHA/tag;
- upstream path;
- detected SPDX/license family;
- local path;
- whether modified;
- Mosaic adaptation notes.

## Adaptation rule

Prefer this order:

1. reuse upstream source unchanged when it is portable and dependency-light;
2. adapt upstream source while preserving its semantic structure;
3. isolate Android/Linux dependencies behind a Mosaic interface;
4. replace only the platform-specific boundary with the Apple backend;
5. independently reimplement only where upstream code is too coupled, incompatible, or license-inappropriate.

The goal is not to fork all of Android. The goal is to preserve as much upstream Android behavior as possible and replace the OS/hardware substrate underneath it.

## Immediate technical consequence

The experimental hand-written DEX interpreter in PR #31 should be treated as a bootstrap/contract test, not the long-term opcode implementation.

Next step:

- import/adapt the smallest dependency-clean subset of AOSP `libdexfile` for instruction decoding and DEX structures;
- compare or replace Mosaic's duplicated opcode handling with the upstream semantics;
- adapt the ART switch-interpreter organization around `MosaicDexFrame` / `AndroidRuntimeBackend` rather than `art::Thread`, GC and JIT state;
- add provenance/license checks to CI so a third-party AOSP file cannot enter without an upstream revision and license record.
