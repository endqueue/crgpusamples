# SmallResources

Microsoft's [`D3D12SmallResources`](https://github.com/microsoft/DirectX-Graphics-Samples/tree/68a2b1e97f71642924e74c7757ca21756ad221b5/Samples/Desktop/D3D12SmallResources/src) over
Carrottus GPU: an 11 x 7 grid of small (32 x 32) checkerboard textures,
each on its own quad, made either placed, one after another in a single
heap, or committed, one device allocation each. Space switches between
them, and the title says which, and how much heap the placed ones take.

![The reference capture: the grid of coloured checkerboards on dark blue, its top and bottom rows at the window's edges](reference/vulkan-radv.png)

At 1280x720 the original's grid is taller than the window (its rows are
sized by the aspect), as here; Microsoft's screenshot is of a 4:3 window.

## What it shows

Heaps and the resources placed in them: `crgpu_heap_create`,
`crgpu_heap_get_buffer_placement_requirements`,
`crgpu_heap_get_image_placement_requirements`,
`crgpu_buffer_create_placed`, `crgpu_image_create_placed`; beside
HelloTexture's calls and `crgpu_command_list_copy_buffer`.

## Deviations

- **Buffers are placed too:** the vertex buffer in a heap of device
  memory, and the staging buffer that fills it and the textures in a heap
  of upload memory where the device reports
  `CRGPU_FEATURE_MAPPABLE_HEAPS` (not a Mac without Apple silicon, where
  it falls back to `crgpu_buffer_create`). The original has no buffer
  heaps.
- **No memory figure** (a Carrottus gap: no memory budget query,
  `QueryVideoMemoryInfo`, `VK_EXT_memory_budget`,
  `MTLDevice.currentAllocatedSize`; a draft, `../../SAMPLES_TODO.md`).
  The title shows the heap's size, so the committed mode can't say what it
  costs.
- **No small-resource packing on D3D12 yet** (a Carrottus gap: its D3D12
  backend places every texture at 64 KiB, not
  `D3D12_SMALL_RESOURCE_PLACEMENT_ALIGNMENT`'s 4 KiB, which is the
  original's point; `carrottus/CLAUDE.md`). On Vulkan and Metal the
  textures pack at the driver's alignment.
- One upload on the graphics queue, not a copy queue, from one staging
  buffer for every texture; a dynamic sampler and split image and sampler
  descriptors, as HelloTexture; a descriptor set a texture for the
  original's table slot a texture.
- **Random colours from the framework's generator** (`sample_random.h`,
  seeded with the original's 100) instead of `rand()`.

## Reference

`reference/vulkan-radv.png`: 300 frames, placed, on an AMD Radeon RX 7800
XT (RADV, Mesa 25.3.6), Fedora 43, 2026-11-30. The committed mode (Space) has
no argument and no reference.
