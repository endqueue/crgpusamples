# Carrottus GPU Samples

Small, complete graphics programs that show how to use **Carrottus GPU**,
the graphics part of [Carrottus](https://github.com/endqueue/carrottus).
Each sample shows one feature (a first triangle, a texture, mesh shaders,
ray tracing...), and the same program runs on Vulkan, Direct3D 12 and
Metal, on desktops, iPhones and iPads.

Most samples are Microsoft's
[DirectX-Graphics-Samples](https://github.com/microsoft/DirectX-Graphics-Samples)
written again in C over Carrottus GPU: the same list, the same names
(without `D3D12`) and the same shape of code, with every `ID3D12*` and
DXGI call replaced by its `crgpu_*` call. A few are our own, for features
Microsoft's set has no sample of.

The samples have three jobs:
- **Teaching:** they are the first code to read to learn Carrottus GPU,
  and the only programs using some of its calls.
- **A maturity test:** a sample that can't be ported as written is a gap
  to close in Carrottus, never a workaround invented here.
- **A visual check:** each sample's picture is captured on every backend
  and compared with a reference.

## The samples

Each folder has a README: what it shows, the Carrottus calls it makes, how
it differs from the original and which differences are Carrottus gaps,
and its reference picture.

| Sample | What it shows | Backends |
|---|---|---|
| [HelloWindow](Samples/HelloWindow) | a clear and a present | all |
| [HelloTriangle](Samples/HelloTriangle) | the smallest frame; present scaling | all |
| [HelloFrameBuffering](Samples/HelloFrameBuffering) | frames in flight | all |
| [HelloBundles](Samples/HelloBundles) | the smallest bundle | Vulkan, D3D12 |
| [HelloConstBuffers](Samples/HelloConstBuffers) | a uniform buffer a frame | all |
| [HelloTexture](Samples/HelloTexture) | a texture upload, a sampler, and an immutable sampler with a border colour | all |
| [Fullscreen](Samples/Fullscreen) | resize, minimise, borderless full screen; a scene at its own resolution, scaled | all |
| [nBodyGravity](Samples/nBodyGravity) | asynchronous compute: a compute queue beside the direct queue, buffers shared between them | all |
| [Multithreading](Samples/Multithreading) | command lists recorded on threads, one submission; a shadow map | all (BC where reported) |
| [DepthBoundsTest](Samples/DepthBoundsTest) | the depth bounds test | all (where reported) |
| [ExecuteIndirect](Samples/ExecuteIndirect) | compute culling, indirect draws | all |
| [SmallResources](Samples/SmallResources) | heaps and placed resources | all |
| [Bundles](Samples/Bundles) | bundles | Vulkan, D3D12 |
| [DynamicIndexing](Samples/DynamicIndexing) | bindless textures, BC1 | Vulkan, D3D12 |
| [MeshletRender](Samples/MeshletRender) | mesh shaders | all (where reported) |
| [MeshletInstancing](Samples/MeshletInstancing) | instancing in a mesh shader | all (where reported) |
| [Raytracing](Samples/Raytracing) | acceleration structures, inline ray queries (Microsoft's HelloWorld, SimpleLighting and ProceduralGeometry) | all (where reported) |
| [StencilOutline](Samples/StencilOutline) | *our own:* the stencil test | all |
| [SoftParticles](Samples/SoftParticles) | *our own:* a read-only depth attachment sampled in its own pass | all |
| [Multisample](Samples/Multisample) | *our own:* MSAA, a resolve in the pass, alpha to coverage | all |

"Where reported" means the sample runs on a graphics card that reports
the feature, and says why it can't run on one that doesn't.

## Where it stands

- Every sample is built and checked on Linux (Vulkan). On Metal, 17 of the
  20 run on the Mac and on an iPhone and iPad, where all but a few match
  their references. D3D12's last full run predates the newest Carrottus
  changes.
- **Our own look.** The samples keep Microsoft's curriculum and code
  shape, but their content is becoming ours: every mesh and texture is
  being replaced by CC0 assets or ones our code makes, chosen as one set
  (one palette, one kind of light, one family of plain subjects).
- **Android** is planned: the same C samples in a thin Kotlin app, once
  Carrottus runs there.

The plan, the open work and the run history are in `SAMPLES_TODO.md`
and `RUNS.md`.

### Coverage of Microsoft's samples

About 55 samples (`Samples/Desktop`, counting the HelloWorld, MeshShaders
and Raytracing families), as of December 2026:

| | Samples |
|---|---|
| **Ported (17)** | the table above, less our own three (three of the twelve Raytracing samples) |
| **Portable now** | MeshletCull and DynamicLOD (task shaders), Residency (the memory budget), RealTimeDenoisedAmbientOcclusion (ray queries) |
| **Needs Carrottus first** | HDR (HDR formats and output), PredicationQueries (occlusion queries, predication), PipelineStateCache, ReservedResources (sparse), MemoryManagement, SM6WaveIntrinsics (subgroups), VariableRateShading, HeterogeneousMultiadapter and LinkedGpus, LibrarySubobjects and MiniEngineSample (ray tracing pipelines) |
| **Out of scope** | AsyncCommands (D3D12's batched copy and clear calls), work graphs and mesh nodes, generic and partial graphics programs, the state object database, D3D11On12, D3D12On7, xGPU, video, shader execution reordering, opacity micromaps, clustered geometry, partitioned TLAS, MiniEngine and ModelViewer, and the offline tools: no cross-API equivalent, or not Carrottus GPU's job |

## Licence

MIT (`LICENSE`), with Microsoft's notice kept beside Endqueue Labs',
since most samples are ports of Microsoft's MIT-licensed samples, and
`occcity.bin`, `SquidRoom.bin` and `ToyRobot.bin` are theirs.

One asset is not under it: the Stanford Dragon
(`Samples/MeshletRender/Dragon_LOD0.bin`), for non-commercial use only
under Stanford's terms (`THIRD_PARTY_ASSETS.md`). This repository is free
and open source, and never sold.

## Running

Every sample takes the framework's options, then its own (`--help` lists
them):

- `--device N`: the Nth graphics card Carrottus lists; without it, the
  first with every feature the sample needs.
- `--frames N`: N frames, then exit. Time then steps by 1/60 s a frame and
  input is ignored, so a run is deterministic.
- `--capture PATH`: with `--frames`, the last frame written to PATH as a
  PNG.
- `--frames-in-flight N`: 1 to 3, default 2.
- `--window WxH`, and HelloTriangle's `--scaling`.
- `--resize-test`, `--capture-selftest PATH`: the framework's own checks.

Alt+Enter toggles borderless full screen. A sample that needs a feature
its graphics card lacks exits with code 77; a hidden window under
`--capture` exits with 3.

## Building

You need CMake 3.30 or later (Carrottus's minimum), a C compiler, SDL3
(on Windows, set `SDL3_DIR` or unpack SDL 3.4.8 beside the checkouts), and
the Vulkan SDK (`VULKAN_SDK`) for the shader tools on every platform. Carrottus must be
checked out beside this repository (`../carrottus`); it isn't fetched yet.

```sh
cmake --preset linux-vulkan          # or windows-d3d12, windows-vulkan, macos-metal
cmake --build --preset linux-vulkan-debug
```

Every preset is multi-config: `-debug`, `-release` and `-relwithdebinfo`
build presets choose the configuration, and each sample lands in
`build-<preset>/Samples/<Sample>/<Config>/`. Sanitizer presets:
`linux-vulkan-asan` and `-tsan`, `macos-metal-asan` and `-tsan`,
`windows-d3d12-asan` and `windows-vulkan-asan`, Debug only. Every sample,
`Framework/` and `Tools/` are C17 with no extension, as MSVC's C compiler
takes it.

**Every sample in one binary.** Each sample is also built as a library,
and `samples_all` links them all and runs each a few frames without a
window (`--frames N`, `--capture-dir DIR`). `framework_tests` tests the
framework. Both run under `ctest -C Debug`.

### On iPhone and iPad

`apple/` holds one universal app with every sample: a sidebar on iPad, a
list on iPhone. Each sample has play, stop and restart, its variants, a
row of its own keys, a touch camera where the original has a camera (one
finger looks, two move) and an optional gyro look (not in Microsoft's,
off by default). A sample that can't run is greyed out with its reason
(Fullscreen always: no window goes full screen there).

Build the static libraries with the `ios-metal` or `iossimulator-metal`
presets, merge them with `apple/make-xcframework.sh` into
`build-apple/CSamples.xcframework`, then build and run
`apple/CrGPUSamples.xcodeproj`. A device needs your team in
`apple/Local.xcconfig` (see `apple/Signing.xcconfig`). The app's test
target runs every variant without a window for 300 frames and compares
each capture with its reference; run `apple/make-test-expected.sh` first.

Carrottus's Metal backend lists only Metal 3 GPUs, and the iOS
simulator's GPU isn't one: in the simulator every sample shows as
unavailable. Run on a device.

## How it's built

### The framework

What every sample repeats (the window, arguments, choosing a graphics card
by the features the sample needs, the swap chain rebuilt on a resize,
frames in flight, the step timer and frame rate in the title, a simple
camera, files next to the executable, shader modules, and capturing) is
in `Framework/`. As Microsoft copies `DXSample` and its helpers, it is
copied into each sample's folder, so each folder builds and reads on its
own. What a sample demonstrates is in its own `main.c`, never in the
framework.

- `Framework/` is the one source; a copy is never edited in place.
  `./sync_framework.sh` writes the copies, and `./check_framework.sh` (and
  the configure step) fail when one differs.
- **Two halves, as Microsoft's `DXSample` and `Win32Application`.** The
  sample's half names nothing of its host: each `main.c` exports itself
  with `SAMPLE_ENTRY(<Sample>)`, reads input in the framework's own types
  (`SAMPLE_KEY_*`, pointer events), and lists the keys it reads, which
  `--help` prints. The host's half is a set of calls a host drives frame
  by frame (`sample_host_create`, `sample_host_frame`,
  `sample_host_resize`, its input, `sample_host_destroy`). The desktop
  host is SDL3 (`Framework/sample_sdl.c`, the one file with SDL); the
  iPhone and iPad app is another. `./check_framework.sh` fails a `main.c`
  that names its host.
- A host may give no surface: the frames are then drawn into an image of
  the framework's own and still captured. A sample that needs what a host
  or graphics card lacks is refused with a reason the host can show.
- **A sample's own keys, tested unattended:** a `--frames` or `--capture`
  run ignores real input, and a sample pushes keys into its host's queue
  (`sample_push_scripted_key`, Fullscreen's `--script`).
- **Not in Microsoft's:** `sample_host_look` takes a host's gyro as turns
  about the screen's own axes and hands them to the camera as look
  deltas. It is off unless the host sends them, and never in a `--frames`
  run.

### Shaders

Carrottus GPU compiles no shader: a module takes code in the graphics
card's own format, SPIR-V on Vulkan, DXIL on D3D12, a `.metallib` on
Metal. Each sample's shaders are Slang
(`Samples/<Sample>/shaders/<stem>.slang`, one entry point each, named for
the stem), built at build time by Carrottus's shader step
(`cr_add_shader()`, `../carrottus/cmake/cr_shaders.cmake`), which
`cmake/crgpusamples_shader.cmake` calls:

- SPIR-V 1.5 on every platform (`slangc -fvk-use-entrypoint-name
  -matrix-layout-column-major -warnings-as-errors all`), checked by
  `spirv-val`.
- DXIL on Windows: Slang writes HLSL and DXC compiles it (`dxc -T <profile>
  -WX`: `vs_6_0`, `ps_6_0`, `cs_6_0`, `ms_6_5`, and `cs_6_5` for ray
  queries).
- Metal source, made by Slang and by SPIR-V through Carrottus's
  `crgpu_msl`, compiled to a `.metallib` on Apple platforms and checked on
  Windows and Linux under `-DCR_SHADERS_CHECK_METAL=ON`. A shader no route
  takes is marked `NO_METAL` with its reason.
- Shared code is a Slang module imported from beside it, named in the
  call's `DEPENDS`.

Each binary is embedded in the executable; a generated `<stem>.shader.h`
declares it, and the framework's `sample_shader.h` makes a module in the
card's format. Nothing is read from disk at run time but the samples'
`.bin` assets.

Carrottus GPU's clip space is +Y up on every backend, as Direct3D's, so
the samples keep the originals' vertices, projections and winding.

### Checking pictures: `run_all.sh`

`./run_all.sh` builds the Debug preset and runs every sample (or those
named), in each of its variants (`Samples/<Sample>/runs.txt`), on every
hardware graphics card, `--frames 300 --capture`, under the API's
validation:
- **Linux** (`linux-vulkan`): the Vulkan validation layer three times:
  validation, synchronization validation and GPU-assisted validation.
- **macOS** (`macos-metal`, the default there): Metal's API validation,
  and API plus shader validation, warnings fatal (`--modes api,shader`).

A run fails on any validation message (GPU-assisted validation's notices
of its own settings excepted, `Tools/gpuav_allow.txt`), the layer not
loaded, an unexpected exit, a time limit passed
(`Samples/<Sample>/limits.txt`), or a capture that differs from the
sample's reference
(`Samples/<Sample>/reference/<backend>-<driver>[-<variant>].png`) by more
than its tolerance: by default no more than 0.1% of pixels off by more
than 2 of 255, and none by more than 48 (`Tools/imgcmp.c`;
`reference/tolerance.txt` overrides it). A sample is expected to run where
its graphics card reports every feature in `Samples/<Sample>/features.txt`,
and to exit 77 where it doesn't.

The summary and every run's files go to `build-<preset>/run_all/<date>/`.
References are never written by the script: each is copied in by hand,
after being looked at. They are per backend and driver: each platform
takes its own and never compares against another's. The script runs on
Linux under Wayland and on macOS, in plain bash 3.2.
