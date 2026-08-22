# ADR 0003: Abilitazione JIT tramite provider debugger-attach (MosaicJIT)

- **Stato:** accettata
- **Data:** 2026-08-22
- **Riferimento:** `docs/MOSAIC_JIT_WHITEPAPER.md`

## Contesto

ADR 0002 concludeva che il DBT dovesse privilegiare la traduzione AOT perché
`MAP_JIT` richiede l'entitlement *dynamic-codesigning*, non disponibile ai certificati
Apple Development standard. Il whitepaper MosaicJIT descrive una strada alternativa:
abilitare il JIT attaccando un debugger al processo principale da un'estensione
separata (`MosaicJIT.appex`) incorporata nello stesso bundle — il pattern dimostrato
da StikJIT/StikDebug.

## Decisione

1. Si adotta l'architettura MosaicJIT: **una installazione, un'app, due processi
   quando il JIT serve**. L'estensione attacca `debugserver` al PID di Mosaic,
   abilita l'esecuzione dinamica e si stacca.
2. Il runtime dipende solo dall'interfaccia generica `ExecutionProvider`
   (`mosaic::exec`), con quattro backend previsti:
   - `DebugJITProvider` — percorso StikJIT/appex (primario su stock device);
   - `NativeJITProvider` — capacità JIT della piattaforma, se presente;
   - `JailbreakJITProvider` — backend privilegiato, fuori scope iniziale;
   - `InterpreterProvider` — fallback senza JIT.
3. Requisiti accettati: build development/sideload con `get-task-allow = true`,
   pairing e Developer Disk Image montata per il flusso debugserver.
4. L'estensione resta minimale (PID, pairing, invocazione provider, stato, detach);
   non contiene loader, layer AppKit né runtime guest.
5. StikJIT entra come dipendenza XCFramework sotto `third_party/StikJIT` (MPL-2.0),
   con provenance tracciata in `docs/LICENSING.md`.

## Conseguenze

- **Emenda ADR 0002**: la strategia d'esecuzione non è più "solo AOT"; l'AOT resta
  ottimizzazione (traduzione anticipata nella code cache), non requisito.
  Il loader continua comunque a trattare le immagini come dati: la decisione
  *dove* eseguire il codice tradetto spetta all'`ExecutionProvider`.
- Il codice host usa solo `mosaic::exec`; nessun riferimento diretto a StikJIT.
- Attivazione JIT una tantum per processo, con cache di DDI/pairing/stato provider.
- Mapping dei percorsi rispetto al §14 del whitepaper:
  `Runtime/Execution/` → `src/exec/`; `MosaicJIT/Extension|IPC|Provider` →
  `src/mosaicjit/` (target appex futuro); `ThirdParty/StikJIT` → `third_party/StikJIT`.
