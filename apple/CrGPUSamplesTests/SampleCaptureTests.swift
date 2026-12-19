// Each sample's iOS capture against the same reference picture as the
// desktop's (SAMPLES_TODO.md M7, rule 4): every variant of every sample
// this build holds, run head-less through the framework's host calls for
// the desktop's 300 frames, its last frame captured and compared within the
// sample's tolerance (Tools/imgcmp.c's rules). A sample that can't run here
// is reported unavailable with its reason (rule 5), never failed.
//
// The pictures come from build-apple/expected/ (apple/make-test-expected.sh):
// references/<Sample>/ (the sample's reference/ folder) and
// macos/<Sample>/<variant>.png (the Mac's capture of the same commit). A
// capture matches its reference; where the Mac's own capture already
// differs from that reference (02a's baseline), it matches the Mac's
// instead, and the test says so.

@testable import CrGPUSamples
import CSamples
import CoreGraphics
import ImageIO
import QuartzCore
import XCTest

final class SampleCaptureTests: XCTestCase {
	static let frames = "300"

	var expected: URL {
		Bundle(for: SampleCaptureTests.self).resourceURL!.appendingPathComponent("expected")
	}

	func testEverySampleMatchesItsReference() throws {
		let folder = (Bundle.main.resourceURL?.appendingPathComponent("SampleData").path ?? "") + "/"
		let scratch = FileManager.default.temporaryDirectory.appendingPathComponent("captures")
		try FileManager.default.createDirectory(at: scratch, withIntermediateDirectories: true)
		var summary: [String] = []
		for sample in SampleInfo.all() {
			for variant in sample.variants {
				let label = "\(sample.name) \(variant.name)"
				let capture = scratch.appendingPathComponent("\(sample.name)-\(variant.name).png")
				try? FileManager.default.removeItem(at: capture)
				let (code, reason) = run(sample, variant: variant, folder: folder, capture: capture.path)
				if code == SAMPLE_EXIT_FEATURE_MISSING {
					summary.append("UNAVAILABLE \(label): \(reason)")
					continue
				}
				guard code == SAMPLE_EXIT_SUCCESS else {
					XCTFail("\(label): exit \(code): \(reason)")
					summary.append("FAIL \(label): \(reason)")
					continue
				}
				let suffix = variant.name == "default" ? "" : "-\(variant.name)"
				let references = expected.appendingPathComponent("references/\(sample.name)")
				let tolerance = Tolerance(file: references.appendingPathComponent("tolerance.txt"))
				let reference = references.appendingPathComponent("vulkan-radv\(suffix).png")
				let metal = references.appendingPathComponent("metal-apple\(suffix).png")
				let macos = expected.appendingPathComponent("macos/\(sample.name)/\(variant.name).png")
				let chosen = FileManager.default.fileExists(atPath: metal.path) ? metal : reference
				let againstReference = compare(capture, chosen, tolerance)
				if againstReference.pass {
					summary.append("PASS \(label): against \(chosen.lastPathComponent): \(againstReference.detail)")
					continue
				}
				// The Mac's own capture: if it differs from the reference too,
				// the iOS capture is held to the Mac's.
				let macAgainstReference = compare(macos, chosen, tolerance)
				let againstMac = compare(capture, macos, tolerance)
				if !macAgainstReference.pass && againstMac.pass {
					summary.append("PASS \(label): against the Mac's capture (which differs from \(chosen.lastPathComponent) too: "
						+ "\(macAgainstReference.detail)): \(againstMac.detail)")
				} else {
					XCTFail("\(label): against \(chosen.lastPathComponent): \(againstReference.detail); against the Mac's: \(againstMac.detail)")
					// The capture, kept with the result, to be looked at.
					let picture = XCTAttachment(contentsOfFile: capture)
					picture.name = "\(sample.name)-\(variant.name).png"
					picture.lifetime = .keepAlways
					add(picture)
					summary.append("FAIL \(label): \(againstReference.detail); against the Mac's: \(againstMac.detail)")
				}
			}
		}
		let text = summary.joined(separator: "\n")
		print("SampleCaptureTests summary:\n\(text)")
		let attachment = XCTAttachment(string: text)
		attachment.name = "summary"
		attachment.lifetime = .keepAlways
		add(attachment)
	}

	/// The iOS surface (M7b's "Found while planning"): HelloTriangle on a
	/// CAMetalLayer handed over as the window handle, so through
	/// crgpu_surface_create(), the swap chain and its presents, its last
	/// frame captured from the drawable and matched to its reference.
	func testSampleOnAMetalLayer() throws {
		let sample = try XCTUnwrap(SampleInfo.all().first { $0.name == "HelloTriangle" })
		let layer = CAMetalLayer()
		layer.frame = CGRect(x: 0, y: 0, width: 640, height: 360)
		layer.contentsScale = 2
		let capture = FileManager.default.temporaryDirectory.appendingPathComponent("layer-HelloTriangle.png")
		try? FileManager.default.removeItem(at: capture)
		var host = sample_host_desc()
		host.window_handle = Unmanaged.passUnretained(layer).toOpaque()
		host.width = 1280
		host.height = 720
		var reason = [CChar](repeating: 0, count: Int(SAMPLE_REASON_SIZE))
		var app: OpaquePointer?
		let code = SampleHost.withArgv([sample.name, "--frames", "30", "--capture", capture.path]) { argc, argv in
			sample_host_create(sample.entry, &host, argc, argv, &app, &reason, reason.count)
		}
		XCTAssertEqual(code, SAMPLE_EXIT_SUCCESS, String(cString: reason))
		guard let app else { return }
		var result = UInt32(SAMPLE_FRAME_DONE)
		var frames = 0
		while result == UInt32(SAMPLE_FRAME_DONE) || result == UInt32(SAMPLE_FRAME_SKIPPED), frames < 10_000 {
			result = sample_host_frame(app, 0)
			frames += 1
		}
		sample_host_destroy(app)
		XCTAssertEqual(result, UInt32(SAMPLE_FRAME_FINISHED))
		let reference = expected.appendingPathComponent("references/HelloTriangle/vulkan-radv.png")
		let outcome = compare(capture, reference, Tolerance(file: expected.appendingPathComponent("references/HelloTriangle/tolerance.txt")))
		print("HelloTriangle on a CAMetalLayer: \(outcome.detail)")
		XCTAssertTrue(outcome.pass, outcome.detail)
	}

