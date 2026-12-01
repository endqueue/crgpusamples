# Run history, 2026-10-16 to 2026-11-04

The run logs the top `README.md` held until 2026-11-30, moved here word for
word when each sample gained a README of its own. History, not added to:
new runs are recorded in the session records that make them
(`../prompts/` in the workspace). The samples are named here by their
names then: CrGPUBundles is now Bundles, CrGPUDepthBoundsTest
DepthBoundsTest, CrGPUDynamicIndexing DynamicIndexing,
CrGPUExecuteIndirect ExecuteIndirect, CrGPUHeaps (Heaps) SmallResources,
CrGPUMeshShaders (MeshShaders) MeshletRender, and CrGPURayTracing
(RayTracing) Raytracing; the Hello samples kept theirs. "The end of this
file" and "see above" in them meant the old README.

## From the samples' notes

CrGPUHeaps:

The sample was written against Carrottus GPU's heap calls the day they landed. It
type-checks against the Vulkan and Metal configurations of `crgpu.h`
(its shaders were then GLSL, compiled with glslang). It was first built and run on 2026-10-22,
on D3D12 and Vulkan on Windows (see the end of this file); it has not run on
Metal.

CrGPURayTracing:

It was
first built and run on 2026-10-31, on D3D12 and Vulkan on Windows (see the
end of this file), and on 2026-11-01 on Metal (Apple M5 Pro, macOS 27.0.1,
Debug, Metal API and shader validation with warnings fatal): each mode 300
frames, exit 0, silent, the instances written by the 72-byte Metal writer
(`rt_instances_col72_comp`) and drawn the right way up, hello and lighting
as on D3D12 and procedural with every primitive. Metal's compiler refused
two things SPIRV-Cross wrote from Slang's SPIR-V under `-Werror`, a vector
filled a component at a time and an unused candidate transform, so
`rt_common.slang` builds the index and unprojected vectors whole and
`candidate_hit` returns the bottom level's normal, transformed only where
it is used (the same arithmetic; D3D12 and Vulkan not rerun since).
Every other sample that builds on Metal (HelloTriangle, HelloConstBuffers,
HelloTexture, CrGPUExecuteIndirect, CrGPUMeshShaders,
CrGPUDepthBoundsTest, CrGPUHeaps) ran 300 frames the same day, exit 0,
silent.

Later on 2026-11-01 the shaders moved to carrottus's one shader step
(`cr_add_shader()`, card X18), whose Metal source pads each set to every
binding the shader declares, and Carrottus GPU's Metal backend began refusing a
module whose sets aren't its layouts' (card S27). Every sample that builds
on Metal ran again on the Mac (Apple M5 Pro, Debug, Metal API and shader
validation with warnings fatal): 300 frames each, CrGPURayTracing in all
three modes, exit 0, no message; the three modes screenshotted, drawn as
before. Windows and Linux not built with the new step.

## Validation run, 2026-10-16

On Windows 11, Debug, with the `windows-vulkan` preset and
`VK_LAYER_KHRONOS_validation`, `--frames 300`, on both devices of one
laptop (Intel Iris Xe, `--device 0`; NVIDIA RTX A2000, `--device 1`), every
sample exits cleanly with no validation message. `CrGPUMeshShaders` exits 1
on the Intel device, by design: that driver reports no mesh shading.

Before that run the samples no longer compiled: Carrottus GPU had replaced
`color_attachment_format` with `color_attachment_formats[]` and
`color_attachment_count`. Once built, the run found:

- `CrGPUBundles`: Carrottus GPU's header said a bundle inherits the direct
  list's viewport and scissor, which a Vulkan secondary command buffer does
  not; the Intel driver crashed on the bundle's first draw. A bundle is now
  given its viewport and scissor in `crgpu_bundle_inheritance_desc`, and
  `crgpu.h` states the bundle rules for every backend.
- `CrGPUDynamicIndexing`: the depth image's transition was recorded into
  the upload list after it had been closed and submitted, so the depth image
  was never transitioned, and the NVIDIA driver crashed recording into the
  finished list. The transition is now recorded each frame.
