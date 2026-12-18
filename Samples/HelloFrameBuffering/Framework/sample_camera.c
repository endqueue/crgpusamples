//
// A simple camera: see sample_camera.h. One source in
// crgpusamples/Framework/, copied into each sample; never edit a copy.
//

#include "sample_camera.h"

#include <math.h>
#include <string.h>

#define CAMERA_PI 3.14159265358979323846f

enum { KEY_W, KEY_A, KEY_S, KEY_D, KEY_LEFT, KEY_RIGHT, KEY_UP, KEY_DOWN };

static float dot3(const float a[3], const float b[3]) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

static void cross3(const float a[3], const float b[3], float out[3]) {
	out[0] = a[1] * b[2] - a[2] * b[1];
	out[1] = a[2] * b[0] - a[0] * b[2];
	out[2] = a[0] * b[1] - a[1] * b[0];
}

static void normalize3(float v[3]) {
	const float length = sqrtf(dot3(v, v));
	if (length > 1e-6f) {
		v[0] /= length;
		v[1] /= length;
		v[2] /= length;
	}
}

static void update_look(sample_camera *camera) {
	const float r              = cosf(camera->pitch);
	camera->look_direction[0] = r * sinf(camera->yaw);
	camera->look_direction[1] = sinf(camera->pitch);
	camera->look_direction[2] = r * cosf(camera->yaw);
}

void sample_camera_init(sample_camera *camera, float x, float y, float z) {
	memset(camera, 0, sizeof(*camera));
	camera->initial_position[0] = x;
	camera->initial_position[1] = y;
	camera->initial_position[2] = z;
	camera->up_direction[1]     = 1.0f;
	camera->move_speed          = 20.0f;
	camera->turn_speed          = CAMERA_PI / 2.0f;
	camera->mouse_speed         = 0.005f;
	sample_camera_reset(camera);
}

void sample_camera_reset(sample_camera *camera) {
	memcpy(camera->position, camera->initial_position, sizeof(camera->position));
	camera->yaw   = CAMERA_PI;
	camera->pitch = 0.0f;
	update_look(camera);
}

void sample_camera_update(sample_camera *camera, float elapsed_seconds) {
	float move[3] = {0.0f, 0.0f, 0.0f};
	if (camera->keys[KEY_A])
		move[0] -= 1.0f;
	if (camera->keys[KEY_D])
		move[0] += 1.0f;
	if (camera->keys[KEY_W])
		move[2] -= 1.0f;
	if (camera->keys[KEY_S])
		move[2] += 1.0f;
	if (fabsf(move[0]) > 0.1f && fabsf(move[2]) > 0.1f)
		normalize3(move);
	const float move_interval   = camera->move_speed * elapsed_seconds;
	const float rotate_interval = camera->turn_speed * elapsed_seconds;
	if (camera->keys[KEY_LEFT])
		camera->yaw += rotate_interval;
	if (camera->keys[KEY_RIGHT])
		camera->yaw -= rotate_interval;
	if (camera->keys[KEY_UP])
		camera->pitch += rotate_interval;
	if (camera->keys[KEY_DOWN])
		camera->pitch -= rotate_interval;
	// Not too far up or down.
	if (camera->pitch > CAMERA_PI / 4.0f)
		camera->pitch = CAMERA_PI / 4.0f;
	if (camera->pitch < -CAMERA_PI / 4.0f)
		camera->pitch = -CAMERA_PI / 4.0f;
	// Moved in model space.
	const float x = move[0] * -cosf(camera->yaw) - move[2] * sinf(camera->yaw);
	const float z = move[0] * sinf(camera->yaw) - move[2] * cosf(camera->yaw);
	camera->position[0] += x * move_interval;
	camera->position[2] += z * move_interval;
	update_look(camera);
}

