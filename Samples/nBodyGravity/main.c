//
// Carrottus GPU port of D3D12nBodyGravity from Microsoft's
// DirectX-Graphics-Samples, over the samples' framework (Framework/: the
// window, the device, the swap chain, frames in flight) - see
// ../../README.md.
//
// What it shows: asynchronous compute. An n-body gravity simulation of
// 10,000 particles runs on a compute queue (CRGPU_COMMAND_LIST_TYPE_COMPUTE)
// beside the direct queue that draws them, the two kept apart by
// synchronization across queues:
//
// - Interactive (the original's form): a thread of the sample's own records
//   and submits simulation steps on the compute queue as fast as the GPU
//   takes them, each into the particle buffer the frames aren't reading.
//   Before it writes a buffer it waits on the CPU for the frames that read
//   it (the frames' fence, sample_frame_fence()); each frame draws the
//   buffer the last finished step wrote. The original makes the GPU wait
//   (ID3D12CommandQueue::Wait on a fence); here the waits are on the CPU, as
//   the original's own compute thread already waits for each step. (Since
//   card S11 f a Carrottus GPU queue waits on fence values too, as below; the
//   interactive form keeps its CPU waits.)
// - Under --frames or --capture: exactly one step a frame, so the picture is
//   the same every run. Each step is submitted to the compute queue waiting
//   on the frames' fence at the last frame's value (the frame read the
//   buffer the step now writes), and signals a fence of its own the frame
//   waits on before it draws.
//   --async keeps the interactive form under --frames, to run it under the
//   layers; its picture isn't deterministic.
//
// Deviations (see ./README.md):
// - Each particle is a quad of two triangles, six vertices an instance, the
//   particle buffer bound as a per-instance vertex buffer. The original
//   draws a point a particle, made into a quad by a geometry shader, which
//   Metal has none of (CRGPU_EXT_GEOMETRY_SHADER is 0 there).
// - The particle buffers are byte-address storage buffers (a storage
//   buffer's raw view on D3D12), padded with zeroed particles to a whole
//   number of the shader's tiles: the original reads past its structured
//   buffers' end, which only D3D12 defines (as 0).
// - The particles' colour is a constant in the vertex shader, not a vertex
//   buffer of one colour repeated.
// - Random numbers from the framework's generator (sample_random.h), seeded
//   0 for each half as the original calls srand(0) for each, so both halves
//   have the same shape.
// - One simulation thread, as the original's ThreadCount of 1.
//

#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sample_camera.h"
#include "sample_framework.h"
#include "sample_random.h"

#include "nbody_comp.shader.h"
#include "particle_frag.shader.h"
#include "particle_vert.shader.h"

// Must match BLOCK_SIZE in shaders/nbody_comp.slang.
#define BLOCK_SIZE 128
#define PARTICLE_COUNT 10000
#define TILE_COUNT ((PARTICLE_COUNT + BLOCK_SIZE - 1) / BLOCK_SIZE)
// Both buffers hold the particles and zeroed ones after them, up to a whole
// number of tiles, which the shader reads.
#define PADDED_PARTICLE_COUNT (TILE_COUNT * BLOCK_SIZE)
#define PARTICLE_SPREAD 400.0f

// How long a wait of the simulation thread lasts before it looks whether
// it is told to stop.
#define WAIT_SLICE_NS 100000000ull

typedef struct Particle {
	float position[4];
	float velocity[4];
} Particle;

// Matches shaders/nbody_comp.slang's Constants.
typedef struct ComputeConstants {
	uint32_t param[4];
	float paramf[4];
} ComputeConstants;

// Matches shaders/particle_vert.slang's Constants.
typedef struct DrawConstants {
	float view_projection[16];
	float camera_right[4];
	float camera_up[4];
} DrawConstants;

typedef struct NBody {
	bool async_requested; // --async
	bool no_simulation;   // --no-simulation
	bool async;           // the simulation thread runs
	sample_camera camera;
	crgpu_command_queue compute_queue;

	crgpu_buffer particles[2];
	crgpu_buffer compute_constants;
	sample_per_frame_buffer draw_constants;

	crgpu_descriptor_set_layout compute_set_layout;
	crgpu_descriptor_pool compute_pool;
	// compute_sets[i] reads particles[i] and writes particles[1 - i].
	crgpu_descriptor_set compute_sets[2];
	crgpu_shader_module compute_module;
	crgpu_compute_pipeline compute_pipeline;

	crgpu_descriptor_set_layout draw_set_layout;
	crgpu_descriptor_pool draw_pool;
	crgpu_descriptor_set draw_sets[SAMPLE_MAX_FRAMES_IN_FLIGHT];
	crgpu_shader_module vertex_module;
	crgpu_shader_module fragment_module;
	crgpu_graphics_pipeline draw_pipeline;

	// One step a frame: a compute list a frame slot, and the fence values
	// that order a step and a frame (card S11 f).
	crgpu_command_allocator step_allocators[SAMPLE_MAX_FRAMES_IN_FLIGHT];
	crgpu_command_list step_lists[SAMPLE_MAX_FRAMES_IN_FLIGHT];
	crgpu_fence step_fence;     // signalled by each step to step_value
	uint64_t step_value;        // the value the last step signals
	uint64_t last_frame_value;  // the frames' fence value the last frame signals; 0 before any
	uint32_t source;            // the buffer the next step reads; the frame draws the other

	// The simulation thread's: its list, its fence, and what it shares with
	// the frames under `lock`.
	crgpu_command_allocator thread_allocator;
	crgpu_command_list thread_list;
	crgpu_fence thread_fence;
	uint64_t thread_fence_value;
	crgpu_fence frame_fence;
	crgpu_device device;
	sample_thread *thread;
	sample_mutex *lock;
	sample_atomic_int stop;
	sample_atomic_int failed;
	uint32_t latest;               // under lock: the buffer the last finished step wrote
	uint64_t last_read[2];         // under lock: the fence value of the last frame drawing each buffer
	uint64_t steps;                // under lock
} NBody;

