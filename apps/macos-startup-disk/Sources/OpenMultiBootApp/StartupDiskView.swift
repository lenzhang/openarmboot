// SPDX-License-Identifier: BSD-2-Clause-Patent
//
// Startup Disk panel view (OpenMultiBoot Spec 06 §5.1, macOS/Darwin).
// Zero external assets: SF Symbols only. The panel shows the discovered OS
// tiles, the current DEFAULT and pending ONCE, and drives every write through
// the MultibootController double contract (dry-run preflight + fresh read-back
// verification). It never reboots: after verification it shows the
// OS-native restart hint instead.

import SwiftUI
import OpenMultiBootClient

// MARK: - Panel catalog

/// One OS tile in the startup disk list.
struct StartupDiskEntry: Identifiable, Hashable {
    let id: String
    let title: String
    let symbolName: String
    let guarded: Bool
    let running: Bool

    /// Known boot-control targets for the reference manifest (Spec 04 §3.2).
    static let catalog: [StartupDiskEntry] = [
        StartupDiskEntry(id: "macos", title: "macOS (Native)", symbolName: "desktopcomputer", guarded: true, running: true),
        StartupDiskEntry(id: "android", title: "Android / HyperOS", symbolName: "gamecontroller", guarded: false, running: false),
        StartupDiskEntry(id: "ubuntu", title: "Ubuntu ARM64", symbolName: "server.rack", guarded: false, running: false),
        StartupDiskEntry(id: "windows", title: "Windows ARM64", symbolName: "display", guarded: false, running: false)
    ]

    /// OS ids whose anti-bootloop Health Guard is NOT enrolled; selecting
    /// them requires an explicit safety confirmation (Spec 06 §5.1).
    static let unguardedIDs: Set<String> = ["windows", "android"]

    var isUnguarded: Bool {
        Self.unguardedIDs.contains(id) || !guarded
    }
}

/// Whether a selection applies as a one-shot switch or a persistent default.
enum SelectionMode: String, CaseIterable, Identifiable {
    case once
    case persistent

    var id: Self { self }

    var label: String {
        switch self {
        case .once: return "Reboot once (ONCE)"
        case .persistent: return "Set as default (DEFAULT)"
        }
    }
}

/// Snapshot passed to the dry-run preview sheet (Spec 06 §4.1(a)).
struct PreviewState: Identifiable {
    let id = UUID()
    let entry: StartupDiskEntry
    let mode: SelectionMode
    let preflight: ControllerResult
    let pendingOnceWarning: String?
}

// MARK: - Panel model

@MainActor
final class StartupDiskPanelModel: ObservableObject {
    @Published private(set) var status: MultibootStatus?
    @Published private(set) var errorBanner: String?
    @Published private(set) var successBanner: String?
    @Published var mode: SelectionMode = .once
    @Published private(set) var busy = false

    /// Resolved CLI driver; `nil` when `multibootctl` could not be located.
    let controller: MultibootController?

    init() {
        var options = MultibootOptions()
        options.backend = .espFile
        options.stateFile = Self.defaultStateFilePath()
        if let resolved = MultibootController.resolveBinaryURL() {
            controller = MultibootController(binaryURL: resolved, options: options)
        } else {
            controller = nil
            errorBanner = MultibootError.binaryNotFound(
                diagnostic: "MULTIBOOTCTL is unset and no build/multibootctl was found relative to the package directory"
            ).guidance
        }
    }

    /// Default OMBCv1 control-file location for development hosts (the real
    /// ESP control block lives on the platform's read-only ESP bridge).
    private static func defaultStateFilePath() -> String? {
        let fileManager = FileManager.default
        guard let support = fileManager.urls(for: .applicationSupportDirectory, in: .userDomainMask).first else {
            return nil
        }
        let directory = support.appendingPathComponent("OpenMultiBoot", isDirectory: true)
        try? fileManager.createDirectory(at: directory, withIntermediateDirectories: true)
        return directory.appendingPathComponent("esp-control.bin").path
    }

