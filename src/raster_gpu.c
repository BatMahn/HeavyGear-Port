#include "raster_gpu.h"
#include "raster_gpu_shaders.h"
#ifdef _WIN32
#include "raster_gpu_dxil.h"
#endif

#include <math.h>
#include <stdlib.h>
#include <string.h>

enum { DRAW, CLEAR, DEPTH_CLEAR };
enum { PIPE_SOLID, PIPE_NO_WRITE, PIPE_NO_DEPTH, PIPE_TONE, PIPE_SHADOW, PIPE_COUNT };
static const SDL_GPUTextureFormat color_format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
static const float depth_scale = 4.0f;

typedef struct {
    float position[4], uv[4], light[4], color[4];
} gpu_vertex;

typedef struct {
    SDL_GPUTexture *texture;
    Uint32 first, count;
    unsigned pipeline, filter, type;
    SDL_FColor clear;
} gpu_draw;

typedef struct {
    const void *pixels;
    int width, height, indexed;
    SDL_GPUTexture *texture;
} gpu_texture;

struct raster_gpu {
    SDL_GPUDevice *device;
    SDL_Renderer *renderer;
    SDL_GPUGraphicsPipeline *pipeline[PIPE_COUNT];
    SDL_GPUSampler *sampler[2];
    SDL_GPUTextureFormat depth_format;
    SDL_GPUTexture *white, *palette, *gamma;
    uint32_t palette_data[32 * 256];
    uint8_t gamma_data[256];
    bool gamma_loaded;
    gpu_texture *textures;
    gpu_texture last_texture;
    gpu_vertex *vertices;
    gpu_draw *draws;
    size_t textures_count, textures_capacity, vertices_count, vertices_capacity, draws_count, draws_capacity;
    SDL_GPUBuffer *buffer;
    SDL_GPUTransferBuffer *transfer;
    Uint32 buffer_size;
    bool failed;
};

static SDL_FColor rgba(uint32_t color)
{
    return (SDL_FColor){((color >> 16) & 255) / 255.0f, ((color >> 8) & 255) / 255.0f,
                        (color & 255) / 255.0f, (color >> 24) / 255.0f};
}

static void *reserve(void *data, size_t *capacity, size_t count, size_t size)
{
    if (count <= *capacity) return data;
    size_t next = *capacity ? *capacity * 2 : 256;
    if (next < count) next = count;
    void *allocation = next <= UINT32_MAX / size ? realloc(data, next * size) : NULL;
    if (!allocation) { SDL_OutOfMemory(); return NULL; }
    *capacity = next;
    return allocation;
}

SDL_Renderer *raster_gpu_renderer(SDL_Window *window, const char *driver)
{
    SDL_PropertiesID props = SDL_CreateProperties();
    if (!props) return NULL;
    SDL_SetStringProperty(props, SDL_PROP_RENDERER_CREATE_NAME_STRING, "gpu");
    SDL_SetPointerProperty(props, SDL_PROP_RENDERER_CREATE_WINDOW_POINTER, window);
    if (driver) SDL_SetStringProperty(props, SDL_PROP_GPU_DEVICE_CREATE_NAME_STRING, driver);
    SDL_SetBooleanProperty(props, SDL_PROP_RENDERER_CREATE_GPU_SHADERS_SPIRV_BOOLEAN, true);
    SDL_SetBooleanProperty(props, SDL_PROP_RENDERER_CREATE_GPU_SHADERS_MSL_BOOLEAN, true);
#ifdef _WIN32
    SDL_SetBooleanProperty(props, SDL_PROP_RENDERER_CREATE_GPU_SHADERS_DXIL_BOOLEAN, true);
#endif
    SDL_Renderer *renderer = SDL_CreateRendererWithProperties(props);
    SDL_DestroyProperties(props);
    return renderer;
}

