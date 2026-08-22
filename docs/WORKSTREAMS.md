# Workstream

Il whitepaper prevede workstream paralleli senza riduzione dello scope. Ogni workstream
è indipendente a livello di moduli CMake e può procedere con propri milestone.

| ID | Workstream | Moduli | Dipendenze |
|---|---|---|---|
| WS-1 | Runtime foundations | `src/core`, `src/loader`, `src/vfs`, `src/process` | — |
| WS-2 | Compatibility layers | `src/objc`, `src/foundation`, `src/appkit`, `src/nib` | WS-1 |
| WS-3 | Desktop experience | `src/windowserver`*, `src/input`, `src/launchservices`, `src/xpc` | WS-2 |
| WS-4 | Graphics & media | `src/graphics`, `src/media`, `third_party` (ANGLE, MoltenVK) | WS-1 |
| WS-5 | Translation & execution backend | `src/dbt`, `src/exec`, `src/mosaicjit`, `third_party/StikJIT` | WS-1, ADR 0003 |
| WS-6 | Tooling & QA | `tools/api-diff`, `tools/shimgen`, `tools/difftest`, `db/`, `tests/*` | WS-2 |
| WS-7 | Swift overlay | `swift/MosaicKit` | WS-2 |

\* il Mosaic Window Server è l'unico modulo senza skeleton dedicato: la sua struttura
verrà definita dall'ADR che ne approva l'architettura interna (compositor, surface tree,
scheduling) — vedi `docs/adr/`.

## Milestone indicative

1. **M0 — scaffold**: build verde, smoke test, CI. *(questo commit)*
2. **M1 — loader**: mapping Mach-O reale (ARM64/ARM64e), chained fixups, code signature check.
3. **M2 — routing + forwarding**: framework router completo, Darwin forwarding end-to-end.
4. **M3 — AppKit minimo**: NSWindow/NSView mappati su UIKit per un'app demo.
5. **M4 — tooling chiuso**: api-diff → shimgen → compatdb pipeline automatica.
