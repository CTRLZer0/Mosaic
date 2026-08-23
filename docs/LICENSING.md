# Licensing & Provenance

Mosaic adotta il principio *forward what already exists*: molte dipendenze sono componenti
Apple o progetti open source esistenti. Ogni componente deve avere provenienza e licenza
verificate **prima** di entrare nel repository.

Matrice (da tenere aggiornata; colonna `stato` = `verified` / `to-verify`):

| Componente | Origine | Licenza (SPDX) | Modalità integrazione | Stato |
|---|---|---|---|---|
| Darwin / libSystem / ObjC runtime | Sistema iOS host (inoltro nativo) | Apple (runtime di sistema) | forwarding a runtime | verified |
| Foundation / CoreFoundation | Sistema iOS host + overlay in-repo | Apple (runtime di sistema) | forwarding + overlay proprietario | verified |
| Metal / CoreGraphics / QuartzCore | Sistema iOS host | Apple (runtime di sistema) | forwarding a runtime | verified |
| ANGLE | https://github.com/google/angle | BSD-3-Clause (vedi `third_party/licenses/ANGLE-LICENSE`) | submodule `third_party/ANGLE`, pinnato a `8076064` (main, 2026-08-22) | verified |
| MoltenVK | https://github.com/KhronosGroup/MoltenVK | Apache-2.0 (vedi `third_party/licenses/MoltenVK-LICENSE`) | submodule `third_party/MoltenVK`, pinnato a `1484e7f` (main, 2026-08-22) | verified |
| StikJIT (StikDebug) | https://github.com/StikDebug/StikJIT | MPL-2.0 (vedi `third_party/licenses/StikJIT-LICENSE`) | submodule `third_party/StikJIT`, pinnato a `acaa0af` (main, 2026-08-22); XCFramework generato via `scripts/build_stikjit.sh` e non committato (`third_party/staged/`) | verified* |

\* La licenza MPL-2.0 del framework è verificata; i componenti bundled (idevice FFI
di jkcoxson, `universal.js`, `legacy.js`) conservano le loro licenze originali e vanno
riportati singolarmente prima della prima distribuzione binaria.
| Tooling Python (`tools/*`) | sviluppato in-repo | TBD (placeholder radice) | sorgente in-repo | verified |

## Regole

1. Nessun codice copiato da SDK Apple o da reverse engineering entra in `src/`.
2. Le dipendenze vendored vivono solo in `third_party/`, pinnate e con licenza completa
   copiata in `third_party/licenses/`.
3. La licenza definitiva del progetto resta un placeholder finché la matrice non è
   completamente `verified`: vedere il file `LICENSE` alla radice.
4. Nuove dipendenze richiedono un ADR se introducono vincoli di licenza (copyleft,
   patent grant, clausole di non-assertione).
