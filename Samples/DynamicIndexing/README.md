# DynamicIndexing

Microsoft's [`D3D12DynamicIndexing`](https://github.com/microsoft/DirectX-Graphics-Samples/tree/68a2b1e97f71642924e74c7757ca21756ad221b5/Samples/Desktop/D3D12DynamicIndexing/src) over
Carrottus GPU: a 15 x 8 grid of the "occcity" building mesh, each
building's pixel shader indexing one shared table of textures to pick its
own generated material, blended with the city's diffuse texture. WASD,
the arrow keys and the mouse move the camera.

![The reference capture: rows of textured cities from red in front through yellow and green to violet at the back, on dark blue](reference/vulkan-radv.png)

## What it shows

Bindless descriptor indexing: the materials registered in the device's
table (`crgpu_bindless_register_sampled_image`), the table bound
(`crgpu_command_list_bind_graphics_bindless_resources`, with
`crgpu_device_get_bindless_descriptor_set_layout` in the pipeline's
layout), and each draw's material index pushed as a constant
(`crgpu_command_list_push_graphics_constants`). The diffuse texture is the
original's BC1 image uploaded as `CRGPU_FORMAT_BC1_UNORM` where the
adapter reports `CRGPU_FEATURE_TEXTURE_COMPRESSION_BC`, as the original
uploads it; on an adapter without it, decoded on the CPU into
`R8G8B8A8_UNORM` (`--decode-bc1-on-cpu` takes that path anywhere). The
two differ by the GPU's decoding rounding, at most 2 of 255.

Carrottus calls, beside the framework's and HelloTexture's: the three
above, `crgpu_bindless_unregister_sampled_image`,
`crgpu_command_list_set_index_buffer`, `crgpu_command_list_draw_indexed`,
`crgpu_command_list_bind_graphics_descriptor_sets_dynamic`.

It needs `CRGPU_FEATURE_BINDLESS` (exit 77 without). `CRGPU_EXT_BINDLESS`
is 0 on Metal (a Carrottus gap: argument buffers in a heap), so the sample
doesn't build there.

## Deviations

- **One mip level**: the original's mip chain is not uploaded.
- Per frame in flight, one constant buffer of every building's slice and
  one set naming it, as the original keeps a frame resource a frame. Where
  the original makes a constant buffer view a building, each draw binds
  the frame's set at its building's offset (a
  `CRGPU_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC` binding, card A3).

## Asset

`occcity.bin`, Microsoft's, copied unchanged from the original's folder
at commit `68a2b1e97f71642924e74c7757ca21756ad221b5`, SHA-256
`7e2ef2e708a636b4d46d3bfc8103431a0ee9d3916234a19072af8aaf09a832f2`;
under `../../LICENSE`'s Microsoft notice. Its offsets and sizes are the
original's `occcity.h`; the loader checks each against the file's size
and refuses a short file by name.

## Reference

`reference/vulkan-radv.png` (BC1 on the GPU) and
`vulkan-radv-cpu-decode.png` (`--decode-bc1-on-cpu`): 300 frames on an
AMD Radeon RX 7800 XT (RADV, Mesa 25.3.6), Fedora 43, 2026-11-30.