static float random_percent(sample_random *random) {
	// The original's (rand() % 10000 - 5000) / 5000.
	return (float) ((int) (sample_random_next(random) % 10000u) - 5000) / 5000.0f;
}

// The original's LoadParticles, seeded 0 each call as it calls srand(0).
static void load_particles(Particle *particles, const float center[3], const float velocity[4], float spread, uint32_t count) {
	sample_random random = sample_random_make(0, 0);
	for (uint32_t i = 0; i < count; i++) {
		float delta[3] = {spread, spread, spread};
		while (delta[0] * delta[0] + delta[1] * delta[1] + delta[2] * delta[2] > spread * spread) {
			delta[0] = random_percent(&random) * spread;
			delta[1] = random_percent(&random) * spread;
			delta[2] = random_percent(&random) * spread;
		}
		particles[i].position[0] = center[0] + delta[0];
		particles[i].position[1] = center[1] + delta[1];
		particles[i].position[2] = center[2] + delta[2];
		particles[i].position[3] = 10000.0f * 10000.0f;
		memcpy(particles[i].velocity, velocity, sizeof(particles[i].velocity));
	}
}

static bool nbody_parse_argument(void *user, int argc, char **argv, int *i) {
	(void) argc;
	NBody *s = (NBody *) user;
	if (strcmp(argv[*i], "--async") == 0) {
		s->async_requested = true;
		return true;
	}
	if (strcmp(argv[*i], "--no-simulation") == 0) {
		s->no_simulation = true;
		return true;
	}
	return false;
}

// Both particle buffers, filled with the same particles, as the original's.
static bool create_particles(sample_app *app, NBody *s) {
	const crgpu_device device = sample_device(app);
	const uint64_t size       = (uint64_t) PADDED_PARTICLE_COUNT * sizeof(Particle);
	Particle *data            = (Particle *) calloc(PADDED_PARTICLE_COUNT, sizeof(Particle));
	if (!data) {
		fprintf(stderr, "out of memory for the particles\n");
		return false;
	}
	const float center_spread  = PARTICLE_SPREAD * 0.5f;
	const float right[3]       = {center_spread, 0.0f, 0.0f};
	const float left[3]        = {-center_spread, 0.0f, 0.0f};
	const float right_speed[4] = {0.0f, 0.0f, -20.0f, 1.0f / 100000000.0f};
	const float left_speed[4]  = {0.0f, 0.0f, 20.0f, 1.0f / 100000000.0f};
	load_particles(&data[0], right, right_speed, PARTICLE_SPREAD, PARTICLE_COUNT / 2);
	load_particles(&data[PARTICLE_COUNT / 2], left, left_speed, PARTICLE_SPREAD, PARTICLE_COUNT / 2);

	const crgpu_buffer_desc staging_desc = {
	    .base        = {CR_STRUCT_TYPE_GPU_BUFFER_DESC, NULL},
	    .usage       = CRGPU_BUFFER_USAGE_TRANSFER_SRC,
	    .memory_kind = CRGPU_MEMORY_KIND_UPLOAD,
	    .size        = size,
	    .debug_name  = "particles staging",
	};
	crgpu_buffer staging = NULL;
	void *mapped         = NULL;
	CR_RESULT result     = crgpu_buffer_create(device, &staging_desc, &staging);
	if ((result == CR_SUCCESS))
		result = crgpu_buffer_map(staging, 0, 0, &mapped);
	if ((result == CR_SUCCESS)) {
		memcpy(mapped, data, (size_t) size);
		result = crgpu_buffer_flush(staging, 0, 0);
		crgpu_buffer_unmap(staging);
	}
	free(data);
	static const char *const names[2] = {"particles 0", "particles 1"};
	// Filled and drawn on the direct queue, stepped on the compute queue:
	// shared between the two kinds (card S94). Where the adapter's direct
	// and compute queues are one family, this costs nothing.
	const crgpu_resource_queue_kinds_desc shared = {
	    .base  = {CR_STRUCT_TYPE_GPU_RESOURCE_QUEUE_KINDS_DESC, NULL},
	    .kinds = CRGPU_QUEUE_KIND_DIRECT | CRGPU_QUEUE_KIND_COMPUTE,
	};
	for (uint32_t i = 0; i < 2 && (result == CR_SUCCESS); ++i) {
		const crgpu_buffer_desc desc = {
		    .base        = {CR_STRUCT_TYPE_GPU_BUFFER_DESC, &shared.base},
		    .usage       = CRGPU_BUFFER_USAGE_STORAGE | CRGPU_BUFFER_USAGE_VERTEX | CRGPU_BUFFER_USAGE_TRANSFER_DST,
		    .memory_kind = CRGPU_MEMORY_KIND_DEVICE,
		    .size        = size,
		    .debug_name  = names[i],
		};
		result = crgpu_buffer_create(device, &desc, &s->particles[i]);
	}
	crgpu_command_list cmd = NULL;
	if (CR_FAILED(result) || !sample_one_time_begin(app, &cmd)) {
		if (CR_FAILED(result))
			fprintf(stderr, "the particle buffers: %s\n", cr_result_str(result));
		crgpu_buffer_destroy(staging);
		return false;
	}
	for (uint32_t i = 0; i < 2; ++i) {
		const crgpu_buffer_barrier to_copy = {
		    .base         = {CR_STRUCT_TYPE_GPU_BUFFER_BARRIER, NULL},
		    .buffer       = s->particles[i],
		    .state_before = CRGPU_RESOURCE_STATE_COMMON,
		    .state_after  = CRGPU_RESOURCE_STATE_COPY_DEST,
		};
		crgpu_command_list_pipeline_barrier(cmd, &to_copy, 1, NULL, 0);
		crgpu_command_list_copy_buffer(cmd, staging, s->particles[i], 0, 0, size);
	}
	const bool submitted = sample_one_time_submit(app, cmd);
	crgpu_buffer_destroy(staging);
	return submitted;
}

