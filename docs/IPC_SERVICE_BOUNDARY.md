# Virtual IPC Service Boundary

macOS applications treat the launchd bootstrap namespace and named XPC services as part of the operating-system ABI. On iOS/iPadOS those macOS service names are not generally present in an application sandbox, so Mosaic virtualizes service discovery instead of accumulating application-specific IPC shims.

## Architecture

The IPC path is split into four responsibilities:

1. **`ServiceBroker`** owns the process-local virtual namespace, policy, aliases, local Mach registrations and native XPC endpoints.
2. **`ServiceTransport`** owns host bootstrap lookup and Mach send-right ownership mechanics.
3. **Guest ABI adapters** translate imported `bootstrap_look_up`, `xpc_connection_create`, and `xpc_connection_create_mach_service` calls into broker operations.
4. **`ServiceContractBridge`** is the cold-path adapter from Compatibility Engine service contracts into a runtime-neutral `ServicePolicyLayer` consumed by the broker.

The runtime keeps native Apple libxpc as the XPC object/message engine. Named virtual listeners are anonymous native listeners whose `xpc_endpoint_t` is published in `ServiceBroker`; clients connect through `xpc_connection_create_from_endpoint`. Mosaic virtualizes discovery and policy, not XPC framing, dispatch, replies or cancellation.

## Resolution order

For a guest service name Mosaic:

1. applies baseline allow/deny policy plus the current compatibility-contract deny layer;
2. resolves contract aliases first, then explicit baseline aliases, rejecting empty targets and cycles;
3. resolves a locally published Mach service or XPC endpoint;
4. asks the host namespace only when global host fallback is enabled **or** the exact resolved service has an explicitly authorized host-service contract;
5. otherwise reports the service as unavailable.

The host fallback remains disabled by default on iOS/iPadOS. A contract policy is replaceable atomically and is deliberately separate from baseline configuration, so a support-pack reload cannot erase application policy or local registrations.

## Service contracts and trust

`ServiceContract` reuses the Compatibility Engine's `SemanticTrust` and `SemanticOrigin` vocabulary, but keeps IPC routing separate from selector/symbol semantics. Four strategies are supported:

- **Unsupported** — fail closed for a known unavailable surface; executable from `Observed` trust upward.
- **Alias** — route a guest name to another virtual name; requires `DifferentiallyVerified` or `BuiltIn` trust.
- **Provider** — route to a stable Mosaic provider ID/name; requires `DifferentiallyVerified` or `BuiltIn` trust.
- **HostService** — route to the host bootstrap/XPC namespace; requires at least `HostExact` semantic trust and a separate runtime authorization to expose host services.

Structural validity and executability are intentionally different. ABI-only or merely observed aliases/providers are retained as evidence but materialize as deny rules instead of guessed behavior. Lower-trust contracts cannot replace stronger installed routing, and equal-trust/equal-precedence disagreements are rejected rather than resolved by insertion order.

### Host-service authorization

A `.mosaicpack` v1 content hash proves integrity, not publisher authenticity. Therefore an unsigned pack cannot authorize host namespace access merely by claiming `HostExact` or `BuiltIn`. `ServiceContractBridge` defaults `allowVerifiedHostServices` to **false**; a trusted caller must explicitly opt in after establishing source trust. The standard `ApplicationRuntime` support-pack auto-load keeps this option disabled.

This makes support packs useful for reusable local providers and negative knowledge without turning a downloaded data file into permission to contact unrelated iOS daemons.

## `.mosaicpack` ServiceTable

IPC contracts use a companion `ServiceSupportPack` codec rather than modifying the core support-pack implementation. It reserves **section type 8 (`ServiceTable`)** inside the existing v1 section-directory container.

A service-only pack still contains the required empty `DescriptorTable` plus `StringPool`, so the generic `SupportPack` decoder accepts and integrity-checks it while ignoring the extension section. Conversely, `ServiceSupportPack` first delegates container validation to the canonical decoder and then parses `ServiceTable`. Normal descriptor/semantic packs with no ServiceTable are accepted and simply contribute zero service contracts.

This separation is intentional: semantic/symbol evolution and IPC policy can advance independently, and current SwiftUI/semantic work does not have to edit the same support-pack codec paths. Directory application remains lexical and atomic per file. Later packs receive higher deterministic precedence at equal trust, while lower-trust updates still cannot replace stronger contracts.

Support packs carry only strings, strategy/trust metadata and stable provider targets. They never contain Mach rights, XPC objects, raw pointers or executable provider code. Decoded service-pack provenance is normalized to `SemanticOrigin::SupportPack`.

## Ownership and lifetime

Mach and XPC objects crossing this boundary use explicit ownership rules:

- registering a local Mach service makes the broker retain one send-right reference for the registration lifetime;
- `lookupMachService` and the `bootstrap_look_up` adapter return one caller-owned send-right reference;
- unregistering/replacing a local Mach service releases only the broker-owned reference and does not destroy the publisher's receive right;
- registering an XPC endpoint/listener retains the native objects for the registration lifetime;
- `copyXPCEndpoint` returns a retained endpoint that the caller must release.

This removes borrowed-right races between lookup and unregistration and keeps provider teardown deterministic.

## Runtime integration

`ApplicationRuntime` registers the three guest ABI adapters in its existing compatibility-symbol resolver. Before Objective-C `+load`, native initializers and guest `main` execute, it scopes the process-local default `ServiceBroker` as the active guest namespace. The active pointer is process-global rather than thread-local so worker threads created by guest initialization observe the same runner namespace.

When `MOSAIC_SUPPORT_PACK_DIR` is present, the runtime's cold startup path reads ServiceTable contracts from that same directory and atomically materializes the resulting policy into the default broker. This does not add IPC state to `ApplicationRuntime`'s public class layout and keeps compatibility-engine data off the service lookup hot path.

A future multi-process guest model can carry brokered Mach rights or XPC endpoints over the runner control channel without changing the guest-facing ABI.

## Upstream reuse and provenance

Mosaic intentionally reuses proven permissively licensed work where it reduces implementation surface:

- **jceel/libxpc / iXsystems libxpc — BSD-2-Clause**: `ServiceTransport` separation and Mach lookup/send-right mechanics are adapted from `transports/mach.c`. The derived Mosaic transport retains the upstream notice.
- **PureDarwin/XPC — BSD-2-Clause portions**: Darwin-oriented reference for the transport/endpoint split; its runtime is not vendored.
- **Apple launchd/libbootstrap — Apache-2.0 portions**: canonical public bootstrap ABI, return-code and name/port behavior reference; Mosaic uses platform headers/APIs rather than copied generated interfaces.
- **FreeBSD openlaunchd — Apache-2.0**: independent reference for bootstrap namespace behavior; the daemon is not embedded because Mosaic needs a per-runner broker, not a general-purpose init system.

Exact provenance is recorded in `docs/LICENSING.md`, and the adapted libxpc license is stored under `third_party/licenses/`.

## Security invariants

- A macOS service name is never treated as permission to access an unrelated host service.
- Deny policy is rechecked at every alias hop.
- Contract-only alias cycles are rejected before policy installation; mixed/baseline cycles still fail deterministically during resolution.
- Invalid contract updates are atomic: the prior valid broker policy stays active.
- Untrusted/non-executable contracts fail closed.
- Host-service forwarding needs both semantic verification and explicit source/policy authorization.
- Provider contracts route only to Mosaic-owned/local namespace targets; support packs cannot manufacture runtime endpoints.
- Connection logging is opt-in because synchronous logging sits on application startup hot paths.
