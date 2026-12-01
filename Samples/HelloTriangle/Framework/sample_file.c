//
// Files next to the executable: see sample_file.h. One source in
// crgpusamples/Framework/, copied into each sample; never edit a copy.
//

#include "sample_file.h"

#include <SDL3/SDL.h>
#include <stdio.h>

bool sample_file_read(const char *name, void **out_data, uint64_t *out_size) {
	*out_data = NULL;
	*out_size = 0;
	const char *base = SDL_GetBasePath();
	if (!base) {
		fprintf(stderr, "%s: the executable's folder isn't known: %s\n", name, SDL_GetError());
		return false;
	}
	char path[4096];
	const int length = snprintf(path, sizeof(path), "%s%s", base, name);
	if (length < 0 || (size_t) length >= sizeof(path)) {
		fprintf(stderr, "%s: the path is too long\n", name);
		return false;
	}
	SDL_IOStream *stream = SDL_IOFromFile(path, "rb");
	if (!stream) {
		fprintf(stderr, "%s: can't be opened: %s\n", path, SDL_GetError());
		return false;
	}
	const Sint64 size = SDL_GetIOSize(stream);
	if (size < 0 || (Uint64) size > (Uint64) SIZE_MAX - 1u) {
		fprintf(stderr, "%s: its size can't be read: %s\n", path, SDL_GetError());
		SDL_CloseIO(stream);
		return false;
	}
	// One byte more than the file, so an empty file is still a block.
	void *data = SDL_malloc((size_t) size + 1u);
	if (!data) {
		fprintf(stderr, "%s: out of memory for %lld bytes\n", path, (long long) size);
		SDL_CloseIO(stream);
		return false;
	}
	size_t read = 0;
	while (read < (size_t) size) {
		const size_t got = SDL_ReadIO(stream, (Uint8 *) data + read, (size_t) size - read);
		if (got == 0)
			break;
		read += got;
	}
	SDL_CloseIO(stream);
	if (read != (size_t) size) {
		fprintf(stderr, "%s: read %zu of its %lld bytes\n", path, read, (long long) size);
		SDL_free(data);
		return false;
	}
	*out_data = data;
	*out_size = (uint64_t) size;
	return true;
}

void sample_file_free(void *data) { SDL_free(data); }

bool sample_file_range(const char *name, uint64_t file_size, uint64_t offset, uint64_t size, const char *what) {
	if (offset > file_size || size > file_size - offset) {
		fprintf(stderr, "%s: %s (%llu bytes at %llu) runs past the file's %llu bytes\n", name, what, (unsigned long long) size,
		        (unsigned long long) offset, (unsigned long long) file_size);
		return false;
	}
	return true;
}
