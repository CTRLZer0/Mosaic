# Virtual IPC Service Boundary

macOS applications frequently treat launchd's bootstrap namespace as part of the operating system ABI. A binary may call `bootstrap_look_up`, `xpc_connection_create`, or `xpc_connection_create_mach_service` with a service name that is valid on macOS but does not exist inside an iOS application sandbox.

Mosaic must not make guest compatibility depend on those names accidentally existing on the host. It also should not require broader sandbox entitlements simply to preserve the guest ABI.

## Design

Mosaic now gives each runner process a **virtual service namespace** owned by `XPCBridge`.

Guest service resolution follows this order:

1. Apply Mosaic's service policy and optional aliases.
2. Resolve a process-local Mach service or XPC endpoint published by a compatibility backend.
3. Only when explicitly enabled, try the real host launchd namespace.
4. Fail deterministically when no compatible endpoint exists.

Host launchd fallback is disabled by default on iOS and iPadOS, including the simulator. macOS host tools retain the fallback for development and compatibility testing.

## Mach services

`bootstrap_look_up` imports in guest Mach-O images are rebound to Mosaic's compatibility entry point. A local service can be published with:

```cpp
runtime.ipcBridge().registerMachService("dev.mosaic.example", port);
runtime.ipcBridge().registerAlias("com.apple.example", "dev.mosaic.example");
```

When the guest asks for `com.apple.example`, Mosaic returns a send right for the registered local port rather than asking iOS launchd for a macOS-only endpoint.

## XPC services

Named XPC clients are rebound at the symbol resolver as well. Mosaic supports two local forms:

- a compatibility backend can register an existing anonymous `xpc_endpoint_t`;
- a guest or backend creating a Mach-service listener is converted into an anonymous XPC listener and published in the virtual namespace.

Clients then use `xpc_connection_create_from_endpoint`, so the connection remains a real libxpc connection while service-name discovery no longer crosses the iOS launchd boundary.

This is intentionally different from faking an `xpc_connection_t` object: message framing, dispatch integration, cancellation, replies, and object ownership remain handled by the platform XPC implementation.

## Security boundary

The virtual namespace is not a sandbox escape and does not attempt to impersonate privileged iOS services. Service aliases and local endpoints are explicitly controlled by Mosaic. The allow/deny policy is evaluated before alias resolution, and aliases cannot target a denied service.

A macOS service that depends on privileged daemon behavior still needs a Mosaic compatibility backend that implements the required semantics. The existence of a macOS service name alone is never treated as permission to reach an unrelated iOS daemon.

## Process model

The active namespace is scoped to guest execution inside a Mosaic runner. It is enabled before Objective-C `+load` methods and native initializers run and remains active through guest `main`, covering the earliest points at which application code can attempt IPC.

The current implementation is process-local, matching Mosaic's isolated runner model. If Mosaic later supports cooperating guest helper processes, the same namespace can be extended by transporting anonymous XPC endpoints or brokered Mach ports through the runner control channel without changing the guest-facing ABI.
