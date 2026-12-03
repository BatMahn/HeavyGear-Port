#ifndef HG_RASTER_GPU_H
#define HG_RASTER_GPU_H

#include "raster.h"
#include <SDL3/SDL.h>

typedef struct raster_gpu raster_gpu;

typedef struct {
    SDL_Texture *texture;
    SDL_GPUTexture *depth;
    SDL_Texture *tone;
    int tone_w, tone_h;
} raster_gpu_view;

/* The window's renderer and the mission targets use the same SDL GPU device. */
SDL_Renderer *raster_gpu_renderer(SDL_Window *window, const char *driver);
raster_gpu *raster_gpu_create(SDL_Renderer *renderer);
void raster_gpu_destroy(raster_gpu *gpu);
bool raster_gpu_make_view(raster_gpu *gpu, raster_gpu_view *view, raster_target *target, int w, int h);
void raster_gpu_free_view(raster_gpu *gpu, raster_gpu_view *view);
void raster_gpu_begin(raster_gpu *gpu);
bool raster_gpu_end(raster_gpu *gpu, const raster_gpu_view *view, const raster_target *target);
SDL_Texture *raster_gpu_tone(raster_gpu *gpu, raster_gpu_view *view, int w, int h, const uint8_t *lut, bool infrared);
SDL_Surface *raster_gpu_read(SDL_Renderer *renderer, SDL_Texture *texture);

#endif