- `CrGPUExecuteIndirect`: Carrottus GPU's Vulkan device never enabled
  `multiDrawIndirect`, so a 256-draw indirect call was invalid. It is enabled
  where reported, and `CRGPU_DEVICE_PROPERTIES::max_draw_indirect_count`
  says how many draws one call takes; the sample splits its call by it.
- `CrGPUMeshShaders`: Carrottus GPU's Vulkan `crgpu_command_list_push_graphics_constants` knew
  only vertex, fragment and compute stages and dropped a mesh-stage push.
  With that fixed, the sample read freed memory every frame (its meshlet
  subsets pointed into the file buffer it had freed); they are now copied.

The same day, with the `windows-d3d12` preset (Debug) under cdb, every
sample runs 300 frames with no D3D12 debug layer message on both devices:
the Iris Xe (`--device 0`) and the NVIDIA RTX A2000 (`--device 1`).
`CrGPUMeshShaders` exits 1 on the Iris Xe, which has no mesh shading. The
Iris Xe was listed on D3D12 only after Carrottus GPU's D3D12 backend stopped
requiring feature level 12_2 (it now requires 12_0); before that, D3D12
listed the NVIDIA device alone, as device 0. Two samples failed there
first, both from Carrottus GPU's D3D12 backend:

- `CrGPUMeshShaders`: `CreateGraphicsPipelineState` failed, the root
  signature not covering the shader's `t3`. SPIRV-Cross declared the GLSL
  `readonly` storage buffers as SRVs, while the backend's root signature and
  descriptors make every storage buffer a UAV; it now compiles them as UAVs.
- `CrGPUDynamicIndexing`, and `CrGPUMeshShaders` once its pipeline was
  made: two errors on every draw, a bound table in a descriptor heap that
  was no longer set. Each descriptor pool, and the bindless state, had its
  own shader-visible heaps, and D3D12 sets one CBV/SRV/UAV heap and one
  sampler heap at a time, so binding a set from a second pool unbound the
  first's. They now all take ranges of the device's two heaps.

