import CoreGraphics
import Foundation
import ImageIO
import UniformTypeIdentifiers

// An instrument dial with a mint usage arc and a small amber limit marker.
let space = CGColorSpace(name: CGColorSpace.sRGB)!
func color(_ rgb: UInt32, alpha: CGFloat = 1) -> CGColor {
    let channels = [CGFloat((rgb >> 16) & 255), CGFloat((rgb >> 8) & 255), CGFloat(rgb & 255)]
    return CGColor(colorSpace: space, components: channels.map { $0 / 255 } + [alpha])!
}
func gradient(_ colors: [CGColor]) -> CGGradient {
    CGGradient(colorsSpace: space, colors: colors as CFArray, locations: nil)!
}
func point(_ radius: CGFloat, _ degrees: CGFloat) -> CGPoint {
    let radians = degrees * .pi / 180
    return CGPoint(x: 512 + radius * cos(radians), y: 506 + radius * sin(radians))
}

func render(_ size: Int) -> CGImage {
    let ctx = CGContext(data: nil, width: size, height: size, bitsPerComponent: 8, bytesPerRow: 0,
                        space: space, bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)!
    ctx.scaleBy(x: CGFloat(size) / 1024, y: CGFloat(size) / 1024)
    let tile = CGPath(roundedRect: CGRect(x: 66, y: 72, width: 892, height: 892),
                      cornerWidth: 207, cornerHeight: 207, transform: nil)
    ctx.saveGState()
    ctx.setShadow(offset: CGSize(width: 0, height: -21), blur: 40, color: color(0x041b26, alpha: 0.48))
    ctx.setFillColor(color(0x112a38)); ctx.addPath(tile); ctx.fillPath()
    ctx.restoreGState()
    ctx.saveGState()
    ctx.addPath(tile); ctx.clip()
    ctx.drawLinearGradient(gradient([color(0x244658), color(0x10212c), color(0x0c161f)]),
                           start: CGPoint(x: 220, y: 895), end: CGPoint(x: 815, y: 125),
                           options: [.drawsBeforeStartLocation, .drawsAfterEndLocation])
    ctx.drawRadialGradient(gradient([color(0x247c79, alpha: 0.41), color(0x247c79, alpha: 0)]),
                           startCenter: CGPoint(x: 325, y: 670), startRadius: 0,
                           endCenter: CGPoint(x: 325, y: 670), endRadius: 510, options: [])
    ctx.setLineWidth(5); ctx.setStrokeColor(color(0xb1e8e4, alpha: 0.20)); ctx.addPath(tile); ctx.strokePath()
    ctx.restoreGState()

    let center = CGPoint(x: 512, y: 506)
    let outerRing = CGRect(x: 209, y: 203, width: 606, height: 606)
    ctx.saveGState()
    ctx.setShadow(offset: CGSize(width: 0, height: -14), blur: 24, color: color(0x000a11, alpha: 0.62))
    ctx.setFillColor(color(0x122631)); ctx.fillEllipse(in: outerRing)
    ctx.restoreGState()
    ctx.setStrokeColor(color(0x446371)); ctx.setLineWidth(4); ctx.strokeEllipse(in: outerRing)
    ctx.setStrokeColor(color(0x244653)); ctx.setLineWidth(3)
    ctx.strokeEllipse(in: CGRect(x: 325, y: 319, width: 374, height: 374))

    func arc(from: CGFloat, to: CGFloat, width: CGFloat, tint: CGColor) {
        ctx.beginPath(); ctx.setLineCap(.round); ctx.setStrokeColor(tint); ctx.setLineWidth(width)
        ctx.addArc(center: center, radius: 230, startAngle: to * .pi / 180,
                   endAngle: from * .pi / 180, clockwise: false)
        ctx.strokePath()
    }
    arc(from: 225, to: -45, width: 37, tint: color(0x2d4d5d))
    arc(from: 225, to: 56, width: 37, tint: color(0x54e2b4))
    arc(from: -28, to: -45, width: 37, tint: color(0xffba6c))

    ctx.setLineCap(.round)
    for i in 0...12 {
        let angle = CGFloat(225) - CGFloat(i) * 22.5
        ctx.setStrokeColor(color(0x9dbac6, alpha: i % 3 == 0 ? 0.86 : 0.42))
        ctx.setLineWidth(i % 3 == 0 ? 6 : 4)
        ctx.move(to: point(i % 3 == 0 ? 262 : 268, angle)); ctx.addLine(to: point(281, angle)); ctx.strokePath()
    }
    let needle = CGMutablePath()
    needle.move(to: point(166, 56)); needle.addLine(to: point(26, 148))
    needle.addLine(to: point(55, 236)); needle.addLine(to: point(27, 326)); needle.closeSubpath()
    ctx.setFillColor(color(0xe8fff5)); ctx.addPath(needle); ctx.fillPath()
    ctx.setFillColor(color(0x70ecbf)); ctx.fillEllipse(in: CGRect(x: 484, y: 478, width: 56, height: 56))
    ctx.setFillColor(color(0x183d45)); ctx.fillEllipse(in: CGRect(x: 496, y: 490, width: 32, height: 32))
    ctx.setFillColor(color(0x40616d)); ctx.fill(CGRect(x: 469, y: 313, width: 86, height: 6))
    return ctx.makeImage()!
}

let folder = URL(fileURLWithPath: CommandLine.arguments[1], isDirectory: true)
try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
for base in [16, 32, 128, 256, 512] {
    for scale in [1, 2] {
        let suffix = scale == 1 ? "" : "@2x"
        let url = folder.appendingPathComponent("icon_\(base)x\(base)\(suffix).png")
        let png = CGImageDestinationCreateWithURL(url as CFURL, UTType.png.identifier as CFString, 1, nil)!
        CGImageDestinationAddImage(png, render(base * scale), nil)
        guard CGImageDestinationFinalize(png) else { throw CocoaError(.fileWriteUnknown) }
    }
}
