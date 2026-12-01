//
// The capture's PNG writer: 8-bit RGBA, not interlaced, its image data in
// stored (uncompressed) deflate blocks, so it needs no library. Tools/imgcmp
// reads exactly this subset.
//
// Part of the framework: one source in crgpusamples/Framework/, copied into
// each sample; never edit a copy.
//

#ifndef SAMPLE_PNG_H
#define SAMPLE_PNG_H

#include <stdbool.h>
#include <stdint.h>

// The largest side the writer takes.
#define SAMPLE_PNG_MAX_SIDE 16384u

// Writes `width` by `height` RGBA pixels, rows top to bottom and tightly
// packed, to `path`. False, printed with the path, on failure.
bool sample_png_write(const char *path, const uint8_t *rgba, uint32_t width, uint32_t height);

// The CRC-32 PNG's chunks carry (ISO 3309, as zlib's crc32), over `size`
// bytes, continuing from `crc` (0 to start).
uint32_t sample_png_crc32(uint32_t crc, const uint8_t *bytes, uint64_t size);

#endif
