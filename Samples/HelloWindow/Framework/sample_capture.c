//
// The capture's conversion: see sample_capture.h. One source in
// crgpusamples/Framework/, copied into each sample; never edit a copy.
//

#include "sample_capture.h"

#include <stdio.h>
#include <stdlib.h>

#include "sample_png.h"

bool sample_capture_to_rgba(const uint8_t *texels, uint64_t row_pitch, uint32_t width, uint32_t height, CRGPU_FORMAT format, uint8_t *out_rgba) {
	bool bgra = false;
	switch (format) {
	case CRGPU_FORMAT_B8G8R8A8_UNORM:
	case CRGPU_FORMAT_B8G8R8A8_UNORM_SRGB:
		bgra = true;
		break;
	case CRGPU_FORMAT_R8G8B8A8_UNORM:
	case CRGPU_FORMAT_R8G8B8A8_UNORM_SRGB:
		bgra = false;
		break;
	default:
		fprintf(stderr, "capture: the back buffer's format (%u) isn't one the capture reads\n", (unsigned) format);
		return false;
	}
	if (row_pitch < (uint64_t) width * 4u) {
		fprintf(stderr, "capture: a row pitch of %llu bytes for %u texels\n", (unsigned long long) row_pitch, width);
		return false;
	}
	for (uint32_t y = 0; y < height; ++y) {
		const uint8_t *in = texels + (uint64_t) y * row_pitch;
		uint8_t *out      = out_rgba + (uint64_t) y * width * 4u;
		for (uint32_t x = 0; x < width; ++x, in += 4, out += 4) {
			out[0] = bgra ? in[2] : in[0];
			out[1] = in[1];
			out[2] = bgra ? in[0] : in[2];
			out[3] = 255;
		}
	}
	return true;
}

bool sample_capture_write_png(const char *path, const uint8_t *texels, uint64_t row_pitch, uint32_t width, uint32_t height, CRGPU_FORMAT format) {
	if (width == 0 || height == 0 || width > SAMPLE_PNG_MAX_SIDE || height > SAMPLE_PNG_MAX_SIDE) {
		fprintf(stderr, "%s: a capture of %ux%u: each side 1 to %u\n", path, width, height, SAMPLE_PNG_MAX_SIDE);
		return false;
	}
	uint8_t *rgba = (uint8_t *) malloc((size_t) width * height * 4u);
	if (!rgba) {
		fprintf(stderr, "%s: out of memory\n", path);
		return false;
	}
	const bool ok = sample_capture_to_rgba(texels, row_pitch, width, height, format, rgba) && sample_png_write(path, rgba, width, height);
	free(rgba);
	return ok;
}