static bool create_compute(sample_app *app, NBody *s) {
	const crgpu_device device = sample_device(app);
	const uint64_t size       = (uint64_t) PADDED_PARTICLE_COUNT * sizeof(Particle);

	// The step's constants, the original's: the particles and tiles, a step
	// of 0.1 and no damping. Written once.
	const ComputeConstants constants = {
	    .param  = {PARTICLE_COUNT, TILE_COUNT, 0, 0},
	    .paramf = {0.1f, 1.0f, 0.0f, 0.0f},
	};
	const crgpu_buffer_desc constants_desc = {
	    .base        = {CR_STRUCT_TYPE_GPU_BUFFER_DESC, NULL},
	    .usage       = CRGPU_BUFFER_USAGE_UNIFORM,
	    .memory_kind = CRGPU_MEMORY_KIND_UPLOAD,
	    .size        = sizeof(constants),
	    .debug_name  = "simulation constants",
	};
	void *mapped     = NULL;
	CR_RESULT result = crgpu_buffer_create(device, &constants_desc, &s->compute_constants);
	if ((result == CR_SUCCESS))
		result = crgpu_buffer_map(s->compute_constants, 0, 0, &mapped);
	if ((result == CR_SUCCESS)) {
		memcpy(mapped, &constants, sizeof(constants));
		result = crgpu_buffer_flush(s->compute_constants, 0, 0);
		crgpu_buffer_unmap(s->compute_constants);
	}
	if (CR_FAILED(result)) {
		fprintf(stderr, "the simulation constants: %s\n", cr_result_str(result));
		return false;
	}

	// The constants (0), the particles read (1) and written (2).
	const crgpu_descriptor_set_layout_desc layout_desc = {
	    .base = {CR_STRUCT_TYPE_GPU_DESCRIPTOR_SET_LAYOUT_DESC, NULL},
	    .bindings =
	        {
	            {.binding = 0, .descriptor_type = CRGPU_DESCRIPTOR_TYPE_UNIFORM_BUFFER, .count = 1, .stage_flags = CRGPU_SHADER_STAGE_COMPUTE},
	            {.binding = 1, .descriptor_type = CRGPU_DESCRIPTOR_TYPE_STORAGE_BUFFER, .count = 1, .stage_flags = CRGPU_SHADER_STAGE_COMPUTE},
	            {.binding = 2, .descriptor_type = CRGPU_DESCRIPTOR_TYPE_STORAGE_BUFFER, .count = 1, .stage_flags = CRGPU_SHADER_STAGE_COMPUTE},
	        },
	    .binding_count = 3,
	};
	result = crgpu_descriptor_set_layout_create(device, &layout_desc, &s->compute_set_layout);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_descriptor_set_layout_create (simulation): %s\n", cr_result_str(result));
		return false;
	}
	const crgpu_descriptor_pool_desc pool_desc = {
	    .base     = {CR_STRUCT_TYPE_GPU_DESCRIPTOR_POOL_DESC, NULL},
	    .max_sets = 2,
	    .pool_sizes =
	        {
	            {.descriptor_type = CRGPU_DESCRIPTOR_TYPE_UNIFORM_BUFFER, .count = 2},
	            {.descriptor_type = CRGPU_DESCRIPTOR_TYPE_STORAGE_BUFFER, .count = 4},
	        },
	    .pool_size_count = 2,
	};
	result = crgpu_descriptor_pool_create(device, &pool_desc, &s->compute_pool);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_descriptor_pool_create (simulation): %s\n", cr_result_str(result));
		return false;
	}
	for (uint32_t i = 0; i < 2; ++i) {
		const crgpu_descriptor_set_desc set_desc = {
		    .base        = {CR_STRUCT_TYPE_GPU_DESCRIPTOR_SET_DESC, NULL},
		    .pool        = s->compute_pool,
		    .set_layouts = {s->compute_set_layout},
		    .set_count   = 1,
		};
		result = crgpu_descriptor_set_create(device, &set_desc, &s->compute_sets[i]);
		if (CR_FAILED(result)) {
			fprintf(stderr, "crgpu_descriptor_set_create (simulation): %s\n", cr_result_str(result));
			return false;
		}
		const crgpu_descriptor_buffer_info constants_info = {.buffer = s->compute_constants, .offset = 0, .range = sizeof(constants)};
		const crgpu_descriptor_buffer_info old_info       = {.buffer = s->particles[i], .offset = 0, .range = size};
		const crgpu_descriptor_buffer_info new_info       = {.buffer = s->particles[1 - i], .offset = 0, .range = size};
		const crgpu_write_descriptor_set writes[3]        = {
            {.base             = {CR_STRUCT_TYPE_GPU_WRITE_DESCRIPTOR_SET, NULL},
             .dst_set          = s->compute_sets[i],
             .dst_binding      = 0,
             .descriptor_count = 1,
             .descriptor_type  = CRGPU_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
             .buffer_info      = &constants_info},
            {.base             = {CR_STRUCT_TYPE_GPU_WRITE_DESCRIPTOR_SET, NULL},
             .dst_set          = s->compute_sets[i],
             .dst_binding      = 1,
             .descriptor_count = 1,
             .descriptor_type  = CRGPU_DESCRIPTOR_TYPE_STORAGE_BUFFER,
             .buffer_info      = &old_info},
            {.base             = {CR_STRUCT_TYPE_GPU_WRITE_DESCRIPTOR_SET, NULL},
             .dst_set          = s->compute_sets[i],
             .dst_binding      = 2,
             .descriptor_count = 1,
             .descriptor_type  = CRGPU_DESCRIPTOR_TYPE_STORAGE_BUFFER,
             .buffer_info      = &new_info},
        };
		crgpu_device_update_descriptor_sets(device, writes, 3);
	}
	s->compute_module = sample_create_shader_module(app, &nbody_comp_shader, CRGPU_SHADER_STAGE_COMPUTE, BLOCK_SIZE, 1, 1);
	if (!s->compute_module)
		return false;
	const crgpu_compute_pipeline_desc pipeline_desc = {
	    .base                        = {CR_STRUCT_TYPE_GPU_COMPUTE_PIPELINE_DESC, NULL},
	    .compute_module              = s->compute_module,
	    .descriptor_set_layouts      = {s->compute_set_layout},
	    .descriptor_set_layout_count = 1,
	};
	result = crgpu_compute_pipeline_create(device, &pipeline_desc, &s->compute_pipeline);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_compute_pipeline_create: %s\n", cr_result_str(result));
		return false;
	}
	return true;
}

