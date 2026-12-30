import Foundation

enum QuotaTone: String, Codable {
    case normal, caution, critical

    // A reached limit is critical: bold red.
    static func exhausted(_ label: String) -> Self { .critical }
}

struct QuotaRow: Codable {
    var label: String
    var detail: String
    var usedPercent: Double? = nil
    var reset: String? = nil
    var tone: QuotaTone = .normal
}

struct QuotaService: Codable {
    var name: String
    var plan: String? = nil
    var rows: [QuotaRow] = []
}

struct QuotaReport: Codable {
    var exitCode: Int
    var services: [QuotaService] = []
    var message: String? = nil
}

enum Quota {
    private static let titles = ["Claude", "ChatGPT (Codex)", "Gemini (Antigravity)", "Hermes", "Kimi"]
    private static let percent = try! NSRegularExpression(pattern:
        #"^(.+?)\s+\[[#-]{20}\]\s*(\d+(?:\.\d+)?) / 100 % verbraucht,\s*(\d+(?:\.\d+)?) % uebrig$"#)
    private static let numberRow = try! NSRegularExpression(pattern: #"^(.+?)\s+(\d+(?:\.\d+)? .+)$"#)

    static var bundledConfig: URL? { Bundle.main.url(forResource: "aiquota", withExtension: "conf") }

    static func fetch(config explicitConfig: URL? = nil) -> QuotaReport {
        guard let config = explicitConfig ?? bundledConfig else {
            return QuotaReport(exitCode: 2, message: "aiquota.conf fehlt im App-Paket. Bitte die App neu bauen.")
        }
        guard let executable = Bundle.main.url(forAuxiliaryExecutable: "aiquota-engine") else {
            return QuotaReport(exitCode: 2, message: "App-Bestandteile fehlen. Bitte die App neu bauen.")
        }

        let home = FileManager.default.homeDirectoryForCurrentUser
        var env = ProcessInfo.processInfo.environment
        env["HOME"] = home.path
        // Finder doesn't start a login shell. Use known CLI install locations, never source shell profiles.
        env["PATH"] = ["/usr/bin", "/bin", "/usr/sbin", "/sbin", "/opt/homebrew/bin", "/usr/local/bin"].joined(separator: ":")
            + ":" + [".local/bin", "bin", ".hermes/hermes-agent/.hermes/bin", ".kimi-code/bin"]
                .map { home.appendingPathComponent($0).path }.joined(separator: ":")
        let process = Process()
        process.executableURL = executable
        process.arguments = ["-n", "-c", config.path]
        process.currentDirectoryURL = home
        process.environment = env
        let pipe = Pipe()
        process.standardOutput = pipe
        process.standardError = pipe
        do {
            try process.run()
            let output = pipe.fileHandleForReading.readDataToEndOfFile()
            process.waitUntilExit()
            return parse(String(decoding: output, as: UTF8.self), code: Int(process.terminationStatus))
        } catch {
            return QuotaReport(exitCode: 2, message: "Die Abfrage konnte nicht gestartet werden: \(error.localizedDescription)")
        }
    }

    private static func groups(_ regex: NSRegularExpression, in text: String) -> [String]? {
        guard let match = regex.firstMatch(in: text, range: NSRange(text.startIndex..., in: text)) else { return nil }
        return (1..<match.numberOfRanges).compactMap { Range(match.range(at: $0), in: text).map { String(text[$0]) } }
    }

    private static func parse(_ output: String, code: Int) -> QuotaReport {
        var report = QuotaReport(exitCode: code)
        var notes: [String] = []
        for raw in output.split(whereSeparator: \.isNewline) {
            let line = raw.trimmingCharacters(in: .whitespaces)
            if titles.contains(line), !raw.hasPrefix(" ") {
                report.services.append(QuotaService(name: line))
                continue
            }
            guard !line.isEmpty else { continue }
            guard !report.services.isEmpty, raw.hasPrefix(" ") else { notes.append(line); continue }
            let i = report.services.count - 1
            if line.hasPrefix("Tarif: ") {
                report.services[i].plan = String(line.dropFirst(7))
            } else if (line.hasPrefix("Reset: ") || line.hasPrefix("LIMIT ERREICHT, wieder frei: ")),
                      let j = report.services[i].rows.indices.last {
                if line.hasPrefix("Reset: ") {
                    report.services[i].rows[j].reset = line
                } else {
                    report.services[i].rows[j].reset = "Limit erreicht · " + line.dropFirst("LIMIT ERREICHT, ".count)
                    report.services[i].rows[j].tone = .exhausted(report.services[i].rows[j].label)
                }
            } else if let parts = groups(percent, in: line), parts.count == 3, let used = Double(parts[1]), used.isFinite {
                report.services[i].rows.append(QuotaRow(label: parts[0].replacingOccurrences(of: "Grosse ", with: "Große "),
                    detail: "\(parts[1]) % belegt · \(parts[2]) % frei", usedPercent: used))
            } else if let parts = groups(numberRow, in: line), parts.count == 2,
                      parts[1].contains(" verbraucht") || parts[1].hasSuffix(" uebrig") {
                report.services[i].rows.append(QuotaRow(label: parts[0].trimmingCharacters(in: .whitespaces),
                    detail: parts[1].replacingOccurrences(of: " uebrig", with: " übrig")))
            } else {
                let tone: QuotaTone
                if line.hasPrefix("Fehler:") || line.hasPrefix("GESPERRT:") { tone = .critical }
                else if line.hasPrefix("PAUSIERT:") { tone = .caution }
                else { tone = .normal }
                report.services[i].rows.append(QuotaRow(label: "", detail: line, tone: tone))
            }
        }
        if !notes.isEmpty { report.message = notes.joined(separator: "\n") }
        if report.services.isEmpty && report.message == nil { report.message = "Keine Kontingentdaten erhalten." }
        return report
    }
}
