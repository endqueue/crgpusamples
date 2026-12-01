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

## Where it stands (2026-11-30)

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

**Ported (10 of ~55):** HelloTriangle, HelloConstBuffers, HelloTexture,
D3D12Bundles, D3D12DepthBoundsTest, D3D12DynamicIndexing,
D3D12ExecuteIndirect, D3D12SmallResources, MeshletRender, and three of the
twelve Raytracing samples. Each with documented deviations, several of
them Carrottus gaps (below).

**Portable now: Carrottus GPU has what they need (about 11).**

| Sample | What it shows | What it exercises in Carrottus |
|---|---|---|
| HelloWindow | clear and present | the smallest correct frame |
| HelloFrameBuffering | frames in flight | fences, per-frame allocators: the pattern no sample here shows (below) |
| HelloBundles | the smallest bundle | `CRGPU_EXT_BUNDLES` |
| D3D12Fullscreen | resize, fullscreen, minimise | swap chain recreation, present scaling, a lost surface. Exclusive fullscreen is DXGI's alone: borderless here |
| D3D12Multithreading | command lists recorded on threads | one allocator and list per thread, one submit; the caller's threads ("Threading") |
| D3D12nBodyGravity | async compute beside graphics | `CRGPU_QUEUE_KIND_COMPUTE`, cross-queue semaphores, buffer barriers |
| D3D12AsyncCommands | (added 2025; to be read) | queues, presumably |
| MeshletCull | task (amplification) shaders culling meshlets | `CRGPU_SHADER_STAGE_TASK`, which `crgpu.h` says no caller uses yet |
| MeshletInstancing | instanced meshlets | mesh shading |
| DynamicLOD | LOD chosen by the task shader | task and mesh shading |
| D3D12RaytracingRealTimeDenoisedAmbientOcclusion | RTAO and a denoiser | ray queries suffice for AO rays; a large port |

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
  Depth pre-passes and shadow maps need both.
- **No static samplers, no border colour:** HelloTexture.
- **No combined image sampler on Metal:** HelloTexture splits them.
  *Stale: fixed in carrottus since 2026-10-22; HelloTexture may go back to
  the original's combined image sampler (not done: its picture is the
  same either way).*
- **No GPU-written draw count** (`vkCmdDrawIndirectCount`, ExecuteIndirect's
  count buffer; an indirect command buffer on Metal): ExecuteIndirect draws
  culled triangles as empty draws.
- **No bindless and no bundles on Metal** (argument buffers in a heap;
  indirect command buffers): DynamicIndexing and Bundles don't build there.
- **No memory budget:** Heaps can't show the original's figure.
- **Decided, never built:** MSAA and resolve (card A4), stencil state
  (A5), read-only depth layouts (A11), dynamic uniform offsets (A3);
  validation as the caller's choice and one message callback (S3, S2;
  `crgpu_instance_desc` has neither yet, so a sample can't choose
  validation or see its messages).
- **No longer a gap, not yet taken up:** BC formats were finished (card
  S48), so DynamicIndexing can upload the original's BC1 texture instead
  of decoding it on the CPU.

### Craft: how each sample is made

Where Microsoft's samples are ahead, sample for sample:

1. **No frames in flight.** Every sample calls
   `crgpu_command_queue_wait_idle` each frame. Microsoft's keep two or three
   frames in flight with a fence each (HelloFrameBuffering, every sample
   after it). A reference that idles the GPU every frame teaches the wrong
   pattern; this is the largest gap.
2. **Fixed-size windows.** No resize, no minimise, no fullscreen, so no
   swap chain recreation is exercised anywhere (the README says so for
   every run). Microsoft's handle all three.
3. **No shared code.** Each `main.c` repeats SDL setup, arguments, adapter
   choice, the swap chain, the loop and cleanup. Microsoft's share a small
   framework (`DXSample`, `Win32Application`, `StepTimer`, `SimpleCamera`,
   `DXSampleHelper`), copied into each sample. Ours has the repetition
   without the framework.
4. **No timing in the title, no camera, little input.** Microsoft's show
   frames a second (and rays a second), most have a camera and keys.
5. **No screenshots, no per-sample README.** One 786-line README holds the
   deviations and every run's log; `CLAUDE.md` asks for records, not run
   logs, in such files. Microsoft has a README and a screenshot per sample.
6. **No unattended check.** `--frames N` exists, but nothing captures the
   picture, so "drawn right" is by eye, and the upside-down comparison of
   2026-11-04 was never finished. Neither has Microsoft one; we can do
   better cheaply: a `--capture` that reads the back buffer with
   `crgpu_command_list_copy_image_to_buffer`, compared per backend against
   a reference image within a tolerance, runnable by `nightly.sh` and CI.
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
   (`D3D12Bundles`) mapped to neither consistently.
10. **No conventions check.** The samples aren't among the six libraries
    `check.sh` reads. As the reference for callers they should model
    `CONVENTIONS.md`'s C API use (no hidden choice, every result checked).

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

**M1. Foundation (no Carrottus change).**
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
Each one a Carrottus call first used is a Carrottus finding: a bug is
fixed in carrottus; a missing call is a card.

**M3. Carrottus drafts for the gaps (approval, card X21).** One draft per
gap, in the order the samples want them: the decided ones first (A4 MSAA,
A5 stencil, A11 read-only depth, A3 dynamic offsets, S3/S2 validation and
messages), then depth-only pipelines and the write mask, static samplers
and border colour, GPU-written draw counts, memory budget, occlusion
queries and predication, pipeline caches, subgroup properties, HDR colour
spaces, VRS, sparse resources. Drafts only; nothing built before approval.

**M4. The samples behind each approved draft,** as each lands: Predication,
PipelineStateCache, HDR, SM6WaveIntrinsics, Residency, VRS,
ReservedResources, and an MSAA and a stencil sample of our own (Microsoft
has none; their features have no other sample here).

**M5. Ray tracing beyond queries.** RTAO by ray queries; then, with S12,
LibrarySubobjects and the pipelines' forms of the three already ported.

**M6. Standalone and public polish.** FetchContent of a tagged carrottus;
CI's GPU runners running `run_all.sh` with captures.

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