static SDL_GPUShader *make_shader(SDL_GPUDevice *device, bool vertex, bool shadow)
{
    SDL_GPUShaderFormat formats = SDL_GetGPUShaderFormats(device);
    bool metal = formats & SDL_GPU_SHADERFORMAT_MSL;
    SDL_GPUShaderCreateInfo info = {
        .format = metal ? SDL_GPU_SHADERFORMAT_MSL : SDL_GPU_SHADERFORMAT_SPIRV,
        .stage = vertex ? SDL_GPU_SHADERSTAGE_VERTEX : SDL_GPU_SHADERSTAGE_FRAGMENT,
        .num_samplers = vertex || shadow ? 0 : 2,
        .num_uniform_buffers = vertex || shadow ? 0 : 1
    };
#ifdef _WIN32
    if (formats & SDL_GPU_SHADERFORMAT_DXIL) {
        info.format = SDL_GPU_SHADERFORMAT_DXIL;
        info.code = vertex ? mission_vert_dxil : shadow ? mission_shadow_dxil : mission_frag_dxil;
        info.code_size = vertex ? sizeof mission_vert_dxil : shadow ? sizeof mission_shadow_dxil : sizeof mission_frag_dxil;
        info.entrypoint = "main";
        return SDL_CreateGPUShader(device, &info);
    }
#endif
    if (metal) {
        info.code = (const uint8_t *)mission_msl;
        info.code_size = sizeof mission_msl - 1;
        info.entrypoint = vertex ? "mission_vertex" : shadow ? "shadow_fragment" : "mission_fragment";
    } else if (shadow) {
        info.code = (const uint8_t *)mission_shadow_spirv;
        info.code_size = sizeof mission_shadow_spirv;
        info.entrypoint = "main";
    } else {
        info.code = (const uint8_t *)(vertex ? mission_vert_spirv : mission_frag_spirv);
        info.code_size = vertex ? sizeof mission_vert_spirv : sizeof mission_frag_spirv;
        info.entrypoint = "main";
    }
    return SDL_CreateGPUShader(device, &info);
}

static bool upload_texture(raster_gpu *gpu, SDL_GPUTexture *texture, const void *pixels,
                           Uint32 width, Uint32 height, Uint32 bytes, bool cycle)
{
    SDL_GPUTransferBufferCreateInfo info = {.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD, .size = width * height * bytes};
    SDL_GPUTransferBuffer *transfer = SDL_CreateGPUTransferBuffer(gpu->device, &info);
    if (!transfer) return false;
    void *mapped = SDL_MapGPUTransferBuffer(gpu->device, transfer, false);
    bool success = false;
    if (mapped) {
        memcpy(mapped, pixels, info.size);
        SDL_UnmapGPUTransferBuffer(gpu->device, transfer);
        SDL_GPUCommandBuffer *cmd = SDL_AcquireGPUCommandBuffer(gpu->device);
        if (cmd) {
            SDL_GPUCopyPass *pass = SDL_BeginGPUCopyPass(cmd);
            SDL_GPUTextureTransferInfo src = {.transfer_buffer = transfer};
            SDL_GPUTextureRegion dst = {.texture = texture, .w = width, .h = height, .d = 1};
            SDL_UploadToGPUTexture(pass, &src, &dst, cycle);
            SDL_EndGPUCopyPass(pass);
            success = SDL_SubmitGPUCommandBuffer(cmd);
        }
    }
    SDL_ReleaseGPUTransferBuffer(gpu->device, transfer);
    return success;
}

static SDL_GPUTexture *make_texture(raster_gpu *gpu, int w, int h, SDL_GPUTextureFormat format, Uint32 usage)
{
    SDL_GPUTextureCreateInfo info = {
        .type = SDL_GPU_TEXTURETYPE_2D, .format = format, .usage = usage,
        .width = w, .height = h, .layer_count_or_depth = 1, .num_levels = 1
    };
    return SDL_CreateGPUTexture(gpu->device, &info);
}

