# ADR 0002: Piattaforma target — iPad reale via rete

- **Stato:** accettata
- **Data:** 2026-08-22

## Contesto

Il runtime deve girare su hardware ARM64/ARM64e reale. Le opzioni erano:
simulatore iOS (su Mac host), Mac Catalyst, iPad fisico. La disponibilità di un iPad
di test in rete locale con developer mode attivo rende possibile lo sviluppo diretto
su hardware vero, che è l'unico caso fedele per Mach-O, PAC e forwarding Darwin.

## Decisione

1. **Target primario: iPad Pro 11-inch (M4)** (`iPad16,3`, ARM64e con PAC),
   iPadOS 27.0 (build 24A5408d), **developer mode abilitato**.
   - Identificatore CoreDevice: `93B96BA7-4B50-5AC9-A4D8-E6C989A91170`
   - Rete: `iPad-di-marco.coredevice.local`
2. **Deployment:** `xcrun devicectl device install app --device <id>` via rete;
   firma con le identità *Apple Development* già presenti nel keychain.
3. **Target secondario:** iPhone 15 (`AD889DA8-BE6C-5BFC-A977-1C12F0D2093B`),
   stesso flusso, usato per verifiche di compatibilità architetturale.
4. **Banco di sviluppo quotidiano: Mac host arm64** — stesse semantiche Mach-O/ARM64;
   unit test e smoke test girano lì in CI, il dispositivo è la fase d'integrazione.
5. Il simulatore NON è target: le sue librerie sono stub x86_64/arm64-simulator e
   falserebbe il principio di forwarding dal runtime nativo.

## Vincoli e rischi noti

- **Codiciigning dinamico**: iPadOS impone che le pagine eseguibili provengano da
  immagini firmate dal kernel (`CS_KILL`). `MAP_JIT` richiede l'entitlement
  *dynamic-codesigning*, non coperto dai certificati Apple Development standard.
  Implicazioni concrete:
  - il backend DBT privilegia **traduzione AOT** incorporata nel bundle firmato,
    non emissione di codice a runtime;
  - il JIT resta un'opzione condizionata (entitlement dedicato o attach da debugger);
  - il custom loader deve trattare le immagini come dati e produrre metadati per il
    traduttore, non mappare ed eseguire direttamente.
- iPadOS 27.0 è una build beta: possibili cambiamenti ABI tra beta; i pin dei test
  vanno aggiornati ad ogni upgrade OS.

## Conseguenze

- WS-1 (loader) produce in prima battuta un *parser+relocator* che alimenta il DBT,
  non un dyld sostitutivo che esegue direttamente.
- La pipeline CI si articola in due stadi: host (veloce, ogni push) e device
  (integrazione, manuale o scheduled).
