# Bundles

Microsoft's [`D3D12Bundles`](https://github.com/microsoft/DirectX-Graphics-Samples/tree/68a2b1e97f71642924e74c7757ca21756ad221b5/Samples/Desktop/D3D12Bundles/src) over Carrottus GPU: a
10 x 3 grid of the "occcity" building mesh, overlapping as the original's,
each building drawn with its own constants, and the same 30 draws
reaching the GPU two ways. C switches between them; WASD, the arrow keys
and the mouse move the camera.

![The reference capture: the overlapping cities in flat colours from red at the front to violet at the back, on dark blue](reference/vulkan-radv.png)

## What it shows

- **Bundles** (the default): the whole bind-and-draw sequence recorded once
  into a `CRGPU_COMMAND_LIST_TYPE_BUNDLE` list
  (`crgpu_command_list_begin_bundle` with a `crgpu_bundle_inheritance_desc`
  naming the attachment formats, viewport and scissor it will replay
  under), then replayed every frame by one
  `crgpu_command_list_execute_bundle` in a pass begun with
  `will_execute_bundles`. Only the constant buffer's bytes change from
  frame to frame; the commands naming them, offsets included, never do.
- **Direct** (`--direct`, or C): the same sequence recorded into the
  frame's list every frame.

Both draw the same picture. As the original keeps a frame resource a frame
in flight, each with its constant buffers and its own bundle, this keeps a
constant buffer, one descriptor set and a bundle a frame slot, the bundles
recorded again on a resize. Where the original makes a constant buffer
view a building, each building's constants here are a slice of the frame's
buffer, its size rounded up to the adapter's
`uniform_buffer_offset_alignment`, and each draw binds the frame's set at
its slice's offset: a `CRGPU_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC`
binding and `crgpu_command_list_bind_graphics_descriptor_sets_dynamic`
(card A3; Vulkan's dynamic offsets, D3D12's root constant buffer views).

Carrottus calls, beside the framework's and HelloConstBuffers':
`crgpu_command_allocator_create`, `crgpu_command_list_create`,
`crgpu_command_list_begin_bundle`, `crgpu_command_list_end`,
`crgpu_command_list_execute_bundle`, `crgpu_command_list_set_index_buffer`,
`crgpu_command_list_draw_indexed`,
`crgpu_command_list_bind_graphics_descriptor_sets_dynamic`, and a depth
image.

`CRGPU_EXT_BUNDLES` is 1 on Vulkan (secondary command buffers with
`VkCommandBufferInheritanceRenderingInfo`) and D3D12, 0 on Metal, whose
command buffers and encoders are single use, so the sample doesn't build
there (a Carrottus gap: Metal's indirect command buffers could carry it).

## Deviations

- **One pipeline, flat colours, no texture or lighting.** The original
  alternates two pipelines from one draw to the next (its second pixel
  shader tints the buildings green), so its bundle records pipeline
  changes too, and shades the city's texture. Here every building has one
  pipeline and a fixed colour from an HSL ramp in its constant buffer.
  Not a Carrottus gap: the sample is to be brought closer
  (`../../SAMPLES_TODO.md`).

## Asset

`occcity.bin`, Microsoft's, copied unchanged from the original's folder
(`D3D12Bundles/src/`, the same file as D3D12DynamicIndexing's) at
commit `68a2b1e97f71642924e74c7757ca21756ad221b5`, SHA-256
`7e2ef2e708a636b4d46d3bfc8103431a0ee9d3916234a19072af8aaf09a832f2`;
under `../../LICENSE`'s Microsoft notice. Only its mesh is read here; its
offsets are the original's `occcity.h`. The loader checks every offset
and size against the file's and refuses a short file by name.

## Reference

`reference/vulkan-radv.png` (bundles) and `vulkan-radv-direct.png`
(direct, the same picture): 300 frames on an AMD Radeon RX 7800 XT (RADV,
Mesa 25.3.6), Fedora 43, 2026-11-30.