raster_gpu *raster_gpu_create(SDL_Renderer *renderer)
{
    SDL_GPUDevice *device = SDL_GetGPURendererDevice(renderer);
    if (!device) return NULL;
    raster_gpu *gpu = calloc(1, sizeof *gpu);
    if (!gpu) { SDL_OutOfMemory(); return NULL; }
    gpu->device = device;
    gpu->renderer = renderer;
    gpu->depth_format = SDL_GPU_TEXTUREFORMAT_D32_FLOAT;
    if (!SDL_GPUTextureSupportsFormat(device, gpu->depth_format, SDL_GPU_TEXTURETYPE_2D,
                                     SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET))
        gpu->depth_format = SDL_GPU_TEXTUREFORMAT_D24_UNORM;
    SDL_GPUShader *vs = make_shader(device, true, false), *fs = make_shader(device, false, false);
    SDL_GPUShader *shadow = make_shader(device, false, true);
    if (vs && fs && shadow) {
        SDL_GPUVertexBufferDescription buffer = {.slot = 0, .pitch = sizeof(gpu_vertex)};
        SDL_GPUVertexAttribute attributes[4];
        for (Uint32 i = 0; i < SDL_arraysize(attributes); i++)
            attributes[i] = (SDL_GPUVertexAttribute){.location = i, .format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4,
                                                     .offset = i * sizeof(float) * 4};
        SDL_GPUColorTargetDescription color = {
            .format = color_format, .blend_state = {
                .enable_blend = true, .src_color_blendfactor = SDL_GPU_BLENDFACTOR_SRC_ALPHA,
                .dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA,
                .color_blend_op = SDL_GPU_BLENDOP_ADD,
                .src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE,
                .dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ZERO,
                .alpha_blend_op = SDL_GPU_BLENDOP_ADD
            }
        };
        for (unsigned i = 0; i < SDL_arraysize(gpu->pipeline); i++) {
            SDL_GPUGraphicsPipelineCreateInfo info = {
                .vertex_shader = vs, .fragment_shader = i == PIPE_SHADOW ? shadow : fs,
                .vertex_input_state = {&buffer, 1, attributes, SDL_arraysize(attributes)},
                .primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST,
                .rasterizer_state = {.fill_mode = SDL_GPU_FILLMODE_FILL, .enable_depth_clip = true},
                .depth_stencil_state = {.compare_op = SDL_GPU_COMPAREOP_GREATER,
                                         .enable_depth_test = i == PIPE_SOLID || i == PIPE_NO_WRITE || i == PIPE_SHADOW,
                                         .enable_depth_write = i == PIPE_SOLID || i == PIPE_SHADOW},
                .target_info = {.color_target_descriptions = &color, .num_color_targets = 1,
                                .depth_stencil_format = gpu->depth_format, .has_depth_stencil_target = i != PIPE_TONE}
            };
            gpu->pipeline[i] = SDL_CreateGPUGraphicsPipeline(device, &info);
            if (!gpu->pipeline[i]) break;
        }
    }
    if (vs) SDL_ReleaseGPUShader(device, vs);
    if (fs) SDL_ReleaseGPUShader(device, fs);
    if (shadow) SDL_ReleaseGPUShader(device, shadow);
    if (!gpu->pipeline[PIPE_SHADOW]) goto failed;
    for (unsigned i = 0; i < SDL_arraysize(gpu->sampler); i++) {
        SDL_GPUFilter filter = i ? SDL_GPU_FILTER_LINEAR : SDL_GPU_FILTER_NEAREST;
        SDL_GPUSamplerCreateInfo info = {.min_filter = filter, .mag_filter = filter,
            .address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_REPEAT, .address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_REPEAT};
        gpu->sampler[i] = SDL_CreateGPUSampler(device, &info);
        if (!gpu->sampler[i]) goto failed;
    }
    gpu->white = make_texture(gpu, 1, 1, color_format, SDL_GPU_TEXTUREUSAGE_SAMPLER);
    gpu->palette = make_texture(gpu, 256, 32, color_format, SDL_GPU_TEXTUREUSAGE_SAMPLER);
    uint32_t white = 0xffffffffu;
    if (!gpu->palette || !gpu->white || !upload_texture(gpu, gpu->white, &white, 1, 1, 4, false)) goto failed;
    return gpu;
failed:
    raster_gpu_destroy(gpu);
    return NULL;
}