static bool create_draw(sample_app *app, NBody *s) {
	const crgpu_device device = sample_device(app);
	const uint32_t frames     = sample_frames_in_flight(app);
	if (!sample_per_frame_buffer_create(app, CRGPU_BUFFER_USAGE_UNIFORM, sizeof(DrawConstants), "draw constants", &s->draw_constants))
		return false;
	const crgpu_descriptor_set_layout_desc layout_desc = {
	    .base          = {CR_STRUCT_TYPE_GPU_DESCRIPTOR_SET_LAYOUT_DESC, NULL},
	    .bindings      = {{.binding = 0, .descriptor_type = CRGPU_DESCRIPTOR_TYPE_UNIFORM_BUFFER, .count = 1, .stage_flags = CRGPU_SHADER_STAGE_VERTEX}},
	    .binding_count = 1,
	};
	CR_RESULT result = crgpu_descriptor_set_layout_create(device, &layout_desc, &s->draw_set_layout);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_descriptor_set_layout_create (draw): %s\n", cr_result_str(result));
		return false;
	}
	const crgpu_descriptor_pool_desc pool_desc = {
	    .base            = {CR_STRUCT_TYPE_GPU_DESCRIPTOR_POOL_DESC, NULL},
	    .max_sets        = frames,
	    .pool_sizes      = {{.descriptor_type = CRGPU_DESCRIPTOR_TYPE_UNIFORM_BUFFER, .count = frames}},
	    .pool_size_count = 1,
	};
	result = crgpu_descriptor_pool_create(device, &pool_desc, &s->draw_pool);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_descriptor_pool_create (draw): %s\n", cr_result_str(result));
		return false;
	}
	for (uint32_t i = 0; i < frames; ++i) {
		const crgpu_descriptor_set_desc set_desc = {
		    .base        = {CR_STRUCT_TYPE_GPU_DESCRIPTOR_SET_DESC, NULL},
		    .pool        = s->draw_pool,
		    .set_layouts = {s->draw_set_layout},
		    .set_count   = 1,
		};
		result = crgpu_descriptor_set_create(device, &set_desc, &s->draw_sets[i]);
		if (CR_FAILED(result)) {
			fprintf(stderr, "crgpu_descriptor_set_create (draw): %s\n", cr_result_str(result));
			return false;
		}
		const crgpu_descriptor_buffer_info info = {.buffer = s->draw_constants.buffers[i], .offset = 0, .range = sizeof(DrawConstants)};
		const crgpu_write_descriptor_set write  = {
            .base             = {CR_STRUCT_TYPE_GPU_WRITE_DESCRIPTOR_SET, NULL},
            .dst_set          = s->draw_sets[i],
            .dst_binding      = 0,
            .descriptor_count = 1,
            .descriptor_type  = CRGPU_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
            .buffer_info      = &info,
        };
		crgpu_device_update_descriptor_sets(device, &write, 1);
	}
	s->vertex_module   = sample_create_shader_module(app, &particle_vert_shader, CRGPU_SHADER_STAGE_VERTEX, 0, 0, 0);
	s->fragment_module = sample_create_shader_module(app, &particle_frag_shader, CRGPU_SHADER_STAGE_FRAGMENT, 0, 0, 0);
	if (!s->vertex_module || !s->fragment_module)
		return false;
	// Blended as the original's: the particle's colour weighted by its
	// alpha added to what is there; no depth.
	const crgpu_graphics_pipeline_desc pipeline_desc = {
	    .base            = {CR_STRUCT_TYPE_GPU_GRAPHICS_PIPELINE_DESC, NULL},
	    .vertex_module   = s->vertex_module,
	    .fragment_module = s->fragment_module,
	    .vertex_attributes =
	        {
	            {.location = 0, .binding = 0, .format = CRGPU_FORMAT_R32G32B32A32_FLOAT, .offset = offsetof(Particle, position)},
	            {.location = 1, .binding = 0, .format = CRGPU_FORMAT_R32G32B32A32_FLOAT, .offset = offsetof(Particle, velocity)},
	        },
	    .vertex_attribute_count   = 2,
	    .vertex_bindings          = {{.binding = 0, .stride = sizeof(Particle), .per_instance = true}},
	    .vertex_binding_count     = 1,
	    .primitive_topology       = CRGPU_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
	    .cull_mode                = CRGPU_CULL_MODE_NONE,
	    .front_face_ccw           = false,
	    .color_attachment_formats = {sample_back_buffer_format(app)},
	    .color_attachment_count   = 1,
	    .blend_attachments        = {{
	               .blend_enable           = true,
	               .src_color_blend_factor = CRGPU_BLEND_FACTOR_SRC_ALPHA,
	               .dst_color_blend_factor = CRGPU_BLEND_FACTOR_ONE,
	               .color_blend_op         = CRGPU_BLEND_OP_ADD,
	               .src_alpha_blend_factor = CRGPU_BLEND_FACTOR_ZERO,
	               .dst_alpha_blend_factor = CRGPU_BLEND_FACTOR_ZERO,
	               .alpha_blend_op         = CRGPU_BLEND_OP_ADD,
        }},
	    .depth_format                = CRGPU_FORMAT_UNKNOWN,
	    .descriptor_set_layouts      = {s->draw_set_layout},
	    .descriptor_set_layout_count = 1,
	};
	result = crgpu_graphics_pipeline_create(device, &pipeline_desc, &s->draw_pipeline);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_graphics_pipeline_create: %s\n", cr_result_str(result));
		return false;
	}
	return true;
}

