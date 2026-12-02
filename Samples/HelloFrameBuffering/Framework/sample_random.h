//
// A small portable random number generator for the samples: PCG32
// (O'Neill's pcg32_random_r, XSH RR), the same numbers on every platform
// and compiler for the same seed, where glibc's and MSVC's rand() differ.
// A capture's picture may depend on it, so samples seed it with a fixed
// value.
//
// Part of the framework: one source in crgpusamples/Framework/, copied into
// each sample; never edit a copy.
//

#ifndef SAMPLE_RANDOM_H
#define SAMPLE_RANDOM_H

#include <stdint.h>

typedef struct sample_random {
	uint64_t state;
	uint64_t increment; // odd
} sample_random;

// The next 32 random bits.
static inline uint32_t sample_random_next(sample_random *random) {
	const uint64_t old     = random->state;
	random->state          = old * 6364136223846793005ull + random->increment;
	const uint32_t shifted = (uint32_t) (((old >> 18u) ^ old) >> 27u);
	const uint32_t rotate  = (uint32_t) (old >> 59u);
	return (shifted >> rotate) | (shifted << ((0u - rotate) & 31u));
}

// A generator from a seed and a stream number (pcg32_srandom_r).
static inline sample_random sample_random_make(uint64_t seed, uint64_t stream) {
	sample_random random = {0u, (stream << 1u) | 1u};
	sample_random_next(&random);
	random.state += seed;
	sample_random_next(&random);
	return random;
}

// A float in [0, 1): the top 24 bits.
static inline float sample_random_float(sample_random *random) {
	return (float) (sample_random_next(random) >> 8) * (1.0f / 16777216.0f);
}

#endif
