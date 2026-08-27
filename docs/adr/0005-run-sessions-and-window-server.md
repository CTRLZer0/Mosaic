# ADR 0005: Persistent run sessions and a frontend-independent window server

- **Status:** accepted
- **Date:** 2026-08-27

## Context

The iOS console historically owned guest logs and represented one guest window
directly as a UIKit view. That made logs easy to overwrite and made future
multi-window support depend on frontend-specific code.

## Decision

1. `mosaic::diagnostics::RunSessionStore` creates a unique metadata and event
   pair for every launch. Metadata is created once; events are appended, so a
   later run cannot overwrite a previous run. Markdown export is available for
   issue reports and diagnostic bundles.
2. `mosaic::windowserver::WindowServer` owns window identity, frame, z-order,
   visibility, focus, fullscreen state, hit testing and input routing. UIKit,
   AppKit compatibility and external-display presenters consume this model as
   platform backends.
3. `mosaic::input::InputSubsystem` remains the normalized event boundary and
   exposes an explicit drain operation for the window server.

## Consequences

- The existing iOS console can adopt persistent run sessions without moving
  runtime logic into UIKit.
- Multiple guest windows, Stage Manager and external displays can be added to a
  presenter without changing application compatibility code.
- The current implementation is an in-process model; IPC/service brokering and
  compositor backends are follow-up work.