    /// Command tokens for the current selection mode (Spec 04 §2.2).
    func command(for entry: StartupDiskEntry) -> [String] {
        switch mode {
        case .once:
            return ["next", entry.id]
        case .persistent:
            return ["default", entry.id]
        }
    }

    /// Fresh `status` read; failures land in the error banner (Spec 06 §3.2).
    func refresh() {
        guard let controller else { return }
        do {
            status = try controller.status()
            errorBanner = nil
        } catch {
            showError(error)
        }
    }

    /// Dry-run preflight for the preview sheet; the preflight itself may fail
    /// with a mapped error, which then goes to the banner (no write happens).
    func preview(for entry: StartupDiskEntry) -> Result<ControllerResult, MultibootError> {
        guard let controller else {
            return .failure(.binaryNotFound(diagnostic: "multibootctl is not available to this panel"))
        }
        do {
            return .success(try controller.preflight(command: command(for: entry)))
        } catch let error as MultibootError {
            return .failure(error)
        } catch {
            return .failure(.cliDefect(detail: error.localizedDescription))
        }
    }

    /// Full Spec 06 §4.1 double-contract write sequence for the selection.
    func apply(_ entry: StartupDiskEntry) -> Result<MutationOutcome, MultibootError> {
        guard let controller else {
            return .failure(.binaryNotFound(diagnostic: "multibootctl is not available to this panel"))
        }
        busy = true
        defer { busy = false }
        do {
            let outcome: MutationOutcome
            switch mode {
            case .once:
                outcome = try controller.setNext(id: entry.id)
            case .persistent:
                outcome = try controller.setDefault(id: entry.id)
            }
            status = outcome.readBack
            errorBanner = nil
            successBanner = "Write verified: control.effective_next = \(outcome.readBack.control.effectiveNext)\n"
                + MultibootController.restartHint
            return .success(outcome)
        } catch let error as MultibootError {
            showError(error)
            return .failure(error)
        } catch {
            showError(error)
            return .failure(.cliDefect(detail: error.localizedDescription))
        }
    }

    func showError(_ error: Error) {
        successBanner = nil
        if let mapped = error as? MultibootError {
            errorBanner = mapped.guidance
        } else {
            errorBanner = MultibootError.cliDefect(detail: error.localizedDescription).guidance
        }
    }

    func dismissError() {
        errorBanner = nil
    }

    /// Spec 06 §5.1: mirror the Spec 04 §4.1 hint that a pending one-shot
    /// outranks a newly set persistent default.
    func pendingOnceWarning(for entry: StartupDiskEntry) -> String? {
        guard mode == .persistent, let status, status.hasPendingOnce else {
            return nil
        }
        return "A one-shot switch (\(status.control.once)) is already pending: it will take priority over the new default on the next reboot."
    }

    /// Guard summary line for the status header.
    static func guardLine(_ status: MultibootStatus) -> String {
        let guardState = status.healthGuard
        if let maxFails = guardState.maxFails {
            return "guard: \(guardState.state) (fail_count \(guardState.failCount)/\(maxFails), rollback \(guardState.usingRollback ? "armed" : "off"))"
        }
        return "guard: \(guardState.state) (fail_count \(guardState.failCount), rollback \(guardState.usingRollback ? "armed" : "off"))"
    }
}

// MARK: - Panel view

struct StartupDiskView: View {
    @StateObject private var model = StartupDiskPanelModel()

    @State private var pendingUnguardedEntry: StartupDiskEntry?
    @State private var showUnguardedAlert = false
    @State private var previewState: PreviewState?

