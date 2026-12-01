# ExecuteIndirect

Microsoft's [`D3D12ExecuteIndirect`](https://github.com/microsoft/DirectX-Graphics-Samples/tree/68a2b1e97f71642924e74c7757ca21756ad221b5/Samples/Desktop/D3D12ExecuteIndirect/src) over
Carrottus GPU: triangles drifting across the window, a compute pass
deciding a triangle at a time whether it is inside the culling rectangle,
and the graphics pass drawing them all from the compute pass's output with
one indirect call. Space toggles the culling.

![The reference capture: pastel triangles in a vertical band in the middle, culled outside it, on dark blue](reference/vulkan-radv.png)

## What it shows

Compute writing draw arguments for the graphics pass on the same queue,
the buffer barrier between them, and `crgpu_command_list_draw_indirect`.
A call takes at most `CRGPU_DEVICE_PROPERTIES::max_draw_indirect_count`
draws, so the sample splits its call by it.

Carrottus calls, beside the framework's and HelloConstBuffers':
`crgpu_compute_pipeline_create`, `crgpu_command_list_bind_compute_pipeline`,
`crgpu_command_list_bind_compute_descriptor_sets`, `crgpu_command_list_dispatch`,
`crgpu_command_list_pipeline_barrier`, `crgpu_command_list_draw_indirect`.

It needs `CRGPU_FEATURE_DRAW_INDIRECT_FIRST_INSTANCE` (Vulkan's
`drawIndirectFirstInstance`; every D3D12 and Metal adapter), since each
draw's `first_instance` is its triangle's index; without it the sample
exits 77.

## Deviations

- **No GPU-written draw count** (a Carrottus gap: Vulkan's draw indirect
  count, D3D12's count buffer, Metal's indirect command buffers; a draft,
  `../../SAMPLES_TODO.md`). The original appends the visible triangles'
  commands to a compacted buffer and draws its count; here every triangle
  has its fixed slot and a culled one's vertex count is written as 0.
- **Per-triangle data as a per-instance vertex attribute**, not the
  original's per-draw root constant buffer view, which only D3D12's
  command signatures can change between indirect draws. The input
  assembler offsets per-instance fetches by `first_instance` on every
  backend, where D3D12's `SV_InstanceID` does not include it, so a
  shader can't index by instance portably.
- **256 triangles, not 1,024**, and the projection in a buffer of its own
  rather than repeated in each triangle's constants: the triangles'
  constants are a uniform buffer here (the original's is a structured
  buffer), kept within the 16 KiB of uniform range every Vulkan device
  guarantees.
- **Random numbers from the framework's generator** (`sample_random.h`,
  seed 1) instead of `rand()`, whose sequence differs between C
  libraries, so the picture is the same on every platform.

## Reference

`reference/vulkan-radv.png`: 300 frames, culling on, on an AMD Radeon RX
7800 XT (RADV, Mesa 25.3.6), Fedora 43, 2026-11-30. The culling-off mode
(Space) has no argument and no reference.
