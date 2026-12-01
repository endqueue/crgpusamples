# DepthBoundsTest

Microsoft's [`D3D12DepthBoundsTest`](https://github.com/microsoft/DirectX-Graphics-Samples/tree/68a2b1e97f71642924e74c7757ca21756ad221b5/Samples/Desktop/D3D12DepthBoundsTest/src) over
Carrottus GPU: a triangle whose vertices sit at different depths, and an
animated depth bounds window that picks out the band of it whose stored
depth lies inside `[min, max]`.

![The reference capture: the triangle in white, its red tip and green corner outside the bounds window, on cornflower blue](reference/vulkan-radv.png)

## What it shows

The depth bounds test, distinct from the depth test: a fragment is kept
only if the depth already in the attachment at its pixel lies inside the
bounds set by `crgpu_command_list_set_depth_bounds`. A first pass draws
the triangle and writes its depth; a second draws it again in a highlight
colour with the depth test off and the bounds test on
(`depth_bounds_test_enable` in the pipeline), so only the pixels inside
the window are highlighted.

Carrottus calls, beside the framework's and HelloTriangle's:
`crgpu_image_create` and `crgpu_image_view_create` (the depth image),
`crgpu_command_list_image_barrier`, `crgpu_command_list_set_depth_bounds`.

The test is `CRGPU_FEATURE_DEPTH_BOUNDS_TEST`, optional here: Vulkan's
`depthBounds`, D3D12's `DepthBoundsTestSupported`, Metal's
`setDepthTestMinBound:maxBound:` on Apple10 GPUs. On an adapter without
it the sample runs with no bounds window, every pixel highlighted. Metal
has no pipeline switch for it: `crgpu_command_list_set_depth_bounds`
alone turns it on there, and `(0, 1)` off.

## Deviations

- **No depth-only first pass** (a Carrottus gap: no pipeline without a
  fragment stage, `CR_RESULT_GPU_VERTEX_AND_FRAGMENT_SHADER_REQUIRED`,
  and no colour write mask; a draft, `../../SAMPLES_TODO.md`). The
  original's first pass writes depth only, so its bounds window shows the
  background through the triangle; here the first pass draws the
  triangle's own colours and the second highlights over them, so the
  window shows as white over the vertex colours.

## Reference

`reference/vulkan-radv.png`: 300 frames (5 s of the animation) on an AMD
Radeon RX 7800 XT (RADV, Mesa 25.3.6), Fedora 43, 2026-11-30.
