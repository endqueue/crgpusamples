//
// imgcmp: compares two of the samples' captures (Framework/sample_png.c's
// PNGs) within a tolerance.
//
//   imgcmp [--tolerance FILE] [--threshold N] [--share-percent P] [--max N] A.png B.png
//
// A pixel differs when one of its channels differs by more than the
// threshold (default 2 of 255). The comparison fails when the share of
// differing pixels is over the share (default 0.1%), or any channel differs
// by more than the hard maximum (default 48 of 255), or the sizes differ.
// A tolerance file (a sample's reference/tolerance.txt) holds lines
// "threshold N", "share_percent P" and "max N", any of them; '#' starts a
// comment. Options after it override it.
//
// Reads only the subset the framework's writer writes: the signature, IHDR
// (8-bit RGBA, not interlaced), IDAT chunks holding a zlib stream of stored
// deflate blocks, and IEND. Every chunk's length is checked against the
// bytes left and its CRC checked; each block's LEN against its NLEN; the
// zlib header and Adler-32; the image's size, computed in 64 bits, against
// 16384 squared before anything is allocated. Anything else is refused with
// a message.
//
// Exit: 0 within the tolerance, 1 over it (or sizes differ), 2 a bad
// argument or a file refused.
//

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_SIDE 16384u
// The largest PNG of the subset at MAX_SIDE squared, with room for chunk
// overheads.
#define MAX_FILE_BYTES ((uint64_t) MAX_SIDE * MAX_SIDE * 4u + (uint64_t) MAX_SIDE * 2u + (uint64_t) 64u * 1024u * 1024u)

typedef struct image {
	uint32_t width;
	uint32_t height;
	uint8_t *rgba; // width * height * 4
} image;

static uint32_t crc32_update(uint32_t crc, const uint8_t *bytes, uint64_t size) {
	crc = ~crc;
	for (uint64_t i = 0; i < size; ++i) {
		crc ^= bytes[i];
		for (int bit = 0; bit < 8; ++bit)
			crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
	}
	return ~crc;
}

static uint32_t get_u32_be(const uint8_t *p) {
	return ((uint32_t) p[0] << 24) | ((uint32_t) p[1] << 16) | ((uint32_t) p[2] << 8) | (uint32_t) p[3];
}

// The whole file, or NULL with a message.
static uint8_t *read_file(const char *path, uint64_t *out_size) {
	FILE *file = fopen(path, "rb");
	if (!file) {
		fprintf(stderr, "%s: can't be opened\n", path);
		return NULL;
	}
	uint64_t capacity = 1u << 20;
	uint64_t size     = 0;
	uint8_t *data     = (uint8_t *) malloc((size_t) capacity);
	while (data) {
		if (size == capacity) {
			if (capacity >= MAX_FILE_BYTES) {
				fprintf(stderr, "%s: larger than any capture of at most %ux%u\n", path, MAX_SIDE, MAX_SIDE);
				free(data);
				fclose(file);
				return NULL;
			}
			capacity *= 2u;
			uint8_t *grown = (uint8_t *) realloc(data, (size_t) capacity);
			if (!grown) {
				free(data);
				data = NULL;
				break;
			}
			data = grown;
		}
		const size_t got = fread(data + size, 1, (size_t) (capacity - size), file);
		size += got;
		if (got == 0) {
			if (ferror(file)) {
				fprintf(stderr, "%s: a read failed\n", path);
				free(data);
				fclose(file);
				return NULL;
			}
			break;
		}
	}
	fclose(file);
	if (!data) {
		fprintf(stderr, "%s: out of memory\n", path);
		return NULL;
	}
	*out_size = size;
	return data;
}

