import SwiftUI
import Combine
import UniformTypeIdentifiers

struct ContentView: View {
    @StateObject private var library = AppLibraryStore()
    @State private var importingApps = false
    @State private var showingImporter = false
    @State private var statusMessage = ""
    @State private var pairingInstalled: Bool
    @State private var launchAlert: GuestApp?
    @State private var localizationRevision = 0

    private let pairingTypes: [UTType] = [.propertyList, .data]
    private let appTypes: [UTType] = [.application, .folder]

    init() {
        _pairingInstalled = State(initialValue: PairingStore.isPairingInstalled())
    }

    var body: some View {
        NavigationStack {
            List {
                Section(L("legacy.home.runtime_section")) {
                    HStack {
                        MosaicStatusBadge(
                            pairingInstalled ? L("legacy.home.pairing_configured") : L("legacy.home.pairing_missing"),
                            status: pairingInstalled ? .ready : .warning
                        )
                        Spacer()
                        Button(L("legacy.home.configure")) {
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
                        Text(L("legacy.home.no_apps"))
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
                    Text(L("legacy.home.applications_title"))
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
                L("legacy.home.launch_unavailable"),
                isPresented: Binding(
                    get: { launchAlert != nil },
                    set: { if !$0 { launchAlert = nil } }
                )
            ) {
                Button(L("common.ok"), role: .cancel) {}
            } message: {
                Text(LF("legacy.home.runtime_unavailable_format", launchAlert?.name ?? ""))
            }
        }
        .id(localizationRevision)
        .onReceive(NotificationCenter.default.publisher(for: MosaicLocalization.languageDidChange)) { _ in
            localizationRevision = localizationRevision + 1
        }
    }

    private func handleLaunch(_ app: GuestApp) {
        switch RuntimeLauncher.launch(app) {
        case .runtimeUnavailable:
            library.markLaunched(app)
            launchAlert = app
        case .launched:
            statusMessage = LF("legacy.home.launched_format", app.name)
        }
    }

    private func handleAppImport(_ result: Result<URL, Error>) {
        switch result {
        case .failure(let error):
            statusMessage = LF("legacy.home.selection_failed_format", error.localizedDescription)
        case .success(let url):
            do {
                let app = try library.importApp(from: url)
                statusMessage = LF("legacy.home.imported_format", app.name, app.displayVersion, app.relativePath)
            } catch {
                statusMessage = LF("legacy.home.import_failed_format", error.localizedDescription)
            }
        }
    }

    private func handlePairingImport(_ result: Result<URL, Error>) {
        switch result {
        case .failure(let error):
            statusMessage = LF("legacy.home.selection_failed_format", error.localizedDescription)
        case .success(let url):
            do {
                try PairingStore.importPairingFile(from: url)
                pairingInstalled = true
                statusMessage = L("legacy.home.pairing_updated")
            } catch {
                statusMessage = LF("legacy.home.pairing_import_failed_format", error.localizedDescription)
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
                Text("\(app.bundleIdentifier ?? L("legacy.home.unknown_bundle")) • v\(app.displayVersion)")
                    .font(.caption)
                    .foregroundStyle(.secondary)
                if let last = app.lastLaunchAt {
                    Text(LF("legacy.home.last_launch_format", last.formatted(date: .abbreviated, time: .shortened)))
                        .font(.caption2)
                        .foregroundStyle(.tertiary)
                }
            }
            Spacer()
            Button(L("legacy.home.launch"), action: onLaunch)
                .buttonStyle(.bordered)
                .tint(.blue)
        }
        .padding(.vertical, 2)
    }
}
