#ifndef MESH_H
#define MESH_H

#include "math3d.h"
#include "rig.h"
#include "anim.h"

typedef enum {
    SHAPE_EMPTY = 0,
    SHAPE_CUBE,
    SHAPE_SPHERE,
    SHAPE_CYLINDER,
    SHAPE_CONE,
    SHAPE_PLANE,
    SHAPE_PYRAMID,
    SHAPE_TORUS,
    SHAPE_FIGHTER,
    SHAPE_GRASS,
    SHAPE_TREE,
    SHAPE_CUSTOM,
    SHAPE_COUNT
} ShapeType;

#define MAX_CUSTOM_MESHES 64

typedef struct {
    Vec3 v[3];
    Vec3 n[3];
    Vec2 uv[3];
} MeshTri;

typedef struct {
    Vec3 bmin, bmax;
    int left_first;
    int tri_count;
} BVHNode;

typedef struct {
    int tri_start;
    int tri_count;
    unsigned int tex_id;
    float color[3];
    bool has_color;
} MeshSubmesh;

typedef struct Mesh {
    MeshTri *tris;
    int tri_count;
    Vec3 bounds_min;
    Vec3 bounds_max;
    Vec3 bounds_center;
    float bound_radius;

    /* GPU VBO + client fallback */
    unsigned int vbo_id;
    unsigned int tex_id;
    float *packed_verts;

    /* Multi-material submeshes */
    MeshSubmesh *submeshes;
    int submesh_count;
    int submesh_cap;

    /* BVH for fast raycasting on complex meshes */
    BVHNode *bvh_nodes;
    int *bvh_indices;
    int bvh_node_count;

    /* Optional skeletal rig & per-vertex skin weights */
    Skeleton *skel;
    SkinVert *skin_verts;
    int skin_vert_cap;

    /* Animations + normalization scale used when sampling bone translations */
    AnimLibrary anims;
    float norm_scale;
    bool alpha_cutout;
} Mesh;

void meshes_init(void);
void meshes_free(void);
const Mesh *mesh_get(ShapeType type);
const Mesh *mesh_get_custom(int custom_id);
const Mesh *mesh_resolve(ShapeType type, int custom_id);
const char *mesh_custom_name(int custom_id);
int         mesh_custom_count(void);
const char *mesh_custom_path(int custom_id);
const char *mesh_custom_tex_path(int custom_id);
int         mesh_find_custom_by_path(const char *filepath);
int  mesh_import_file(const char *filepath, char *out_name, int out_name_cap);
bool mesh_set_custom_texture(int custom_id, const char *img_path);
int  mesh_add_anim_file(ShapeType type, int custom_id, const char *filepath);
Mesh *mesh_resolve_mut(ShapeType type, int custom_id);
void mesh_add_submesh(Mesh *m, int tri_start, int tri_count, unsigned int tex_id,
                      const float *color3);
const char *shape_type_name(ShapeType type);

void mesh_draw(const Mesh *m, bool wireframe);
void mesh_draw_tinted(const Mesh *m, bool wireframe, const float tint[3]);
bool mesh_raycast(const Mesh *m, Mat4 model_mat, Ray world_ray, float *out_dist);

#endif