// Decodes `data` into `out`, or false with a message naming `path`.
static bool decode_png(const char *path, const uint8_t *data, uint64_t size, image *out) {
	static const uint8_t signature[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
	memset(out, 0, sizeof(*out));
	if (size < 8 || memcmp(data, signature, 8) != 0) {
		fprintf(stderr, "%s: not a PNG (no signature)\n", path);
		return false;
	}
	uint64_t pos          = 8;
	bool have_ihdr        = false;
	bool have_iend        = false;
	uint8_t *zlib         = NULL;
	uint64_t zlib_size    = 0;
	uint64_t zlib_capacity = 0;
	while (!have_iend) {
		if (size - pos < 12) {
			fprintf(stderr, "%s: truncated: a chunk's header at byte %llu runs past the file\n", path, (unsigned long long) pos);
			goto fail;
		}
		const uint32_t length = get_u32_be(data + pos);
		const uint8_t *type   = data + pos + 4;
		if ((uint64_t) length > size - pos - 12) {
			fprintf(stderr, "%s: truncated: chunk %.4s at byte %llu says %u bytes, %llu are left\n", path, (const char *) type,
			        (unsigned long long) pos, length, (unsigned long long) (size - pos - 12));
			goto fail;
		}
		const uint8_t *body = data + pos + 8;
		const uint32_t crc  = get_u32_be(body + length);
		if (crc32_update(0, type, (uint64_t) length + 4u) != crc) {
			fprintf(stderr, "%s: chunk %.4s at byte %llu: bad CRC\n", path, (const char *) type, (unsigned long long) pos);
			goto fail;
		}
		if (memcmp(type, "IHDR", 4) == 0) {
			if (have_ihdr || pos != 8 || length != 13) {
				fprintf(stderr, "%s: IHDR not the first chunk, repeated, or not 13 bytes\n", path);
				goto fail;
			}
			out->width  = get_u32_be(body);
			out->height = get_u32_be(body + 4);
			if (body[8] != 8 || body[9] != 6 || body[10] != 0 || body[11] != 0 || body[12] != 0) {
				fprintf(stderr, "%s: not 8-bit RGBA, deflate, adaptive filtering, not interlaced (depth %u, colour type %u, interlace %u)\n",
				        path, body[8], body[9], body[12]);
				goto fail;
			}
			if (out->width == 0 || out->height == 0 || out->width > MAX_SIDE || out->height > MAX_SIDE) {
				fprintf(stderr, "%s: %ux%u: each side 1 to %u\n", path, out->width, out->height, MAX_SIDE);
				goto fail;
			}
			have_ihdr = true;
		} else if (memcmp(type, "IDAT", 4) == 0) {
			if (!have_ihdr) {
				fprintf(stderr, "%s: IDAT before IHDR\n", path);
				goto fail;
			}
			if (zlib_size + length > zlib_capacity) {
				uint64_t capacity = zlib_capacity ? zlib_capacity : 4096u;
				while (capacity < zlib_size + length)
					capacity *= 2u;
				uint8_t *grown = (uint8_t *) realloc(zlib, (size_t) capacity);
				if (!grown) {
					fprintf(stderr, "%s: out of memory\n", path);
					goto fail;
				}
				zlib          = grown;
				zlib_capacity = capacity;
			}
			memcpy(zlib + zlib_size, body, length);
			zlib_size += length;
		} else if (memcmp(type, "IEND", 4) == 0) {
			if (length != 0) {
				fprintf(stderr, "%s: IEND with data\n", path);
				goto fail;
			}
			have_iend = true;
		} else {
			fprintf(stderr, "%s: chunk %.4s isn't one the capture writes\n", path, (const char *) type);
			goto fail;
		}
		pos += (uint64_t) length + 12u;
	}
	if (pos != size) {
		fprintf(stderr, "%s: %llu bytes after IEND\n", path, (unsigned long long) (size - pos));
		goto fail;
	}
	if (!have_ihdr || zlib_size == 0) {
		fprintf(stderr, "%s: no IHDR or no IDAT\n", path);
		goto fail;
	}

	// The zlib stream: a header, stored blocks, Adler-32.
	const uint64_t row_bytes = 1u + (uint64_t) out->width * 4u;
	const uint64_t raw_size  = row_bytes * out->height;
	out->rgba                = (uint8_t *) malloc((size_t) ((uint64_t) out->width * out->height * 4u));
	if (!out->rgba) {
		fprintf(stderr, "%s: out of memory\n", path);
		goto fail;
	}
	if (zlib_size < 6 || (zlib[0] & 0x0Fu) != 8 || (zlib[0] >> 4) > 7 || (((uint32_t) zlib[0] << 8) | zlib[1]) % 31u != 0 || (zlib[1] & 0x20u)) {
		fprintf(stderr, "%s: not a zlib stream of deflate with no dictionary\n", path);
		goto fail;
	}
	uint64_t zpos     = 2;
	uint64_t produced = 0;
	uint32_t adler_a  = 1;
	uint32_t adler_b  = 0;
	bool final        = false;
	while (!final) {
		if (zlib_size - zpos < 5) {
			fprintf(stderr, "%s: truncated: a block's header runs past the stream\n", path);
			goto fail;
		}
		const uint8_t header = zlib[zpos];
		if ((header >> 1) & 3u) {
			fprintf(stderr, "%s: a compressed deflate block (type %u): the capture writes stored blocks only\n", path, (header >> 1) & 3u);
			goto fail;
		}
		final               = header & 1u;
		const uint32_t len  = (uint32_t) zlib[zpos + 1] | ((uint32_t) zlib[zpos + 2] << 8);
		const uint32_t nlen = (uint32_t) zlib[zpos + 3] | ((uint32_t) zlib[zpos + 4] << 8);
		if ((len ^ 0xFFFFu) != nlen) {
			fprintf(stderr, "%s: a stored block's LEN (%u) and NLEN (%u) disagree\n", path, len, nlen);
			goto fail;
		}
		zpos += 5;
		if (len > zlib_size - zpos) {
			fprintf(stderr, "%s: truncated: a %u-byte block runs past the stream\n", path, len);
			goto fail;
		}
		if (len > raw_size - produced) {
			fprintf(stderr, "%s: more image data than %ux%u holds\n", path, out->width, out->height);
			goto fail;
		}
		for (uint32_t i = 0; i < len; ++i) {
			const uint8_t byte  = zlib[zpos + i];
			const uint64_t at   = produced + i;
			const uint64_t row  = at / row_bytes;
			const uint64_t col  = at % row_bytes;
			adler_a             = (adler_a + byte) % 65521u;
			adler_b             = (adler_b + adler_a) % 65521u;
			if (col == 0) {
				if (byte != 0) {
					fprintf(stderr, "%s: row %llu has filter %u: the capture writes filter 0 only\n", path, (unsigned long long) row, byte);
					goto fail;
				}
			} else {
				out->rgba[row * out->width * 4u + (col - 1u)] = byte;
			}
		}
		produced += len;
		zpos += len;
	}
	if (produced != raw_size) {
		fprintf(stderr, "%s: %llu bytes of image data, %ux%u needs %llu\n", path, (unsigned long long) produced, out->width, out->height,
		        (unsigned long long) raw_size);
		goto fail;
	}
	if (zlib_size - zpos != 4 || get_u32_be(zlib + zpos) != ((adler_b << 16) | adler_a)) {
		fprintf(stderr, "%s: the zlib stream's Adler-32 is missing or wrong\n", path);
		goto fail;
	}
	free(zlib);
	return true;

fail:
	free(zlib);
	free(out->rgba);
	out->rgba = NULL;
	return false;
}

static bool load_png(const char *path, image *out) {
	uint64_t size = 0;
	uint8_t *data = read_file(path, &size);
	if (!data)
		return false;
	const bool ok = decode_png(path, data, size, out);
	free(data);
	return ok;
}

static bool parse_unsigned(const char *what, const char *text, unsigned long max, unsigned long *out) {
	errno     = 0;
	char *end = NULL;
	if (!text || text[0] < '0' || text[0] > '9') {
		fprintf(stderr, "%s %s: a whole number from 0 to %lu\n", what, text ? text : "(missing)", max);
		return false;
	}
	const unsigned long value = strtoul(text, &end, 10);
	if (errno != 0 || *end != '\0' || value > max) {
		fprintf(stderr, "%s %s: a whole number from 0 to %lu\n", what, text, max);
		return false;
	}
	*out = value;
	return true;
}

static bool parse_percent(const char *what, const char *text, double *out) {
	errno     = 0;
	char *end = NULL;
	if (!text || ((text[0] < '0' || text[0] > '9') && text[0] != '.')) {
		fprintf(stderr, "%s %s: a percentage from 0 to 100\n", what, text ? text : "(missing)");
		return false;
	}
	const double value = strtod(text, &end);
	if (errno != 0 || *end != '\0' || !(value >= 0.0 && value <= 100.0)) {
		fprintf(stderr, "%s %s: a percentage from 0 to 100\n", what, text);
		return false;
	}
	*out = value;
	return true;
}

typedef struct tolerance {
	unsigned long threshold;
	double share_percent;
	unsigned long max;
} tolerance;

static bool read_tolerance(const char *path, tolerance *t) {
	FILE *file = fopen(path, "r");
	if (!file) {
		fprintf(stderr, "%s: can't be opened\n", path);
		return false;
	}
	char line[256];
	unsigned number = 0;
	bool ok         = true;
	while (ok && fgets(line, sizeof(line), file)) {
		++number;
		char *hash = strchr(line, '#');
		if (hash)
			*hash = '\0';
		char key[64];
		char value[64];
		char extra[2];
		const int fields = sscanf(line, "%63s %63s %1s", key, value, extra);
		if (fields <= 0)
			continue;
		if (fields != 2) {
			fprintf(stderr, "%s:%u: \"key value\"\n", path, number);
			ok = false;
		} else if (strcmp(key, "threshold") == 0) {
			ok = parse_unsigned("threshold", value, 255, &t->threshold);
		} else if (strcmp(key, "share_percent") == 0) {
			ok = parse_percent("share_percent", value, &t->share_percent);
		} else if (strcmp(key, "max") == 0) {
			ok = parse_unsigned("max", value, 255, &t->max);
		} else {
			fprintf(stderr, "%s:%u: %s: threshold, share_percent or max\n", path, number, key);
			ok = false;
		}
	}
	fclose(file);
	return ok;
}

int main(int argc, char **argv) {
	tolerance t           = {2, 0.1, 48};
	const char *paths[2]  = {NULL, NULL};
	int path_count        = 0;
	for (int i = 1; i < argc; ++i) {
		const char *value = i + 1 < argc ? argv[i + 1] : NULL;
		if (strcmp(argv[i], "--tolerance") == 0) {
			if (!value || !read_tolerance(value, &t))
				return 2;
			++i;
		} else if (strcmp(argv[i], "--threshold") == 0) {
			if (!parse_unsigned(argv[i], value, 255, &t.threshold))
				return 2;
			++i;
		} else if (strcmp(argv[i], "--share-percent") == 0) {
			if (!parse_percent(argv[i], value, &t.share_percent))
				return 2;
			++i;
		} else if (strcmp(argv[i], "--max") == 0) {
			if (!parse_unsigned(argv[i], value, 255, &t.max))
				return 2;
			++i;
		} else if (argv[i][0] == '-' && argv[i][1] == '-') {
			fprintf(stderr, "%s: not an option\n", argv[i]);
			return 2;
		} else if (path_count < 2) {
			paths[path_count++] = argv[i];
		} else {
			fprintf(stderr, "usage: imgcmp [--tolerance FILE] [--threshold N] [--share-percent P] [--max N] A.png B.png\n");
			return 2;
		}
	}
	if (path_count != 2) {
		fprintf(stderr, "usage: imgcmp [--tolerance FILE] [--threshold N] [--share-percent P] [--max N] A.png B.png\n");
		return 2;
	}
	image a;
	image b;
	if (!load_png(paths[0], &a))
		return 2;
	if (!load_png(paths[1], &b)) {
		free(a.rgba);
		return 2;
	}
	int exit_code = 0;
	if (a.width != b.width || a.height != b.height) {
		printf("sizes differ: %ux%u and %ux%u: FAIL\n", a.width, a.height, b.width, b.height);
		exit_code = 1;
	} else {
		const uint64_t total = (uint64_t) a.width * a.height;
		uint64_t differing   = 0;
		unsigned largest     = 0;
		for (uint64_t p = 0; p < total; ++p) {
			unsigned pixel_largest = 0;
			for (int c = 0; c < 4; ++c) {
				const int d        = (int) a.rgba[p * 4u + (uint64_t) c] - (int) b.rgba[p * 4u + (uint64_t) c];
				const unsigned ad  = (unsigned) (d < 0 ? -d : d);
				if (ad > pixel_largest)
					pixel_largest = ad;
			}
			if (pixel_largest > t.threshold)
				++differing;
			if (pixel_largest > largest)
				largest = pixel_largest;
		}
		const double share   = 100.0 * (double) differing / (double) total;
		const bool over_share = share > t.share_percent;
		const bool over_max   = largest > t.max;
		exit_code             = (over_share || over_max) ? 1 : 0;
		printf("%llu of %llu pixels differ by more than %lu (%.4f%%, allowed %.4f%%); largest difference %u (allowed %lu): %s\n",
		       (unsigned long long) differing, (unsigned long long) total, t.threshold, share, t.share_percent, largest, t.max,
		       exit_code ? "FAIL" : "pass");
	}
	free(a.rgba);
	free(b.rgba);
	return exit_code;
}
