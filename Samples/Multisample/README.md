# Multisample

A sample of our own (Microsoft's set has no MSAA sample): a bed of leaves
and grass, turning and swaying, drawn multisampled and resolved into the
back buffer, the leaves cut out by alpha to coverage.

![The reference capture at 4x: rows of green leaves on a pale blue sky, each with pale slits between its veins and soft cut-out edges, thin blades of grass in front along the bottom](reference/vulkan-radv.png)

## What it shows

Multisampling, resolve and alpha to coverage (card A4):

1. A colour and a depth image of N samples a pixel
   (`crgpu_image_multisample_desc` chained onto the image desc), both
   `CRGPU_IMAGE_USAGE_TRANSIENT_ATTACHMENT`: drawn into, resolved, never
   stored (the colour's store op `DONT_CARE`), so a tile-based GPU keeps
   them in tile memory.
2. One pipeline a count (`crgpu_graphics_pipeline_multisample_desc`: its
   sample count, which is the pass's, and alpha to coverage).
3. The pass resolves its colour into the back buffer at its end
   (`crgpu_rendering_resolve_desc`): no separate resolve call or copy.

Each leaf is one quad its fragment shader cuts out by alpha (a pointed
blade, softly edged, with slits between the veins). Alpha to coverage turns
that alpha into the share of the pixel's samples the fragment covers, so
the cut-out edges are smooth at 2x and up, where a 1x alpha test leaves
stairs. Each blade of grass is a thin solid quad, whose long steep edges
the samples smooth with no alpha at all.

`M` cycles through 1, 2, 4 and 8 samples, each where the back buffer's
format and `D32_FLOAT` both report it
(`crgpu_adapter_get_format_capabilities`: the
`CRGPU_FORMAT_CAPABILITY_SAMPLE_COUNT_*` bits and, for the back buffer,
`CRGPU_FORMAT_CAPABILITY_RESOLVE`); the targets are made again at the new
count. At 1 the pass draws into the back buffer directly, with no resolve.
`--samples N` starts at N (default 4, the reference's). `--samples 1` is
the feature off, which `run_all.sh` doesn't run (it fails against the
reference: 11.3% of the pixels differ, by up to 182 of 255).

Carrottus calls, beside the framework's and HelloTriangle's:
`crgpu_adapter_get_format_capabilities`, `crgpu_image_create` with a
chained `crgpu_image_multisample_desc`, `crgpu_image_view_create`,
`crgpu_command_list_image_barrier`, a pipeline's
`crgpu_graphics_pipeline_multisample_desc`, and a pass's
`crgpu_rendering_resolve_desc`.

The leaves' layout comes from a hash of each one's index, not a random
generator: the same on every run and platform.

## Deviations

None: there is no original.

## Reference

`reference/vulkan-radv.png`: 300 frames (5 s of the turning) at 4x on an
AMD Radeon RX 7800 XT (RADV, Mesa 25.3.6), Fedora 43, 2026-12-01. RADV
reports 2, 4 and 8 for `B8G8R8A8_UNORM` and `D32_FLOAT`; at 2x and 8x the
sample runs as cleanly, those pictures not kept. Which samples alpha to
coverage chooses, and so the dither of the leaves' edges, is the device's:
references from other vendors will differ there.