void sample_camera_on_key(sample_camera *camera, const sample_key_event *event) {
	const bool down = event->down;
	switch (event->key) {
	case SAMPLE_KEY_W: camera->keys[KEY_W] = down; break;
	case SAMPLE_KEY_A: camera->keys[KEY_A] = down; break;
	case SAMPLE_KEY_S: camera->keys[KEY_S] = down; break;
	case SAMPLE_KEY_D: camera->keys[KEY_D] = down; break;
	case SAMPLE_KEY_LEFT: camera->keys[KEY_LEFT] = down; break;
	case SAMPLE_KEY_RIGHT: camera->keys[KEY_RIGHT] = down; break;
	case SAMPLE_KEY_UP: camera->keys[KEY_UP] = down; break;
	case SAMPLE_KEY_DOWN: camera->keys[KEY_DOWN] = down; break;
	default: break;
	}
}

void sample_camera_look(sample_camera *camera, float yaw, float pitch) {
	camera->yaw += yaw;
	camera->pitch += pitch;
	if (camera->pitch > CAMERA_PI / 4.0f)
		camera->pitch = CAMERA_PI / 4.0f;
	if (camera->pitch < -CAMERA_PI / 4.0f)
		camera->pitch = -CAMERA_PI / 4.0f;
	update_look(camera);
}

void sample_camera_on_mouse(sample_camera *camera, const sample_pointer_event *event) {
	if (event->type == SAMPLE_POINTER_DOWN && event->button == SAMPLE_BUTTON_LEFT)
		camera->dragging = true;
	else if (event->type == SAMPLE_POINTER_UP && event->button == SAMPLE_BUTTON_LEFT)
		camera->dragging = false;
	else if (event->type == SAMPLE_POINTER_MOVE && camera->dragging)
		sample_camera_look(camera, -event->dx * camera->mouse_speed, -event->dy * camera->mouse_speed);
	else if (event->type == SAMPLE_POINTER_LOOK)
		sample_camera_look(camera, event->dx, event->dy);
}

void sample_camera_view(const sample_camera *camera, float out[16]) {
	sample_mat4_look_to_rh(camera->position, camera->look_direction, camera->up_direction, out);
}

void sample_mat4_identity(float out[16]) {
	memset(out, 0, sizeof(float) * 16);
	out[0] = out[5] = out[10] = out[15] = 1.0f;
}

void sample_mat4_multiply(const float a[16], const float b[16], float out[16]) {
	float result[16];
	for (int column = 0; column < 4; ++column) {
		for (int row = 0; row < 4; ++row) {
			float sum = 0.0f;
			for (int k = 0; k < 4; ++k)
				sum += a[k * 4 + row] * b[column * 4 + k];
			result[column * 4 + row] = sum;
		}
	}
	memcpy(out, result, sizeof(result));
}

void sample_mat4_translation(float x, float y, float z, float out[16]) {
	sample_mat4_identity(out);
	out[12] = x;
	out[13] = y;
	out[14] = z;
}

void sample_mat4_look_to_rh(const float eye[3], const float direction[3], const float up[3], float out[16]) {
	float z_axis[3] = {-direction[0], -direction[1], -direction[2]};
	normalize3(z_axis);
	float x_axis[3];
	cross3(up, z_axis, x_axis);
	normalize3(x_axis);
	float y_axis[3];
	cross3(z_axis, x_axis, y_axis);
	out[0]  = x_axis[0];
	out[1]  = y_axis[0];
	out[2]  = z_axis[0];
	out[3]  = 0.0f;
	out[4]  = x_axis[1];
	out[5]  = y_axis[1];
	out[6]  = z_axis[1];
	out[7]  = 0.0f;
	out[8]  = x_axis[2];
	out[9]  = y_axis[2];
	out[10] = z_axis[2];
	out[11] = 0.0f;
	out[12] = -dot3(x_axis, eye);
	out[13] = -dot3(y_axis, eye);
	out[14] = -dot3(z_axis, eye);
	out[15] = 1.0f;
}

void sample_mat4_perspective_rh(float fov_y_radians, float aspect, float z_near, float z_far, float out[16]) {
	const float f = 1.0f / tanf(fov_y_radians * 0.5f);
	memset(out, 0, sizeof(float) * 16);
	out[0]  = f / aspect;
	out[5]  = f; // not negated: +Y up on every backend
	out[10] = z_far / (z_near - z_far);
	out[11] = -1.0f;
	out[14] = (z_near * z_far) / (z_near - z_far);
}