static bool create_list(crgpu_device device, crgpu_command_allocator *out_allocator, crgpu_command_list *out_list) {
	const crgpu_command_allocator_desc desc = {
	    .base = {CR_STRUCT_TYPE_GPU_COMMAND_ALLOCATOR_DESC, NULL},
	    .type = CRGPU_COMMAND_LIST_TYPE_COMPUTE,
	};
	CR_RESULT result = crgpu_command_allocator_create(device, &desc, out_allocator);
	if ((result == CR_SUCCESS))
		result = crgpu_command_list_create(*out_allocator, out_list);
	if (CR_FAILED(result)) {
		fprintf(stderr, "a compute command list: %s\n", cr_result_str(result));
		return false;
	}
	return true;
}

// Records one step: particles[source] read, particles[1 - source] written.
// Both buffers start the submission in COMMON (crgpu_buffer_barrier), and
// the barrier out of it orders the step after what earlier submissions on
// this queue did with them. False, printed, if the dispatch was refused.
static bool record_step(NBody *s, crgpu_command_list cmd, uint32_t source) {
	const crgpu_buffer_barrier to_storage[2] = {
	    {.base = {CR_STRUCT_TYPE_GPU_BUFFER_BARRIER, NULL}, .buffer = s->particles[0], .state_before = CRGPU_RESOURCE_STATE_COMMON, .state_after = CRGPU_RESOURCE_STATE_UNORDERED_ACCESS},
	    {.base = {CR_STRUCT_TYPE_GPU_BUFFER_BARRIER, NULL}, .buffer = s->particles[1], .state_before = CRGPU_RESOURCE_STATE_COMMON, .state_after = CRGPU_RESOURCE_STATE_UNORDERED_ACCESS},
	};
	crgpu_command_list_pipeline_barrier(cmd, to_storage, 2, NULL, 0);
	crgpu_command_list_bind_compute_pipeline(cmd, s->compute_pipeline);
	crgpu_command_list_bind_compute_descriptor_sets(cmd, s->compute_pipeline, 0, &s->compute_sets[source], 1);
	return sample_recorded(crgpu_command_list_dispatch(cmd, TILE_COUNT, 1, 1), "crgpu_command_list_dispatch");
}

