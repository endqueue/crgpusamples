# Raytracing

The three tutorials of Microsoft's [`D3D12Raytracing`](https://github.com/microsoft/DirectX-Graphics-Samples/tree/68a2b1e97f71642924e74c7757ca21756ad221b5/Samples/Desktop/D3D12Raytracing/src)
over Carrottus GPU, as one sample with three modes (`--mode`):

- `hello` ([`D3D12RaytracingHelloWorld`](https://github.com/microsoft/DirectX-Graphics-Samples/tree/68a2b1e97f71642924e74c7757ca21756ad221b5/Samples/Desktop/D3D12Raytracing/src/D3D12RaytracingHelloWorld)):
  the triangle traced in screen space with orthographic rays inside the
  original's stencil window (a 0.1 border), its hits coloured by their
  barycentrics and its misses black; outside the window each pixel is its
  place in the target, as the original's ray generation shader writes it.
- `lighting` ([`D3D12RaytracingSimpleLighting`](https://github.com/microsoft/DirectX-Graphics-Samples/tree/68a2b1e97f71642924e74c7757ca21756ad221b5/Samples/Desktop/D3D12Raytracing/src/D3D12RaytracingSimpleLighting)):
  the original's cube, its camera going round in 24 seconds and its point
  light in 8 the other way, diffuse plus ambient, the miss its dark blue.
- `procedural` ([`D3D12RaytracingProceduralGeometry`](https://github.com/microsoft/DirectX-Graphics-Samples/tree/68a2b1e97f71642924e74c7757ca21756ad221b5/Samples/Desktop/D3D12Raytracing/src/D3D12RaytracingProceduralGeometry)):
  the ground plane with its filtered checkers, and every procedural
  primitive of the original in an AABB bottom level of ten geometries
  (the analytic box and spheres, the volumetric metaballs, the seven
  signed distance primitives), with the original's materials, animation
  (G; the camera's C and the light's L off at start, as there), shadow
  rays and reflections to its recursion depth of 3. The signed distance
  functions are Inigo Quilez's (MIT), as the original credits them.

![hello: the barycentric triangle inside the stencil window's gradient border](reference/vulkan-radv-hello.png)
![lighting: the cube, its lit faces shading towards red, on dark blue](reference/vulkan-radv-lighting.png)
![procedural: the original's primitives on the checkered plane, with shadows and reflections](reference/vulkan-radv-procedural.png)

## What it shows

Acceleration structures and inline ray queries
(`CRGPU_FEATURE_RAY_QUERY`; `SPV_KHR_ray_query`, DXR 1.1's `RayQuery`,
Metal's `intersection_query`). The structures are built once, in one
setup submission: the geometry staged into device memory, the bottom
levels in one `crgpu_command_list_build_acceleration_structures`, the top
level after a barrier, one scratch buffer at the device's scratch
alignment, and the barriers `crgpu.h` states. Instances are in the
device's layout (`crgpu_device_get_acceleration_structure_instance_layout`),
written on the CPU by `crgpu_device_write_acceleration_structure_instances`
and, in the procedural mode, one set by the sample's own compute shader
for the layout's kind (`rt_instances_row64_comp` for Vulkan and D3D12,
`rt_instances_col72_comp` for Metal's 72-byte layout), so both writers
run. A frame moves the output to `GENERAL`, traces, moves it back to
`SHADER_READ_ONLY` and draws it; nothing is created in the loop. Frames
in flight share the one output image, as the originals' frames share their
one output; a resize makes it again with nothing in flight.

Carrottus calls, beside the framework's: `crgpu_acceleration_structure_create`,
`crgpu_acceleration_structure_get_reference`,
`crgpu_device_get_acceleration_structure_build_sizes`,
`crgpu_command_list_build_acceleration_structures`,
`crgpu_command_list_acceleration_structure_barrier`, the two instance
calls above, `crgpu_compute_pipeline_create`, `crgpu_command_list_dispatch`,
`crgpu_command_list_push_compute_constants`, `crgpu_command_list_copy_buffer`.

Without `CRGPU_FEATURE_RAY_QUERY` the sample exits 77.

## Deviations

- **Inline ray queries, not ray tracing pipelines** (a Carrottus gap: no
  ray tracing pipeline EXT, card S12). Each mode traces in one compute
  shader, `shaders/rt_<mode>_comp.slang`, whose functions are the
  original's stages: the ray generation shader its body, closest-hit and
  miss the two ends of a query's committed status, the intersection
  shaders (`shaders/rt_primitives.slang`) what each procedural candidate
  runs before it is committed. Which primitive and material a candidate is
  comes from its geometry index, where the original reads its hit group's
  local root arguments. `TraceRay`'s recursion is a loop over the
  bounces, each adding its own term weighted by what the bounces before it
  pass on: the original's result. The pictures match; the shader
  structure doesn't.
- **The output is drawn onto the back buffer, not copied**: a pass of one
  triangle (`shaders/rt_present_*.slang`) loads the trace's
  `R8G8B8A8_UNORM` image, texel for pixel, into the `B8G8R8A8_UNORM` back
  buffer, which is neither a copy destination nor a storage image unless
  asked for.
- **What changes each frame is pushed**: the scene's fixed constants are a
  uniform buffer written once, and each frame pushes only what moves; the
  procedural shader makes each primitive's transform from per-primitive
  data.
- The shadow ray's `RAY_FLAG_SKIP_CLOSEST_HIT_SHADER` means nothing to a
  query and is dropped (the first hit ends it); the title shows no rays a
  second.

## Reference

`reference/vulkan-radv-hello.png`, `-lighting.png` and
`-procedural.png`: 300 frames each (5 s of the animation) on an AMD
Radeon RX 7800 XT (RADV, Mesa 25.3.6), Fedora 43, 2026-11-30.