void raster_gpu_destroy(raster_gpu *gpu)
{
    if (!gpu) return;
    SDL_GPUDevice *device = gpu->device;
    for (size_t i = 0; i < gpu->textures_count; i++) SDL_ReleaseGPUTexture(device, gpu->textures[i].texture);
    for (unsigned i = 0; i < SDL_arraysize(gpu->pipeline); i++)
        if (gpu->pipeline[i]) SDL_ReleaseGPUGraphicsPipeline(device, gpu->pipeline[i]);
    for (unsigned i = 0; i < SDL_arraysize(gpu->sampler); i++)
        if (gpu->sampler[i]) SDL_ReleaseGPUSampler(device, gpu->sampler[i]);
    if (gpu->white) SDL_ReleaseGPUTexture(device, gpu->white);
    if (gpu->palette) SDL_ReleaseGPUTexture(device, gpu->palette);
    if (gpu->gamma) SDL_ReleaseGPUTexture(device, gpu->gamma);
    if (gpu->buffer) SDL_ReleaseGPUBuffer(device, gpu->buffer);
    if (gpu->transfer) SDL_ReleaseGPUTransferBuffer(device, gpu->transfer);
    free(gpu->textures);
    free(gpu->vertices);
    free(gpu->draws);
    free(gpu);
}

static bool texture_matches(const gpu_texture *cached, const void *pixels, const raster_texture *tex, bool indexed)
{
    return cached->pixels == pixels && cached->indexed == indexed && cached->width == tex->w && cached->height == tex->h;
}

static SDL_GPUTexture *cached_texture(raster_gpu *gpu, const raster_texture *tex, bool indexed)
{
    const void *pixels = indexed ? (const void *)tex->idx : tex->texels;
    if (!pixels || tex->w <= 0 || tex->h <= 0) return NULL;
    if (texture_matches(&gpu->last_texture, pixels, tex, indexed)) return gpu->last_texture.texture;
    for (size_t i = 0; i < gpu->textures_count; i++) {
        gpu_texture *cached = &gpu->textures[i];
        if (texture_matches(cached, pixels, tex, indexed)) {
            gpu->last_texture = *cached;
            return cached->texture;
        }
    }
    gpu_texture *textures = reserve(gpu->textures, &gpu->textures_capacity, gpu->textures_count + 1, sizeof *textures);
    if (!textures) return NULL;
    gpu->textures = textures;
    SDL_GPUTextureFormat format = indexed ? SDL_GPU_TEXTUREFORMAT_R8_UNORM : SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM;
    SDL_GPUTexture *texture = make_texture(gpu, tex->w, tex->h, format, SDL_GPU_TEXTUREUSAGE_SAMPLER);
    if (!texture) return NULL;
    if (!upload_texture(gpu, texture, pixels, tex->w, tex->h, indexed ? 1 : 4, false)) {
        SDL_ReleaseGPUTexture(gpu->device, texture);
        return NULL;
    }
    gpu->last_texture = (gpu_texture){pixels, tex->w, tex->h, indexed, texture};
    gpu->textures[gpu->textures_count++] = gpu->last_texture;
    return texture;
}

static gpu_draw *append_draw(raster_gpu *gpu)
{
    if (gpu->failed) return NULL;
    gpu_draw *draws = reserve(gpu->draws, &gpu->draws_capacity, gpu->draws_count + 1, sizeof *draws);
    if (!draws) {
        gpu->failed = true;
        return NULL;
    }
    gpu->draws = draws;
    return &gpu->draws[gpu->draws_count++];
}