    var body: some View {
        VStack(alignment: .leading, spacing: 12) {
            header
            Divider()
            Picker("Selection mode", selection: $model.mode) {
                ForEach(SelectionMode.allCases) { mode in
                    Text(mode.label).tag(mode)
                }
            }
            .pickerStyle(.segmented)
            .disabled(model.status == nil || model.busy)
            osList
            Spacer(minLength: 0)
            bannerArea
        }
        .padding()
        .toolbar {
            ToolbarItem(placement: .primaryAction) {
                Button {
                    model.refresh()
                } label: {
                    Label("Reload status", systemImage: "arrow.clockwise")
                }
                .disabled(model.busy)
                .help("Read a fresh multibootctl status (never caches)")
            }
        }
        .task {
            model.refresh()
        }
        .alert("Unguarded OS selected", isPresented: $showUnguardedAlert, presenting: pendingUnguardedEntry) { entry in
            Button("Cancel", role: .cancel) {
                pendingUnguardedEntry = nil
            }
            Button("Continue") {
                pendingUnguardedEntry = nil
                presentPreview(for: entry)
            }
        } message: { entry in
            Text(
                "The anti-bootloop Health Guard is not enrolled for \(entry.id) (\(entry.title)). "
                    + "Switching to it can leave the device in a boot loop without automatic rollback. "
                    + "Only continue if you are sure this system boots cleanly."
            )
        }
        .sheet(item: $previewState) { state in
            DryRunPreviewSheet(model: model, state: state)
        }
    }

    private var header: some View {
        VStack(alignment: .leading, spacing: 6) {
            Text("OpenMultiBoot Startup Disk")
                .font(.title2.bold())
            Text("Companion per Spec 06: all writes go through the multibootctl contract; this panel never reboots.")
                .font(.callout)
                .foregroundStyle(.secondary)
            if let status = model.status {
                controlLines(status)
                Text(StartupDiskPanelModel.guardLine(status))
                    .font(.system(.caption, design: .monospaced))
                    .foregroundStyle(.secondary)
            } else {
                Text("No status available yet (backend not readable or multibootctl missing).")
                    .foregroundStyle(.secondary)
            }
        }
    }

    private func controlLines(_ status: MultibootStatus) -> some View {
        VStack(alignment: .leading, spacing: 2) {
            Text("backend: \(status.backend)")
            Text("default: \(status.control.defaultID)")
            Text("once: \(status.control.once)")
            Text("effective next: \(status.control.effectiveNext)")
        }
        .font(.system(.callout, design: .monospaced))
    }

    private var osList: some View {
        VStack(alignment: .leading, spacing: 8) {
            ForEach(StartupDiskEntry.catalog) { entry in
                StartupDiskRow(entry: entry, status: model.status) { selected in
                    beginSelection(selected)
                }
                .disabled(model.status == nil || model.busy)
            }
        }
    }

    @ViewBuilder
    private var bannerArea: some View {
        if let errorBanner = model.errorBanner {
            HStack(alignment: .top, spacing: 8) {
                Image(systemName: "exclamationmark.octagon.fill")
                    .foregroundStyle(.red)
                Text(errorBanner)
                    .font(.callout)
                Spacer()
                Button("Dismiss") { model.dismissError() }
            }
            .padding(10)
            .background(.red.opacity(0.15), in: RoundedRectangle(cornerRadius: 8))
        }
        if let successBanner = model.successBanner {
            HStack(alignment: .top, spacing: 8) {
                Image(systemName: "checkmark.seal.fill")
                    .foregroundStyle(.green)
                Text(successBanner)
                    .font(.callout)
                    .textSelection(.enabled)
                Spacer()
            }
            .padding(10)
            .background(.green.opacity(0.15), in: RoundedRectangle(cornerRadius: 8))
        }
    }

    /// Row tap flow: unguarded OS first gets the safety dialog, then every
    /// selection lands in the dry-run preview sheet before the write applies.
    private func beginSelection(_ entry: StartupDiskEntry) {
        if entry.isUnguarded {
            pendingUnguardedEntry = entry
            showUnguardedAlert = true
            return
        }
        presentPreview(for: entry)
    }

