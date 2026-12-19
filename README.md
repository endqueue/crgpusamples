# Carrottus GPU Samples

Microsoft's [DirectX-Graphics-Samples](https://github.com/microsoft/DirectX-Graphics-Samples)
(read at commit
[`68a2b1e`](https://github.com/microsoft/DirectX-Graphics-Samples/tree/68a2b1e97f71642924e74c7757ca21756ad221b5/Samples/Desktop))
written again over **Carrottus GPU** (`crgpu.h`, the GPU module of
carrottus) in C, one feature a
sample, each `ID3D12*` and DXGI call replaced by its `crgpu_*` call, each
sample's shaders in Slang built for Vulkan, D3D12 and Metal.

They have three jobs: the first code to read to learn Carrottus GPU, and
the only caller of the calls nothing else uses; its maturity test, since a
sample that can't be ported as written is a gap to close in carrottus,
never a workaround invented here; and a visual check across the three
backends, each sample's picture captured and compared with a reference.

**Licence:** MIT (`LICENSE`), with Microsoft's notice kept beside Endqueue
Labs', since the samples are ports of Microsoft's MIT-licensed samples and
`occcity.bin`, `SquidRoom.bin` and `ToyRobot.bin` are theirs. One asset is not under it: the Stanford Dragon
(`Samples/MeshletRender/Dragon_LOD0.bin`), non-commercial use only under
Stanford's terms (`THIRD_PARTY_ASSETS.md`). This repository is free and
open source, and never sold.

## The samples

Each folder has a README: what it shows, the Carrottus calls it makes, how
it differs from the original and which differences are Carrottus gaps, and
its reference picture.

| Sample | Microsoft's | What it shows | Backends |
|---|---|---|---|
| [HelloWindow](Samples/HelloWindow) | `D3D12HelloWorld/HelloWindow` | a clear and a present | all |
| [HelloTriangle](Samples/HelloTriangle) | `D3D12HelloWorld/HelloTriangle` | the smallest frame; present scaling | all |
| [HelloFrameBuffering](Samples/HelloFrameBuffering) | `D3D12HelloWorld/HelloFrameBuffering` | frames in flight | all |
| [HelloBundles](Samples/HelloBundles) | `D3D12HelloWorld/HelloBundles` | the smallest bundle | Vulkan, D3D12 |
| [HelloConstBuffers](Samples/HelloConstBuffers) | `D3D12HelloWorld/HelloConstBuffers` | a uniform buffer a frame | all |
| [HelloTexture](Samples/HelloTexture) | `D3D12HelloWorld/HelloTexture` | a texture upload and a sampler | all |
| [Fullscreen](Samples/Fullscreen) | `D3D12Fullscreen` | resize, minimise, borderless full screen; a scene at its own resolution, scaled | all |
| [nBodyGravity](Samples/nBodyGravity) | `D3D12nBodyGravity` | asynchronous compute: a compute queue beside the direct queue, semaphores across them | all |
| [Multithreading](Samples/Multithreading) | `D3D12Multithreading` | command lists recorded on threads, one submission; a shadow map | all (BC where reported) |
| [DepthBoundsTest](Samples/DepthBoundsTest) | `D3D12DepthBoundsTest` | the depth bounds test | all (the test where reported) |
| [ExecuteIndirect](Samples/ExecuteIndirect) | `D3D12ExecuteIndirect` | compute culling, indirect draws | all |
| [SmallResources](Samples/SmallResources) | `D3D12SmallResources` | heaps and placed resources | all |
| [Bundles](Samples/Bundles) | `D3D12Bundles` | bundles | Vulkan, D3D12 |
| [DynamicIndexing](Samples/DynamicIndexing) | `D3D12DynamicIndexing` | bindless textures, BC1 | Vulkan, D3D12 |
| [MeshletRender](Samples/MeshletRender) | `D3D12MeshShaders/MeshletRender` | mesh shaders | all (where reported) |
| [MeshletInstancing](Samples/MeshletInstancing) | `D3D12MeshShaders/MeshletInstancing` | instancing in a mesh shader, the last meshlet's instances packed | all (where reported) |
| [Raytracing](Samples/Raytracing) | `D3D12Raytracing`: HelloWorld, SimpleLighting, ProceduralGeometry | acceleration structures, inline ray queries | all (where reported) |
| [StencilOutline](Samples/StencilOutline) | none: our own | the stencil test, a reference a draw | all |
| [SoftParticles](Samples/SoftParticles) | none: our own | a read-only depth attachment sampled in its own pass | all |
| [Multisample](Samples/Multisample) | none: our own | MSAA, a resolve in the pass, alpha to coverage | all |

The names are the originals' without `D3D12`; the three of our own cover
Carrottus GPU features Microsoft's set has no sample of. Run history up to
2026-11-04 is in `RUNS.md`; the plan, the assessment against Microsoft's
repository and the open work are in `SAMPLES_TODO.md`.

### Coverage of Microsoft's samples

About 55 samples (`Samples/Desktop`, counting the HelloWorld, MeshShaders
and Raytracing families), measured 2026-11-30:

| | Samples |
|---|---|
| **Ported (17)** | the table above (three of the twelve Raytracing samples) |
| **Portable now** | MeshletCull and DynamicLOD once task shaders are drafted; RealTimeDenoisedAmbientOcclusion by ray queries |
| **Needs Carrottus first** | HDR (swap chain colour spaces), PredicationQueries (occlusion queries, predication), PipelineStateCache, ReservedResources (sparse), Residency and MemoryManagement (memory budget), SM6WaveIntrinsics (subgroups), VariableRateShading, HeterogeneousMultiadapter and LinkedGpus, LibrarySubobjects and MiniEngineSample (ray tracing pipelines, card S12) |
| **Out of scope** | AsyncCommands (D3D12's batched copy and clear calls, `SAMPLES_TODO.md`), work graphs and mesh nodes, generic and partial graphics programs, the state object database, D3D11On12, D3D12On7, xGPU, video, shader execution reordering, opacity micromaps, clustered geometry, partitioned TLAS, MiniEngine and ModelViewer, and the offline tools: no cross-API equivalent, or not Carrottus GPU's |

## Building

Each sample is an executable linking carrottus and SDL3 (windows and
surfaces through `crgpu_sdl3.h`), built by CMake's presets, one a backend:

```
cmake --preset linux-vulkan          # or windows-d3d12, windows-vulkan, macos-metal
cmake --build --preset linux-vulkan-debug
```

Every preset is multi-config: `-debug`, `-release` and `-relwithdebinfo`
build presets choose the configuration, and each sample lands in
`build-<preset>/Samples/<Sample>/<Config>/`. carrottus is taken from
`../carrottus` beside this repository (it isn't fetched yet). Sanitizer
presets: `linux-vulkan-asan` and `-tsan`, `macos-metal-asan` and `-tsan`,
`windows-d3d12-asan` and `windows-vulkan-asan`, Debug only. Every sample,
`Framework/` and `Tools/` are C17 with no extension, as MSVC's C compiler
takes it.

**The framework.** What every sample repeats (the window, arguments, the
adapter chosen by the features the sample needs, the swap chain made again
on a resize, frames in flight with a fence and allocator each, the step
timer and frames a second in the title, a simple camera, files next to the
executable, shader modules, and the capture) is in `Framework/`, copied
into each sample's folder as Microsoft copies `DXSample` and its helpers,
so each folder builds and reads on its own. `Framework/` is the one
source: a copy is never edited in place. `./sync_framework.sh` writes the
copies (the files `Framework/files.txt` lists, into the samples
`Framework/samples.txt` lists), and `./check_framework.sh`, and the
configure step, fail when a copy differs. What a sample demonstrates is in
its own `main.c`, never in the framework.

The framework has two halves, as Microsoft's `DXSample` and
`Win32Application` (card S122, `SAMPLES_TODO.md` M7). The sample's half
names nothing of its host: each `main.c` exports itself with
`SAMPLE_ENTRY(<Sample>)` (its desc, its callbacks, its state), reads
input in the framework's own types (`SAMPLE_KEY_*`, Win32's virtual-key
codes, and pointer events) and lists the keys it reads in its desc, which
`--help` prints. Threads go through `sample_thread.h`. The host's half is
calls a host drives frame by frame (`sample_host_create`,
`sample_host_frame`, `sample_host_resize`, its input, `sample_host_destroy`):
`sample_main()`, the one-line `main()` `SAMPLE_ENTRY` writes, is the desktop
host over them on SDL3 (`Framework/sample_sdl.c`, the one file with SDL),
and an app is another. A host may give no surface: the frames are then
drawn into an image of the framework's own and still captured
(head-less). A sample that needs what a host lacks (Fullscreen, a window
that goes full screen) or a feature no adapter has is refused with a
reason the host can show. `./check_framework.sh` also fails a `main.c`
that names its host (`TARGET_OS`, UIKit, CoreMotion, SDL, a touch or gyro
symbol: M7's rule 1).

Not in Microsoft's (M7's rule 3): `sample_host_look` takes a host's gyro
as turns about the screen's own up and right axes (the host knows how the
screen is held) and hands them to the camera as look deltas
(`SAMPLE_POINTER_LOOK`); off unless the host sends them, never in a
`--frames` run.

**Every sample in one binary.** Each sample's `main.c` is also built as an
object library with `SAMPLE_NO_MAIN` (`<Sample>_entry`), and the
framework's core once (`crgpusamples_framework`): `samples_all` links them
all and runs each a few frames head-less through the host's calls
(`--frames N`, `--capture-dir DIR`), and `framework_tests` tests the
host's calls, a key list read back, the refusals and the input types.
Both run under `ctest -C Debug`. Built on the Mac (Metal) 2026-12-18; on
Vulkan and D3D12 not verified yet.

**On iPhone and iPad** (`apple/`, `SAMPLES_TODO.md` M7b). One universal
app holds every sample: a sidebar on iPad, a list on iPhone; each sample
with play, stop and restart, its variants, a row of its own keys, the
touch camera where the original has a camera (one finger looks, two move:
SimpleCamera's drag and WASD) and a gyro look (not in Microsoft's, off by
default). A sample that can't run is greyed with its reason (Fullscreen
always: no window goes full screen there). Swift calls the framework's
host calls only, never Carrottus, and hands the view's `CAMetalLayer`
over as the window handle. On iOS and iPadOS each sample builds as a
static library of its entry (`ios-metal`, `iossimulator-metal`), and
`apple/make-xcframework.sh` merges them with the framework's core and
carrottus into `build-apple/CSamples.xcframework`, which the Xcode
project's CSamples target builds for the slice it needs. Build and run
it from `apple/CrGPUSamples.xcodeproj` (a device needs your team in
`apple/Local.xcconfig`, see `apple/Signing.xcconfig`). Its test target
runs every variant head-less for 300 frames and compares the capture with
the reference, or with the Mac's capture where the Mac's already differs
from it: run `apple/make-test-expected.sh` first.

Carrottus' Metal backend lists only Metal 3 GPUs, and the iOS simulator's
GPU isn't one: in the simulator the app runs and every sample shows as
unavailable. Run on a device. On an iPhone 18 Pro (2026-12-18) 19 of the
20 variants match, Raytracing's `procedural` differing along its floor's
lines; on an iPad Pro (M4) 18, Multithreading's two differing in a few
isolated pixels (card S123 for both).

**Shaders.** Carrottus GPU compiles no shader: a module takes code in the
format its adapter reports, SPIR-V on Vulkan, DXIL on D3D12, a `.metallib`
on Metal. Each sample's shaders are Slang
(`Samples/<Sample>/shaders/<stem>.slang`, one entry point each, named for
the stem), built at build time by carrottus's shader step
(`cr_add_shader()`, `../carrottus/cmake/cr_shaders.cmake`), which
`cmake/crgpusamples_shader.cmake` calls:

- SPIR-V 1.5 on every platform (`slangc -fvk-use-entrypoint-name
  -matrix-layout-column-major -warnings-as-errors all`), checked by
  `spirv-val`.
- DXIL on Windows: Slang writes HLSL and DXC compiles it (`dxc -T <profile>
  -WX`: `vs_6_0`, `ps_6_0`, `cs_6_0`, `ms_6_5`, and `cs_6_5` for ray
  queries).
- Metal source by Slang and by SPIR-V through carrottus's `crgpu_msl`
  (each set padded to every binding the shader declares), a `.metallib` on
  Apple platforms, checked on Windows and Linux under
  `-DCR_SHADERS_CHECK_METAL=ON`. A shader no route takes is marked
  `NO_METAL` with its reason.
- Shared code is a Slang module imported from beside it, named in the
  call's `DEPENDS`.

Each binary is embedded in the executable; a generated `<stem>.shader.h`
declares it, and the framework's `sample_shader.h` makes a module in the
adapter's format. Nothing is read from disk at run time but the samples'
`.bin` assets. `slangc`, `spirv-val` and `dxc` come from the Vulkan SDK
(`VULKAN_SDK`).

Carrottus GPU's clip space is +Y up on every backend, as Direct3D's, so
the samples keep the originals' vertices, projections and winding.

## Running

Every sample takes the framework's options, then its own (`--help` lists
them):

