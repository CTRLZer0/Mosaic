<div align="center">

<img src="assets/logo-nobg.png" width="520" alt="Mosaic" />

<br>

**macOS Application Compatibility Runtime for iOS and iPadOS.**

<br>

![Platforms: iOS / iPadOS](https://img.shields.io/badge/Platforms-iOS%20%2F%20iPadOS-2f6feb?style=flat-square)
![Runtime: Darwin / ARM64](https://img.shields.io/badge/Runtime-Darwin%20%2F%20ARM64-8a63d2?style=flat-square)
![Status: active development](https://img.shields.io/badge/Status-active%20development-0ea5e9?style=flat-square)

</div>

---

Mosaic esegue applicazioni macOS su iPadOS/iOS sfruttando il fatto che entrambi i sistemi
condividono Darwin, Mach, ARM64, libSystem, Objective-C, Foundation, CoreGraphics, QuartzCore
e Metal. Il principio architetturale centrale:

> **Forward what already exists, translate what differs, and reimplement only what is missing.**

Mosaic non è un mini-macOS: inoltra ciò che esiste già, traduce ciò che differisce,
reimplementa solo ciò che manca.

## Layout del repository

```
├── CMakeLists.txt          Build radice (C++20 + ObjC++)
├── cmake/                  Helper CMake condivisi
├── docs/                   Whitepaper, LICENSING, WORKSTREAMS, ADR
├── src/
│   ├── core/               Utilità comuni: logging, diagnostica, result types
│   ├── loader/             Custom Mach-O loader (ARM64 / ARM64e)
│   ├── routing/            Framework routing + native Darwin forwarding
│   ├── objc/               Objective-C runtime nativo: forwarding e shim registry
│   ├── foundation/         Foundation nativa + overlay
│   ├── appkit/             AppKit compatibility layer
│   ├── nib/                NIB / storyboard compatibility
│   ├── vfs/                Virtual filesystem
│   ├── process/            Virtual process manager
│   ├── xpc/                XPC emulation/routing
│   ├── launchservices/     LaunchServices / NSWorkspace
│   ├── input/              Input, clipboard, drag-and-drop
│   ├── graphics/           Metal nativo, CoreGraphics/QuartzCore, ANGLE, MoltenVK
│   ├── media/              Pipeline audio/video
│   ├── exec/               Provider di esecuzione e abilitazione JIT
│   ├── runtime/            Bundle discovery e launch preflight
│   └── dbt/                Backend x86_64 dynamic binary translation (opzionale)
├── swift/MosaicKit/        Pacchetto SwiftPM: Swift runtime overlay
├── ios/                    App shell iOS (xcodegen): import pairing file MosaicJIT
├── tools/
│   ├── api-diff/           Diff automatico API macOS ↔ iOS
│   ├── shimgen/            Generazione automatica degli shim
│   ├── difftest/           Differential testing harness macOS ↔ Mosaic
│   └── mosaic-run/         CLI host per il preflight delle app
├── examples/               App macOS minime usate dai test end-to-end
├── db/                     Compatibility database (schema + seed)
├── tests/
│   ├── unit/               Test unitari (CTest)
│   └── differential/       Confronti comportamentali con macOS host
└── third_party/            Dipendenze vendored (ANGLE, MoltenVK, ...)
```

## Build

Requisiti: Xcode command line tools, CMake ≥ 3.28, Ninja, Python 3.11+ (tooling).

```bash
cmake -B build -G Ninja -DMOSAIC_BUILD_TESTS=ON -DMOSAIC_BUILD_DBT=OFF
cmake --build build
ctest --test-dir build --output-on-failure
```

### Host mobile iOS/iPadOS

Il primo host UIKit si può cross-compilare direttamente con l'SDK `iphoneos`:

```bash
cmake -B build-ios -G Ninja \
  -DCMAKE_SYSTEM_NAME=iOS \
  -DCMAKE_OSX_SYSROOT=iphoneos \
  -DCMAKE_OSX_ARCHITECTURES=arm64 \
  -DCMAKE_OSX_DEPLOYMENT_TARGET=17.0 \
  -DMOSAIC_BUILD_TESTS=OFF \
  -DMOSAIC_BUILD_EXAMPLES=OFF \
  -DMOSAIC_BUILD_HOST_TOOLS=OFF
cmake --build build-ios --target mosaic_mobile_host
```

Il risultato è `build-ios/apps/mobile-host/MosaicMobile.app`. Per una build Xcode
firmata si può valorizzare `MOSAIC_DEVELOPMENT_TEAM`; il team non è salvato nel
repository e il bundle identifier usato per il provisioning è `dev.mosaic.Mobile`.

Il mobile-host è l'**unica app utente**: integra la schermata di gestione
(libreria delle app macOS importate + file di pairing MosaicJIT) con il runtime
di compatibilità. Build firmata e installazione su device:

```bash
scripts/build_mobile_host.sh "<UDID-del-device>"
```

## Prime applicazioni eseguibili

La build host produce bundle macOS ARM64 che coprono C++, inizializzatori Mach-O,
Foundation, classi Objective-C definite dal guest e un primo flusso AppKit. La suite li
esegue tramite il custom loader di Mosaic. Una fixture dedicata viene linkata con
`-no_fixup_chains` e verifica end-to-end anche gli opcode legacy
`LC_DYLD_INFO_ONLY` (rebase, bind e lazy bind) nell'eseguibile e in una dylib privata.
Il decoder copre anche le catene bind/rebase threaded ARM64 originali.
Include inoltre un'app che importa una dylib
privata da `Contents/Frameworks`, risolta attraverso il suo export trie:
il fixture include dipendenze transitive, initializer e una classe Objective-C esportata
da una delle dylib guest, oltre a un facade `LC_REEXPORT_DYLIB` e storage TLV della
dylib isolato tra il thread principale e un pthread. La dipendenza base risiede in
`Contents/Shared` ed è trovata dalle dylib transitive ereditando lo stack `LC_RPATH`
dell'eseguibile, come nel caricamento dyld.
Un'ulteriore fixture C++ registra dinamicamente `__unwind_info` con libunwind e
verifica un'eccezione lanciata da una dylib guest e catturata nel main executable.
La fixture TLV inizializza inoltre i descrittori `__thread_vars` nel formato dyld v2
e verifica storage `thread_local` inizializzato e zero-fill isolato tra pthread,
inclusi costruzione lazy e distruzione di oggetti C++ tramite `__tlv_atexit`.
La fixture Foundation verifica che `NSBundle.mainBundle` esponga identifier e risorse
del bundle guest e che `NSProcessInfo.arguments` coincida con l'`argv` consegnato a
`LC_MAIN`, anziché mostrare l'identità del processo host `mosaic-run`.
L'app hello include infine un `LC_LOAD_WEAK_DYLIB` intenzionalmente assente: preflight
e fixup lo trattano come opzionale, lasciando nullo il relativo weak import.
La fixture initializer copre sia costruttori/distruttori C++ sia una sezione legacy
`__mod_term_func`, registrata tramite `__cxa_atexit` e invocata all'uscita del processo.
Un initializer esplicito verifica inoltre l'ABI dyld completa con `argc`, `argv`,
`envp`, vettore Apple e program vars del guest.

```bash
ctest --test-dir build -R app_ --output-on-failure
build/tools/mosaic-run/mosaic-run --execute build/examples/hello/MosaicHello.app
build/tools/mosaic-run/mosaic-run --execute \
    build/examples/legacy-fixups/MosaicLegacyFixups.app
build/tools/mosaic-run/mosaic-run --execute \
    build/examples/exceptions/MosaicExceptions.app
build/tools/mosaic-run/mosaic-run --execute \
    build/examples/objc-class/MosaicObjectiveCClass.app
build/tools/mosaic-run/mosaic-run --execute \
    build/examples/thread-local/MosaicThreadLocal.app
build/tools/mosaic-run/mosaic-run --execute build/examples/dylib/MosaicDylib.app
build/tools/mosaic-run/mosaic-run --execute build/examples/window/MosaicWindow.app
build/tools/mosaic-run/mosaic-run --host-appkit --execute \
    build/examples/window/MosaicWindow.app
build/tools/mosaic-run/mosaic-run --host-appkit --execute \
    build/examples/native-cocoa/MosaicNativeCocoa.app
build/tools/mosaic-run/mosaic-run --host-appkit --execute \
    build/examples/native-nib/MosaicNativeNib.app
```

`mosaic-run` legge `Info.plist`, individua `CFBundleExecutable`, seleziona la slice
ARM64/ARM64e anche nei Mach-O Universal, valida segmenti e `LC_MAIN` e costruisce il
piano di routing. Con `--execute` verifica la firma embedded, materializza i segmenti,
applica chained fixup oppure stream legacy `LC_DYLD_INFO(_ONLY)`, protegge le pagine con W^X, registra selector e classi
Objective-C, incluse categorie, descrizioni dei protocolli e metodi `+load` ordinati
superclassi → sottoclassi → categorie, esegue gli initializer e
inizializza le pthread key e i template per le variabili thread-local, registra i
metadati compact/DWARF per l'unwinding C++ e trasferisce il controllo a
`LC_MAIN`, usando per entrambi l'ABI di avvio dyld e gli argomenti guest. Dopo la
registrazione, mapping e librerie risolte restano vive fino alla terminazione del
processo: il runtime non offre ancora l'unload delle immagini guest.
I terminator Mach-O ARM64 vengono registrati dopo gli initializer e quindi eseguiti in
ordine inverso durante la terminazione del processo.
Prima degli initializer, l'overlay Foundation associa inoltre `NSBundle.mainBundle`
al path dell'applicazione guest, rendendo disponibili `Info.plist` e `Resources`, e
sincronizza gli argomenti esposti da `NSProcessInfo`.

Il primo adattatore AppKit implementa `NSApplication` e `NSWindow` sufficienti a
eseguire il delegate dell'app di esempio. Il percorso predefinito è headless per
rendere la suite deterministica. Su macOS, `--host-appkit` inoltra invece il framework
ad AppKit di sistema: la stessa immagine guest crea una `NSWindow` reale, percorre il
run loop e restituisce il controllo al loader. Il test visivo si abilita in CMake con
`-DMOSAIC_TEST_NATIVE_UI=ON` perché richiede una sessione WindowServer; il prepare con
AppKit host resta sempre incluso nella suite.

Su iOS/iPadOS lo shim `NSWindow` usa ora un presenter UIKit: associa la finestra alla
`UIWindowScene` attiva, traduce titolo e dimensioni guest in una superficie adattiva e
la presenta con `UIWindow.makeKeyAndVisible()`. Gli shim `NSView`,
`NSWindow.contentView` e `NSTextField` traducono inoltre frame, testo, allineamento e
`addSubview:` nei corrispondenti oggetti UIKit. `MosaicMobile` è il primo contenitore
mobile ARM64 e percorre questa traduzione senza dipendere da AppKit. `NSButton` viene
materializzato come `UIButton`: `UIControlEventPrimaryActionTriggered` rientra nel
target/action Objective-C del guest attraverso `performClick:`. Il backend macOS
headless implementa lo stesso confine ed è verificato dalla suite; controlli aggiuntivi
e la traduzione degli eventi di puntamento sono i prossimi incrementi dell'interfaccia.

La fixture `MosaicNativeCocoa` percorre anche l'avvio Cocoa canonico: il suo `LC_MAIN`
chiama `NSApplicationMain`, AppKit legge `NSPrincipalClass` dall'`Info.plist` guest,
istanzia una sottoclasse `NSApplication` registrata dal loader e presenta controlli
AppKit host reali. Il test controlla inoltre che `NSBundle.mainBundle` mantenga
l'identità `dev.mosaic.NativeCocoa` durante il lifecycle.

`MosaicNativeNib` estende lo stesso percorso a un'app Cocoa basata su Interface
Builder. CMake compila `MainMenu.xib` con `ibtool` e lo inserisce nelle risorse del
bundle; `NSApplicationMain` risolve `NSMainNibFile`, crea la finestra e la label
archiviate e collega gli outlet a un delegate Objective-C guest. I test UI opzionali
eseguono il bundle sia direttamente con il loader di macOS sia attraverso Mosaic.

Prima di allocare pagine guest, il runtime richiede l'attivazione di un
`ExecutionProvider`. Su macOS e nel simulatore usa il provider nativo; su device il
`DebugJITProvider` espone il punto di integrazione per l'attach al PID. Il trasporto
appex, pairing e DDI necessario ad alimentare quel callback su iOS/iPadOS stock non è
ancora incluso.

Pacchetto SwiftPM:

```bash
cd swift/MosaicKit && swift build && swift test
```

## Workstream

La mappa componente → workstream → milestone è in [docs/WORKSTREAMS.md](docs/WORKSTREAMS.md).
Le decisioni architetturali sono registrate come ADR in [docs/adr/](docs/adr/).

## Licensing

Nessuna dipendenza entra nel repository senza provenance verificata:
vedi [docs/LICENSING.md](docs/LICENSING.md) e la policy in [third_party/](third_party/).
