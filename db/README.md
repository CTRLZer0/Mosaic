# Compatibility database

Database SQLite che traccia, per ogni framework e simbolo, la disposizione scelta
secondo il principio del whitepaper:

- **forward**: inoltro diretto al runtime iOS nativo;
- **translate**: traduzione/adattamento dello shim;
- **reimplement**: re-implementazione dentro Mosaic.

Schema: `schema.sql`. Popolato automaticamente da `tools/api-diff` + `tools/shimgen`,
arricchito dai risultati di `tests/differential`.
