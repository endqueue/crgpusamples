# HelloTexture

Microsoft's [`D3D12HelloWorld/HelloTexture`](https://github.com/microsoft/DirectX-Graphics-Samples/tree/68a2b1e97f71642924e74c7757ca21756ad221b5/Samples/Desktop/D3D12HelloWorld/src/HelloTexture)
over Carrottus GPU: the triangle, its pixels sampled from a generated
black and white checkerboard texture.

![The reference capture: a checkered triangle on dark blue](reference/vulkan-radv.png)

## What it shows

A texture uploaded once through a staging buffer laid out as
`crgpu_image_get_buffer_copy_size` says (D3D12's rows are 256-byte
aligned, Vulkan's and Metal's are not), copied with
`crgpu_command_list_copy_buffer_to_image`, moved to a shader-readable
layout, and its view bound through a descriptor set whose layout holds
the original's static sampler as its own: an immutable sampler (card S90),
point filtered and clamped to a transparent black border.

Carrottus calls, beside the framework's and HelloConstBuffers':
`crgpu_image_create`, `crgpu_image_view_create`,
`crgpu_descriptor_set_layout_immutable_samplers_desc` on the layout,
`crgpu_image_get_buffer_copy_size`, `crgpu_command_list_copy_buffer_to_image`,
`crgpu_command_list_image_barrier`.

This sample was the first caller of buffer-to-image copies on Metal, which
were placeholders until it needed them (`../../RUNS.md`).

## Deviations

- **A sampled image and a sampler instead of one combined image sampler**,
  the split idiom DynamicIndexing uses. Combined image samplers work on
  every backend since 2026-10-22, so the sample may go back to the
  original's (`../../SAMPLES_TODO.md`); not a gap any more.

The static sampler and its transparent black border, gaps until card S90
(built 2026-12-19), are the original's now.

## Reference

`reference/vulkan-radv.png`: 300 frames on an AMD Radeon RX 7800 XT
(RADV, Mesa 25.3.6), Fedora 43, 2026-11-30.