    private func presentPreview(for entry: StartupDiskEntry) {
        switch model.preview(for: entry) {
        case .success(let preflight):
            previewState = PreviewState(
                entry: entry,
                mode: model.mode,
                preflight: preflight,
                pendingOnceWarning: model.pendingOnceWarning(for: entry)
            )
        case .failure(let error):
            model.showError(error)
        }
    }
}

// MARK: - Row

private struct StartupDiskRow: View {
    let entry: StartupDiskEntry
    let status: MultibootStatus?
    let onSelect: (StartupDiskEntry) -> Void

    var body: some View {
        Button {
            onSelect(entry)
        } label: {
            HStack(spacing: 10) {
                Image(systemName: entry.symbolName)
                    .font(.title3)
                    .frame(width: 34)
                VStack(alignment: .leading, spacing: 2) {
                    Text(entry.title)
                        .font(.body.weight(.medium))
                    Text(entry.id)
                        .font(.caption)
                        .foregroundStyle(.secondary)
                }
                Spacer()
                badges
            }
            .padding(.vertical, 6)
            .padding(.horizontal, 10)
            .frame(maxWidth: .infinity, alignment: .leading)
            .background(.quaternary.opacity(0.5), in: RoundedRectangle(cornerRadius: 8))
            .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
    }

    @ViewBuilder
    private var badges: some View {
        HStack(spacing: 6) {
            if entry.running {
                Badge(text: "running", color: .green)
            }
            if status?.control.defaultID == entry.id {
                Badge(text: "default", color: .blue)
            }
            if let once = status?.control.once, once != "none", once == entry.id {
                Badge(text: "next boot", color: .orange)
            }
            if entry.isUnguarded {
                Image(systemName: "exclamationmark.triangle.fill")
                    .foregroundStyle(.yellow)
                    .help("Anti-bootloop guard not enrolled for this OS")
            }
        }
    }
}

private struct Badge: View {
    let text: String
    let color: Color

    var body: some View {
        Text(text)
            .font(.caption2.bold())
            .padding(.horizontal, 6)
            .padding(.vertical, 3)
            .background(color.opacity(0.25), in: Capsule())
            .foregroundStyle(color)
    }
}

// MARK: - Dry-run preview sheet

private struct DryRunPreviewSheet: View {
    @ObservedObject var model: StartupDiskPanelModel
    let state: PreviewState
    @Environment(\.dismiss) private var dismiss

    var body: some View {
        VStack(alignment: .leading, spacing: 10) {
            Text("Confirm: \(state.mode.label) -> \(state.entry.title)")
                .font(.headline)
            if state.entry.isUnguarded {
                Label(
                    "Guard not enrolled for \(state.entry.id): a boot loop here has no automatic rollback.",
                    systemImage: "exclamationmark.triangle.fill"
                )
                .font(.callout)
                .foregroundStyle(.orange)
            }
            if let warning = state.pendingOnceWarning {
                Label(warning, systemImage: "arrow.triangle.2.circlepath")
                    .font(.callout)
                    .foregroundStyle(.secondary)
            }
            Text("Planned command (exact argv):")
                .font(.caption.bold())
            Text(state.preflight.argv.joined(separator: " "))
                .font(.system(.caption, design: .monospaced))
                .textSelection(.enabled)
                .frame(maxWidth: .infinity, alignment: .leading)
            Text("Dry-run result (before/after JSON):")
                .font(.caption.bold())
            ScrollView {
                Text(state.preflight.jsonText)
                    .font(.system(.caption, design: .monospaced))
                    .textSelection(.enabled)
                    .frame(maxWidth: .infinity, alignment: .leading)
            }
            .frame(maxHeight: 220)
            HStack {
                Button("Cancel") { dismiss() }
                Button("Apply write") {
                    switch model.apply(state.entry) {
                    case .success, .failure:
                        dismiss()
                    }
                }
                .keyboardShortcut(.defaultAction)
                .disabled(model.busy)
            }
        }
        .padding(16)
        .frame(width: 560, height: 420)
    }
}
