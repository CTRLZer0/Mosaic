# Common host contracts

This directory is reserved for the future host abstraction boundary shared by iOS/iPadOS, Linux and Windows.

It is intentionally documentation-only while Mosaic remains mobile-first.

When the multiplatform workstream is activated, introduce only contracts justified by existing runtime requirements. Expected areas include:

- virtual memory and executable-memory policy;
- process/thread lifecycle and exception translation;
- clocks and synchronization;
- backing filesystem access;
- sockets and local IPC transport;
- window/surface presentation;
- normalized input collection;
- clipboard and display integration;
- graphics/audio host capabilities.

Do not move guest semantics into this directory. It should describe *how Mosaic asks the host to perform an operation*, not *how macOS is supposed to behave*.

See `docs/MULTIPLATFORM_HOST_ROADMAP.md`.
