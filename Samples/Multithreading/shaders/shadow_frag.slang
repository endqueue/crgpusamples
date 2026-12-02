// Multithreading: the shadow pass's fragment shader, which does nothing:
// the pass writes depth alone. The original's shadow pipeline has no pixel
// shader; Carrottus GPU has no pipeline without a fragment stage yet
// (CR_RESULT_GPU_VERTEX_AND_FRAGMENT_SHADER_REQUIRED).

[shader("fragment")]
void shadow_frag() {
}
