# ADR 0010 — Application lifecycle, persistent containers, workspaces, and Home Screen shortcuts

**Status:** Accepted  
**Date:** 2026-08-28

## Context

Mosaic can already launch controlled guest applications and owns a frontend-independent
`WindowServer`, but the mobile frontend still treats execution primarily as one foreground
operation. Expanding compatibility requires a single application model that can support:

- multiple applications and multiple guest windows at the same time;
- safe suspend/resume and resource pressure handling;
- cold hibernation without pretending arbitrary native process memory is serializable;
- graceful termination before forced teardown;
- persistent, private per-application files independent of ephemeral runner slots;
- stable launch identities that can be represented by iPadOS Home Screen shortcuts.

The window-management direction is conceptually inspired by Nyxian by emexlab. Mosaic does
not copy or adapt Nyxian source code: the implementation is independently designed around
Mosaic's own WindowServer, runtime, runner-slot and compatibility abstractions.

## Decision

### 1. Application identity is stable and container-first

Every imported application receives a stable `appKey`. Persistent guest data lives below a
versioned application container selected by the host:

```text
<storage>/<appKey>/v1/
├── Data/
│   ├── Desktop/
│   ├── Documents/
│   ├── Downloads/
│   └── Library/
│       ├── Application Support/
│       └── Preferences/
├── Cache/
├── Temporary/
├── State/
└── Snapshots/
```

`Data`, `Cache`, and `Temporary` are deliberately disjoint physical roots so they can be
expressed directly through `SandboxPolicy` without weakening its root-separation invariant.
The guest continues to see normal macOS-style virtual paths such as
`/Users/mosaic/Documents`, `/Users/mosaic/Library/Caches`, and `/tmp`.

The persistent application container is **not** a runner slot. A runner slot is an ephemeral
OS execution identity that must be sanitized before reuse; persistent application data can be
remounted into a different clean runner on a later launch.

### 2. One lifecycle authority

`ApplicationSessionManager` owns the state machine:

```text
Launching → Running
             │
             ├─→ Suspending → Suspended → Resuming ─┐
             │                                      │
             ├─→ Hibernating → Hibernated → Resuming┤
             │                                      │
             └─→ Terminating → Terminated           │
                                                    └─→ Running
```

Any live state may become `Failed` when the runtime reports an unrecoverable error.

There is one live session per application identity by default. Relaunching an already-running
application should activate its existing session instead of creating concurrent writers to the
same private container. Explicit multi-instance support, if added later, must use a separate
instance identity and storage policy.

Runner-transport details are behind `ApplicationSessionBackend`; the lifecycle model does not
know whether an AOT session is hosted by the validation process, an isolated NSExtension slot,
or a future AOT runner transport. This abstraction does **not** introduce a JIT fallback and
does not change Mosaic's AOT-only device execution policy.

### 3. Suspend and hibernate are different contracts

**Suspend** pauses live execution and freezes presentation while keeping the execution context
available for a cheap resume.

**Hibernate** is a safe *cold checkpoint*: Mosaic asks the backend/application compatibility
layer to persist restoration state, freezes the presentation, and permits live execution
resources to be released. It does not claim to dump and later restore arbitrary native process
memory, Objective-C runtime pointers, UIKit/Metal objects, Mach rights, or OS handles.

A future AOT runner may implement a stronger checkpoint where technically valid, but that is not
the generic contract.

### 4. Safe close precedes forced teardown

The default termination mode is `Graceful`. A backend should route this through the guest's
normal application termination path so document saves, delegates, destructors/terminators and
compatibility-layer flushes can run. Forced teardown exists as an explicit fallback and must not
be silently treated as a normal close.

### 5. WorkspaceManager groups windows; WindowServer still owns windows

`WorkspaceManager` adds only session membership and presentation policy:

- attach/detach WindowServer window IDs to an application session;
- minimize a running application without suspending it;
- hide one application without hiding peers;
- freeze a suspended/hibernated application's live windows;
- restore only the windows that were previously visible;
- focus the top-most visible window belonging to a selected application;
- tear down one application's windows without disturbing other sessions.

Geometry, z-order, focus invariants, hit testing and input routing remain authoritative in
`WindowServer`. UIKit presenters must not create a second window-state model.

### 6. Home Screen shortcuts are explicit user-owned launch records

Mosaic declares the deep-link form:

```text
mosaic://launch/<library-entry-id>
```

On iOS/iPadOS, Mosaic can export a user-installable Web Clip configuration profile with a custom
label and PNG icon. The profile is removable and contains no MDM payload. Installation remains
an explicit iPadOS/user action; Mosaic does not use private SpringBoard APIs or attempt silent
Home Screen modification.

Shortcut creation is an adapter around stable application identity. Shortcut metadata must not
contain host filesystem paths or execution-provider details.

## Consequences

- Multi-app/window behavior is implemented above the existing WindowServer instead of through
  UIKit-specific hacks.
- Persistent app files survive runner sanitization and can later be migrated by schema version.
- Suspension/hibernation semantics are testable without depending on one AOT runner transport.
- The architecture avoids application-specific lifecycle hacks and is suitable for future
  Stage Manager/external-display presenters.
- The mobile UI can progressively consume these APIs while the existing AOT launch path is
  migrated into the lifecycle backend.

## Clean-room provenance

Nyxian is credited only for conceptual inspiration around application/window-session management.
No Nyxian implementation source is incorporated into this ADR or the corresponding Mosaic code.