static void gpu_submit_triangle(raster_target *target, const raster_vertex *a, const raster_vertex *b,
                                const raster_vertex *c, const raster_texture *tex, SDL_FColor tint, unsigned flags,
                                unsigned pipeline)
{
    raster_gpu *gpu = target->backend;
    if (gpu->failed) return;
    if ((a->x < 0 && b->x < 0 && c->x < 0) || (a->x >= target->w && b->x >= target->w && c->x >= target->w) ||
        (a->y < 0 && b->y < 0 && c->y < 0) || (a->y >= target->h && b->y >= target->h && c->y >= target->h)) return;
    bool indexed = tex && tex->idx && target->pal;
    SDL_GPUTexture *texture = tex ? cached_texture(gpu, tex, indexed) : gpu->white;
    if (!texture) { gpu->failed = true; return; }
    unsigned filter = tex && target->bilinear && !indexed && !(flags & RASTER_NEAREST);
    gpu_draw *draw = gpu->draws_count ? &gpu->draws[gpu->draws_count - 1] : NULL;
    if (!draw || draw->type != DRAW || draw->texture != texture || draw->filter != filter || draw->pipeline != pipeline) {
        draw = append_draw(gpu);
        if (!draw) return;
        *draw = (gpu_draw){.texture = texture, .first = (Uint32)gpu->vertices_count, .pipeline = pipeline, .filter = filter};
    }
    gpu_vertex *vertices = reserve(gpu->vertices, &gpu->vertices_capacity, gpu->vertices_count + 3, sizeof *vertices);
    if (!vertices) {
        gpu->failed = true;
        return;
    }
    gpu->vertices = vertices;
    float material = indexed ? 2 : tex ? 1 : 0;
    const raster_vertex *verts[] = {a, b, c};
    for (int i = 0; i < 3; i++) {
        const raster_vertex *v = verts[i];
        float iw = target->orthographic || (flags & RASTER_NO_DEPTH) ? 1.0f : SDL_max(v->iw, 1e-12f);
        gpu->vertices[gpu->vertices_count++] = (gpu_vertex){
            .position = {2.0f * v->x / target->w - 1.0f, 1.0f - 2.0f * v->y / target->h,
                         SDL_clamp(v->iw * depth_scale, 0.0f, 1.0f), material},
            .uv = {v->u * iw, v->v * iw, iw, v->lum},
            .light = {v->r, v->g, v->b, v->fog},
            .color = {tint.r, tint.g, tint.b, tint.a}
        };
    }
    draw->count += 3;
}

static void gpu_triangle(raster_target *target, const raster_vertex *a, const raster_vertex *b, const raster_vertex *c,
                         const raster_texture *tex, uint32_t color, unsigned flags)
{
    unsigned pipeline = flags & RASTER_NO_DEPTH ? PIPE_NO_DEPTH : flags & RASTER_NO_WRITE ? PIPE_NO_WRITE : PIPE_SOLID;
    gpu_submit_triangle(target, a, b, c, tex, rgba(color), flags, pipeline);
}

static void gpu_shadow(raster_target *target, const raster_vertex *a, const raster_vertex *b, const raster_vertex *c,
                       const raster_depth_plane *plane, int opaque)
{
    /* The fragment shader evaluates the same plane for every overlapping face at this pixel. */
    SDL_FColor data = {plane->dx * depth_scale, plane->dy * depth_scale, plane->origin * depth_scale,
                       opaque ? 1.0f : 128.0f / 255.0f};
    gpu_submit_triangle(target, a, b, c, NULL, data, 0, PIPE_SHADOW);
}

static void gpu_clear(raster_target *target, uint32_t color, int depth_only)
{
    raster_gpu *gpu = target->backend;
    gpu_draw *draw = append_draw(gpu);
    if (draw) *draw = (gpu_draw){.type = depth_only ? DEPTH_CLEAR : CLEAR, .clear = rgba(color)};
}

