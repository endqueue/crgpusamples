# crgpusamples: assessment and roadmap

Written 2026-11-30 on the build desktop (Fedora 43, RX 7800 XT on RADV),
at the user's request: an overall assessment of crgpusamples against
Microsoft's `DirectX-Graphics-Samples`, and a roadmap toward its maturity,
before any code. The open questions are at the end; the session prompt
that carries out the roadmap's first milestones is written after they are
answered.

## What this repository is for

Carrottus GPU's samples: Microsoft's D3D12 samples written again over
`crgpu_*` calls, one feature each, public (MIT, `endqueue/crgpusamples`).
Three jobs, in this order:

1. **Carrottus GPU's reference for how it is used.** The first code a
   person reads to learn `crgpu.h`, and the only caller of every Carrottus
   GPU call no layer above uses (`CLAUDE.md`, "Platform targets": such a
   call is only as verified as its sample or test).
2. **Its maturity test.** A Microsoft sample that can't be ported as
   written is a Carrottus gap to close in carrottus, never a workaround
   invented here (README, opening).
3. **A visual check across the three backends,** beside `rabbittustests`,
   which checks every command headless, under validation, on CI runners.
   The samples are the windowed, presented, interactive half.

It is not an engine: Microsoft's MiniEngine and ModelViewer are what Rend
is for (`rabbittus/CLAUDE.md`, Hazel the bar), and they have no place
here.

## Identity (decided with the user 2026-12-19)

**Microsoft's curriculum and code shape; Endqueue's content, look and
devices.**

- **Kept from Microsoft:** the list of samples and their names (without
  `D3D12`), one feature a sample, and each `main.c` read top to bottom in
  the original's shape (`OnInit`, `OnUpdate`, `OnRender`, `OnDestroy`),
  every `crgpu_*` call in sight. The 1:1 correspondence is the maturity
  test (job 2), so the curriculum is not ours to redesign.
- **Ours, the content:** every mesh and texture CC0 from its author or
  made by our code (card S129, `../prompts/crgpusamples_03_own_meshes.md`),
  chosen as **one set**: one palette, one kind of light, one family of
  plain subjects across the samples, instead of the original's
  unrelated city, room, robot and dragon. The picture is ours by design;
  the feature shown is the original's.
