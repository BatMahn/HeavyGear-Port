#version 450
layout (location = 0) in vec4 position;
layout (location = 1) in vec4 texcoord;
layout (location = 2) in vec4 light;
layout (location = 3) in vec4 colorIn;
layout (location = 0) out vec4 sampleInfo;
layout (location = 1) out vec4 lighting;
layout (location = 2) flat out vec4 color;
layout (location = 3) flat out int material;
void main() {
    gl_Position = vec4(position.xyz, 1.0);
    sampleInfo = texcoord;
    lighting = light;
    color = colorIn;
    material = int(position.w);
}
