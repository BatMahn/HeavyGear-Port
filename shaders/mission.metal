#include <metal_stdlib>
using namespace metal;

struct Vertex {
    float4 position [[attribute(0)]];
    float4 texcoord [[attribute(1)]];
    float4 light [[attribute(2)]];
    float4 color [[attribute(3)]];
};

struct Varying {
    float4 position [[position]];
    float4 sampleInfo;
    float4 lighting;
    float4 color [[flat]];
    int material [[flat]];
};

vertex Varying mission_vertex(Vertex v [[stage_in]]) {
    return {float4(v.position.xyz, 1.0), v.texcoord, v.light, v.color, int(v.position.w)};
}

struct Shadow {
    float4 color [[color(0)]];
    float depth [[depth(any)]];
};

fragment Shadow shadow_fragment(Varying v [[stage_in]]) {
    float4 plane = v.color;
    float depth = clamp(plane.z + plane.y * v.position.y + plane.x * v.position.x, 0.0f, 1.0f);
    return {float4(0.0f, 0.0f, 0.0f, plane.w), depth};
}

fragment float4 mission_fragment(Varying v [[stage_in]],
                                 texture2d<float> picture [[texture(0)]], sampler imageSampler [[sampler(0)]],
                                 texture2d<float> palette [[texture(1)]],
                                 constant float4 &fog [[buffer(0)]]) {
    float2 uv = v.sampleInfo.xy / v.sampleInfo.z;
    float4 pixel = v.color;
    if (v.material == 3) {
        uint3 rgb = uint3(picture.sample(imageSampler, uv).rgb * fog.rgb * 255.0 + 0.5);
        return float4(palette.read(uint2(rgb.r, 0)).r, palette.read(uint2(rgb.g, 0)).r,
                      palette.read(uint2(rgb.b, 0)).r, 1.0);
    }
    if (v.material == 2) {
        int index = int(picture.sample(imageSampler, uv).r * 255.0 + 0.5);
        if (index == 255) discard_fragment();
        uint row = uint(31 - clamp(int(v.sampleInfo.w), 0, 31));
        return palette.read(uint2(uint(index), row));
    }
    if (v.material == 1) pixel = picture.sample(imageSampler, uv);
    if (pixel.a == 0.0) discard_fragment();
    return float4(mix(fog.rgb, pixel.rgb * clamp(v.lighting.rgb, 0.0, 1.0), clamp(v.lighting.a, 0.0, 1.0)), pixel.a);
}
