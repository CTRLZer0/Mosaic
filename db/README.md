# Compatibility database

SQLite database that tracks the selected handling strategy for each framework and symbol, following the whitepaper's core principle:

- **forward**: forward directly to the native iOS runtime;
- **translate**: adapt or translate through a compatibility shim;
- **reimplement**: provide a Mosaic-native reimplementation.

Schema: `schema.sql`. The database is populated automatically by `tools/api-diff` and `tools/shimgen`, then enriched with results from `tests/differential`.

Declarative application profiles live under `db/compat/apps/`. A profile is a
small `key=value` file consumed by `mosaic::compatibility::CompatibilityDatabase`;
the runtime never needs an application-name conditional to select a workaround.
Repeated `framework`, `flag`, and `override` keys are supported. Profiles can be
copied into compatibility packs without changing the runtime binary.
