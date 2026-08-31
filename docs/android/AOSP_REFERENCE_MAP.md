# AOSP reference map for Mosaic Android

Mosaic's Android runtime uses Android Open Source Project (AOSP) as the authoritative behavioral and structural reference for Android runtime semantics.

This file intentionally records **what to learn/reuse**, not copied implementations. Where AOSP code is incorporated directly later, preserve the original copyright/license notices and record the exact upstream revision.

## Runtime / DEX interpreter

Primary AOSP areas:

- `platform/art/runtime/interpreter/`
- `platform/art/libdexfile/dex/`
- `platform/art/runtime/shadow_frame*`

Important concepts to preserve:

- DEX PC measured in 16-bit code units;
- register-based execution model;
- one register frame per interpreted method;
- separate result register for invoke/move-result semantics;
- exact instruction-format decoding rather than variable host instruction assumptions;
- exception delivery at the DEX semantic boundary;
- native/JNI invocation as an explicit transition out of interpreted code;
- switch interpreter as the baseline correctness engine.

Mosaic mapping:

- `DexInstructionDecoder`
- `DexFrame`
- `DexInterpreter`
- `AndroidObjectRuntime`
- `AndroidNativeBridge`

Do not port ART's GC, JIT, compiler, Linux thread runtime or complete VM. Mosaic needs the DEX execution semantics, not an ART process image.

## Application bootstrap and lifecycle

Primary AOSP areas:

- `frameworks/base/core/java/android/app/ActivityThread.java`
- `frameworks/base/core/java/android/app/Activity.java`
- `frameworks/base/core/java/android/app/servertransaction/`
- Activity/task manager service code under `frameworks/base/services/`

Important concepts:

- bind application before component launch;
- create application/context/resources before first Activity;
- instantiate the target Activity through the class loader;
- attach Activity to its context/window/runtime state;
- deliver lifecycle transitions in Android order;
- lifecycle is driven by runtime transactions rather than UIKit callbacks directly.

Mosaic mapping:

- `AndroidApplicationRuntime`
- `AndroidActivityRecord`
- `AndroidLifecycleTransaction`
- `AndroidActivityService`
- Apple scene/window callbacks feed lifecycle decisions, but never become the public Android lifecycle contract themselves.

## Message loop

Primary AOSP areas:

- `frameworks/base/core/java/android/os/Looper.java`
- `frameworks/base/core/java/android/os/MessageQueue.java`
- `frameworks/base/core/java/android/os/Handler.java`
- native `libutils/Looper.cpp`

Important concepts:

- one Looper bound to a thread;
- ordered MessageQueue;
- delayed messages based on monotonic time;
- wakeup when earlier work is inserted;
- Handler dispatches Runnable/Message onto the owning Looper.

Mosaic mapping:

- `AndroidLooper`
- `AndroidMessageQueue`
- `AndroidHandlerRuntime`
- Apple backend can use GCD/CFRunLoop/kqueue primitives internally while preserving Android ordering/timing semantics.

## Binder / Parcel / services

Primary AOSP areas:

- `frameworks/native/libs/binder/`
- `frameworks/base/core/java/android/os/Binder.java`
- `frameworks/base/core/java/android/os/Parcel.java`
- service manager interfaces

Important concepts:

- Binder object identity/handles;
- synchronous and one-way transactions;
- Parcel wire semantics;
- caller identity;
- death recipients;
- service lookup by stable name;
- thread/process implementation is separable from the semantic IPC contract.

Mosaic mapping:

- `AndroidBinderObject`
- `AndroidBinderHandleTable`
- `AndroidParcel`
- `AndroidServiceManager`
- `AndroidBinderDispatcher`

Mosaic should implement Binder semantics in userspace. It does not require `/dev/binder` or Linux binder-driver compatibility for interpreted Android services living inside the Mosaic runtime.

## Package manager and intent resolution

Primary AOSP areas:

- `frameworks/base/services/core/java/com/android/server/pm/`
- `frameworks/base/core/java/android/content/pm/`
- package parsing/resolution code

Important concepts:

