//
// The capture's PNG writer: see sample_png.h. One source in
// crgpusamples/Framework/, copied into each sample; never edit a copy.
//

#include "sample_png.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// A stored deflate block holds at most this many bytes.
#define STORED_BLOCK_MAX 65535u

uint32_t sample_png_crc32(uint32_t crc, const uint8_t *bytes, uint64_t size) {
	crc = ~crc;
	for (uint64_t i = 0; i < size; ++i) {
		crc ^= bytes[i];
		for (int bit = 0; bit < 8; ++bit)
			crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
	}
	return ~crc;
}

static void put_u32_be(uint8_t *out, uint32_t value) {
	out[0] = (uint8_t) (value >> 24);
	out[1] = (uint8_t) (value >> 16);
	out[2] = (uint8_t) (value >> 8);
	out[3] = (uint8_t) value;
}

// Writes one chunk: its length, type, data and CRC over type and data.
static bool write_chunk(FILE *file, const char type[4], const uint8_t *data, uint32_t size) {
	uint8_t header[8];
	put_u32_be(header, size);
	memcpy(header + 4, type, 4);
	uint32_t crc = sample_png_crc32(0, header + 4, 4);
	crc          = sample_png_crc32(crc, data, size);
	uint8_t trailer[4];
	put_u32_be(trailer, crc);
	return fwrite(header, 1, 8, file) == 8 && (size == 0 || fwrite(data, 1, size, file) == size) && fwrite(trailer, 1, 4, file) == 4;
}

bool sample_png_write(const char *path, const uint8_t *rgba, uint32_t width, uint32_t height) {
	if (width == 0 || height == 0 || width > SAMPLE_PNG_MAX_SIDE || height > SAMPLE_PNG_MAX_SIDE) {
		fprintf(stderr, "%s: a PNG of %ux%u: each side 1 to %u\n", path, width, height, SAMPLE_PNG_MAX_SIDE);
		return false;
	}
	// The filtered rows (a filter byte of 0 before each), in stored blocks,
	// inside a zlib stream: 2 bytes of header, 5 a block, 4 of Adler-32.
	const uint64_t row_bytes   = 1u + (uint64_t) width * 4u;
	const uint64_t raw_size    = row_bytes * height;
	const uint64_t block_count = (raw_size + STORED_BLOCK_MAX - 1u) / STORED_BLOCK_MAX;
	const uint64_t zlib_size   = 2u + raw_size + block_count * 5u + 4u;
	uint8_t *zlib              = (uint8_t *) malloc((size_t) zlib_size);
	if (!zlib) {
		fprintf(stderr, "%s: out of memory for %llu bytes\n", path, (unsigned long long) zlib_size);
		return false;
	}
	uint8_t *out = zlib;
	*out++       = 0x78; // deflate, a 32 KiB window
	*out++       = 0x01; // no dictionary, the fastest level; (0x78 << 8 | 0x01) % 31 == 0
	uint32_t adler_a = 1;
	uint32_t adler_b = 0;
	uint64_t row     = 0;
	uint64_t in_row  = 0; // the next byte of the current filtered row
	uint64_t left    = raw_size;
	while (left > 0) {
		const uint32_t block = left > STORED_BLOCK_MAX ? STORED_BLOCK_MAX : (uint32_t) left;
		left -= block;
		*out++ = left == 0 ? 1 : 0; // BFINAL on the last; BTYPE 00, stored
		*out++ = (uint8_t) block;
		*out++ = (uint8_t) (block >> 8);
		*out++ = (uint8_t) ~block;
		*out++ = (uint8_t) (~block >> 8);
		for (uint32_t i = 0; i < block; ++i) {
			const uint8_t byte = in_row == 0 ? 0 : rgba[row * width * 4u + (in_row - 1u)];
			*out++             = byte;
			adler_a            = (adler_a + byte) % 65521u;
			adler_b            = (adler_b + adler_a) % 65521u;
			if (++in_row == row_bytes) {
				in_row = 0;
				++row;
			}
		}
	}
	put_u32_be(out, (adler_b << 16) | adler_a);

	FILE *file = fopen(path, "wb");
	if (!file) {
		fprintf(stderr, "%s: can't be opened for writing\n", path);
		free(zlib);
		return false;
	}
	static const uint8_t signature[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
	uint8_t ihdr[13];
	put_u32_be(ihdr, width);
	put_u32_be(ihdr + 4, height);
	ihdr[8]  = 8; // bits a channel
	ihdr[9]  = 6; // RGBA
	ihdr[10] = 0; // deflate
	ihdr[11] = 0; // adaptive filtering
	ihdr[12] = 0; // not interlaced
	bool ok = fwrite(signature, 1, 8, file) == 8 && write_chunk(file, "IHDR", ihdr, 13) &&
	          write_chunk(file, "IDAT", zlib, (uint32_t) zlib_size) && write_chunk(file, "IEND", NULL, 0);
	ok = (fclose(file) == 0) && ok;
	free(zlib);
	if (!ok)
		fprintf(stderr, "%s: writing failed\n", path);
	return ok;
}
