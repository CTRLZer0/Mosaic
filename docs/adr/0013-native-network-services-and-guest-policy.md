# ADR 0013 — Native network services and guest policy

- **Status:** Accepted
- **Date:** 2026-08-29

## Context

Mosaic runs macOS guest code inside an iOS AOT runner. iOS already provides a
mature BSD socket stack, DNS resolver, CFNetwork, Foundation URL loading,
SystemConfiguration, DNS-SD and Network.framework. Reimplementing TCP/IP would
add latency and compatibility risk without improving isolation.

At the same time, forwarding networking without an explicit guest capability
would let a compromised application use every network scope available to the
runner. DNS also needs to obey the same decision as connect/bind or a supposedly
offline guest could still leak hostname lookups.

## Decision

Mosaic forwards the data plane to Apple's native networking implementation and
adds policy only at address-sensitive boundaries.

The runner contract carries `MOSAIC_NETWORK_ACCESS` with one of four values:

- `none` — no IP networking;
- `loopback` — localhost only;
- `local` — loopback, RFC1918/ULA, link-local and local-scope multicast;
- `internet` — unrestricted native IP connectivity subject to iOS policy.

The default remains `internet` until the mobile settings/per-application policy
UI starts supplying an explicit value, preserving existing guest behavior.

`MosaicNetworkCompat.c` interposes `connect`, `connectx`, `bind`, destination
`sendto`/`sendmsg`, `getaddrinfo`, `getnameinfo`, `gethostbyname` and
`gethostbyname2`. Permitted calls immediately forward to libSystem. Ordinary
connected `send`/`recv` traffic is never wrapped, keeping the hot data path
native.

The IP classifier is shared between C and C++ through
`NetworkPolicyC.h`, covers IPv4, IPv6 and IPv4-mapped IPv6, and performs no heap
allocation. Unix-domain and platform-private socket families remain governed by
the iOS process sandbox rather than Mosaic's IP policy.

For local-only DNS, Mosaic permits `localhost`, numeric local addresses,
`*.local` and simple LAN hostnames. The eventual destination is checked again at
the socket boundary. Reverse DNS is forced to numeric output below the Internet
capability.

CFNetwork remains a native augmented provider: iOS CFNetwork is re-exported and
only missing macOS constants/symbols are supplied. `Network.framework`,
`SystemConfiguration` and `libdns_sd` are classified as native-forwarded
providers. CoreWLAN remains a compatibility fallback because iOS does not expose
the same desktop Wi-Fi management surface.

## Security boundary

This policy is an additional guest capability boundary, not a replacement for
iOS sandboxing. High-level Apple frameworks may own internal connections that
do not necessarily resolve through an interposed guest symbol. Therefore the
strictest future per-app network denial must also be enforced by the isolated
runner/container architecture or a host-owned high-level request broker before
Mosaic advertises framework-independent network isolation.

Until then, direct BSD/DNS guest traffic is policy-controlled while forwarded
Apple frameworks retain native iOS behavior.

## Consequences

- Native network performance is preserved.
- Offline/loopback/LAN modes have deterministic BSD and DNS semantics.
- DNS cannot trivially bypass restricted BSD policies.
- Local Network privacy usage is declared by both the mobile host and AOT
  runner build specification.
- Arbitrary Bonjour service browsing still depends on iOS privacy declarations;
  Mosaic must not claim unrestricted dynamic Bonjour service discovery where
  iOS requires statically declared service types.
- Network policy is already part of `RunnerEnvironment`, so isolated slot
  transport can consume it without redesigning the compatibility layer.