- installed package state distinct from APK file state;
- component registry;
- intent-filter matching;
- permissions and exported-component visibility;
- package/application/activity metadata queries;
- shared-library and feature declarations.

Mosaic mapping:

- `AndroidPackageRegistry`
- `AndroidIntentResolver`
- `AndroidPermissionService`
- current APK/manifest parser becomes the package-ingestion frontend rather than the complete PackageManager.

## Resources

Primary AOSP areas:

- `frameworks/base/libs/androidfw/`
- `frameworks/base/core/java/android/content/res/`

Important concepts:

- compiled resource table identifiers;
- configurations and qualifiers;
- AssetManager lookup;
- theme/style resolution;
- resource references remain Android resource IDs even when the renderer is native Apple.

Mosaic mapping:

- `AndroidResourceTable`
- `AndroidAssetManager`
- `AndroidResources`

## Native ABI / Bionic

Primary AOSP area:

- `platform/bionic/`

Use Bionic as a definition of the ABI and behavior expected by Android native libraries. Do not treat it as a requirement to boot a Linux userspace.

Classify dependencies into:

1. direct Darwin equivalents (`memcpy`, pthreads, clocks, sockets, etc.);
2. semantic adapters (`futex`, properties, Android logging, asset/window APIs);
3. Linux-only behavior that needs an Android runtime service;
4. unsupported kernel/device interfaces.

Mosaic mapping:

- `AndroidNativeBridge`
- `AndroidLibcBackend`
- `AndroidSynchronizationBackend`
- `AndroidPropertyService`

The existing ARM64 ELF inspector should drive dependency planning before a `.so` is admitted.

## Graphics / surfaces

Primary AOSP areas:

- `frameworks/native/services/surfaceflinger/`
- `frameworks/native/libs/gui/`
- `frameworks/native/libs/ui/`
- `frameworks/base/libs/hwui/`

Preserve Android concepts such as Surface, BufferQueue, layer transactions, frame scheduling and fences at the semantic level. Replace HWC/gralloc/display-driver dependencies with Mosaic-owned Apple implementations.

Mosaic mapping:

- `AndroidSurface`
- `AndroidBufferQueue`
- `AndroidLayerTransaction`
- `AppleMetalSurfaceBackend`
- `AppleCoreAnimationCompositionBackend`

## System services before GMS

AOSP services are the intermediate milestone between "an Activity runs" and "Google Play services can run".

Prioritize:

- activity/task lifecycle;
- package manager;
- window/display;
- connectivity;
- clipboard;
- notification;
- audio/media;
- sensors;
- location abstraction;
- account/credential primitives needed by later service packages.

The service implementation can reuse AOSP algorithms/data contracts when licensing permits, while Linux/HAL/device dependencies terminate at `AndroidPlatformBackend`.

## GMS boundary

Google Mobile Services / Google Play services are not part of AOSP. Do not assume their source or redistribution rights from AOSP openness.

When Tier-0 and Tier-1 are working, Mosaic can experimentally load user-supplied service packages obtained legitimately by the user, but the core runtime must not depend on proprietary firmware extraction or redistributed proprietary Google packages.

## Licensing rule

AOSP is predominantly Apache-2.0 in userspace, with exceptions. Never assume a whole repository has one license: inspect the specific file/module before copying code.

For Mosaic:

- behavioral study and independent implementation: record upstream references;
- direct source reuse: preserve AOSP notices and license headers;
- record upstream repository + revision in the Mosaic file header or adjacent NOTICE/reference manifest;
- do not copy GPL kernel code into a userspace module merely because it is part of Android;
- keep proprietary Google components outside the source tree unless redistribution rights are clear.

## Immediate implementation sequence

1. DEX code-item parser.
2. Instruction decoder generated from a declarative opcode/format table.
3. Register frame and result-register model.
4. Interpreter for constants, moves, arithmetic, branches and returns.
5. Object/class model and field access.
6. invoke-* and exception dispatch.
7. native/JNI transition to `AndroidPlatformBackend`.
8. main Looper + Handler.
9. Activity bootstrap/lifecycle.
10. resource table + first View rendering.
