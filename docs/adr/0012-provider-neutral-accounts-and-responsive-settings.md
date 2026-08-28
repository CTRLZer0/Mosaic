# ADR 0012 — Provider-neutral accounts and responsive settings

**Status:** Accepted  
**Date:** 2026-08-28

## Context

The mobile host is becoming a desktop shell rather than a single-purpose launcher. Two UI
concerns must therefore scale without coupling unrelated subsystems:

1. Mosaic needs an Account surface that can connect optional external services. Patreon is the
   first planned integration, but it must not define the Account architecture because additional
   providers are expected later.
2. The legacy settings controller eagerly built every category whenever any category appeared.
   That included recursively measuring every imported application bundle and summarizing all run
   logs on the UIKit main thread. As the library grows, opening an unrelated settings page can
   therefore become proportional to the size of the user's application collection.

## Decision

### 1. Account is a provider registry, not a Patreon feature

`MOSAICAccountService` is the provider-neutral authority. It knows only:

- provider descriptors and capabilities;
- connection snapshots;
- a credential-store contract;
- adapter registration;
- connect/disconnect lifecycle and state notifications.

A provider adapter supplies its own identifier, display metadata, capability flags and
authentication implementation. The Account UI renders descriptors generically and must not branch
on concrete provider identifiers.

Mosaic-shipped providers live in a separate built-in provider pack. Patreon is initially
registered there as a non-configured adapter so the UI/infrastructure can land before OAuth client
configuration. Adding another provider should require a new adapter and registration, not changes
to `MOSAICAccountService` or desktop presentation code.

### 2. Credentials are isolated from presentation

Provider credentials use the `MOSAICAccountCredentialStore` interface. The current implementation
uses Keychain generic-password entries under the `dev.mosaic.accounts` service and namespaces each
credential key by provider identifier.

Tokens, refresh credentials and provider-specific secrets must never be stored in `NSUserDefaults`
or exposed through provider descriptors/snapshots. Snapshots contain only presentation-safe account
metadata and provider-defined non-secret attributes.

### 3. Settings pages build only their own model

The settings sidebar routes to category-local controllers and caches those controller instances for
the lifetime of the presented settings workspace.

Lightweight categories such as General, Execution, Compatibility and Developer construct only the
rows they display. Log summaries are built only when the Log page is opened. Library and storage
statistics are measured only by their dedicated page.

The legacy monolithic settings controller remains temporarily for specialized flows that have not
yet been extracted (notably certificate management), but it is no longer the normal destination of
the settings sidebar.

### 4. Filesystem-heavy work never blocks UIKit

Recursive library-size measurement, AOT-cache deletion and wallpaper decode/resize/compression run
on background queues. Before filesystem work begins, mutable library collections are copied to an
immutable snapshot so concurrent import/removal cannot invalidate enumeration.

Results are published back on the main queue. Generation counters reject stale asynchronous
results when a newer operation supersedes them.

### 5. Continuous controls do not rebuild their own hierarchy

Appearance changes still notify desktop/wallpaper presenters immediately, but the settings page
suppresses its own notification-triggered table reload while a local control is performing the
mutation. In particular, dragging wallpaper dimming must update the desktop without replacing the
active `UISlider` on every value change.

## Consequences

- The Account surface can grow to multiple independent providers without becoming Patreon-centric.
- OAuth/network details remain inside provider adapters and can be added later without changing the
  desktop shell.
- Opening common settings categories has cost proportional to the visible category, not the entire
  application library.
- Large libraries and wallpapers no longer make UIKit wait on recursive file enumeration or image
  normalization.
- The old settings controller can be decomposed incrementally instead of being rewritten in one
  risky migration.

## Follow-up

- Implement OAuth/callback handling in individual provider adapters when credentials/configuration
  are available.
- Add provider-specific synchronization only through declared capabilities.
- Finish extracting certificate management from the legacy settings controller.
- Add performance instrumentation for settings presentation latency so regressions are measurable.
