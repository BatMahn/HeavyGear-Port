#version 450
layout (location = 2) flat in vec4 plane;
layout (location = 0) out vec4 result;
void main() {
    gl_FragDepth = clamp(plane.z + plane.y * gl_FragCoord.y + plane.x * gl_FragCoord.x, 0.0, 1.0);
    result = vec4(0.0, 0.0, 0.0, plane.w);
}
