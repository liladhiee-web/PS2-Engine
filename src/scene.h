#ifndef SCENE_H
#define SCENE_H

#include "math3d.h"
#include "mesh.h"
#include "anim_layers.h"
#include "control_rig.h"

#define MAX_SCENE_OBJECTS 256

typedef struct {
    char name[48];
    ShapeType shape;
    int custom_mesh_id; /* -1 for built-in shapes, >= 0 for imported meshes */
    Vec3 pos;
    Vec3 rot;   /* Euler degrees */
    Vec3 scale;
    float color[3];
    bool visible;
    bool expanded;
    bool permanent; /* Cannot be deleted or duplicated (e.g. infinite terrain) */
    int parent; /* -1 for root */
    int parent_bone; /* -1 for parent origin, >= 0 for parent's skeleton bone */
    BonePose *pose;
    AnimPlayer anim;
    AnimLayerStack *anim_layers;
    ControlRig *ctrl_rig;
} SceneObject;

typedef struct {
    SceneObject objs[MAX_SCENE_OBJECTS];
    int count;
    int selected; /* -1 if none */
    int next_id;
} Scene;

void scene_init_default(Scene *s);
void scene_free(Scene *s);
void scene_sync_object_pose(SceneObject *o);
int  scene_add(Scene *s, ShapeType shape, const char *name, int parent_idx);
void scene_delete(Scene *s, int idx);
int  scene_duplicate(Scene *s, int idx);
bool scene_has_children(const Scene *s, int idx);
bool scene_is_ancestor(const Scene *s, int ancestor, int node);
Mat4 scene_local_matrix(const Scene *s, int idx);
Mat4 scene_world_matrix(const Scene *s, int idx);
Mat4 scene_parent_world_matrix(const Scene *s, int idx);
struct Terrain;
void scene_update_ik_constraints(Scene *s);
void scene_apply_ground_ik(const Scene *s, int obj_idx, const struct Terrain *t, float dt);
void scene_evaluate_character_pose(const Scene *s, int obj_idx, const struct Terrain *t, float dt);
void scene_update_animations(Scene *s, float dt);
void scene_update_animations_ex(Scene *s, const struct Terrain *t, float dt);
bool scene_any_anim_playing(const Scene *s);
int  scene_pick(const Scene *s, Ray world_ray);

#endif
