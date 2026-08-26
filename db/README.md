# Compatibility database

SQLite database that tracks the selected handling strategy for each framework and symbol, following the whitepaper's core principle:

- **forward**: forward directly to the native iOS runtime;
- **translate**: adapt or translate through a compatibility shim;
- **reimplement**: provide a Mosaic-native reimplementation.

Schema: `schema.sql`. The database is populated automatically by `tools/api-diff` and `tools/shimgen`, then enriched with results from `tests/differential`.
