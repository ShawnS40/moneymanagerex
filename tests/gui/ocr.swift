// Print the text of a screenshot (macOS only): swift ocr.swift <image>
import AppKit
import Vision

guard CommandLine.arguments.count == 2,
      let image = NSImage(contentsOfFile: CommandLine.arguments[1]),
      let cgImage = image.cgImage(forProposedRect: nil, context: nil, hints: nil)
else { fatalError("usage: ocr.swift <image>") }

let request = VNRecognizeTextRequest()
request.recognitionLevel = .accurate
request.usesLanguageCorrection = false
try VNImageRequestHandler(cgImage: cgImage).perform([request])
for result in request.results ?? [] {
    print(result.topCandidates(1).first?.string ?? "")
}