bool raster_gpu_make_view(raster_gpu *gpu, raster_gpu_view *view, raster_target *target, int w, int h)
{
    view->texture = SDL_CreateTexture(gpu->renderer, SDL_PIXELFORMAT_RGBA32,
                                      SDL_TEXTUREACCESS_TARGET, w, h);
    if (!view->texture) return false;
    SDL_SetTextureBlendMode(view->texture, SDL_BLENDMODE_NONE);
    view->depth = make_texture(gpu, w, h, gpu->depth_format, SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET);
    if (!view->depth) { raster_gpu_free_view(gpu, view); return false; }
    static const raster_ops ops = {.triangle = gpu_triangle, .clear = gpu_clear, .shadow = gpu_shadow};
    *target = (raster_target){.w = w, .h = h, .sample_scale = 1, .ops = &ops, .backend = gpu};
    return true;
}

void raster_gpu_free_view(raster_gpu *gpu, raster_gpu_view *view)
{
    if (view->texture) SDL_DestroyTexture(view->texture);
    if (view->tone) SDL_DestroyTexture(view->tone);
    if (view->depth) SDL_ReleaseGPUTexture(gpu->device, view->depth);
    *view = (raster_gpu_view){0};
}

void raster_gpu_begin(raster_gpu *gpu)
{
    gpu->failed = false;
    gpu->vertices_count = gpu->draws_count = 0;
}

static bool prepare_palette(raster_gpu *gpu, const raster_target *t)
{
    if (!t->pal) return true;
    uint32_t data[32 * 256];
    for (int i = 0; i < 32 * 256; i++) {
        const uint8_t *p = t->pal[t->luma ? t->luma[i] : i & 255];
        data[i] = 0xff000000u | ((uint32_t)p[2] << 16) | ((uint32_t)p[1] << 8) | p[0];
    }
    if (!memcmp(data, gpu->palette_data, sizeof data)) return true;
    if (!upload_texture(gpu, gpu->palette, data, 256, 32, 4, true)) return false;
    memcpy(gpu->palette_data, data, sizeof data);
    return true;
}

static bool prepare_vertices(raster_gpu *gpu, Uint32 bytes)
{
    if (!bytes) return true;
    if (bytes > gpu->buffer_size) {
        /* The CPU vertex array grows geometrically. Reuse its headroom on the GPU to avoid
         * creating new buffers on every frame that adds a little more visible geometry. */
        Uint32 size = SDL_max((Uint32)(gpu->vertices_capacity * sizeof *gpu->vertices), 65536u);
        SDL_GPUBufferCreateInfo bi = {.usage = SDL_GPU_BUFFERUSAGE_VERTEX, .size = size};
        SDL_GPUTransferBufferCreateInfo ti = {.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD, .size = size};
        SDL_GPUBuffer *buffer = SDL_CreateGPUBuffer(gpu->device, &bi);
        SDL_GPUTransferBuffer *transfer = SDL_CreateGPUTransferBuffer(gpu->device, &ti);
        if (!buffer || !transfer) {
            if (buffer) SDL_ReleaseGPUBuffer(gpu->device, buffer);
            if (transfer) SDL_ReleaseGPUTransferBuffer(gpu->device, transfer);
            return false;
        }
        if (gpu->buffer) SDL_ReleaseGPUBuffer(gpu->device, gpu->buffer);
        if (gpu->transfer) SDL_ReleaseGPUTransferBuffer(gpu->device, gpu->transfer);
        gpu->buffer = buffer;
        gpu->transfer = transfer;
        gpu->buffer_size = size;
    }
    void *mapped = SDL_MapGPUTransferBuffer(gpu->device, gpu->transfer, true);
    if (!mapped) return false;
    memcpy(mapped, gpu->vertices, bytes);
    SDL_UnmapGPUTransferBuffer(gpu->device, gpu->transfer);
    return true;
}

