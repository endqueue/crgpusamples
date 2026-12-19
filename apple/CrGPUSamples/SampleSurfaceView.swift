// The view a sample draws into: a CAMetalLayer, sized in pixels, and the
// touch camera (SAMPLES_TODO.md M7, rule 2): touch arrives as what the
// original reads. One finger dragged is the mouse dragged with its left
// button (SimpleCamera's look); two fingers dragged hold W, A, S or D
// (its moves). A sample with no camera in the original gets neither.

import CSamples
import SwiftUI
import UIKit

final class MetalLayerView: UIView {
	override class var layerClass: AnyClass { CAMetalLayer.self }
	var metalLayer: CAMetalLayer { layer as! CAMetalLayer }

	/// The drawable's size in pixels changed.
	var onResize: ((UInt32, UInt32) -> Void)?
	/// Whether touch drives the camera (the sample has one).
	var cameraTouch = false

	private var lastLook: CGPoint = .zero
	private var heldMoves: Set<UInt32> = []

	override init(frame: CGRect) {
		super.init(frame: frame)
		isMultipleTouchEnabled = true
		let look = UIPanGestureRecognizer(target: self, action: #selector(lookPan(_:)))
		look.minimumNumberOfTouches = 1
		look.maximumNumberOfTouches = 1
		addGestureRecognizer(look)
		let move = UIPanGestureRecognizer(target: self, action: #selector(movePan(_:)))
		move.minimumNumberOfTouches = 2
		move.maximumNumberOfTouches = 2
		addGestureRecognizer(move)
	}

	required init?(coder: NSCoder) { fatalError("init(coder:) is not used") }

	var pixelSize: (UInt32, UInt32) {
		let scale = window?.screen.scale ?? traitCollection.displayScale
		return (UInt32(max(0, (bounds.width * scale).rounded())), UInt32(max(0, (bounds.height * scale).rounded())))
	}

	override func layoutSubviews() {
		super.layoutSubviews()
		metalLayer.contentsScale = window?.screen.scale ?? traitCollection.displayScale
		let (width, height) = pixelSize
		onResize?(width, height)
	}

	@objc private func lookPan(_ gesture: UIPanGestureRecognizer) {
		guard cameraTouch else { return }
		let point = gesture.location(in: self)
		let left = UInt32(SAMPLE_BUTTON_LEFT)
		switch gesture.state {
		case .began:
			lastLook = point
			SampleHost.shared.pointer(UInt32(SAMPLE_POINTER_DOWN), button: left, x: Float(point.x), y: Float(point.y), dx: 0, dy: 0)
		case .changed:
			SampleHost.shared.pointer(UInt32(SAMPLE_POINTER_MOVE), button: 0, x: Float(point.x), y: Float(point.y),
			                          dx: Float(point.x - lastLook.x), dy: Float(point.y - lastLook.y))
			lastLook = point
		default:
			SampleHost.shared.pointer(UInt32(SAMPLE_POINTER_UP), button: left, x: Float(point.x), y: Float(point.y), dx: 0, dy: 0)
		}
	}

	@objc private func movePan(_ gesture: UIPanGestureRecognizer) {
		guard cameraTouch else { return }
		var wanted: Set<UInt32> = []
		if gesture.state == .began || gesture.state == .changed {
			let t = gesture.translation(in: self)
			let threshold: CGFloat = 12
			if t.y < -threshold { wanted.insert(UInt32(SAMPLE_KEY_W)) }
			if t.y > threshold { wanted.insert(UInt32(SAMPLE_KEY_S)) }
			if t.x < -threshold { wanted.insert(UInt32(SAMPLE_KEY_A)) }
			if t.x > threshold { wanted.insert(UInt32(SAMPLE_KEY_D)) }
		}
		for key in heldMoves.subtracting(wanted) { SampleHost.shared.key(key, down: false) }
		for key in wanted.subtracting(heldMoves) { SampleHost.shared.key(key, down: true) }
		heldMoves = wanted
	}
}

struct SampleSurface: UIViewRepresentable {
	let cameraTouch: Bool
	/// The layer, once, when the view is made.
	let onLayer: (CAMetalLayer) -> Void
	/// The drawable's size in pixels, each time it changes (0 by 0 never).
	let onSize: (UInt32, UInt32) -> Void

	func makeUIView(context: Context) -> MetalLayerView {
		let view = MetalLayerView(frame: .zero)
		onLayer(view.metalLayer)
		return view
	}

	func updateUIView(_ view: MetalLayerView, context: Context) {
		view.cameraTouch = cameraTouch
		let onSize = self.onSize
		var last: (UInt32, UInt32) = (0, 0)
		view.onResize = { width, height in
			guard width > 0, height > 0, (width, height) != last else { return }
			last = (width, height)
			onSize(width, height)
		}
		view.setNeedsLayout()
	}
}
