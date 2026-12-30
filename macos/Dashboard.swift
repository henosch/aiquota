import AppKit
import SwiftUI

struct AIQuotaApp: App {
    @StateObject private var model = DashboardModel()

    var body: some Scene {
        // Use an explicit scene ID so the previous, shorter window isn't restored.
        WindowGroup("AIQuota", id: "quota-dashboard") {
            Dashboard(model: model)
                .frame(minWidth: 520, idealWidth: 900, minHeight: 430, idealHeight: 820)
                .background(WindowInitialSize(width: 900, height: 820))
                .task { if model.lastUpdated == nil { model.refresh() } }
        }
        .commands {
            CommandGroup(replacing: .newItem) { }
            CommandMenu("Kontingente") {
                Button("Aktualisieren", action: model.refresh)
                    .keyboardShortcut("r", modifiers: .command)
                    .disabled(model.loading)
                Button("Konfiguration im Finder zeigen", action: model.revealConfig)
            }
        }
    }
}

@MainActor final class DashboardModel: ObservableObject {
    @Published var report: QuotaReport?
    @Published var loading = false
    @Published var lastUpdated: Date?
    @Published var configError: String?

    func refresh() {
        guard !loading else { return }
        loading = true
        Task {
            let result = await Task.detached(priority: .userInitiated) { Quota.fetch() }.value
            report = result
            lastUpdated = Date()
            loading = false
        }
    }

    func revealConfig() {
        guard let url = Quota.bundledConfig else {
            configError = "aiquota.conf fehlt im App-Paket."
            return
        }
        NSWorkspace.shared.activateFileViewerSelecting([url])
    }
}

private struct Dashboard: View {
    @ObservedObject var model: DashboardModel
    @Environment(\.colorScheme) private var scheme

    private func adaptive(_ light: UInt32, _ dark: UInt32) -> Color {
        let rgb = scheme == .dark ? dark : light
        return Color(red: Double((rgb >> 16) & 255) / 255, green: Double((rgb >> 8) & 255) / 255,
                     blue: Double(rgb & 255) / 255)
    }

    private var accent: Color { adaptive(0x086A53, 0x55DDB6) }

    private func providerColor(_ name: String) -> Color {
        switch name {
        case "Claude": return adaptive(0xF0BB00, 0xFFE14A)
        case "ChatGPT (Codex)": return adaptive(0xCF6F00, 0xFFA35C)
        case "Gemini (Antigravity)": return adaptive(0x245CA9, 0x84BDFF)
        case "Hermes": return adaptive(0x6841AB, 0xC8ABFF)
        case "Kimi": return adaptive(0x0E7490, 0x4ECDC4)
        default: return .primary
        }
    }

    private func statusColor(_ tone: QuotaTone) -> Color {
        switch tone {
        case .normal: return accent
        case .caution: return adaptive(0x855400, 0xFFD275)
        case .critical: return adaptive(0xB12536, 0xFF8995)
        }
    }

    var body: some View {
        VStack(spacing: 0) {
            header
            Divider()
            if model.report == nil {
                VStack(spacing: 8) {
                    ProgressView().controlSize(.small).tint(accent)
                    Text("Kontingente werden abgefragt …").foregroundStyle(.secondary)
                        .accessibilityAddTraits(.updatesFrequently)
                }
                .frame(maxWidth: .infinity, maxHeight: .infinity)
            } else if let report = model.report {
                ScrollView {
                    VStack(alignment: .leading, spacing: 7) {
                        if let message = report.message {
                            Label(message, systemImage: "exclamationmark.triangle")
                                .font(.system(size: 14)).foregroundStyle(statusColor(.critical)).textSelection(.enabled)
                                .frame(maxWidth: .infinity, alignment: .leading)
                                .padding(9).background(.background, in: RoundedRectangle(cornerRadius: 9))
                        }
                        ForEach(report.services, id: \.name) { service in providerCard(service) }
                    }
                    .frame(maxWidth: 780).padding(.horizontal, 12).padding(.vertical, 8)
                    .frame(maxWidth: .infinity)
                }
            }
        }
        .background(Color(nsColor: .windowBackgroundColor))
        .alert("Konfiguration nicht gefunden", isPresented: Binding(
            get: { model.configError != nil }, set: { if !$0 { model.configError = nil } }
        )) {
            Button("OK", role: .cancel) { model.configError = nil }
        } message: {
            Text(model.configError ?? "")
        }
    }

    private var header: some View {
        HStack(spacing: 9) {
            Image(systemName: "gauge").font(.system(size: 19, weight: .medium))
                .foregroundStyle(accent).frame(width: 32, height: 32)
                .background(accent.opacity(0.12), in: RoundedRectangle(cornerRadius: 8))
                .accessibilityHidden(true)
            VStack(alignment: .leading, spacing: 1) {
                Text("KI-Kontingente").font(.system(size: 22, weight: .semibold)).foregroundStyle(.primary)
                    .accessibilityAddTraits(.isHeader)
                if model.loading {
                    Text("Abfrage läuft …")
                } else if let date = model.lastUpdated {
                    if model.report?.exitCode == 1 {
                        Text("Teilweise abgefragt · \(date.formatted(date: .omitted, time: .shortened))")
                    } else if model.report?.exitCode == 0 {
                        Text("Stand: \(date.formatted(date: .omitted, time: .shortened))")
                    } else {
                        Text("Abfrage fehlgeschlagen")
                    }
                } else {
                    Text("Verbrauch und Reset-Zeiten")
                }
            }
            .font(.system(size: 13)).foregroundStyle(.secondary)
            Spacer()
            if model.loading { ProgressView().controlSize(.small).accessibilityHidden(true) }
            Button(action: model.refresh) {
                Label("Aktualisieren", systemImage: "arrow.clockwise")
            }
            .disabled(model.loading)
            Button(action: model.revealConfig) {
                Image(systemName: "gearshape")
            }
            .help("Konfiguration im Finder zeigen").accessibilityLabel(Text("Konfiguration im Finder zeigen"))
        }
        .controlSize(.regular).padding(.horizontal, 12).padding(.vertical, 7)
    }

