# StencilOutline

A sample of our own (Microsoft's set has no stencil sample): three
overlapping shapes, turning, each outlined by the stencil test.

![The reference capture: a teal hexagon, a gold square and a red star, overlapping, each with a pale rim that passes behind the shapes in front of it](reference/vulkan-radv.png)

## What it shows

The stencil test (card A5): a `crgpu_graphics_pipeline_stencil_desc`
chained onto a pipeline's desc, and the reference set per draw with
`crgpu_command_list_set_stencil_reference`.

1. Each shape is drawn with the depth test and stencil `REPLACE`, its
   reference its own number (1, 2, 3), so every pixel's stencil holds the
   number of the shape seen there.
2. Each shape is drawn again, 8% larger, at its own depth (tested
   `LESS_OR_EQUAL`, not written), in the outline colour, with the stencil
   test `NOT_EQUAL` to its number and nothing written: nothing lands on
   its own pixels, its rim is drawn around them, and the depth test keeps
   the rim behind any shape in front of it.

One pipeline a pass and one reference a draw: a pipeline bind leaves the
reference undefined, so each draw sets it after the bind (`crgpu.h`).

Carrottus calls, beside the framework's and HelloTriangle's:
`crgpu_adapter_get_format_capabilities` (the first of
`D32_FLOAT_S8X24_UINT` and `D24_UNORM_S8_UINT` the adapter renders to:
Apple GPUs have no `D24_S8`, and a Vulkan device has at least one of the
two), `crgpu_image_create` and `crgpu_image_view_create` (a depth and
stencil view), `crgpu_command_list_image_barrier`, a pipeline's stencil
state and `crgpu_command_list_set_stencil_reference`.

`--no-stencil` draws the outlines with no stencil test, so each covers
its own shape: the feature off, which `run_all.sh` doesn't run (it fails
against the reference: 13% of the pixels differ).

The masks are one pair for both faces and the reference one for both, as
on every backend (D3D12 has them so); the faces' operations may differ
(not used here: nothing is culled and every shape faces front).

## Deviations

None: there is no original.

## Reference

`reference/vulkan-radv.png`: 300 frames (5 s of the turning) on an AMD
Radeon RX 7800 XT (RADV, Mesa 25.3.6), Fedora 43, 2026-11-30.