// A wait on `fence` reaching `value`, in slices, so a stop request ends it.
// False on a failure or a stop.
static bool thread_wait(NBody *s, crgpu_fence fence, uint64_t value) {
	for (;;) {
		if (sample_atomic_get(&s->stop))
			return false;
		crgpu_fence fences[1]    = {fence};
		const uint64_t values[1] = {value};
		const CR_RESULT result   = crgpu_fence_wait(s->device, fences, values, 1, true, WAIT_SLICE_NS);
		if (result == CR_SUCCESS)
			return true;
		if (result != CR_RESULT_GPU_FENCE_WAIT_TIMED_OUT) {
			fprintf(stderr, "simulation thread: crgpu_fence_wait: %s\n", cr_result_str(result));
			return false;
		}
	}
}

// The simulation thread: steps as fast as the GPU takes them, each into the
// buffer the latest step didn't write, once the frames drawing it are done.
// It alone uses the compute queue, its allocator and its list while it runs.
static int simulation_thread(void *user) {
	NBody *s = (NBody *) user;
	while (!sample_atomic_get(&s->stop)) {
		sample_mutex_lock(s->lock);
		const uint32_t source     = s->latest;
		const uint64_t last_frame = s->last_read[1 - source];
		sample_mutex_unlock(s->lock);
		if (!thread_wait(s, s->frame_fence, last_frame))
			break;

		CR_RESULT result = crgpu_command_allocator_reset(s->thread_allocator);
		if (CR_FAILED(result)) {
			fprintf(stderr, "simulation thread: crgpu_command_allocator_reset: %s\n", cr_result_str(result));
			sample_atomic_set(&s->failed, 1);
			break;
		}
		crgpu_command_list_begin(s->thread_list);
		const bool stepped = record_step(s, s->thread_list, source);
		crgpu_command_list_end(s->thread_list);
		if (!stepped) {
			sample_atomic_set(&s->failed, 1);
			break;
		}
		crgpu_command_list lists[1]    = {s->thread_list};
		const crgpu_submit_desc submit = {
		    .base               = {CR_STRUCT_TYPE_GPU_SUBMIT_DESC, NULL},
		    .cmd_lists          = lists,
		    .cmd_list_count     = 1,
		    .signal_fence       = s->thread_fence,
		    .signal_fence_value = s->thread_fence_value + 1,
		};
		result = crgpu_command_queue_submit(s->compute_queue, &submit);
		if (CR_FAILED(result)) {
			fprintf(stderr, "simulation thread: crgpu_command_queue_submit: %s\n", cr_result_str(result));
			sample_atomic_set(&s->failed, 1);
			break;
		}
		s->thread_fence_value += 1;
		if (!thread_wait(s, s->thread_fence, s->thread_fence_value))
			break;

		sample_mutex_lock(s->lock);
		s->latest = 1 - source;
		s->steps += 1;
		sample_mutex_unlock(s->lock);
	}
	if (!sample_atomic_get(&s->stop))
		sample_atomic_set(&s->failed, 1);
	return 0;
}

static bool nbody_init(sample_app *app, void *user) {
	NBody *s                  = (NBody *) user;
	const crgpu_device device = sample_device(app);
	s->device                 = device;
	s->frame_fence            = sample_frame_fence(app);
	s->async                  = !s->no_simulation && (s->async_requested || !sample_is_deterministic(app));

	sample_camera_init(&s->camera, 0.0f, 0.0f, 1500.0f);
	s->camera.move_speed = 250.0f;

	CR_RESULT result = crgpu_command_queue_get(device, CRGPU_COMMAND_LIST_TYPE_COMPUTE, 0, &s->compute_queue);
	if (CR_FAILED(result)) {
		fprintf(stderr, "the compute queue: %s\n", cr_result_str(result));
		return false;
	}
	if (!create_particles(app, s) || !create_compute(app, s) || !create_draw(app, s))
		return false;

	if (s->async) {
		if (!create_list(device, &s->thread_allocator, &s->thread_list))
			return false;
		result = crgpu_fence_create(device, CRGPU_FENCE_FLAG_NONE, 0, &s->thread_fence);
		if (CR_FAILED(result)) {
			fprintf(stderr, "the simulation's fence: %s\n", cr_result_str(result));
			return false;
		}
		s->lock = sample_mutex_create();
		if (!s->lock) {
			fprintf(stderr, "sample_mutex_create: %s\n", sample_thread_error());
			return false;
		}
		s->thread = sample_thread_create(simulation_thread, "simulation", s);
		if (!s->thread) {
			fprintf(stderr, "sample_thread_create: %s\n", sample_thread_error());
			return false;
		}
		sample_set_title_detail(app, "asynchronous compute");
	} else {
		for (uint32_t i = 0; i < sample_frames_in_flight(app); ++i)
			if (!create_list(device, &s->step_allocators[i], &s->step_lists[i]))
				return false;
		result = crgpu_fence_create(device, CRGPU_FENCE_FLAG_NONE, 0, &s->step_fence);
		if (CR_FAILED(result)) {
			fprintf(stderr, "the steps' fence: %s\n", cr_result_str(result));
			return false;
		}
		sample_set_title_detail(app, "one step a frame");
	}
	return true;
}

