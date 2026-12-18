//
// A simple camera, as Microsoft's SimpleCamera: WASD moves it, the arrow
// keys turn it, and so does the mouse dragged with its left button held. In
// the framework's input types (sample_framework.h): a host without keys
// sends the same keys for its moves (SAMPLES_TODO.md M7, rule 2), and a
// host's attitude arrives as a look delta (SAMPLE_POINTER_LOOK, rule 3's
// extension, not in Microsoft's).
// Right-handed, looking down -Z when its yaw is pi, matrices column major
// (element [column * 4 + row]) as the samples' shaders read them with
// mul(matrix, vector). Projections map depth to [0, 1], and Carrottus GPU's
// clip space is +Y up on every backend, so nothing is flipped.
//
// Part of the framework: one source in crgpusamples/Framework/, copied into
// each sample; never edit a copy.
//

#ifndef SAMPLE_CAMERA_H
#define SAMPLE_CAMERA_H

#include <stdbool.h>

#include "sample_framework.h"

typedef struct sample_camera {
	float initial_position[3];
	float position[3];
	float yaw;
	float pitch;
	float look_direction[3];
	float up_direction[3];
	float move_speed; // units a second
	float turn_speed; // radians a second
	float mouse_speed; // radians a pixel
	bool keys[8];      // w a s d left right up down
	bool dragging;
} sample_camera;

// A camera at `position`, looking down -Z, moving 20 units and turning
// pi/2 radians a second (SimpleCamera's).
void sample_camera_init(sample_camera *camera, float x, float y, float z);
void sample_camera_reset(sample_camera *camera);
// Moves and turns it by the keys held, over `elapsed_seconds`.
void sample_camera_update(sample_camera *camera, float elapsed_seconds);
// A key went down or up: WASD and the arrows, by their meaning on the
// layout (as SimpleCamera's virtual keys).
void sample_camera_on_key(sample_camera *camera, const sample_key_event *event);
// A pointer moved or a button changed: a drag with the left button turns
// it, by mouse_speed radians a point; a LOOK event turns it by its radians.
void sample_camera_on_mouse(sample_camera *camera, const sample_pointer_event *event);
// Turns it by `yaw` and `pitch` radians, the pitch held within a quarter
// turn up or down: what the drag and the look delta do.
void sample_camera_look(sample_camera *camera, float yaw, float pitch);
void sample_camera_view(const sample_camera *camera, float out[16]);

// Matrices, column major.
void sample_mat4_identity(float out[16]);
void sample_mat4_multiply(const float a[16], const float b[16], float out[16]);
void sample_mat4_translation(float x, float y, float z, float out[16]);
void sample_mat4_look_to_rh(const float eye[3], const float direction[3], const float up[3], float out[16]);
// Right-handed perspective, depth 0 at z_near and 1 at z_far.
void sample_mat4_perspective_rh(float fov_y_radians, float aspect, float z_near, float z_far, float out[16]);

#endif
