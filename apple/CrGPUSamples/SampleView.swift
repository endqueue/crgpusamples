// One sample: its surface, play, stop and restart, its variant, its row of
// keys (from its key bindings, rule 2), and the gyro look (rule 3, not in
// Microsoft's, off by default). A sample that can't run here shows its
// reason instead (rule 5).

import CoreMotion
import CSamples
import SwiftUI
import UIKit

struct SampleView: View {
	let sample: SampleInfo
	let unavailable: String?

	@State private var layer: CAMetalLayer?
	@State private var size: (UInt32, UInt32) = (0, 0)
	@State private var running: RunningSample?
	@State private var starting = false
	@State private var message: String?
	@State private var variantIndex = 0
	@State private var gyro = false
	@State private var displayLink: DisplayLinkDriver?
	@State private var gyroLook = GyroLook()
	@State private var title = ""

	var body: some View {
		VStack(spacing: 0) {
			ZStack {
				Color.black
				SampleSurface(cameraTouch: running?.hasCamera ?? false, onLayer: { layer in
					DispatchQueue.main.async { self.layer = layer }
				}, onSize: { width, height in
					DispatchQueue.main.async {
						size = (width, height)
						if running != nil { SampleHost.shared.resize(width: width, height: height) }
					}
				})
				if running == nil {
					VStack(spacing: 8) {
						Image(systemName: unavailable == nil ? "play.circle" : "nosign").font(.system(size: 44))
						Text(unavailable ?? message ?? (starting ? "Starting…" : "Stopped"))
							.multilineTextAlignment(.center).padding(.horizontal)
							.accessibilityIdentifier("sample-status")
					}
					.foregroundStyle(.white.opacity(0.8))
				}
			}
			if let running {
				VStack(spacing: 8) {
					if !title.isEmpty {
						Text(title).font(.footnote.monospacedDigit()).foregroundStyle(.secondary)
							.accessibilityIdentifier("sample-title")
					}
					let keys = rowKeys(running)
					if !keys.isEmpty {
						ViewThatFits(in: .horizontal) {
							keyRow(keys)
							ScrollView(.horizontal, showsIndicators: false) { keyRow(keys) }
						}
					}
				}
				.padding(.vertical, 10)
				.frame(maxWidth: .infinity)
				.background(.bar)
			}
		}
		.navigationTitle(sample.name)
		.toolbar {
			ToolbarItemGroup {
				if sample.variants.count > 1 {
					Picker("Variant", selection: $variantIndex) {
						ForEach(sample.variants.indices, id: \.self) { i in Text(sample.variants[i].name).tag(i) }
					}
					.onChange(of: variantIndex) { if running != nil { restart() } }
				}
				if running?.hasCamera == true, gyroLook.available {
					Toggle(isOn: $gyro) { Label("Gyro look", systemImage: "gyroscope") }
						.onChange(of: gyro) { setGyro(gyro) }
				}
				Button(action: play) { Label("Play", systemImage: "play.fill") }
					.disabled(unavailable != nil || running != nil || starting || layer == nil)
					.accessibilityIdentifier("play")
				Button(action: stop) { Label("Stop", systemImage: "stop.fill") }
					.disabled(running == nil)
					.accessibilityIdentifier("stop")
				Button(action: restart) { Label("Restart", systemImage: "arrow.counterclockwise") }
					.disabled(unavailable != nil || layer == nil || starting)
					.accessibilityIdentifier("restart")
			}
		}
		.onDisappear { stop() }
	}

	private func keyRow(_ keys: [KeyBinding]) -> some View {
		HStack(spacing: 10) {
			ForEach(keys, id: \.self) { binding in
				Button(binding.label) {}
					.buttonStyle(KeyPressStyle(binding: binding))
					.accessibilityIdentifier("key-\(binding.label)")
			}
		}
		.padding(.horizontal, 12)
	}

	/// The sample's own keys; the camera's come by touch.
	private func rowKeys(_ running: RunningSample) -> [KeyBinding] {
		let camera: Set<UInt32> = running.hasCamera
			? [UInt32(SAMPLE_KEY_W), UInt32(SAMPLE_KEY_A), UInt32(SAMPLE_KEY_S), UInt32(SAMPLE_KEY_D)]
			: []
		let cameraLabels: Set<String> = ["Turn left", "Turn right", "Look up", "Look down"]
		return running.keys.filter { !camera.contains($0.key) && !(running.hasCamera && cameraLabels.contains($0.label)) }
	}

