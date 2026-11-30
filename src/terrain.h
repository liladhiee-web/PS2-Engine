#ifndef TERRAIN_H
#define TERRAIN_H

#include "math3d.h"
#include <stdbool.h>

#define TERRAIN_GRID_N 128
#define TERRAIN_CELL   1.0f
#define TERRAIN_HALF   ((TERRAIN_GRID_N - 1) * TERRAIN_CELL * 0.5f)

typedef enum {
    BRUSH_RAISE = 0,
    BRUSH_LOWER,
    BRUSH_SMOOTH,
    BRUSH_FLATTEN,
    BRUSH_NOISE,
    BRUSH_COUNT
} TerrainBrushMode;

typedef struct {
    float heights[TERRAIN_GRID_N * TERRAIN_GRID_N];
    Vec3  normals[TERRAIN_GRID_N * TERRAIN_GRID_N];
    unsigned int tex_id;

    bool tool_active;
    TerrainBrushMode brush_mode;
    float brush_radius;
    float brush_strength;

    bool stroke_active;
    float flatten_target_y;

    bool has_hover;
    Vec3 hover_pos;

    /* GPU VBO cache */
    unsigned int vbo_verts;
    unsigned int vbo_indices;
    float *grid_verts;
    unsigned int *grid_indices;
    int grid_index_count;
    bool vbo_dirty;
} Terrain;

void terrain_init(Terrain *t);
void terrain_init_gl(Terrain *t);
void terrain_free(Terrain *t);

const char *terrain_brush_name(TerrainBrushMode mode);
float terrain_sample_height(const Terrain *t, float x, float z);
bool  terrain_raycast(const Terrain *t, Ray r, float max_dist, Vec3 *out_hit);
void  terrain_sculpt(Terrain *t, Vec3 world_pos, float dt, bool shift_invert);
void  terrain_reset(Terrain *t);
void  terrain_recompute_normals(Terrain *t);

void  terrain_draw(Terrain *t, Vec3 cam_target, bool wireframe);
void  terrain_draw_brush(const Terrain *t);

#endif
