#ifndef TERRAIN_H
#define TERRAIN_H

#include "math3d.h"
#include <stdint.h>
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
    BRUSH_GRASS,
    BRUSH_TREE,
    BRUSH_COUNT
} TerrainBrushMode;

#define MAX_VISIBLE_GRASS_CLUMPS 16384
#define MAX_VISIBLE_TREES        4096

typedef struct {
    float x, y, z;
    float yaw;
    float width;
    float height;
    float phase;
    float cr, cg, cb;
} GrassClump;

typedef struct Terrain {
    float heights[TERRAIN_GRID_N * TERRAIN_GRID_N];
    Vec3  normals[TERRAIN_GRID_N * TERRAIN_GRID_N];
    uint8_t grass_density[TERRAIN_GRID_N * TERRAIN_GRID_N]; /* 0..4 clumps/cell */
    uint8_t tree_density[TERRAIN_GRID_N * TERRAIN_GRID_N];  /* 0..1 pine tree/cell */
    unsigned int tex_id;
    unsigned int grass_tex_id;
    unsigned int tree_tex_id;

    bool tool_active;
    TerrainBrushMode brush_mode;
    float brush_radius;
    float brush_strength;
    bool grass_enabled;
    bool trees_enabled;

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

    /* Real-time 3D Grass VBO + visible clump cache */
    unsigned int grass_vbo;
    float *grass_verts;
    int grass_vert_count;
    int grass_vert_cap;
    GrassClump *grass_clumps;
    int grass_clump_count;
    bool grass_dirty;
    float grass_wind_time;
    float grass_anim_accum;
    Vec3 grass_last_cam;

    /* Real-time 3D Tree VBO + visible instance cache */
    unsigned int tree_vbo;
    float *tree_verts;
    int tree_vert_count;
    int tree_vert_cap;
    GrassClump *tree_clumps;
    int tree_clump_count;
    bool tree_dirty;
    float tree_anim_accum;
    Vec3 tree_last_cam;
} Terrain;

void terrain_init(Terrain *t);
void terrain_init_gl(Terrain *t);
void terrain_free(Terrain *t);

const char *terrain_brush_name(TerrainBrushMode mode);
float terrain_sample_height(const Terrain *t, float x, float z);
Vec3  terrain_sample_normal(const Terrain *t, float x, float z);
bool  terrain_raycast(const Terrain *t, Ray r, float max_dist, Vec3 *out_hit);
void  terrain_sculpt(Terrain *t, Vec3 world_pos, float dt, bool shift_invert);
void  terrain_reset(Terrain *t);
void  terrain_recompute_normals(Terrain *t);
void  terrain_fill_grass_area(Terrain *t, Vec3 center, float radius, uint8_t density);
void  terrain_clear_grass(Terrain *t);
void  terrain_update_grass(Terrain *t, Vec3 cam_target, float dt);

void  terrain_fill_trees_area(Terrain *t, Vec3 center, float radius, uint8_t density);
void  terrain_clear_trees(Terrain *t);
void  terrain_update_trees(Terrain *t, Vec3 cam_target, float dt);

void  terrain_draw(Terrain *t, Vec3 cam_target, bool wireframe);
void  terrain_draw_grass(const Terrain *t, bool wireframe, bool depth_only);
void  terrain_draw_trees(const Terrain *t, bool wireframe, bool depth_only);
void  terrain_draw_brush(const Terrain *t);

#endif
