# Virtual IPC Service Boundary

macOS applications treat the launchd bootstrap namespace and named XPC services as part of the operating-system ABI. On iOS/iPadOS those macOS service names are not generally present in the application environment, so Mosaic virtualizes service discovery rather than making compatibility depend on the host namespace.

## Architecture

The IPC layer is split into three responsibilities:

1. **`ServiceBroker`** owns the process-local service namespace, aliases, policy and registration lifetime.
2. **`ServiceTransport`** owns the mechanics of looking up and retaining Mach send rights.
3. **Guest ABI adapters** translate imported `bootstrap_look_up` and XPC creation calls into broker operations.

This split follows the transport architecture used by the BSD-licensed iXsystems `libxpc` project and its PureDarwin continuation. Mosaic does not import their incomplete XPC object implementation on Apple platforms; native libxpc already provides the object model, dispatch integration, cancellation, reply routing and endpoint primitives.

Named XPC listeners are therefore represented as native anonymous listeners plus `xpc_endpoint_t` values published in `ServiceBroker`. Clients connect through `xpc_connection_create_from_endpoint`. Only service-name discovery is virtualized.

## Resolution order

For a guest service name Mosaic:

1. applies allow/deny policy;
2. resolves aliases and rejects invalid chains or cycles;
3. resolves a local Mach service or XPC endpoint published by a compatibility backend;
4. if explicitly enabled, asks the configured host transport/native XPC namespace;
5. otherwise reports the service as unavailable.

The host fallback is disabled by default on iOS/iPadOS and remains injectable for development, tests and future transports. Connection logging is opt-in because service lookup can sit on hot startup paths and synchronous stderr output is unnecessarily expensive on device.

## Ownership and lifetime

Mach and XPC objects crossing this boundary use explicit ownership rules:

- registering a local Mach service makes the broker retain one send-right reference for the registration lifetime;
- `lookupMachService` and the `bootstrap_look_up` adapter return one send-right reference owned by the caller;
- unregistering a local Mach service releases only the broker's retained reference and does not destroy the publisher's receive right;
- registering an XPC endpoint/listener retains the required native objects for the registration lifetime;
- `copyXPCEndpoint` returns a retained endpoint that the caller must release.

This removes borrowed-right races between lookup and unregistration and keeps provider teardown deterministic.

## Compatibility Engine integration

This layer is runtime infrastructure, not a catalog of application-specific shims. The semantic compatibility engine should publish reusable service backends into `ServiceBroker` in the same way that it publishes typed bridges or verified recipes for API contracts.

A backend can expose a Mach port directly or publish a native XPC listener/endpoint. The guest continues to use the macOS service name; aliases can map that name to an internal Mosaic provider without exposing unrelated host services.

Alias resolution is bounded by the number of configured aliases, so cycle detection does not allocate a visited set on each lookup. Allow/deny lists are normalized into hash sets at broker construction for the same reason.

## Upstream reuse and provenance

Mosaic intentionally reuses proven open-source work where it reduces implementation surface:

- **jceel/libxpc / iXsystems libxpc — BSD-2-Clause**: the `ServiceTransport` separation and the Mach lookup/send-right mechanics are adapted from `transports/mach.c`. The derived Mosaic transport retains the upstream BSD notice in source.
- **PureDarwin/XPC — BSD-2-Clause portions**: used as the Darwin-oriented continuation/reference for the transport/endpoint split. Mosaic keeps Apple's native libxpc implementation where it is more complete.
- **Apple launchd/libbootstrap — Apache-2.0**: public bootstrap ABI, return-code semantics and name/port binding model are treated as the canonical behavior reference. Mosaic uses the platform bootstrap headers/API instead of vendoring duplicate generated interfaces.
- **FreeBSD openlaunchd — Apache-2.0**: used as an independent open implementation/reference for the launchd/bootstrap namespace model. The daemon itself is not embedded because Mosaic needs a per-runner service broker, not a general-purpose init system.

This keeps the amount of Mosaic-owned IPC code small while avoiding a hard dependency on the historical implementation details or incompleteness of any one upstream project.

## Security boundary

The broker never interprets a macOS service name as permission to access an unrelated host service. Host lookup is a policy-controlled fallback. On mobile builds it is off by default; compatibility backends must explicitly provide the semantics a guest requires.

Aliases are trusted routing configuration, but deny rules are rechecked at each alias hop so an alias cannot route into an explicitly denied service. Cycles and empty alias targets fail deterministically.

## Process model

The active broker is scoped to one guest execution in a Mosaic runner and is installed before Objective-C `+load`, native initializers and guest `main`. A future multi-process guest model can carry brokered Mach rights or XPC endpoints over the runner control channel without changing the guest-facing API.