	/// The sample run head-less, its last frame captured: the exit code and reason.
	private func run(_ sample: SampleInfo, variant: SampleInfo.VariantInfo, folder: String, capture: String) -> (Int32, String) {
		var host = sample_host_desc()
		var reason = [CChar](repeating: 0, count: Int(SAMPLE_REASON_SIZE))
		var app: OpaquePointer?
		let arguments = [sample.name, "--frames", Self.frames, "--capture", capture] + variant.arguments
		let code = folder.withCString { pointer -> Int32 in
			host.file_folder = pointer
			return SampleHost.withArgv(arguments) { argc, argv in
				sample_host_create(sample.entry, &host, argc, argv, &app, &reason, reason.count)
			}
		}
		guard code == SAMPLE_EXIT_SUCCESS, let app else { return (code, String(cString: reason)) }
		var result = UInt32(SAMPLE_FRAME_DONE)
		var frames = 0
		while result == UInt32(SAMPLE_FRAME_DONE) || result == UInt32(SAMPLE_FRAME_SKIPPED), frames < 100_000 {
			result = sample_host_frame(app, 0)
			frames += 1
		}
		sample_host_destroy(app)
		if result != UInt32(SAMPLE_FRAME_FINISHED) { return (SAMPLE_EXIT_FAILURE, "a frame failed") }
		return (SAMPLE_EXIT_SUCCESS, "")
	}
}

/// imgcmp's tolerance: a pixel differs when a channel is off by more than
/// `threshold`; over `sharePercent` of pixels differing, or any channel off
/// by more than `max`, or another size, fails.
struct Tolerance {
	var threshold = 2
	var sharePercent = 0.1
	var max = 48

	init(file: URL) {
		guard let text = try? String(contentsOf: file, encoding: .utf8) else { return }
		for line in text.split(separator: "\n") {
			let words = line.split(separator: "#", maxSplits: 1).first?.split(separator: " ") ?? []
			guard words.count == 2 else { continue }
			switch words[0] {
			case "threshold": threshold = Int(words[1]) ?? threshold
			case "share_percent": sharePercent = Double(words[1]) ?? sharePercent
			case "max": max = Int(words[1]) ?? max
			default: break
			}
		}
	}
}

func compare(_ a: URL, _ b: URL, _ tolerance: Tolerance) -> (pass: Bool, detail: String) {
	guard let first = rgba(a) else { return (false, "\(a.lastPathComponent) unreadable") }
	guard let second = rgba(b) else { return (false, "\(b.lastPathComponent) unreadable") }
	guard first.width == second.width, first.height == second.height else {
		return (false, "sizes differ: \(first.width)x\(first.height) and \(second.width)x\(second.height)")
	}
	var differing = 0
	var largest = 0
	for p in 0..<(first.width * first.height) {
		var off = false
		for c in 0..<3 {
			let d = abs(Int(first.pixels[p * 4 + c]) - Int(second.pixels[p * 4 + c]))
			largest = Swift.max(largest, d)
			if d > tolerance.threshold { off = true }
		}
		if off { differing += 1 }
	}
	let share = Double(differing) * 100 / Double(first.width * first.height)
	let pass = share <= tolerance.sharePercent && largest <= tolerance.max
	return (pass, String(format: "%d pixels differ by more than %d (%.4f%%, allowed %.4f%%); largest %d (allowed %d)",
	                     differing, tolerance.threshold, share, tolerance.sharePercent, largest, tolerance.max))
}

/// A PNG as 8-bit RGBA, unpremultiplied as written (alpha 255).
func rgba(_ url: URL) -> (width: Int, height: Int, pixels: [UInt8])? {
	guard let source = CGImageSourceCreateWithURL(url as CFURL, nil),
	      let image = CGImageSourceCreateImageAtIndex(source, 0, nil) else { return nil }
	let width = image.width
	let height = image.height
	var pixels = [UInt8](repeating: 0, count: width * height * 4)
	let drawn = pixels.withUnsafeMutableBytes { raw -> Bool in
		guard let context = CGContext(data: raw.baseAddress, width: width, height: height, bitsPerComponent: 8, bytesPerRow: width * 4,
		                              space: CGColorSpace(name: CGColorSpace.sRGB)!,
		                              bitmapInfo: CGImageAlphaInfo.noneSkipLast.rawValue) else { return false }
		context.draw(image, in: CGRect(x: 0, y: 0, width: width, height: height))
		return true
	}
	return drawn ? (width, height, pixels) : nil
}
