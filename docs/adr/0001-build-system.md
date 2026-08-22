# ADR 0001: Build system ibrido CMake + SwiftPM, core in C++20/ObjC++

- **Stato:** accettata
- **Data:** 2026-08-22

## Contesto

Mosaic combina componenti di basso livello (loader Mach-O, DBT x86_64→ARM64, VFS) con layer
ad alto grado di riflessione Objective-C e overlay Swift. Serve un build system che gestisca
C/C++/ObjC/ASM misti, sia scriptabile in CI, e che non precluda l'integrazione futura di
pacchetti Swift.

## Decisione

1. **CMake ≥ 3.28 + Ninja** come build radice per tutto il codice `src/` e i test C++.
2. Linguaggi abilitati: `C`, `CXX`, `OBJC`, `OBJCXX`; standard C++20.
3. **SwiftPM** per il codice Swift (`swift/MosaicKit`), integrato via Xcode o come step di
   build separato; nessun Package.swift alla radice per evitare conflitti con CMake.
4. Monorepo con un target statico per modulo (`mosaic_<nome>`, alias `mosaic::<nome>`)
   creato tramite l'helper `mosaic_add_module` in `cmake/MosaicModules.cmake`.
5. Il backend DBT è opzionale (`MOSAIC_BUILD_DBT=OFF` di default) finché la traduzione
   x86_64 non entra in roadmap attiva.

## Conseguenze

- Build riproducibile da riga di comando su macOS e in CI Linux/macOS runner.
- I moduli restano disaccoppiati: dipendenze esplicite nei `DEPS` dell'helper.
- L'eventuale passaggio a Xcode project per debugging resta possibile tramite
  `cmake -G Xcode`.
