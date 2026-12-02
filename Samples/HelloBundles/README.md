# HelloBundles

Microsoft's [`D3D12HelloWorld/HelloBundles`](https://github.com/microsoft/DirectX-Graphics-Samples/tree/68a2b1e97f71642924e74c7757ca21756ad221b5/Samples/Desktop/D3D12HelloWorld/src/HelloBundles)
over Carrottus GPU: HelloTriangle's triangle, its draw recorded once into
a bundle and replayed every frame. Vulkan and D3D12 only:
`CRGPU_EXT_BUNDLES` is 0 on Metal, which has nothing to record once and
replay.

![The reference capture: the triangle, red at the apex, green at the bottom right, blue at the bottom left, on dark blue](reference/vulkan-radv.png)

## What it shows

The smallest bundle. A command list of an allocator of
`CRGPU_COMMAND_LIST_TYPE_BUNDLE`, begun with
`crgpu_command_list_begin_bundle`, holds the pipeline bind, the vertex
buffer and the draw; each frame's pass (begun with
`will_execute_bundles`) sets the viewport and scissor and calls
`crgpu_command_list_execute_bundle`. One bundle serves every frame in
flight, as the original's one bundle does: executing it changes nothing in
it (Vulkan records it with `SIMULTANEOUS_USE`).

Carrottus calls, beside HelloTriangle's: `crgpu_command_allocator_create`
(of type BUNDLE), `crgpu_command_list_create`,
`crgpu_command_list_begin_bundle` with a `crgpu_bundle_inheritance_desc`,
`crgpu_command_list_end`, `crgpu_command_allocator_reset`,
`crgpu_command_list_execute_bundle`. Microsoft's larger
[Bundles](../Bundles) sample is the same feature over a city of buildings.

## Running

```
HelloBundles [--device N] [--frames N] [--capture PATH] [--frames-in-flight N] [--window WxH]
```

## Deviations

By Carrottus GPU's bundle rules (`crgpu.h`, `CRGPU_EXT_BUNDLES`), none a
gap in what is drawn:

- A bundle is recorded for one viewport and scissor, named in its
  inheritance desc and set by the frame's list before executing it, since a
  Vulkan secondary command buffer inherits neither. So the bundle is
  recorded again when the window is resized (nothing in flight then); the
  original's inherits them from the list and is recorded once.
- The bundle binds the pipeline itself; the original's takes it as the
  initial state given to `CreateCommandList`.

## Reference

`reference/vulkan-radv.png`: 300 frames on an AMD Radeon RX 7800 XT
(RADV, Mesa 25.3.6), Fedora 43, 2026-12-01: byte for byte HelloTriangle's.
`../../run_all.sh` compares each capture with it.
