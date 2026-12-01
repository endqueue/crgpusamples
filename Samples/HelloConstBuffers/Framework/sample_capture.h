//
// The capture's conversion: a back buffer read back into a buffer, in its
// own format and row pitch, to tightly packed RGBA with alpha 255 (the swap
// chain is opaque, and what shaders leave in alpha differs by backend).
//
// Part of the framework: one source in crgpusamples/Framework/, copied into
// each sample; never edit a copy.
//

#ifndef SAMPLE_CAPTURE_H
#define SAMPLE_CAPTURE_H

#include <crgpu.h>
#include <stdbool.h>
#include <stdint.h>

// Converts `height` rows of `width` texels, `row_pitch` bytes apart, of a
// B8G8R8A8 or R8G8B8A8 format (UNORM or SRGB: the bytes are kept as they
// are) into `out_rgba`, width * height * 4 bytes. False, printed, for any
// other format.
bool sample_capture_to_rgba(const uint8_t *texels, uint64_t row_pitch, uint32_t width, uint32_t height, CRGPU_FORMAT format, uint8_t *out_rgba);

// sample_capture_to_rgba, then sample_png_write to `path`.
bool sample_capture_write_png(const char *path, const uint8_t *texels, uint64_t row_pitch, uint32_t width, uint32_t height, CRGPU_FORMAT format);

#endif