static void record_vertices(raster_gpu *gpu, SDL_GPUCommandBuffer *cmd, Uint32 bytes)
{
    SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(cmd);
    SDL_GPUTransferBufferLocation src = {.transfer_buffer = gpu->transfer};
    SDL_GPUBufferRegion dst = {.buffer = gpu->buffer, .size = bytes};
    SDL_UploadToGPUBuffer(copy, &src, &dst, true);
    SDL_EndGPUCopyPass(copy);
}

static SDL_GPUTexture *texture_handle(SDL_Texture *texture)
{
    return SDL_GetPointerProperty(SDL_GetTextureProperties(texture), SDL_PROP_TEXTURE_GPU_TEXTURE_POINTER, NULL);
}

bool raster_gpu_end(raster_gpu *gpu, const raster_gpu_view *view, const raster_target *target)
{
    Uint32 bytes = (Uint32)(gpu->vertices_count * sizeof *gpu->vertices);
    if (gpu->failed || !prepare_palette(gpu, target) || !prepare_vertices(gpu, bytes)) return false;
    SDL_GPUTexture *texture = texture_handle(view->texture);
    if (!texture) return SDL_SetError("Mission texture has no SDL GPU backing");
    SDL_GPUCommandBuffer *cmd = SDL_AcquireGPUCommandBuffer(gpu->device);
    if (!cmd) return false;
    if (bytes) record_vertices(gpu, cmd, bytes);
    SDL_FColor fog = rgba(target->fog_rgb);
    SDL_PushGPUFragmentUniformData(cmd, 0, &fog, sizeof fog);
    SDL_GPUColorTargetInfo color = {.texture = texture, .load_op = SDL_GPU_LOADOP_CLEAR,
                                    .store_op = SDL_GPU_STOREOP_STORE, .clear_color = {0, 0, 0, 1}};
    SDL_GPUDepthStencilTargetInfo depth = {.texture = view->depth, .load_op = SDL_GPU_LOADOP_CLEAR,
                                          .store_op = SDL_GPU_STOREOP_DONT_CARE, .clear_depth = 0};
    SDL_GPURenderPass *pass = NULL;
    unsigned pipeline = PIPE_COUNT;
    for (size_t i = 0; i < gpu->draws_count; i++) {
        const gpu_draw *draw = &gpu->draws[i];
        if (draw->type != DRAW) {
            if (pass) {
                SDL_EndGPURenderPass(pass);
                pass = NULL;
                color.load_op = SDL_GPU_LOADOP_LOAD;
            }
            if (draw->type == CLEAR) {
                color.load_op = SDL_GPU_LOADOP_CLEAR;
                color.clear_color = draw->clear;
            }
            continue;
        }
        if (!pass) {
            pass = SDL_BeginGPURenderPass(cmd, &color, 1, &depth);
            SDL_GPUBufferBinding vertex = {.buffer = gpu->buffer};
            SDL_BindGPUVertexBuffers(pass, 0, &vertex, 1);
            pipeline = PIPE_COUNT;
        }
        if (pipeline != draw->pipeline) {
            SDL_BindGPUGraphicsPipeline(pass, gpu->pipeline[draw->pipeline]);
            pipeline = draw->pipeline;
        }
        if (pipeline != PIPE_SHADOW) {
            SDL_GPUTextureSamplerBinding bindings[] = {
                {draw->texture, gpu->sampler[draw->filter]}, {gpu->palette, gpu->sampler[0]}
            };
            SDL_BindGPUFragmentSamplers(pass, 0, bindings, SDL_arraysize(bindings));
        }
        SDL_DrawGPUPrimitives(pass, draw->count, 1, draw->first, 0);
    }
    if (!pass) pass = SDL_BeginGPURenderPass(cmd, &color, 1, &depth);
    SDL_EndGPURenderPass(pass);
    return SDL_SubmitGPUCommandBuffer(cmd);
}

