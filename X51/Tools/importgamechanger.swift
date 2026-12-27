// Imports only the supplied launcher's artwork and configuration. No emulator or game is downloaded.
import AppKit
import Foundation
import SwiftUI

let arguments = CommandLine.arguments
let source = URL(fileURLWithPath: arguments.count > 1 ? arguments[1] : "../GameChanger/Sources/GameChanger")
let destination = URL(fileURLWithPath: "X51/Files/System/GameChanger")
try FileManager.default.createDirectory(at: destination, withIntermediateDirectories: true)
let catalogData = try Data(contentsOf: source.appendingPathComponent("Resources/app_items.json"))
let settingsData = try Data(contentsOf: source.appendingPathComponent("Resources/gamechanger-ui.json"))
let catalog = try JSONSerialization.jsonObject(with: catalogData) as! [String: Any]
let sections = catalog["sections"] as! [[String: Any]]
let settings = (try JSONSerialization.jsonObject(with: settingsData) as! [String: Any])["GameChangerUI"] as! [String: Any]
var packed = Data()
func word(_ value: Int) { var big = UInt32(value).bigEndian; withUnsafeBytes(of: &big) { packed.append(contentsOf: $0) } }
var pictures: [(String, NSImage, Int, Int)] = []
func image(_ name: String, _ path: String, width: Int, height: Int? = nil) throws {
    let url = source.appendingPathComponent(path)
    guard let image = NSImage(contentsOf: url) else { throw NSError(domain: "Cannot read \(url.path)", code: 1) }
    pictures.append((name, image, width, height ?? Int(Double(width) * image.size.height / image.size.width)))
}
func text(_ key: String, _ text: String, size: CGFloat, medium: Bool = false) {
    guard let font = NSFont(name: medium ? "AvenirNext-Medium" : "AvenirNext-Regular", size: size) else { fatalError("Avenir Next is needed to import the original typography") }
    let attributes: [NSAttributedString.Key: Any] = [.font: font, .foregroundColor: NSColor.white]
    let string = NSAttributedString(string: text, attributes: attributes)
    let size = string.size()
    let image = NSImage(size: NSSize(width: ceil(size.width) + 2, height: ceil(size.height)))
    image.lockFocus()
    string.draw(at: NSPoint(x: 1, y: 0))
    image.unlockFocus()
    pictures.append((key, image, Int(image.size.width), Int(image.size.height)))
}
try image("background", "images/jpg/backgroundimage.jpg", width: 2560)
try image("logo", "images/logo/superbox64headerlogo.svg", width: 1024)
var icons = Set<String>()
var header = "// Imported from GameChanger's app_items.json and gamechanger-ui.json by Tools/importgamechanger.swift.\n"
header += "typedef struct { const char *name, *icon, *action, *path; int section; } LauncherItem;\n"
header += "static const LauncherItem launcherItems[] = {\n"
func quoted(_ text: String) -> String { "\"" + text.replacingOccurrences(of: "\\", with: "\\\\").replacingOccurrences(of: "\"", with: "\\\"") + "\"" }
var starts: [Int] = [], counts: [Int] = [], count = 0
for (sectionIndex, section) in sections.enumerated() {
    let name = section["name"] as! String
    text("title\(sectionIndex)", name, size: 72, medium: true)
    let items = section["items"] as! [[String: Any]]
    starts.append(count); counts.append(items.count)
    for item in items {
        let name = item["name"] as! String, icon = item["systemIcon"] as! String
        text("label\(count)", name, size: 54)
        if icons.insert(icon).inserted { try image(icon, "images/svg/\(icon).svg", width: 512, height: 512) }
        header += "    {\(quoted(name)), \(quoted(icon)), \(quoted(item["action"] as? String ?? "")), \(quoted(item["path"] as? String ?? "")), \(sectionIndex)},\n"
        count += 1
    }
}
header += "};\ntypedef struct { const char *name; int first, count; } LauncherSection;\nstatic const LauncherSection launcherSections[] = {\n"
for (index, section) in sections.enumerated() { header += "    {\(quoted(section["name"] as! String)), \(starts[index]), \(counts[index])},\n" }
header += "};\ntypedef struct { int width, height; double icon, corner, gap, label, selection, title, titleTop, clock, date, clockGap, clockTop, clockRight, hintTitle, hintSubtitle; } LauncherSizing;\nstatic const LauncherSizing launcherSizes[] = {\n"
let resolutions = settings["resolutions"] as! [String: [String: Any]]
for key in resolutions.keys.sorted(by: { Int($0.split(separator: "x")[0])! < Int($1.split(separator: "x")[0])! }) {
    let dimensions = key.split(separator: "x").map { Int($0)! }
    let entry = resolutions[key]!, carousel = entry["carousel"] as! [String: Any], title = entry["title"] as! [String: Any], clock = entry["clock"] as! [String: Any], hint = entry["shortcut"] as! [String: Any]
    let values = [carousel["iconSize"]!, carousel["cornerRadius"]!, carousel["gridSpacing"]!, carousel["labelSize"]!, carousel["selectionPadding"]!, title["size"]!, title["topPadding"]!, clock["timeSize"]!, clock["dateSize"]!, clock["spacing"]!, clock["topPadding"]!, clock["trailingPadding"]!, hint["titleSize"]!, hint["subtitleSize"]!].map { ($0 as! NSNumber).stringValue }
    header += "    {\(dimensions[0]), \(dimensions[1]), \(values.joined(separator: ", "))},\n"
}
header += "};\n"
for value in 32...126 { text("glyph\(value)", String(UnicodeScalar(value)!), size: 56, medium: true) }
text("hideMouse", "Hide Mouse", size: 24)
text("showMouse", "Show Mouse", size: 24)
text("escape", "Press esc key", size: 20)
// Render the same SwiftUI text as GameGridItemView, at 2x for fine displays.
@MainActor func gridLabel(_ key: String, _ name: String) {
    let label = Text(verbatim: name.isEmpty ? "Empty" : name)
        .foregroundColor(.white)
        .font(.system(size: 18))
        .lineLimit(2)
        .multilineTextAlignment(.center)
        .opacity(name.isEmpty ? 0.5 : 1)
        .frame(width: 160)
        .fixedSize(horizontal: false, vertical: true)
    let renderer = ImageRenderer(content: label)
    renderer.scale = 2
    guard let bitmap = renderer.cgImage else { fatalError("Cannot render grid label \(name)") }
    let image = NSImage(cgImage: bitmap, size: NSSize(width: bitmap.width, height: bitmap.height))
    pictures.append((key, image, bitmap.width, bitmap.height))
}
MainActor.assumeIsolated {
    let items = sections.flatMap { $0["items"] as! [[String: Any]] }
    for (index, item) in items.prefix(20).enumerated() {
        gridLabel("gridLabel\(index)", item["name"] as! String)
    }
}
word(0x4743494d); word(pictures.count)
for (name, image, width, height) in pictures {
    var key = Data(name.utf8); precondition(key.count < 64); key.append(Data(repeating: 0, count: 64 - key.count)); packed.append(key)
    word(width); word(height)
    let bitmap = NSBitmapImageRep(bitmapDataPlanes: nil, pixelsWide: width, pixelsHigh: height, bitsPerSample: 8, samplesPerPixel: 4, hasAlpha: true, isPlanar: false, colorSpaceName: .deviceRGB, bytesPerRow: width * 4, bitsPerPixel: 32)!
    let context = NSGraphicsContext(bitmapImageRep: bitmap)!
    NSGraphicsContext.saveGraphicsState(); NSGraphicsContext.current = context
    context.imageInterpolation = .high
    image.draw(in: NSRect(x: 0, y: 0, width: width, height: height), from: .zero, operation: .copy, fraction: 1)
    NSGraphicsContext.restoreGraphicsState()
    let bytes = bitmap.bitmapData!
    for y in 0..<height { for x in 0..<width {
        let offset = y * bitmap.bytesPerRow + x * 4
        packed.append(bytes[offset + 3]); packed.append(bytes[offset]); packed.append(bytes[offset + 1]); packed.append(bytes[offset + 2])
    } }
}
try packed.write(to: destination.appendingPathComponent("Artwork"), options: .atomic)
try catalogData.write(to: destination.appendingPathComponent("app_items.json"))
try settingsData.write(to: destination.appendingPathComponent("gamechanger-ui.json"))
try header.write(toFile: "X51/Apps/GameChangerCatalog.h", atomically: true, encoding: .utf8)
print("Imported \(count) entries, \(sections.count) sections, \(pictures.count) pictures (\(packed.count) bytes).")