Later on 2026-10-16 every sample ran again, the same way, against Carrottus
with the Mac's Metal work, the D3D12 fix for 2D views of a layer past the
first and for cube views to render to or store into, storage cube images
in D3D12 shaders, and Vulkan's `imageCubeArray`. On Vulkan every sample
exited cleanly with no validation message on both devices (`CrGPUMeshShaders`
exits 1 on the Iris Xe, as before). On D3D12 there was no debug layer
message on either device but one: `CrGPUMeshShaders` on the Iris Xe
returned from `main` without destroying the instance when it found no mesh
shading, and the debug layer reported the device's live objects at process
exit. Every sample now leaves `main` through one cleanup on every failure:
each object `main` makes starts as NULL, a failure jumps to the cleanup at
the end, which waits for the queue if there is one and destroys whatever
exists, and the helpers that called `exit(1)` (reading a file, loading a
shader, uploading a texture, `CrGPUHeaps`' `check`) return NULL or false
for the caller to jump. Only a failed `SDL_Init` still returns directly. Run
again on both devices and both backends, every sample is clean as above, and
each run with `--device 9` (a failure right after the instance is made)
reports no live objects on D3D12. Under cdb, each run on the RTX A2000 also logs two first-chance
C++ exceptions inside Intel's D3D12 driver as it loads, caught there, with
no debug layer message.

On 2026-10-22 every sample was built (Debug) and run again on D3D12 and
Vulkan on Windows 11, on the Intel Iris Xe and the NVIDIA RTX A2000, and on
D3D12's WARP adapter, after Carrottus GPU's adapter and device change. That was the
first build and run of `CrGPUHeaps` on any backend. Neither backend built at
first: Carrottus Audio's WASAPI backend named `max_align_t`, which MSVC's C compiler
doesn't have (`CR_MAX_ALIGN`, `carrottus/src/crallocator.h`, now). The plain
runs, 300 frames each, were clean on both backends: no validation layer or
debug layer message and exit 0, but for `CrGPUMeshShaders` on the Iris Xe,
which has no mesh shading and exits 1 as before. Three stricter runs found two
Vulkan bugs, both fixed in Carrottus:

- Synchronization validation (`VK_KHRONOS_VALIDATION_VALIDATE_SYNC=1`)
  reported a WRITE_AFTER_READ against `vkAcquireNextImageKHR` in every
  sample: the barrier that takes a back buffer out of `UNDEFINED` or
  `PRESENT_SRC` started at `TOP_OF_PIPE` (or `BOTTOM_OF_PIPE` out of
  `CRGPU_RESOURCE_STATE_PRESENT`), which doesn't chain to the acquire
  semaphore's wait at `COLOR_ATTACHMENT_OUTPUT`. Such a barrier now starts at
  its destination stage.
- GPU-assisted validation (`VK_LAYER_GPUAV_ENABLE=1`) reported
  `VUID-VkDrawIndirectCommand-firstInstance-00501` in
  `CrGPUExecuteIndirect`: its draws' `first_instance` is the triangle's
  index, and the Vulkan device never enabled `drawIndirectFirstInstance`.
  That is `CRGPU_FEATURE_DRAW_INDIRECT_FIRST_INSTANCE` now, which the
  sample asks for.

D3D12 with GPU-based validation on (a temporary
`SetEnableGPUBasedValidation(TRUE)`, both devices) reported nothing. After
the fixes every sample is clean on both backends and both devices in every
mode above, and a screenshot of each sample on the RTX A2000 showed the same
image on D3D12 and on Vulkan.

## Present scaling run, 2026-10-23

After Carrottus GPU's present scaling (every sample names one), on Windows 11,
Debug, both presets, both devices (Intel Iris Xe `--device 0`, NVIDIA RTX
A2000 `--device 1`): the first build of the change on D3D12 and the first
run on either backend. Every sample ran 300 frames with the D3D12 debug
layer, the Vulkan validation layer, and the validation layer with
`VK_LAYER_VALIDATE_SYNC=1`: no layer message, exit 0, but for
`CrGPUMeshShaders` on the Iris Xe (no mesh shading, exit 1 as before).

HelloTriangle, `--window 900x900 --frames 600`, each `--scaling`:

| Backend, device | Surface takes | Back buffers | one-to-one | stretch | aspect-fit |
|---|---|---|---|---|---|
| D3D12, Iris Xe | one-to-one stretch | 1280x720 | top left, cropped right | fills the window | refused |
| D3D12, RTX A2000 | one-to-one stretch | 1280x720 | top left, cropped right | fills the window | refused |
| Vulkan, Iris Xe | one-to-one | 900x900 | the window's size, nothing scaled | refused | refused |
| Vulkan, RTX A2000 | one-to-one stretch | 1280x720 | top left, cropped right | fills the window | refused |

A screenshot of each was taken while it ran. On the RTX A2000 the Vulkan
captures of one-to-one and stretch are byte for byte the D3D12 ones. Two
Carrottus GPU Vulkan bugs were found and fixed first (`carrottus/CLAUDE.md`,
"Present scaling"): HelloTriangle crashed on the RTX A2000 in
`crgpu_surface_get_present_scalings`, and its surface offered aspect-fit
and showed a stretch, so a Win32 surface no longer offers it. HelloTriangle
itself drew a 1280x720 render area whatever its back buffers were, larger
than the Iris Xe's 900x900; it now reads their size and prints it (the old
draw was never run on 900x900 back buffers).

## Linux run, 2026-10-25

Every sample built (Debug, `linux-vulkan`) and ran on Fedora 44 under KDE
Plasma on Wayland, on an Intel Iris Xe (Mesa ANV 26.2.4), with
`VK_LAYER_KHRONOS_validation` reporting errors, warnings and performance
warnings: no message from any of them, and each closed cleanly. SDL3 opens
the windows as native Wayland windows, and on Vulkan SDL makes the surface
itself, so `CRGPU_LINUX_WSI` doesn't apply to the samples. None of the
windows is resizable (each is made with no flags, as the originals' are
fixed-size), so this run tested no swap chain resize; the compositor kept
each at its size. `CrGPUMeshShaders` refused to start: the Iris Xe has no
mesh shading.

