// The app's host for one sample (SAMPLES_TODO.md M7b): every call into the
// samples' framework (sample_framework.h's host calls) runs on one serial
// queue, the render context, so the app's main thread never waits on the
// GPU. One sample is alive at a time: a new one destroys the last.
// Swift calls the framework only, never Carrottus: the CAMetalLayer is
// handed over as the host's window handle.

import CSamples
import Foundation
import QuartzCore

/// A sample from the binary's list, as the app shows it.
struct SampleInfo: Identifiable, Hashable {
	let index: UInt32
	let name: String
	let variants: [VariantInfo]
	var id: UInt32 { index }

	struct VariantInfo: Hashable {
		let name: String
		let arguments: [String]
	}

	/// Every sample this build holds, from samples_list.h: names only, so
	/// the list is shown before any device is made (the Launch rules).
	static func all() -> [SampleInfo] {
		(0..<samples_count).map { i in
			let sample = samples_list_at(i)!.pointee
			var variants: [VariantInfo] = []
			for v in 0..<Int(sample.variant_count) {
				let variant = sample.variants[v]
				let arguments = withUnsafeBytes(of: variant.arguments) { raw -> [String] in
					let pointers = raw.bindMemory(to: UnsafePointer<CChar>?.self)
					return (0..<Int(variant.argument_count)).compactMap { pointers[$0].map { String(cString: $0) } }
				}
				variants.append(VariantInfo(name: String(cString: variant.name), arguments: arguments))
			}
			return SampleInfo(index: i, name: String(cString: sample.name), variants: variants)
		}
	}

	var entry: sample_entry_fn { samples_list_at(index)!.pointee.entry }
}

/// A key the sample reads, from its desc's list.
struct KeyBinding: Hashable {
	let key: UInt32
	let mod: UInt32
	let label: String
}

/// What the host's view shows of the sample alive.
struct RunningSample {
	let keys: [KeyBinding]
	/// The camera's keys are in its list: touch drives it (rule 2).
	let hasCamera: Bool
}

/// The render context: the one queue every framework call runs on.
final class SampleHost: @unchecked Sendable {
	static let shared = SampleHost()

	private let queue = DispatchQueue(label: "crgpusamples.render", qos: .userInteractive)
	// Read and written on `queue` only.
	private var app: OpaquePointer?
	// A frame queued and not yet run: a display link's ticks never pile up
	// behind a slow frame. Under `lock`.
	private let lock = NSLock()
	private var frameQueued = false

	/// The folder the samples' data files are in, with its separator.
	private var fileFolder: String {
		(Bundle.main.resourceURL?.appendingPathComponent("SampleData").path ?? "") + "/"
	}

	/// Whether a sample can run here, before it is made: its reason when it
	/// can't (sample_host_check). Run after the first frame, on the render
	/// queue, before any sample is made.
	func check(_ sample: SampleInfo, completion: @escaping @MainActor (String?) -> Void) {
		queue.async {
			// A surface is given when the sample runs: say so, so presenting
			// is checked too.
			let layer = CAMetalLayer()
			var host = sample_host_desc()
			host.window_handle = Unmanaged.passUnretained(layer).toOpaque()
			var reason = [CChar](repeating: 0, count: Int(SAMPLE_REASON_SIZE))
			let code = sample_host_check(sample.entry, &host, &reason, reason.count)
			let text: String? = code == SAMPLE_EXIT_SUCCESS ? nil : String(cString: reason)
			Task { @MainActor in completion(text) }
		}
	}

