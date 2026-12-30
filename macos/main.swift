import Foundation
import SwiftUI

let arguments = CommandLine.arguments
if (2...3).contains(arguments.count), arguments[1] == "--check" {
    let config = arguments.count == 3 ? URL(fileURLWithPath: arguments[2]) : nil
    let report = Quota.fetch(config: config)
    FileHandle.standardOutput.write(try JSONEncoder().encode(report))
} else {
    AIQuotaApp.main()
}
