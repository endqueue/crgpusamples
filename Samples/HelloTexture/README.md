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
layout, and its view and a sampler bound through a descriptor set.

Carrottus calls, beside the framework's and HelloConstBuffers':
`crgpu_image_create`, `crgpu_image_view_create`, `crgpu_sampler_create`,
`crgpu_image_get_buffer_copy_size`, `crgpu_command_list_copy_buffer_to_image`,
`crgpu_command_list_image_barrier`.

This sample was the first caller of buffer-to-image copies on Metal, which
were placeholders until it needed them (`../../RUNS.md`).

## Deviations

- **No static sampler** (a Carrottus gap: immutable samplers, card S7,
  decided, not built). A `crgpu_sampler` is bound like any descriptor:
  the same picture, not the same zero-descriptor cost.
- **A sampled image and a sampler instead of one combined image sampler**,
  the split idiom DynamicIndexing uses. Combined image samplers work on
  every backend since 2026-10-22, so the sample may go back to the
  original's (`../../SAMPLES_TODO.md`); not a gap any more.
- **Clamp to edge instead of clamp to border** with a transparent black
  border (a Carrottus gap: `crgpu_sampler_desc` has no border colour).
  The triangle's coordinates never leave [0, 1], so the picture is the
  same.

## Reference

`reference/vulkan-radv.png`: 300 frames on an AMD Radeon RX 7800 XT
(RADV, Mesa 25.3.6), Fedora 43, 2026-11-30.