static void nbody_update(sample_app *app, void *user, double time, double delta) {
	(void) app;
	(void) time;
	sample_camera_update(&((NBody *) user)->camera, (float) delta);
}

static void nbody_key(sample_app *app, void *user, const sample_key_event *event) {
	(void) app;
	sample_camera_on_key(&((NBody *) user)->camera, event);
}

static void nbody_mouse(sample_app *app, void *user, const sample_pointer_event *event) {
	(void) app;
	sample_camera_on_mouse(&((NBody *) user)->camera, event);
}

// One step a frame: submitted to the compute queue after the last frame
// (which drew the buffer it writes), before this one (which draws it).
static bool submit_step(NBody *s, sample_frame *frame) {
	const crgpu_command_list cmd = s->step_lists[frame->index];
	CR_RESULT result             = crgpu_command_allocator_reset(s->step_allocators[frame->index]);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_command_allocator_reset (step): %s\n", cr_result_str(result));
		return false;
	}
	crgpu_command_list_begin(cmd);
	const bool stepped = record_step(s, cmd, s->source);
	crgpu_command_list_end(cmd);
	if (!stepped)
		return false;

	// The step waits for the last frame, which read the buffer it writes
	// (submitted before it, as a fence wait asks), and signals its own value.
	crgpu_command_list lists[1]  = {cmd};
	crgpu_fence waits[1]         = {s->frame_fence};
	const uint64_t wait_values[1] = {s->last_frame_value};
	const crgpu_submit_desc desc = {
	    .base               = {CR_STRUCT_TYPE_GPU_SUBMIT_DESC, NULL},
	    .cmd_lists          = lists,
	    .cmd_list_count     = 1,
	    .wait_fences        = s->last_frame_value ? waits : NULL,
	    .wait_fence_values  = s->last_frame_value ? wait_values : NULL,
	    .wait_fence_count   = s->last_frame_value ? 1u : 0u,
	    .signal_fence       = s->step_fence,
	    .signal_fence_value = s->step_value + 1,
	};
	result = crgpu_command_queue_submit(s->compute_queue, &desc);
	if (CR_FAILED(result)) {
		fprintf(stderr, "crgpu_command_queue_submit (step): %s\n", cr_result_str(result));
		return false;
	}
	s->step_value += 1;

	// The frame waits for the step before it reads the particles; the next
	// step waits for the frame's own value.
	frame->wait_fences[0]       = s->step_fence;
	frame->wait_fence_values[0] = s->step_value;
	frame->wait_fence_count     = 1;
	s->last_frame_value         = frame->fence_value;
	s->source                   = 1 - s->source;
	return true;
}

