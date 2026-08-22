# third_party

Policy per le dipendenze esterne (ANGLE, MoltenVK, ...).

1. Ogni dipendenza vive in una propria sottodirectory, idealmente come git submodule
   pinnato a un commit verificato.
2. Prima dell'integrazione va aggiornata la matrice in `docs/LICENSING.md`:
   provenienza, licenza SPDX, modalità di integrazione e impatto sul licensing del progetto.
3. Non modificare mai i sorgenti vendored direttamente: le patch locali vanno tenute in
   `patches/<dependency>/*.patch` e applicate in modo riproducibile dal build.
4. Le licenze complete dei progetti upstream vanno copiate in `third_party/licenses/`.

Stato attuale:

| Dipendenza | Commit pinnato | Note |
|---|---|---|
| `ANGLE` | `8076064` | clone shallow di `main`; valutare il passaggio a uno snapshot branch `chromium/XXXXX` per stabilità |
| `MoltenVK` | `1484e7f` | clone shallow di `main`; le dipendenze esterne si scaricano con `Scripts/fetch_dependencies` |

Entrambe le dipendenze non sono ancora collegate al build CMake: l'integrazione grafica
(WS-4) avverrà tramite opzioni dedicate (`MOSAIC_ENABLE_ANGLE`, `MOSAIC_ENABLE_MOLTENVK`).
