# Mosaic — Architecture Whitepaper

Il whitepaper completo definisce **Mosaic** come *macOS Application Compatibility Runtime for iOS and iPadOS*.

La versione corrente comprende:

- custom Mach-O loader;
- ARM64 e ARM64e;
- framework routing;
- native Darwin forwarding;
- Objective-C runtime nativo;
- Foundation native + overlay;
- AppKit compatibility layer;
- Mosaic Window Server;
- NIB/storyboard compatibility;
- virtual filesystem;
- virtual process manager;
- XPC;
- LaunchServices / NSWorkspace;
- input, clipboard e drag-and-drop;
- Metal nativo;
- CoreGraphics / QuartzCore;
- ANGLE;
- MoltenVK;
- audio/video;
- Swift runtime;
- backend x86_64/DBT;
- compatibility database;
- API-diff automatico macOS ↔ iOS;
- generazione automatica degli shim;
- differential testing macOS ↔ Mosaic;
- provenance/licensing delle dipendenze;
- workstream paralleli senza riduzione dello scope.

Il principio architetturale centrale è:

> **Forward what already exists, translate what differs, and reimplement only what is missing.**

Mosaic non deve diventare un mini-macOS. Deve sfruttare il fatto che iPadOS/iOS possiedono già Darwin, Mach, ARM64, libSystem, Objective-C, Foundation, CoreFoundation, CoreGraphics, QuartzCore, Metal e buona parte dello stack multimediale e di rete.

La parte originale di Mosaic dovrebbe quindi concentrarsi principalmente su **loader, routing, AppKit, desktop services e compatibility tooling**, riutilizzando tutto il resto quando tecnicamente e legalmente possibile.

Il documento completo, con tutte le 60 sezioni tecniche, è allegato nel file Markdown.