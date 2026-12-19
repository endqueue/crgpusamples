// Carrottus GPU Samples on iPhone and iPad (SAMPLES_TODO.md M7b): every
// sample in one universal app (card X46: laid out by capability, a sidebar
// on iPad and a list on iPhone, from one NavigationSplitView). The system's
// look: no theme reader exists for this app's Swift (02b's record).

import SwiftUI

@main
struct CrGPUSamplesApp: App {
	var body: some Scene {
		WindowGroup {
			ContentView()
		}
	}
}

/// The list, and which samples can't run here, with their reasons.
@MainActor
final class Catalog: ObservableObject {
	let samples = SampleInfo.all()
	/// A sample's reason it can't run here; absent while unchecked or when it can.
	@Published var unavailable: [UInt32: String] = [:]
	@Published var checked = false
	private var started = false

	/// After the first frame (the Launch rules): each sample checked on the
	/// render queue, with no device made.
	func checkAfterFirstFrame() {
		guard !started else { return }
		started = true
		var remaining = samples.count
		for sample in samples {
			SampleHost.shared.check(sample) { [weak self] reason in
				guard let self else { return }
				if let reason { self.unavailable[sample.index] = reason }
				remaining -= 1
				if remaining == 0 { self.checked = true }
			}
		}
	}
}

struct ContentView: View {
	@StateObject private var catalog = Catalog()
	@State private var selection: UInt32?

	var body: some View {
		NavigationSplitView {
			List(catalog.samples, selection: $selection) { sample in
				NavigationLink(value: sample.index) {
					VStack(alignment: .leading, spacing: 2) {
						Text(sample.name)
						if let reason = catalog.unavailable[sample.index] {
							Text(reason).font(.caption).foregroundStyle(.secondary).lineLimit(3)
						}
					}
				}
				.foregroundStyle(catalog.unavailable[sample.index] == nil ? .primary : .secondary)
				.accessibilityIdentifier("sample-\(sample.name)")
			}
			.navigationTitle("Samples")
		} detail: {
			if let selection, let sample = catalog.samples.first(where: { $0.index == selection }) {
				SampleView(sample: sample, unavailable: catalog.unavailable[sample.index])
					.id(sample.index)
			} else {
				Text("Choose a sample").foregroundStyle(.secondary)
			}
		}
		.task {
			// The list is drawn; now the checks.
			await Task.yield()
			catalog.checkAfterFirstFrame()
		}
	}
}
