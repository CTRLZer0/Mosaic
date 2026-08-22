# third_party

Policy per le dipendenze esterne (ANGLE, MoltenVK, ...).

1. Ogni dipendenza vive in una propria sottodirectory, idealmente come git submodule
   pinnato a un commit verificato.
2. Prima dell'integrazione va aggiornata la matrice in `docs/LICENSING.md`:
   provenienza, licenza SPDX, modalità di integrazione e impatto sul licensing del progetto.
3. Non modificare mai i sorgenti vendored direttamente: le patch locali vanno tenute in
   `patches/<dependency>/*.patch` e applicate in modo riproducibile dal build.
4. Le licenze complete dei progetti upstream vanno copiate in `third_party/licenses/`.

Stato attuale: nessuna dipendenza integrata.