static bool nbody_render(sample_app *app, void *user, sample_frame *frame) {
	(void) app;
	NBody *s               = (NBody *) user;
	crgpu_command_list cmd = frame->cmd;

	uint32_t drawn = 0;
	if (s->async) {
		if (sample_atomic_get(&s->failed)) {
			fprintf(stderr, "the simulation thread stopped\n");
			return false;
		}
		sample_mutex_lock(s->lock);
		drawn                = s->latest;
		s->last_read[drawn]  = frame->fence_value;
		sample_mutex_unlock(s->lock);
	} else if (!s->no_simulation) {
		if (!submit_step(s, frame))
			return false;
		drawn = s->source; // the buffer the step just wrote
	}

	// The original's camera: a 0.8 radian field of view, depth from 1 to
	// 5000; the quads face the camera, along its right and up.
	DrawConstants constants;
	float view[16];
	float projection[16];
	sample_camera_view(&s->camera, view);
	sample_mat4_perspective_rh(0.8f, (float) frame->width / (float) frame->height, 1.0f, 5000.0f, projection);
	sample_mat4_multiply(projection, view, constants.view_projection);
	constants.camera_right[0] = view[0];
	constants.camera_right[1] = view[4];
	constants.camera_right[2] = view[8];
	constants.camera_right[3] = 0.0f;
	constants.camera_up[0]    = view[1];
	constants.camera_up[1]    = view[5];
	constants.camera_up[2]    = view[9];
	constants.camera_up[3]    = 0.0f;
	sample_per_frame_buffer_write(&s->draw_constants, frame, 0, &constants, sizeof(constants));

	const crgpu_buffer_barrier to_vertex = {
	    .base         = {CR_STRUCT_TYPE_GPU_BUFFER_BARRIER, NULL},
	    .buffer       = s->particles[drawn],
	    .state_before = CRGPU_RESOURCE_STATE_COMMON,
	    .state_after  = CRGPU_RESOURCE_STATE_VERTEX_BUFFER,
	};
	crgpu_command_list_pipeline_barrier(cmd, &to_vertex, 1, NULL, 0);
	crgpu_command_list_image_barrier_view(cmd, frame->back_buffer, CRGPU_IMAGE_LAYOUT_UNDEFINED, CRGPU_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
	const crgpu_rendering_begin_desc rendering_desc = {
	    .base = {CR_STRUCT_TYPE_GPU_RENDERING_BEGIN_DESC, NULL},
	    .color_attachments =
	        {
	            {
	                .image_view  = frame->back_buffer,
	                .load_op     = CRGPU_LOAD_OP_CLEAR,
	                .store_op    = CRGPU_STORE_OP_STORE,
	                .clear_color = {0.0f, 0.0f, 0.1f, 0.0f},
	            },
	        },
	    .color_attachment_count = 1,
	    .width                  = frame->width,
	    .height                 = frame->height,
	};
	crgpu_command_list_begin_rendering(cmd, &rendering_desc);
	crgpu_command_list_bind_graphics_pipeline(cmd, s->draw_pipeline);
	crgpu_command_list_bind_graphics_descriptor_sets(cmd, s->draw_pipeline, 0, &s->draw_sets[frame->index], 1);
	const CRGPU_VIEWPORT viewport = {.x = 0, .y = 0, .width = (float) frame->width, .height = (float) frame->height, .minDepth = 0.0f, .maxDepth = 1.0f};
	const CRGPU_SCISSOR_RECT scissor = {.x = 0, .y = 0, .width = frame->width, .height = frame->height};
	crgpu_command_list_set_viewports(cmd, 0, 1, &viewport);
	crgpu_command_list_set_scissor_rects(cmd, 0, 1, &scissor);
	const crgpu_vertex_buffer_binding binding = {.buffer = s->particles[drawn], .offset = 0, .size = (uint64_t) PADDED_PARTICLE_COUNT * sizeof(Particle)};
	crgpu_command_list_set_vertex_buffers(cmd, 0, 1, &binding);
	if (!sample_recorded(crgpu_command_list_draw_instanced(cmd, 6, PARTICLE_COUNT, 0, 0), "crgpu_command_list_draw_instanced"))
		return false;
	crgpu_command_list_end_rendering(cmd);
	frame->back_buffer_layout = CRGPU_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
	return true;
}

static void nbody_destroy(sample_app *app, void *user) {
	(void) app;
	NBody *s = (NBody *) user;
	if (s->thread) {
		sample_atomic_set(&s->stop, 1);
		sample_thread_wait(s->thread, NULL);
	}
	if (s->compute_queue)
		crgpu_command_queue_wait_idle(s->compute_queue);
	sample_mutex_destroy(s->lock);
	crgpu_fence_destroy(s->thread_fence);
	crgpu_command_list_destroy(s->thread_list);
	crgpu_command_allocator_destroy(s->thread_allocator);
	crgpu_fence_destroy(s->step_fence);
	for (uint32_t i = 0; i < SAMPLE_MAX_FRAMES_IN_FLIGHT; ++i) {
		crgpu_command_list_destroy(s->step_lists[i]);
		crgpu_command_allocator_destroy(s->step_allocators[i]);
	}
	crgpu_graphics_pipeline_destroy(s->draw_pipeline);
	crgpu_shader_module_destroy(s->fragment_module);
	crgpu_shader_module_destroy(s->vertex_module);
	crgpu_descriptor_pool_destroy(s->draw_pool);
	crgpu_descriptor_set_layout_destroy(s->draw_set_layout);
	sample_per_frame_buffer_destroy(&s->draw_constants);
	crgpu_compute_pipeline_destroy(s->compute_pipeline);
	crgpu_shader_module_destroy(s->compute_module);
	crgpu_descriptor_pool_destroy(s->compute_pool);
	crgpu_descriptor_set_layout_destroy(s->compute_set_layout);
	crgpu_buffer_destroy(s->compute_constants);
	for (uint32_t i = 0; i < 2; ++i) {
		crgpu_buffer_destroy(s->particles[i]);
	}
}

SAMPLE_ENTRY(nBodyGravity) {
	static const sample_key_binding keys[] = {
	    SAMPLE_CAMERA_KEY_BINDINGS,
	};
	static const sample_desc desc = {
	    .name      = "Carrottus GPU nBodyGravity",
	    .width     = 1280,
	    .height    = 720,
	    .resizable = true,
	    // The simulation's queue, beside the direct queue that draws.
	    .compute_queue_count = 1,
	    .back_buffer_format  = CRGPU_FORMAT_B8G8R8A8_UNORM,
	    .max_descriptors     = 64,
	    .max_samplers        = 0,
	    .usage               = "  --async          the interactive form (a simulation thread) under --frames too\n"
	                           "  --no-simulation  the particles drawn where they start, no step run\n",
	    .keys              = keys,
	    .key_count         = (uint32_t) (sizeof(keys) / sizeof(keys[0])),
	};
	static const sample_callbacks callbacks = {
	    .parse_argument = nbody_parse_argument,
	    .init           = nbody_init,
	    .update         = nbody_update,
	    .render         = nbody_render,
	    .key            = nbody_key,
	    .mouse          = nbody_mouse,
	    .destroy        = nbody_destroy,
	};
	static NBody state;
	memset(&state, 0, sizeof(state));
	return sample_entry_set(sample_entry_out, &desc, &callbacks, &state);
}
