import SwiftUI
import UniformTypeIdentifiers

struct ContentView: View {
    @StateObject private var library = AppLibraryStore()
    @State private var importingApps = false
    @State private var showingImporter = false
    @State private var statusMessage = ""
    @State private var pairingInstalled: Bool
    @State private var launchAlert: GuestApp?

    private let pairingTypes: [UTType] = [.propertyList, .data]
    private let appTypes: [UTType] = [.application, .folder]

    init() {
        _pairingInstalled = State(initialValue: PairingStore.isPairingInstalled())
    }

    var body: some View {
        NavigationStack {
            List {
                Section("Runtime Mosaic") {
                    HStack {
                        Label(
                            pairingInstalled ? "Pairing configurato" : "Pairing mancante",
                            systemImage: pairingInstalled ? "checkmark.seal.fill" : "exclamationmark.triangle.fill"
                        )
                        .foregroundStyle(pairingInstalled ? Color.green : Color.orange)
                        Spacer()
                        Button("Configura") {
                            showingImporter = true
                        }
                        .buttonStyle(.borderless)
                    }
                    if !statusMessage.isEmpty {
                        Text(statusMessage)
                            .font(.caption)
                            .foregroundStyle(.secondary)
                    }
                }

                Section {
                    if library.apps.isEmpty {
                        Text("Nessuna applicazione macOS installata.\nUsa + per importare un bundle .app.")
                            .font(.footnote)
                            .foregroundStyle(.secondary)
                    } else {
                        ForEach(library.apps) { app in
                            AppRow(app: app) {
                                handleLaunch(app)
                            }
                        }
                        .onDelete { offsets in
                            for index in offsets {
                                library.remove(library.apps[index])
                            }
                        }
                    }
                } header: {
                    Text("Applicazioni macOS")
                }
            }
            .navigationTitle("Mosaic")
            .toolbar {
                ToolbarItem(placement: .primaryAction) {
                    Button {
                        importingApps = true
                    } label: {
                        Image(systemName: "plus")
                    }
                }
            }
            .fileImporter(
                isPresented: $showingImporter,
                allowedContentTypes: pairingTypes
            ) { result in
                handlePairingImport(result)
            }
            .fileImporter(
                isPresented: $importingApps,
                allowedContentTypes: appTypes
            ) { result in
                handleAppImport(result)
            }
            .alert(
                "Lancio non disponibile",
                isPresented: Binding(
                    get: { launchAlert != nil },
                    set: { if !$0 { launchAlert = nil } }
                )
            ) {
                Button("OK", role: .cancel) {}
            } message: {
                Text("\(launchAlert?.name ?? ""): il runtime di esecuzione non è ancora collegato. Il bundle è stato importato correttamente.")
            }
        }
    }

    private func handleLaunch(_ app: GuestApp) {
        switch RuntimeLauncher.launch(app) {
        case .runtimeUnavailable:
            library.markLaunched(app)
            launchAlert = app
        case .launched:
            statusMessage = "\(app.name) avviata."
        }
    }

    private func handleAppImport(_ result: Result<URL, Error>) {
        switch result {
        case .failure(let error):
            statusMessage = "Selezione non riuscita: \(error.localizedDescription)"
        case .success(let url):
            do {
                let app = try library.importApp(from: url)
                statusMessage = "\(app.name) \(app.displayVersion) importata in Applications/\(app.relativePath)."
            } catch {
                statusMessage = "Import non riuscito: \(error.localizedDescription)"
            }
        }
    }

    private func handlePairingImport(_ result: Result<URL, Error>) {
        switch result {
        case .failure(let error):
            statusMessage = "Selezione non riuscita: \(error.localizedDescription)"
        case .success(let url):
            do {
                try PairingStore.importPairingFile(from: url)
                pairingInstalled = true
                statusMessage = "File di pairing aggiornato."
            } catch {
                statusMessage = "Import pairing non riuscito: \(error.localizedDescription)"
            }
        }
    }
}

struct AppRow: View {
    let app: GuestApp
    let onLaunch: () -> Void

    var body: some View {
        HStack {
            VStack(alignment: .leading, spacing: 4) {
                Text(app.name)
                    .font(.headline)
                Text("\(app.bundleIdentifier ?? "bundle sconosciuto") • v\(app.displayVersion)")
                    .font(.caption)
                    .foregroundStyle(.secondary)
                if let last = app.lastLaunchAt {
                    Text("Ultimo avvio: \(last.formatted(date: .abbreviated, time: .shortened))")
                        .font(.caption2)
                        .foregroundStyle(.tertiary)
                }
            }
            Spacer()
            Button("Avvia", action: onLaunch)
                .buttonStyle(.bordered)
                .tint(.blue)
        }
        .padding(.vertical, 2)
    }
}