    private func providerCard(_ service: QuotaService) -> some View {
        let tint = providerColor(service.name)
        return VStack(alignment: .leading, spacing: 3) {
            HStack(spacing: 6) {
                Circle().fill(tint).frame(width: 7, height: 7).accessibilityHidden(true)
                Text(service.name).font(.system(size: 17, weight: .semibold)).foregroundStyle(tint)
                    .accessibilityAddTraits(.isHeader)
                Spacer(minLength: 6)
                if let plan = service.plan {
                    Text(plan).font(.system(size: 13, weight: .medium)).foregroundStyle(tint)
                        .padding(.horizontal, 7).padding(.vertical, 1)
                        .background(tint.opacity(0.14), in: Capsule())
                        .accessibilityLabel(Text("Tarif: \(plan)"))
                }
            }
            ForEach(service.rows.indices, id: \.self) { i in
                if i > 0 { Divider().opacity(0.65) }
                reading(service.rows[i])
            }
        }
        .padding(.horizontal, 10).padding(.vertical, 6)
        .frame(maxWidth: .infinity, alignment: .leading)
        .background(Color(nsColor: .controlBackgroundColor), in: RoundedRectangle(cornerRadius: 9))
        .overlay(RoundedRectangle(cornerRadius: 9).strokeBorder(tint.opacity(0.28)))
    }

    private func reading(_ row: QuotaRow) -> some View {
        let tint = statusColor(row.tone)
        return VStack(alignment: .leading, spacing: 2) {
            HStack(alignment: .firstTextBaseline, spacing: 8) {
                if !row.label.isEmpty {
                    Text(row.label).font(.system(size: 14, weight: .medium))
                    Spacer(minLength: 4)
                }
                Text(row.detail).font(.system(size: 14, weight: row.tone == .critical ? .bold : (row.usedPercent != nil ? .medium : .regular)).monospacedDigit())
                    .foregroundStyle(row.usedPercent != nil || row.tone != .normal ? tint : Color.primary)
                    .multilineTextAlignment(row.label.isEmpty ? .leading : .trailing)
            }
            .textSelection(.enabled)
            if row.usedPercent != nil || row.reset != nil {
                HStack(spacing: 8) {
                    if let used = row.usedPercent {
                        GeometryReader { proxy in
                            ZStack(alignment: .leading) {
                                Capsule().fill(tint.opacity(0.15))
                                Capsule().fill(tint).frame(width: proxy.size.width * min(max(used / 100, 0), 1))
                            }
                        }
                        .frame(height: 5).accessibilityHidden(true)
                    } else {
                        Spacer(minLength: 0)
                    }
                    if let reset = row.reset {
                        Label(reset, systemImage: row.tone == .normal ? "clock" : "exclamationmark.circle")
                            .font(.system(size: 13, weight: row.tone == .critical ? .semibold : .regular).monospacedDigit())
                            .foregroundStyle(row.tone == .normal ? Color.secondary : tint)
                            .multilineTextAlignment(.trailing)
                            .textSelection(.enabled)
                            .layoutPriority(1)
                    }
                }
            }
        }
    }
}

private struct WindowInitialSize: NSViewRepresentable {
    let width: CGFloat
    let height: CGFloat

    final class ProbeView: NSView {
        var onWindow: ((NSWindow) -> Void)?
        private var configuredWindow: ObjectIdentifier?

        override func viewDidMoveToWindow() {
            super.viewDidMoveToWindow()
            guard let window else { return }
            let id = ObjectIdentifier(window)
            guard configuredWindow != id else { return }
            configuredWindow = id
            DispatchQueue.main.async { [weak window, onWindow] in
                guard let window else { return }
                onWindow?(window)
            }
        }
    }

    func makeNSView(context: Context) -> ProbeView {
        let view = ProbeView()
        view.onWindow = { [width, height] window in
            let visible = (window.screen ?? NSScreen.main)?.visibleFrame
            let maxW = visible.map { $0.width - 24 } ?? width
            let maxH = visible.map { $0.height - 24 } ?? height
            let newW = min(max(window.frame.width, width), maxW)
            let newH = min(max(window.frame.height, height), maxH)
            guard newW != window.frame.width || newH != window.frame.height else { return }
            var frame = window.frame
            let top = frame.maxY
            frame.size = NSSize(width: newW, height: newH)
            frame.origin.y = top - newH
            if let visible {
                frame.origin.x = min(max(frame.origin.x, visible.minX), visible.maxX - frame.width)
                frame.origin.y = min(max(frame.origin.y, visible.minY), visible.maxY - frame.height)
            }
            window.setFrame(frame, display: true)
        }
        return view
    }

    func updateNSView(_ nsView: ProbeView, context: Context) {}
}