- **Ours, the samples Microsoft lacks:** a sample of our own for each
  Carrottus GPU feature with no Microsoft sample (StencilOutline,
  SoftParticles and Multisample so far; M4's list), favouring what
  matters on our targets: tile-based GPUs, unified memory, Metal's paths.
- **Ours, the devices:** the phone and tablet are first-class hosts of the
  same C samples (M7 on iPhone and iPad, M8 on Android), not ports of a
  desktop app.

**Gadgets** (gyro, touch, pinch, haptics) on top of M7's rules 1 to 6,
which they never bend:
1. A gadget shows the sample's feature; none is decoration.
2. **On a port of Microsoft's,** a gadget drives only inputs the original
   reads (its keys, its camera; rule 2) or a framework extension
   labelled "not in Microsoft's" (rule 3), never a new input in `main.c`.
   Examples: Fullscreen's resize by turning the device (once rule 5
   allows it there), the key row as sliders where the original's keys
   step a value (DepthBoundsTest's bounds), Multithreading's per-thread
   timings in the host's overlay.
3. **On a sample of our own,** the sample may read the framework's
   pointer and look events itself, since it has no original to stay
   true to: Multisample's pinch to the edges and a toggle of the sample
   count, SoftParticles' particles pushed by touch. Still no host name in
   `main.c` (rule 1).
4. Every gadget is off under `--frames`/`--capture`/`-still`: captures
   and `run_all.sh` never read a sensor (rule 3).

A gadget that needs a port to read something the original doesn't
(nBodyGravity's particles pulled by touch, Raytracing's light by tilt)
is a sample of our own beside the port, not a change to it.

## Where it stands (2026-11-30)

*Since: 20 samples on a shared framework, each with a reference image
checked by `run_all.sh` in three validation modes and nightly; see the
Coverage table and `prompts/crgpusamples_01_record.md` in eqdev. The
section below is as assessed before that run.*

- **10 samples, 7,700 lines of C** (one `main.c` each, 370 to 1,660 lines)
  and their Slang shaders, built by carrottus's shader step (`cr_add_shader`)
  into SPIR-V, DXIL and Metal: HelloTriangle, HelloConstBuffers,
  HelloTexture, CrGPUExecuteIndirect, CrGPUDynamicIndexing,
  CrGPUMeshShaders (MeshletRender), CrGPUBundles, CrGPUDepthBoundsTest,
  CrGPUHeaps (SmallResources) and CrGPURayTracing (DXR's HelloWorld,
  SimpleLighting and ProceduralGeometry, by inline ray queries, three
  modes).
- **Run on every backend:** Windows D3D12 and Vulkan (2026-10-31, the
  ThinkPad P1's Iris Xe, RTX A2000 and WARP), Metal (2026-11-01, M5 Pro),
  Linux Vulkan on ANV, NVK and llvmpipe (2026-11-04).
- **Today, on this desktop:** every sample built with no warning
  (`linux-vulkan`, Debug, against the workspace's carrottus, which then
  carried the nightly triage's uncommitted changes) and ran 300 frames on
  the RX 7800 XT (RADV NAVI32) under the validation layer, errors,
  warnings and performance warnings reported: exit 0 and no message, the
  ray tracing sample in its three modes. **The first run on an AMD GPU,
  and the first Linux run of mesh shading and ray queries** (NVK offered
  neither, ANV has no mesh shading). Not run today: synchronization
  validation, GPU-assisted validation, screenshots.

## Against Microsoft's repository

Microsoft's `Samples/Desktop` (read through GitHub's API 2026-11-30, its
last commit 2026-10-28) has 26 folders and about 55 samples counting the
HelloWorld, MeshShaders and Raytracing sub-samples, plus MiniEngine and one
technique demo. Measured two ways: which samples exist, and how well each
is made.

### Coverage

**Ported (17 of ~55, 2026-12-01; was 10):** HelloWindow, HelloTriangle,
HelloFrameBuffering, HelloBundles, HelloConstBuffers, HelloTexture,
D3D12Fullscreen, D3D12nBodyGravity, D3D12Multithreading, D3D12Bundles,
D3D12DepthBoundsTest, D3D12DynamicIndexing, D3D12ExecuteIndirect,
D3D12SmallResources, MeshletRender, MeshletInstancing, and three of the
twelve Raytracing samples; beside them three of our own (StencilOutline,
SoftParticles, Multisample). Each with documented deviations in its own
README, several of them Carrottus gaps (below). Built and run on Linux
Vulkan (RADV) 2026-11-30 and 12-01; **not verified yet on Windows and
Metal** (`prompts/crgpusamples_01_not_verified.md` in eqdev, the port
passes).

**Portable now: Carrottus GPU has what they need (about 11 on
2026-11-30).**

| Sample | What it shows | What it exercises in Carrottus | Status |
|---|---|---|---|
| HelloWindow | clear and present | the smallest correct frame | ported 2026-12-01 |
| HelloFrameBuffering | frames in flight | fences, per-frame allocators | ported 2026-12-01 |
| HelloBundles | the smallest bundle | `CRGPU_EXT_BUNDLES` | ported 2026-12-01 |
| D3D12Fullscreen | resize, fullscreen, minimise | swap chain recreation, present scaling, a lost surface. Exclusive fullscreen is DXGI's alone: borderless here | ported 2026-12-01 (Fullscreen) |
| D3D12Multithreading | command lists recorded on threads | one allocator and list per thread, one submit; the caller's threads ("Threading") | ported 2026-12-01 |
| D3D12nBodyGravity | async compute beside graphics | `CRGPU_QUEUE_KIND_COMPUTE`, cross-queue semaphores, buffer barriers | ported 2026-12-01; its particle buffers shared DIRECT and COMPUTE by `crgpu_resource_queue_kinds_desc` (card S94, built 2026-12-20) |
| D3D12AsyncCommands | D3D12's batched copy and clear calls | none | read 2026-12-01: out of scope (below) |
| MeshletCull | task (amplification) shaders culling meshlets | `CRGPU_FEATURE_TASK_SHADING`, `task_module` and its payload desc | task shaders built 2026-12-20 (card S93, Vulkan run); the port owed, a session of its own |
| MeshletInstancing | instanced meshlets | mesh shading | ported 2026-12-01 |
| DynamicLOD | LOD chosen by the task shader | task and mesh shading | task shaders built 2026-12-20 (card S93, Vulkan run); the port owed, a session of its own |
| D3D12RaytracingRealTimeDenoisedAmbientOcclusion | RTAO and a denoiser | ray queries suffice for AO rays; a large port | not started (M5) |

**Needs Carrottus first (about 14): each a Carrottus card and an approved
draft (card X21) before a sample.**

| Sample | Carrottus gap | Card |
|---|---|---|
| D3D12HDR | swap chain colour space and HDR formats (`VK_EXT_swapchain_colorspace`, DXGI colour space, `CAMetalLayer` EDR) | none |
| D3D12PredicationQueries | occlusion queries (every API); predication (D3D12, Vulkan's conditional rendering; Metal none) | none |
| D3D12PipelineStateCache | pipeline caches (`VkPipelineCache`, a PSO library or cached blob, `MTLBinaryArchive`) | none |
| D3D12ReservedResources | sparse/tiled resources | none |
| D3D12Residency, D3D12MemoryManagement | memory budget (`VK_EXT_memory_budget`, `QueryVideoMemoryInfo`, `recommendedMaxWorkingSetSize`); residency is D3D12's | none (CrGPUHeaps' title lacks it too) |
| D3D12SM6WaveIntrinsics | subgroup size and operations reported per device | none |
| D3D12VariableRateShading | fragment shading rate (Metal's rasterization rate maps differ in kind) | none |
| D3D12HeterogeneousMultiadapter, D3D12LinkedGpus | memory shared across devices | none |
| D3D12RaytracingLibrarySubobjects, ...MiniEngineSample | ray tracing pipelines | S12 |

**Out of scope: no cross-API equivalent, or not Carrottus GPU (about 20).**
Work graphs, mesh nodes, generic and partial graphics programs, the state
object database and advanced shader delivery (D3D12's own state-object
machinery); D3D11On12, D3D12On7 and xGPU (D3D interop); video decode and
encode (no Carrottus video module: a module of its own if ever wanted);
shader execution reordering, opacity micromaps, clustered geometry and
partitioned TLAS (after ray tracing pipelines, and vendor-specific today);
MiniEngine and ModelViewer (Rend's job). The meshlet generator and
Wavefront converter are offline tools, not samples.

### Gaps the existing ports already worked around

Each deviation in the README that is a Carrottus gap, not a choice:

- **No pipeline without a fragment stage** (`CR_RESULT_GPU_VERTEX_AND_FRAGMENT_SHADER_REQUIRED`)
  and **no colour write mask**: DepthBoundsTest's depth-only priming pass.
  Depth pre-passes and shadow maps need both. *Built in carrottus
  2026-12-19 (card S89, `../prompts/owed_builds_12_s89_record.md`):*
  Multithreading's shadow pass has no fragment stage since, its empty
  shader removed. **Owed:** DepthBoundsTest's deviation. Its first pass
  shares the pass with the back buffer, so it keeps its fragment stage and
  takes a write mask of 0 (`crgpu_graphics_pipeline_color_write_desc`);
  its picture then changes (the bounds window over the background, as the
  original's), and a new reference is looked at and copied in by hand.
- **No static samplers, no border colour:** HelloTexture (and Fullscreen's
  clamp). *Drafted 2026-12-01: card S90. Built in carrottus 2026-12-19
  (`../prompts/owed_builds_13_s90_record.md`):* HelloTexture's sampler is
  the original's static one since, an immutable sampler clamped to a
  transparent black border, its two deviations gone. **Owed:** Fullscreen's
  post pass, whose original static sampler has a border (its deviation in
  `Samples/Fullscreen/main.c`): the same change, its picture looked at
  against the original's letterbox first (its reference may change).
- **No combined image sampler on Metal:** HelloTexture splits them.
  *Stale: fixed in carrottus since 2026-10-22; HelloTexture may go back to
  the original's combined image sampler (not done: its picture is the
  same either way).*
- **No GPU-written draw count** (`vkCmdDrawIndirectCount`, ExecuteIndirect's
  count buffer; an indirect command buffer on Metal): ExecuteIndirect draws
  culled triangles as empty draws. *Drafted 2026-12-01: card S91.*
- **No bindless and no bundles on Metal** (argument buffers in a heap;
  indirect command buffers): DynamicIndexing and Bundles don't build there.
- **No memory budget:** Heaps can't show the original's figure.
  *Drafted 2026-12-01: card S92. Built in carrottus 2026-12-20
  (`crgpu_device_get_memory_budget()`, Vulkan run here): the Residency
  sample (M4) and Heaps' figure on it are owed, a session of their own.*
- **Decided, never built:** MSAA and resolve (card A4), stencil state
  (A5), read-only depth layouts (A11), dynamic uniform offsets (A3).
  *Built on Linux 2026-11-30 and 12-01 (carrottus 0.7.0; crgpusamples 01,
  Parts 3 to 5), not verified yet on Windows and Metal; StencilOutline,
  SoftParticles and Multisample show them, Bundles and DynamicIndexing use
  A3.* Still unbuilt: validation as the caller's choice and one message callback (S3, S2;
  `crgpu_instance_desc` has neither yet, so a sample can't choose
  validation or see its messages).
- **No longer a gap, not yet taken up:** BC formats were finished (card
  S48), so DynamicIndexing can upload the original's BC1 texture instead
  of decoding it on the CPU. *Done 2026-11-30: BC1 where reported, the
  CPU decode kept for an adapter without it.*
- **Found by the 2026-11-30 to 12-01 run, drafted:** a resource used on
  two queue kinds (S94; built 2026-12-20, nBodyGravity's particle buffers
  take it), the swap chain's frames in flight and present
  modes (S95), a buffer's largest range and const input arrays (S96).
- **Draws and dispatches return a result** (cards S55 and S56, built
  2026-12-19 on the Fedora desktop): every sample reads it through the
  framework's `sample_recorded()`, which prints the call and the code, and
  its render returns false. No sample is refused on RADV (`run_all.sh`,
  the owed builds chain's step 11 record); Metal and D3D12 not verified yet.
- **Found 2026-12-19, not yet looked into:** `samples_all` under
  `run_validated.sh --mode sync` reports two
  `SYNC-HAZARD-WRITE-AFTER-WRITE` (a barrier's layout move against the
  previous submission's colour store) that no sample shows alone
  (`run_all.sh`); present before the draw and dispatch checks (the owed
  builds chain's step 11 record). Which variant's image it is, and whether
  the hold is the framework's between variants.

### Craft: how each sample is made

Where Microsoft's samples are ahead, sample for sample:

1. **No frames in flight.** Every sample calls
   `crgpu_command_queue_wait_idle` each frame. Microsoft's keep two or three
   frames in flight with a fence each (HelloFrameBuffering, every sample
   after it). A reference that idles the GPU every frame teaches the wrong
   pattern; this is the largest gap. *Fixed 2026-11-30: every sample
   keeps 2 by default (1 to 3), the framework's frame slots; on Vulkan the
   GPU still doesn't overlap frames (card S95's draft).*
2. **Fixed-size windows.** No resize, no minimise, no fullscreen, so no
   swap chain recreation is exercised anywhere (the README says so for
   every run). Microsoft's handle all three. *Fixed 2026-11-30: the
   framework's window resizes, minimises and goes borderless full screen;
   `--resize-test` checks each sample.*
3. **No shared code.** Each `main.c` repeats SDL setup, arguments, adapter
   choice, the swap chain, the loop and cleanup. Microsoft's share a small
   framework (`DXSample`, `Win32Application`, `StepTimer`, `SimpleCamera`,
   `DXSampleHelper`), copied into each sample. Ours has the repetition
   without the framework. *Fixed 2026-11-30: `Framework/`, copied
   (card S81).*
4. **No timing in the title, no camera, little input.** Microsoft's show
   frames a second (and rays a second), most have a camera and keys.
   *Fixed 2026-11-30: frames a second in the title, the framework's
   camera; the keys each original has.*
5. **No screenshots, no per-sample README.** One 786-line README holds the
   deviations and every run's log; `CLAUDE.md` asks for records, not run
   logs, in such files. Microsoft has a README and a screenshot per sample.
   *Fixed 2026-11-30: a README and a reference image a sample; the logs
   in `RUNS.md`.*
6. **No unattended check.** `--frames N` exists, but nothing captures the
   picture, so "drawn right" is by eye, and the upside-down comparison of
   2026-11-04 was never finished. Neither has Microsoft one; we can do
   better cheaply: a `--capture` that reads the back buffer with
   `crgpu_command_list_copy_image_to_buffer`, compared per backend against
   a reference image within a tolerance, runnable by `nightly.sh` and CI.
   *Fixed 2026-11-30: `--capture`, `Tools/imgcmp`, `run_all.sh` in three
   validation modes, the nightly's `samples` stage.*
7. **Doesn't build standalone.** A public repository whose `CMakeLists.txt`
   needs `../carrottus` (the FetchContent path is commented out, naming
   no repository yet). Fine until carrottus is tagged; then pin it as
   trellis and latran pin theirs.
8. **Stale text.** The README says clip space is Vulkan's +Y down in one
   section and +Y up in another (`crgpu.h`: +Y up); `CMakeLists.txt` names
   `CRGPU_EXT_BINDLESS_DESCRIPTOR_INDEXING` (the macro is `CRGPU_EXT_BINDLESS`);
   `hello_triangle_vulkan_out.log`, committed 2026-09-14, is an old log
   with a validation error; MeshShaders' culling note waits on a device
   with mesh shading, which this desktop is.
   *Fixed 2026-11-30 (`prompts/crgpusamples_01_record.md`): the README
   rewritten short with a README a sample and the run logs in `RUNS.md`;
   the macro's name (Part 2a); the log removed; MeshletRender's culling
   checked on RADV, right as it was (Part 2a).*
9. **Names.** `Hello*` and `CrGPU*` side by side; the originals' names
   (`D3D12Bundles`) mapped to neither consistently. *Fixed 2026-11-30:
   the original's name with `D3D12` dropped.*
10. **No conventions check.** The samples aren't among the six libraries
    `check.sh` reads. As the reference for callers they should model
    `CONVENTIONS.md`'s C API use (no hidden choice, every result checked).

### Read in Part 6c (2026-12-01)

- **D3D12AsyncCommands: out of scope.** A console benchmark (no window,
  no picture) of `ID3D12GraphicsCommandList12`'s batched asynchronous
  copies, fills, clears and resolves (Agility SDK 620) against D3D12's own
  serialized `CopyBufferRegion`, `ClearUnorderedAccessView*` and the rest,
  with D3D12's fallback object and its NATIVE and FALLBACK tiers. It
  measures D3D12's command surface; there is no cross-API form to port:
  Vulkan's transfer commands already overlap unless a barrier orders them,
  and Metal's blits are ordered by its hazard tracking. What it could mean
  for Carrottus is a D3D12 backend matter, not a sample: the backend using
  the batched calls where the driver offers them, if `crgpu.h`'s ordering of
  copies without a barrier allows it. Not drafted.
- **MeshletInstancing: ported** (`Samples/MeshletInstancing`), at most 1024
  groups a dispatch (`crgpu.h`'s mesh grid, Metal's), so its packed groups
  hold 3 instances where the original's hold up to 9. Taking it found
  MeshletRender dispatching the dragon's 2,262 meshlets at once, past that
  rule: fixed in the sample, the picture unchanged.
- **MeshletCull and DynamicLOD are owed**: task shaders (card S93) were
  built 2026-12-20 (`CRGPU_FEATURE_TASK_SHADING`, `taskShader` enabled
  with it; `../carrottus/CRGPU_DEVICE_TODO.md`, S93's entry), so the two
  ports wait only on a session of their own.

### Found taking the references (2026-11-30)

Each sample's capture on RADV was compared with Microsoft's screenshot.
Fixed then: HelloTriangle and HelloConstBuffers had their own vertices
and a near-black clear (the original's vertices, scaled by the aspect, and
its dark blue now); ExecuteIndirect's clear was 0.02, 0.04 for 0.2, 0.4;
Bundles' cities stood 16 apart, not the original's 8 (overlapping, each
raised 0.02 against z-fighting). Still to bring closer, none a Carrottus
gap:

- **Bundles**: the original alternates two pipelines from draw to draw
  (its second pixel shader tints the buildings green), so its bundle
  records pipeline changes, and shades the city's texture with lighting;
  ours draws flat colours with one pipeline.
- **ExecuteIndirect**: 256 triangles, not 1,024, to keep the triangles'
  uniform buffer within Vulkan's guaranteed 16 KiB; a storage buffer, as
  the original's structured buffer, would carry 1,024.

## Roadmap

Milestones in order; each ends built and run on the build machine
(Linux Vulkan here, card X64), every backend's code written, Windows and
Metal recorded "Not verified yet" until their port passes.

**M1. Foundation (no Carrottus change).** *Built on Linux 2026-11-30
(crgpusamples 01, Parts 1 to 2b; `Framework/` in place of `common/`, card
S81); not verified yet on Windows and Metal.*
- A small shared library, `common/` (question Q2): the window (resizable,
  minimise, borderless fullscreen), arguments (`--device`, `--frames`,
  `--capture`, `--validation` once S3 exists), adapter choice by feature,
  the swap chain and its recreation, **N frames in flight** with a fence
  and allocator each, a step timer and frames a second in the title, a
  simple camera, file loading, and the capture. It holds no Carrottus
  policy a sample is meant to show: what a sample demonstrates stays in
  its `main.c`.
- Every existing sample moved onto it: frames in flight, resizable,
  captured. MeshShaders' culling checked on RADV.
- The README split: a short top README (what, how to build and run, the
  coverage table), a README and a reference capture per sample with its
  deviations, and the run logs moved to a record. Stale text fixed, the
  old log removed.
- Captures compared on each run; a `run_all.sh` (every sample, every
  adapter, each validation mode) that `nightly.sh` can call.

**M2. Portable now.** HelloWindow, HelloFrameBuffering, HelloBundles,
Fullscreen, Multithreading, nBodyGravity, AsyncCommands (once read),
MeshletCull, MeshletInstancing, DynamicLOD. DynamicIndexing on real BC1.
*Built on Linux 2026-12-01 (Parts 2a, 6a to 6c): all but MeshletCull and
DynamicLOD (waiting on draft S93) and AsyncCommands (out of scope); not
verified yet on Windows and Metal.*
Each one a Carrottus call first used is a Carrottus finding: a bug is
fixed in carrottus; a missing call is a card.

**M3. Carrottus drafts for the gaps (approval, card X21).** One draft per
gap, in the order the samples want them: the decided ones first (A4 MSAA,
A5 stencil, A11 read-only depth, A3 dynamic offsets, S3/S2 validation and
messages), then depth-only pipelines and the write mask, static samplers
and border colour, GPU-written draw counts, memory budget, occlusion
queries and predication, pipeline caches, subgroup properties, HDR colour
spaces, VRS, sparse resources. Drafts only; nothing built before approval.

Drafted 2026-12-01 (crgpusamples 01, Part 7; cards S89 to S96, for
approval): depth-only pipelines and the write mask
(`crgpu_depth_only_pipeline_draft.h`), immutable samplers and the border
colour (`crgpu_immutable_samplers_draft.h`), a GPU-written draw count
(`crgpu_draw_indirect_count_draft.h`), the memory budget
(`crgpu_memory_budget_draft.h`), task shaders (`crgpu_task_shaders_draft.h`),
and the gaps the run's ports found: resources used on more than one queue
(`crgpu_queue_sharing_draft.h`), the swap chain's frames in flight and
present modes (`crgpu_swap_chain_frames_draft.h`), a buffer's largest range
and const input arrays (`crgpu_uniform_range_draft.h`), all in carrottus.
S3 and S2 (validation and messages) are a build waiting on S10's approved
`cr_platform_error_draft.h`, not a draft. **Not drafted in this run**, in
order: occlusion queries and predication, pipeline caches, subgroup
properties, HDR colour spaces, VRS, sparse resources.

**M4. The samples behind each approved draft,** as each lands: Predication,
PipelineStateCache, HDR, SM6WaveIntrinsics, Residency, VRS,
ReservedResources, and an MSAA and a stencil sample of our own (Microsoft
has none; their features have no other sample here). *The MSAA and
stencil samples (Multisample, StencilOutline) and SoftParticles built on
Linux 2026-11-30 and 12-01 with A4, A5 and A11; not verified yet on
Windows and Metal.*

**M5. Ray tracing beyond queries.** RTAO by ray queries; then, with S12,
LibrarySubobjects and the pipelines' forms of the three already ported.

**M6. Standalone and public polish.** FetchContent of a tagged carrottus;
CI's GPU runners running `run_all.sh` with captures.

**M7. The samples on iPhone and iPad** (the user's idea, 2026-12-18;
card S122). One app holds every sample, each one runnable
from a list, with play, stop and restart, touch navigation, a row of the
sample's keys, and an optional gyro look.

*The rule that keeps the ports 1:1:* Microsoft splits each sample
(`DXSample`: `OnInit`, `OnUpdate`, `OnRender`, `OnDestroy`,
`OnKeyDown(UINT8)`) from the one thing that owns the window and the loop
(`Win32Application`). `Framework/` is our `Win32Application`; the app is
a second one. So:
1. The app changes no sample's port. A `main.c` changes once, when its
   `main()` becomes an exported entry (Microsoft's `Main.cpp` calling
   `Win32Application::Run`). No sample names `TARGET_OS`, UIKit,
   CoreMotion, touch or gyro, or branches on its host; a check fails it.
2. The app's inputs arrive as the inputs the original reads: the key row
   sends the sample's own keys, touch moves the camera through what
   `SimpleCamera` does for WASD and the arrows, a sample with no camera
   in the original gets no touch camera.
3. What the original lacks (gyro look, pinch) is a `sample_camera`
   extension, labelled "not in Microsoft's" in the framework's README,
   off unless the host turns it on, and off under `--frames`/`--capture`.
4. The iOS capture is compared with the same reference picture as the
   desktop's. A miss is a Carrottus or framework gap, recorded as one,
   never a sample change.
5. A sample that means nothing there (Fullscreen) or lacks its features
   (Bundles and DynamicIndexing on Metal, mesh shaders or ray tracing on
   an older GPU family) is shown unavailable with the reason, never
   reinterpreted.
6. No sample README's "how it differs" section gains a line for Apple.

*M7a. The framework, host-driven (tier 2; on the Mac, before the owed
builds, by the user's choice of 2026-12-18: an exception to X64).*
- The loop turned out: calls a host drives (create the sample on a
  surface the host gives, a frame, a resize, destroy). `sample_run()`
  becomes the SDL host over those same calls, so desktop and app share
  one path.
- Each sample's `main()` becomes an exported entry (its desc and
  callbacks); `main()` is a one-line wrapper for the desktop build.
- Input in the framework's own types (a key code, a pointer event), not
  SDL's: closer to `OnKeyDown(UINT8)` than today's callbacks. The SDL
  host translates.
- A sample's key bindings listed in its desc (key, label): the app's row
  and the desktop's `--help` read the one list.
- `sample_camera` takes moves, a look delta and, as rule 3's extension,
  an attitude.
- A sample's features checked before it starts, with a reason the host
  can show (rule 5).
- One framework compiled for a binary holding every sample: the copies
  (S81) are identical, so the app builds `Framework/` once with each
  sample's own files.
- Captures unchanged on every desktop backend after the refactor.

*Built on the Mac (Apple M5 Pro, Metal) 2026-12-18*
(`prompts/crgpusamples_02_record.md`; shapes in `claude_made_decisions.md`):
`SAMPLE_ENTRY` and `sample_entry_set`, the host's calls
(`sample_host_parse`, `_create`, `_frame`, `_resize`, `_key`, `_pointer`,
`_look`, `_destroy`; a head-less host draws into the framework's own
image), `sample_main()` the SDL host (`Framework/sample_sdl.c`),
`SAMPLE_KEY_*` (Win32's virtual keys) and pointer events, the key lists,
`sample_camera_look()` and LOOK events, refusals with a reason
(`desc->needs`), `sample_thread.h`; every `main.c` changed once (its
`main()` and its SDL names, card S122); rule 1 in `check_framework.sh`;
`samples_all` and `framework_tests` over the core built once. Every
sample's Metal capture the same as before, windowed and head-less. Not
verified yet: Vulkan (the desktop's check before the owed builds, the
record's Report), D3D12, and `sample_thread.c`'s Win32 half. Metal's
ASan and TSan clean over the same samples and tests.

*M7b. The app (tier 3; the Mac).* `apple/`: one universal SwiftUI app
(card X46: no authoring, so one app laid out by capability: a sidebar on
iPad, a list on iPhone), a test target that runs each sample for N
frames and compares its capture (rule 4), and a script building
carrottus and the samples for iOS and the simulator. Swift calls the
samples' framework only, never `crgpu_*`; it makes the `CAMetalLayer` and
hands it over. One sample alive at a time, each with its own device.
Gyro through CoreMotion in the app, passed as an attitude.

*Built 2026-12-18 on the Mac and an iPhone 18 Pro (A20 Pro GPU)*
(`prompts/crgpusamples_02_record.md`, 02b): `apple/` (the universal app,
its test target, `make-xcframework.sh`, `make-test-expected.sh`), each
sample a static library of its entry on iOS, one generated list for the
app and `samples_all` (`cmake/crgpusamples_list.cmake`, with each
sample's variants), and `sample_host_check()`. The simulator can run no
sample (its GPU isn't Metal 3): the app runs there with every sample
unavailable and its reason. On the iPhone 18 Pro 19 of 20 variants match
(11 their RADV reference, 8 the Mac's capture where the Mac's already
differs from it); Raytracing `procedural` doesn't (card S123); Fullscreen
unavailable, as rule 5 has it. The app's play, stop, restart, key row and
touch camera on a device: tried by hand, good after the fixes below. No
`main.c` changed. On an iPad Pro 13-inch (M4) 18 of 20: Multithreading's
two variants miss in a few isolated pixels (card S123, widened). The gyro look, tried on the
iPhone, was wrong (the attitude's Euler angles in the wrong frame): now
`sample_host_look`, the host's rotation rate about the screen's own axes. Raytracing's keys, the
procedural original's alone, showed in every mode: now `key_only_with`
in the desc and `sample_host_key_active()` (Raytracing's `main.c` +3
lines, the user's exception to "no `main.c` change").

*Found while planning:* `crgpu_surface_create()`'s documentation names
`CAMetalLayer*` under macOS only, though carrottus has `ios-metal`
presets. M7b finds whether iOS works and is just undocumented, or is a
gap (a card, tier 1 if the header changes). *Answered 2026-12-18: it works (HelloTriangle on a
`CAMetalLayer` on the iPhone 18 Pro, matching its reference); the doc
line is card S124.*

**M8. The samples on Android** (the Identity section, 2026-12-19). The
same C samples in a thin Kotlin host, laid out as M7's app (X46: one app
by capability), the framework's host calls through JNI, sensors and touch
mapped onto the same pointer and look events. Waits on Carrottus on
Android (cards S47, S67: Vulkan 1.3, a device that reports it, minimum
API level 33 by S66). Worth more than parity: the first samples on a
tile-based Vulkan driver (Adreno, Mali), where the Vulkan backend's
captures are expected to find Carrottus cards. Rule 4 holds: the same
reference pictures. Not planned in detail yet.

## Decided 2026-11-30 with the user (cards S80 to S83)

- **S80, scope: a.** Every Microsoft sample with a cross-API equivalent;
  the rest recorded out of scope above, each with its reason. MiniEngine
  never.
- **S81, shared code: c, Microsoft's way.** The framework's files are
  copied into each sample, so each sample folder builds and reads on its
  own. Their one source is `Framework/` at the root; a sample's copy is
  never edited in place. `check_framework.sh` (and a configure-time
  check in `CMakeLists.txt`) fails when a copy differs from `Framework/`,
  as `check.sh`'s `theme-copies` does for themes; `sync_framework.sh`
  writes them. What a sample demonstrates stays in its own files, never
  in the framework. This replaces M1's `common/` library above.
- **S82, carrottus: b.** Besides fixes within `crgpu.h`'s contract, the
  session builds the four decided cards from their shapes in
  `carrottus/CRGPU_DEVICE_TODO.md` ("Later, not in this change") without
  a separate draft: dynamic uniform offsets (A3), MSAA and resolve (A4),
  stencil state (A5) and read-only depth layouts (A11), and A13's format
  query as far as A4's sample counts need it. The user's exception to
  card X21 for these four only, so each shape as built goes to
  `claude_made_decisions.md` open for review, with what it follows, and
  every ABI break is listed (`check.sh abi`). Anything else new in
  carrottus is still a draft for approval.
- **S83, checking pictures: a.** `--capture <path>` reads the presented
  frame back; `run_all.sh` compares it per backend against a reference
  image in the sample's folder within a tolerance, and `nightly.sh` runs
  it.

M3 above loses A3, A4, A5 and A11 (built in the session, S82); M4's MSAA
and stencil samples move into the session with them.