- `--device N`: the Nth adapter `crgpu_adapter_enumerate` lists; without
  it, the first with every feature the sample needs.
- `--frames N`: N frames, then exit. Time then steps by 1/60 s a frame and
  input is ignored, so a run is deterministic.
- `--capture PATH`: with `--frames`, the last frame's back buffer written
  to PATH as a PNG.
- `--frames-in-flight N`: 1 to 3, default 2.
- `--window WxH`, and HelloTriangle's `--scaling`.
- `--resize-test`, `--capture-selftest PATH`: the framework's own checks.

Alt+Enter toggles borderless full screen. A `--frames` or `--capture` run
ignores real input; a sample tests its own keys unattended by pushing them
into its host's own queue (`sample_push_scripted_key`, Fullscreen's
`--script`). A sample that needs a feature its
adapter lacks exits 77; a hidden window under `--capture` exits 3.

## Checking pictures: `run_all.sh`

`./run_all.sh` builds the Debug preset and runs every sample (or those
named), in each of its variants (`Samples/<Sample>/runs.txt`), on every
hardware adapter, `--frames 300 --capture`, under the API's validation:
on Linux (`linux-vulkan`) the Vulkan validation layer three times
(validation, synchronization validation and GPU-assisted validation), on
macOS (`macos-metal`, chosen by `RUN_ALL_PRESET`, the default there)
Metal's API validation and API plus shader validation, warnings fatal
(`--modes api,shader`). A run fails on any layer message (GPU-AV's notices of its own
settings excepted, `Tools/gpuav_allow.txt`), the layer not loaded, an
unexpected exit, a time limit passed (`Samples/<Sample>/limits.txt`), or a
capture that differs from the sample's reference
(`Samples/<Sample>/reference/<backend>-<driver>[-<variant>].png`) by more
than its tolerance: by default no more than 0.1% of pixels off by more
than 2 of 255, and none by more than 48 (`Tools/imgcmp.c`;
`reference/tolerance.txt` overrides it). A sample is expected to run where
its adapter reports every feature in `Samples/<Sample>/features.txt`, and
to exit 77 where it doesn't. The summary and every run's files go to
`build-<preset>/run_all/<date>/`; references are never written by it, but
copied in by hand, each looked at. Linux under Wayland, and macOS (no
display or lock check there; a hidden window still exits 3); plain bash
3.2, the Mac's.

References are per backend and driver: each platform takes and looks at
its own, never compares against another's.
