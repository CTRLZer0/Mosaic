# Experimental Android runtime

Mosaic's Android work is intentionally isolated behind
`MOSAIC_ENABLE_EXPERIMENTAL_ANDROID`. The experiment must not alter the existing
Darwin/macOS application path until an Android package can be identified,
staged and rejected or launched deterministically.

## Why Android is viable

Modern Android applications commonly ship DEX bytecode plus optional native
`arm64-v8a` ELF shared objects. On ARM64 iPad hardware, native guest code does
not inherently require a different CPU ISA; the difficult boundary is the
Android userspace ABI and framework rather than instruction decoding.

That makes Android a useful second runtime family for Mosaic, while also
producing components that can later be reused by a Linux/ELF runtime.

## Architecture

The Android path is split into layers instead of application-specific shims:

1. **APK container** — bounded ZIP inspection, package structure, DEX/native
   library discovery and archive safety policy.
2. **Android metadata** — binary `AndroidManifest.xml`, resources and package
   identity/capability extraction.
3. **DEX runtime** — verifier plus interpreter first; optional AOT cache later.
   The design must not require JIT to launch an application.
4. **JNI/native loader** — ARM64 ELF loading, symbol resolution and a Bionic
   compatibility surface.
5. **Linux userspace ABI** — futex/epoll/filesystem/time/thread compatibility
   routed through Mosaic primitives where practical.
6. **Binder/services** — userspace Binder semantics and the minimum Android
   service graph required by applications.
7. **Graphics/input/media** — Android surfaces and input mapped to Mosaic's
   window/input stack, with accelerated rendering routed toward Metal.
8. **Framework APIs** — grow Android framework coverage by API semantics, not
   per-application patches.

Google Mobile Services, Play Integrity, Widevine and hardware-backed
attestation are explicitly outside the first runtime milestone.

## Current milestone

The first commit introduces `mosaic::android::inspectApk()`. It reads only the
ZIP central directory and therefore does not execute or extract untrusted APK
content. It currently:

- validates the single-disk ZIP boundary and central-directory bounds;
- rejects ZIP64, encrypted entries and unsafe archive paths until they have a
  deliberately implemented policy;
- discovers `AndroidManifest.xml`;
- discovers `classes.dex`, `classes2.dex`, ...;
- discovers native libraries under `lib/<abi>/*.so`;
- classifies `arm64-v8a`, `armeabi-v7a`, `x86` and `x86_64` payloads;
- performs checked aggregate size accounting.

This is deliberately smaller than an APK installer. A package must not enter
Mosaic's application library as runnable Android software until manifest
parsing and an Android-specific launch descriptor exist.

## Next milestones

### M1 — package identity

- read stored/deflated `AndroidManifest.xml` with bounded decompression;
- parse Android binary XML string/resource pools;
- expose package name, version, min/target SDK and application/activity entry;
- expose requested permissions as metadata only.

### M2 — DEX bring-up

- parse DEX headers/maps with strict offset validation;
- implement a small verifier and interpreter;
- run a headless Java-only test APK through a synthetic Android process
  context.

### M3 — JNI + ARM64 native code

- add Android ARM64 ELF inspection/loading;
- introduce the first Bionic/libdl/liblog compatibility calls;
- support a controlled NativeActivity/NDK smoke application.

### M4 — first visible Activity

- lifecycle (`Activity`, `Context`, `Looper`, `Handler`);
- basic resources/views;
- Mosaic window/input bridge;
- render and interact with a minimal Android Activity on iPadOS.

## Rules for this experiment

- No application-specific compatibility branches.
- No silent fallback to host/Darwin APIs when Android semantics differ.
- No unbounded archive/resource allocation from guest-controlled sizes.
- Unsupported features fail explicitly with a Mosaic status.
- Android execution remains opt-in until the compatibility surface is useful
  enough to avoid misleading users about APK support.
