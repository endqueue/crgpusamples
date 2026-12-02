# SoftParticles

A sample of our own (none of Microsoft's reads the depth it tests
against): puffs of smoke rising from vents in a floor, beside a pillar,
each faded where it meets the scene behind it.

![The reference capture: a dusk-blue wall, a grey-green floor and a sandy pillar, with pale round puffs over the floor fading into it where they meet it](reference/vulkan-radv.png)

## What it shows

A read-only depth attachment (card A11), tested against and sampled in
the same pass:

1. The scene (the floor, the wall, the pillar) is drawn and its depth
   written into a `D32_FLOAT` image made with `SAMPLED` as well as
   `DEPTH_STENCIL_ATTACHMENT`.
2. The image moves to `CRGPU_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY`, and
   the puffs' pass begins with a `crgpu_rendering_depth_read_only_desc`
   chained onto its begin desc (the depth loaded and stored, its contents
   kept). Their pipeline tests depth `LESS` and writes none; their
   fragment shader loads the same image at its pixel, through a view in a
   set written with the read-only layout, and fades the puff by its gap to
   the scene behind it.
3. The image moves back to `DEPTH_STENCIL_ATTACHMENT_OPTIMAL` for the next
   frame, the samples' reads ordered before the next writes.

The puffs sit at the depth of the floor under their vents, so the floor
cuts through each one there: below the cut it is hidden (the depth
test), above it the fade takes it in softly instead of the hard line an
ordinary particle shows. No copy of the depth is made.

The scene is in clip space with `w` 1, so a depth is its `z`, and the
fade reads it as it is; a perspective scene would linearise it first.

Carrottus calls, beside the framework's and HelloTexture's: a read-only
depth layout through `crgpu_command_list_image_barrier`, the
`crgpu_rendering_depth_read_only_desc` chained onto
`crgpu_rendering_begin_desc`, a sampled image written with the read-only
layout, an instanced draw (`crgpu_command_list_draw_instanced`) over a
per-instance vertex binding, and alpha blending.

`--hard-particles` draws the puffs without the fade (the depth tested, not
sampled): the feature off, a hard line wherever a puff meets the floor,
which `run_all.sh` doesn't run (it fails against the reference: 8% of the
pixels differ).

The puffs' bases, depths, sizes and timing come from the framework's
generator with a fixed seed, so the picture is the same on every
platform.

## Deviations

None: there is no original.

## Reference

`reference/vulkan-radv.png`: 300 frames (5 s of the rise) on an AMD
Radeon RX 7800 XT (RADV, Mesa 25.3.6), Fedora 43, 2026-11-30.
