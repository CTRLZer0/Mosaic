# Mosaic localization catalogs

Mosaic ships every locale catalog inside the application bundle by default. Localization is therefore fully available offline and never requires a language download after installation.

The build keeps an opt-in future delivery hook: `MOSAIC_LOCALIZATION_ON_DEMAND` defaults to `OFF`. In this default mode, CMake ignores per-language delivery selection and embeds every `*.json` catalog in the IPA.

If external/on-demand delivery is reintroduced later, configure with `-DMOSAIC_LOCALIZATION_ON_DEMAND=ON`. In that mode, `manifest.json` remains bundled and each language's `embedded` boolean controls whether its catalog is packaged locally. The external provider/download layer is intentionally not active today.

`en.json` remains the authoritative key catalog. Run `python3 scripts/validate_locales.py` after changing catalogs or manifest metadata.