The screenshots showed six samples upside down. Carrottus GPU's clip space is
Vulkan's on every backend (+Y down; D3D12 and Metal flip Y when they
translate a shader), and those ports had kept the originals' +Y-up data:
`HelloTexture`, `CrGPUDepthBoundsTest` and `CrGPUHeaps` now negate Y
in their clip-space vertices, and `CrGPUExecuteIndirect`,
`CrGPUBundles` and `CrGPUDynamicIndexing` negate the projection's Y
scale. Run again, all six draw the right way up, still with no validation
message. `CrGPUMeshShaders` has the same projection and also culls with
D3D12's clockwise front faces, which the flip reverses; it is left as it
was until it can be run on a device with mesh shading.

## Ray tracing run, 2026-10-31

`CrGPURayTracing`'s first build and run, on Windows 11 (ThinkPad P1 Gen
5), Debug, from the workspace root's `build-windows-d3d12` and
`build-windows-vulkan` (the sample target alone: the root build stops in
libdemo, which is deprecated), with slangc 2026.17 and DXC 1.9.0.5512 from
the Vulkan SDK 1.4.363.0; the RTX A2000's driver is 597.30. It built with
no warning. Every run below is `--frames 300`, from the executable's own
directory, in each of the three modes:

| Backend, adapter | Validation | Result |
|---|---|---|
| D3D12, RTX A2000 (`--device 1`) | debug layer; GPU-based validation (`d3dconfig`, scoped to the sample, set back after) | exit 0, no message |
| D3D12, Iris Xe (`--device 0`) | debug layer | refused: "doesn't support ray queries (no CRGPU_FEATURE_RAY_QUERY)", exit 1, no message |
| D3D12, WARP (`--device 2`) | debug layer; GPU-based validation (hello and lighting) | WARP reports ray queries (raytracing tier 1.1) and draws all three modes as the A2000 does: exit 0, no message. The procedural mode takes about 0.4 s a frame there (60 frames in 26 s; 300 in 123 s) |
| Vulkan, RTX A2000 (`--device 1`) | validation layer (errors, warnings, performance warnings); synchronization validation (`VK_LAYER_VALIDATE_SYNC=1`); GPU-assisted validation (`VK_LAYER_GPUAV_ENABLE=1`) | exit 0, no message but GPU-AV's notices of its own settings |
| Vulkan, Iris Xe (`--device 0`) | the same three | refused as on D3D12, exit 1, no message |

The first D3D12 run found one bug of the sample's own, fixed: it unmapped
its scene constants a second time at exit (debug layer error 310).

Each mode was screenshotted on the RTX A2000 on both backends and compared
by eye with the original's `Screenshot.png`:

- hello: the same picture as the original's, pixel geometry and colours
  alike: the stencil window's border (black at the top left, red at the
  top right, green at the bottom left, yellow at the bottom right), the
  black window, and the triangle with its apex red at the top, green at
  the bottom left and blue at the bottom right. D3D12 and Vulkan look the
  same.
- lighting: the cube at the original's size and place in the frame, the
  same dark blue background, faces lit away from the light at the 0.5
  grey of the ambient and lit faces shading towards red. The cube is
  turned another way and lit on another face than in the original's
  capture, and between the two backends' captures: the camera and the
  light go round all the time, and each capture is of another moment.
- procedural: the original's scene, every primitive where the original
  has it and of its colour and material: the red cylinders, the green
  round cube, the reflective square torus, the fractal pyramid, the
  spheres, the green mini spheres, the red box, the twisted torus, the cog
  and the metaballs; shadows, reflections in the plane and in the chrome,
  the checkers fading into the sky. What differs is the animation's
  phase (the metaballs' shape, the turn of the spheres, twisted torus and
  cog), as between the two backends' captures; the metaballs' edge shows
  the same thin light fringe in the original. WARP's capture is the same
  picture.
- Every capture differs from the originals' in the title bar only by
  what it says: the originals show the frame rate and rays a second.