SDL_Texture *raster_gpu_tone(raster_gpu *gpu, raster_gpu_view *view, int w, int h, const uint8_t *lut, bool infrared)
{
    if (!view->tone || view->tone_w != w || view->tone_h != h) {
        if (view->tone) SDL_DestroyTexture(view->tone);
        view->tone = SDL_CreateTexture(gpu->renderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_TARGET, w, h);
        if (!view->tone) return NULL;
        SDL_SetTextureBlendMode(view->tone, SDL_BLENDMODE_NONE);
        view->tone_w = w;
        view->tone_h = h;
    }
    if (!gpu->gamma) gpu->gamma = make_texture(gpu, 256, 1, SDL_GPU_TEXTUREFORMAT_R8_UNORM, SDL_GPU_TEXTUREUSAGE_SAMPLER);
    if (!gpu->gamma) return NULL;
    if (!gpu->gamma_loaded || memcmp(gpu->gamma_data, lut, 256)) {
        if (!upload_texture(gpu, gpu->gamma, lut, 256, 1, 1, true)) return NULL;
        memcpy(gpu->gamma_data, lut, 256);
        gpu->gamma_loaded = true;
    }
    static const gpu_vertex triangle[] = {
        {.position = {-1, 1, 0, 3}, .uv = {0, 0, 1}},
        {.position = {3, 1, 0, 3}, .uv = {2, 0, 1}},
        {.position = {-1, -3, 0, 3}, .uv = {0, 2, 1}}
    };
    gpu_vertex *vertices = reserve(gpu->vertices, &gpu->vertices_capacity, 3, sizeof *vertices);
    if (!vertices) return NULL;
    gpu->vertices = vertices;
    memcpy(gpu->vertices, triangle, sizeof triangle);
    if (!prepare_vertices(gpu, sizeof triangle)) return NULL;
    SDL_GPUTexture *dest = texture_handle(view->tone), *source = texture_handle(view->texture);
    if (!dest || !source) return NULL;
    SDL_GPUCommandBuffer *cmd = SDL_AcquireGPUCommandBuffer(gpu->device);
    if (!cmd) return NULL;
    record_vertices(gpu, cmd, sizeof triangle);
    float tint = infrared ? 75.0f / 255.0f : 1.0f;
    const SDL_FColor mod = {tint, 1, tint, 1};
    SDL_PushGPUFragmentUniformData(cmd, 0, &mod, sizeof mod);
    SDL_GPUColorTargetInfo color = {.texture = dest, .load_op = SDL_GPU_LOADOP_DONT_CARE, .store_op = SDL_GPU_STOREOP_STORE};
    SDL_GPURenderPass *pass = SDL_BeginGPURenderPass(cmd, &color, 1, NULL);
    SDL_BindGPUGraphicsPipeline(pass, gpu->pipeline[PIPE_TONE]);
    SDL_GPUTextureSamplerBinding bindings[] = {{source, gpu->sampler[1]}, {gpu->gamma, gpu->sampler[0]}};
    SDL_BindGPUFragmentSamplers(pass, 0, bindings, SDL_arraysize(bindings));
    SDL_GPUBufferBinding vertex = {.buffer = gpu->buffer};
    SDL_BindGPUVertexBuffers(pass, 0, &vertex, 1);
    SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
    SDL_EndGPURenderPass(pass);
    return SDL_SubmitGPUCommandBuffer(cmd) ? view->tone : NULL;
}

SDL_Surface *raster_gpu_read(SDL_Renderer *renderer, SDL_Texture *texture)
{
    SDL_Texture *previous = SDL_GetRenderTarget(renderer);
    if (!SDL_SetRenderTarget(renderer, texture)) return NULL;
    SDL_Surface *result = SDL_RenderReadPixels(renderer, NULL);
    SDL_SetRenderTarget(renderer, previous);
    return result;
}
