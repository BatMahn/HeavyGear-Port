#version 450
layout (location = 0) in vec4 sampleInfo;
layout (location = 1) in vec4 lighting;
layout (location = 2) flat in vec4 color;
layout (location = 3) flat in int material;
layout (location = 0) out vec4 result;
layout (set = 2, binding = 0) uniform sampler2D picture;
layout (set = 2, binding = 1) uniform sampler2D palette;
layout (set = 3, binding = 0, std140) uniform Scene { vec4 fog; };
void main() {
    vec2 uv = sampleInfo.xy / sampleInfo.z;
    vec4 pixel = color;
    if (material == 3) {
        ivec3 rgb = ivec3(texture(picture, uv).rgb * fog.rgb * 255.0 + 0.5);
        result = vec4(texelFetch(palette, ivec2(rgb.r, 0), 0).r,
                      texelFetch(palette, ivec2(rgb.g, 0), 0).r,
                      texelFetch(palette, ivec2(rgb.b, 0), 0).r, 1.0);
        return;
    }
    if (material == 2) {
        int index = int(texture(picture, uv).r * 255.0 + 0.5);
        if (index == 255) discard;
        int row = 31 - clamp(int(sampleInfo.w), 0, 31);
        result = texelFetch(palette, ivec2(index, row), 0);
        return;
    }
    if (material == 1) pixel = texture(picture, uv);
    if (pixel.a == 0.0) discard;
    result = vec4(mix(fog.rgb, pixel.rgb * clamp(lighting.rgb, 0.0, 1.0), clamp(lighting.a, 0.0, 1.0)), pixel.a);
}