	private func play() {
		guard let layer, unavailable == nil, size.0 > 0 else { return }
		starting = true
		message = nil
		let variant = sample.variants.isEmpty ? nil : sample.variants[variantIndex]
		SampleHost.shared.start(sample, variant: variant, layer: layer, width: size.0, height: size.1) { result in
			starting = false
			switch result {
			case .success(let sample):
				running = sample
				title = ""
				SampleHost.shared.onTitle = { line in title = line }
				let driver = DisplayLinkDriver {
					SampleHost.shared.frame { reason in
						stopped(reason)
					}
				}
				displayLink = driver
			case .failure(let error):
				message = error.reason
			}
		}
	}

	private func stopped(_ reason: String?) {
		displayLink?.invalidate()
		displayLink = nil
		running = nil
		setGyro(false)
		gyro = false
		message = reason
	}

	private func stop() {
		displayLink?.invalidate()
		displayLink = nil
		running = nil
		setGyro(false)
		gyro = false
		SampleHost.shared.stop()
	}

	private func restart() {
		displayLink?.invalidate()
		displayLink = nil
		running = nil
		SampleHost.shared.stop { play() }
	}

	private func setGyro(_ on: Bool) {
		if on { gyroLook.start() } else { gyroLook.stop() }
	}
}

/// The gyro look (rule 3, not in Microsoft's): the device's rotation rate
/// (the gyro's, bias removed), turned into turns about the screen's own up
/// and right axes for the way the screen is held, so turning the device left
/// turns the view left in every orientation.
final class GyroLook {
	private let motion = CMMotionManager()
	private var last: TimeInterval?

	var available: Bool { motion.isDeviceMotionAvailable }

	func start() {
		guard motion.isDeviceMotionAvailable, !motion.isDeviceMotionActive else { return }
		last = nil
		motion.deviceMotionUpdateInterval = 1.0 / 60.0
		motion.startDeviceMotionUpdates(to: .main) { [weak self] data, _ in
			guard let self, let data else { return }
			defer { self.last = data.timestamp }
			guard let last = self.last else { return }
			let seconds = data.timestamp - last
			let r = data.rotationRate
			// The screen's up and right axes in the device's frame (x right
			// and y up in portrait, z out of the screen).
			let (yaw, pitch): (Double, Double)
			switch Self.orientation() {
			case .landscapeRight: (yaw, pitch) = (r.x, -r.y) // the device's top to the left
			case .landscapeLeft: (yaw, pitch) = (-r.x, r.y) // its top to the right
			case .portraitUpsideDown: (yaw, pitch) = (-r.y, -r.x)
			default: (yaw, pitch) = (r.y, r.x)
			}
			SampleHost.shared.look(yaw: Float(yaw * seconds), pitch: Float(pitch * seconds))
		}
	}

	func stop() {
		motion.stopDeviceMotionUpdates()
		last = nil
	}

	private static func orientation() -> UIInterfaceOrientation {
		let scene = UIApplication.shared.connectedScenes.compactMap { $0 as? UIWindowScene }.first
		return scene?.effectiveGeometry.interfaceOrientation ?? .portrait
	}
}

/// A key of the sample's as a button: the key goes down when the button is
/// pressed and up when it's let go (a held key, as Multithreading's arrows,
/// acts while held), shown filled while pressed, with a tap felt.
struct KeyPressStyle: ButtonStyle {
	let binding: KeyBinding

	func makeBody(configuration: Configuration) -> some View {
		configuration.label
			.font(.body.weight(.medium))
			.padding(.horizontal, 18)
			.frame(minHeight: 44)
			.foregroundStyle(configuration.isPressed ? Color.white : Color.accentColor)
			.background(configuration.isPressed ? Color.accentColor : Color.accentColor.opacity(0.15), in: Capsule())
			.contentShape(Capsule())
			.onChange(of: configuration.isPressed) { _, pressed in
				if pressed { UIImpactFeedbackGenerator(style: .light).impactOccurred() }
				SampleHost.shared.key(binding.key, mod: binding.mod, down: pressed)
			}
	}
}

/// The display's ticks on the main run loop, each asking for one frame.
final class DisplayLinkDriver {
	private var link: CADisplayLink?
	private let tick: () -> Void

	init(tick: @escaping () -> Void) {
		self.tick = tick
		let link = CADisplayLink(target: self, selector: #selector(fire))
		link.add(to: .main, forMode: .common)
		self.link = link
	}

	@objc private func fire() { tick() }

	func invalidate() {
		link?.invalidate()
		link = nil
	}
}