	/// Makes the sample on `layer` at the drawable's size in pixels, the
	/// last one destroyed first. The reason, on the main actor, when it
	/// can't run; else what the view shows.
	func start(_ sample: SampleInfo, variant: SampleInfo.VariantInfo?, layer: CAMetalLayer, width: UInt32, height: UInt32,
	           completion: @escaping @MainActor (Result<RunningSample, SampleError>) -> Void) {
		let folder = fileFolder
		queue.async {
			self.destroyOnQueue()
			// A sample whose original is fixed size keeps its back buffers at
			// its size, shown aspect-fit in the view.
			var described = sample_entry()
			_ = sample.entry(&described)
			let resizable = described.desc?.pointee.resizable ?? true
			var arguments = [sample.name]
			if !resizable { arguments += ["--scaling", "aspect-fit"] }
			arguments += variant?.arguments ?? []

			var host = sample_host_desc()
			host.window_handle = Unmanaged.passUnretained(layer).toOpaque()
			host.width = width
			host.height = height
			host.user = Unmanaged.passUnretained(self).toOpaque()
			host.set_title = { user, title in
				guard let user, let title else { return }
				let host = Unmanaged<SampleHost>.fromOpaque(user).takeUnretainedValue()
				// The framework's line is "<name> - <fps> fps[ - <detail>]".
				let line = String(cString: title)
				let shown = line.range(of: " - ").map { String(line[$0.upperBound...]) } ?? line
				Task { @MainActor in host.onTitle?(shown) }
			}
			var reason = [CChar](repeating: 0, count: Int(SAMPLE_REASON_SIZE))
			var made: OpaquePointer?
			let code = folder.withCString { folderPointer -> Int32 in
				host.file_folder = folderPointer
				return Self.withArgv(arguments) { argc, argv in
					sample_host_create(sample.entry, &host, argc, argv, &made, &reason, reason.count)
				}
			}
			guard code == SAMPLE_EXIT_SUCCESS, let made else {
				let text = String(cString: reason)
				Task { @MainActor in completion(.failure(SampleError(reason: text.isEmpty ? "exit \(code)" : text))) }
				return
			}
			self.app = made
			let desc = sample_host_sample_desc(made)!.pointee
			var keys: [KeyBinding] = []
			// Only the keys that act in this variant (Raytracing's procedural
			// keys, say), as the sample's desc says.
			for k in 0..<Int(desc.key_count) where sample_host_key_active(made, UInt32(k)) {
				let binding = desc.keys[k]
				keys.append(KeyBinding(key: binding.key, mod: binding.mod, label: binding.label.map { String(cString: $0) } ?? ""))
			}
			let running = RunningSample(keys: keys, hasCamera: keys.contains { $0.key == UInt32(SAMPLE_KEY_W) })
			Task { @MainActor in completion(.success(running)) }
		}
	}

	/// One frame, if the last has finished; `finished` on the main actor
	/// when the sample stopped itself (Escape, a failure).
	func frame(finished: @escaping @MainActor (String?) -> Void) {
		lock.lock()
		let queued = frameQueued
		frameQueued = true
		lock.unlock()
		if queued { return }
		queue.async {
			defer {
				self.lock.lock()
				self.frameQueued = false
				self.lock.unlock()
			}
			guard let app = self.app else { return }
			let result = sample_host_frame(app, DispatchTime.now().uptimeNanoseconds)
			if result == UInt32(SAMPLE_FRAME_FAILED) || result == UInt32(SAMPLE_FRAME_FINISHED) {
				self.destroyOnQueue()
				let text: String? = result == UInt32(SAMPLE_FRAME_FAILED) ? "The sample stopped: a frame failed." : nil
				Task { @MainActor in finished(text) }
			}
		}
	}

	func resize(width: UInt32, height: UInt32) {
		queue.async {
			guard let app = self.app else { return }
			sample_host_resize(app, width, height)
		}
	}

	func key(_ key: UInt32, mod: UInt32 = 0, down: Bool) {
		queue.async {
			guard let app = self.app else { return }
			var event = sample_key_event(key: key, mod: mod, down: down, repeat: false, scripted: false)
			sample_host_key(app, &event)
		}
	}

	func pointer(_ type: UInt32, button: UInt32, x: Float, y: Float, dx: Float, dy: Float) {
		queue.async {
			guard let app = self.app else { return }
			var event = sample_pointer_event(type: type, button: button, x: x, y: y, dx: dx, dy: dy)
			sample_host_pointer(app, &event)
		}
	}

	/// The gyro look (rule 3, not in Microsoft's): radians about the screen's
	/// up axis (left positive) and right axis (up positive) since the last.
	func look(yaw: Float, pitch: Float) {
		queue.async {
			guard let app = self.app else { return }
			sample_host_look(app, yaw, pitch)
		}
	}

	/// The sample's title line, after its name: frames a second and what its
	/// keys changed (sample_set_title_detail), on the main actor about once a
	/// second.
	var onTitle: (@MainActor (String) -> Void)?

	func stop(completion: (@MainActor () -> Void)? = nil) {
		queue.async {
			self.destroyOnQueue()
			if let completion { Task { @MainActor in completion() } }
		}
	}

	private func destroyOnQueue() {
		if let app {
			sample_host_destroy(app)
			self.app = nil
		}
	}

	/// argv for the framework: argv[0] the sample's name, then its arguments.
	static func withArgv<R>(_ arguments: [String], _ body: (Int32, UnsafeMutablePointer<UnsafeMutablePointer<CChar>?>) -> R) -> R {
		var argv: [UnsafeMutablePointer<CChar>?] = arguments.map { strdup($0) }
		argv.append(nil)
		defer { argv.forEach { free($0) } }
		return argv.withUnsafeMutableBufferPointer { body(Int32(arguments.count), $0.baseAddress!) }
	}
}

struct SampleError: Error {
	let reason: String
}