Not run on Metal (written for it: the Metal sources of every shader are
build outputs here, and the 72-byte instance writer is chosen by the
layout's kind, but nothing was compiled for Apple); Linux not built.

## Linux run, 2026-11-04

Every sample built (Debug, `linux-vulkan`, no warning) and ran on the
ThinkPad P1 Gen 5 under Fedora 44, KDE Plasma 6.6.4 on Wayland, with the
Vulkan SDK 1.4.363.1, on all three of its adapters: the Intel Iris Xe
(Mesa ANV 26.0.3, `--device 0`), the NVIDIA RTX A2000 8GB Laptop (the
in-kernel `nouveau` driver with Mesa's NVK 26.0.3, `--device 1`) and
llvmpipe (Mesa 26.0.3 on LLVM 22.1.1, `--device 2`). Every run was
`--frames 300` from the executable's own directory, under the validation
layer with errors, warnings and performance warnings reported
(`VK_LAYER_REPORT_FLAGS=error,warn,perf`), then with synchronization
validation (`VK_LAYER_VALIDATE_SYNC=1`), then with GPU-assisted
validation too (`VK_LAYER_GPUAV_ENABLE=1`); the ray tracing sample in each
of its three modes. This is the first Linux run on an NVIDIA GPU.

| Adapter | Result, in all three modes |
|---|---|
| RTX A2000 (NVK) | HelloTriangle, HelloConstBuffers, HelloTexture, Bundles, DepthBoundsTest, DynamicIndexing, ExecuteIndirect and Heaps: 300 frames, exit 0, no message but GPU-AV's notices of its own settings, nothing in the kernel log. MeshShaders and RayTracing refused as they should, exit 1: NVK 26.0.3 offers neither mesh shading nor ray queries on this GPU (NVIDIA's driver does, on Windows) |
| Iris Xe | the same, the same refusals |
| llvmpipe | the first six and Heaps as above; ExecuteIndirect and the three ray tracing modes segfault and MeshShaders aborts, each inside LLVM while llvmpipe compiles a shader (`InstCombine`'s `simplifyMaskedScatter`; `Cannot select ... X86ISD::MGATHER`), validation silent: llvmpipe's, taken up in `../DECISIONS.md` card S36 (llvmpipe reports ray queries here) |

**No hang.** The user saw these samples freeze on the NVIDIA card on an
earlier Fedora install (not recorded). Nothing froze in any of the 108
runs, every one of them under a time limit with a thread dump and the
kernel log ready for a hang. Not run: a sample left running unlimited, and
a resize (the samples' windows are fixed-size). SDL3 made native Wayland
windows; `CRGPU_LINUX_WSI` (`Xlib` in the preset) doesn't apply, SDL
making the surface.

The same day under the sanitizers (`../prompts/fedora_linux_sanitizers.md`;
Debug, `build-linux-vulkan-asan` and `-tsan` on the `linux-vulkan` preset
with carrottus's `sanitize-asan`/`-tsan` flags, the validation layer on):
every sample `--frames 300` on the Iris Xe and the A2000 under each, the
ray tracing sample in its three modes. One report was ours:
CrGPUDynamicIndexing's BC1 decoder shifted a byte promoted to `int` left
by 24 (UBSan), widened first now, then clean on both. The rest are
third-party (`../DECISIONS.md` card S37): NVK leaks 64 bytes per device
(every sample on the A2000); ANV leaks an internal kernel it loads from
Mesa's disk cache in `vkCmdDrawIndirect` (ExecuteIndirect on the Iris Xe,
gone with `MESA_SHADER_CACHE_DISABLE=true`); under TSan the validation
layer's queue thread races its own `DestroyFence` at shutdown (every
windowed sample, after `crgpu_command_queue_wait_idle`; gone with the layer off),
and with the layer off libdbus, loaded by SDL3, reports a lock-order
inversion of its own at exit. MeshShaders and RayTracing refused as before.


Screenshots: HelloTriangle, HelloTexture and DynamicIndexing were seen
the right way up on the A2000, and Bundles on both GPUs. Bundles on the
A2000 drew the city with triangles missing, specks in the sky and, in one
capture, a flat green triangle over half the window; the Iris Xe's frame
had none of it. Validation was silent there too: the same NVK fault as
card S36's (`../DECISIONS.md`). **The upside-down comparison of every
sample wasn't finished:** capturing each sample's window needed it
focused, and KWin didn't focus most of them in time (the samples open
fixed-size windows behind the active one).
