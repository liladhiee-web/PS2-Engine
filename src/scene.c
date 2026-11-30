#include "scene.h"
#include <stdio.h>
#include <string.h>

static void set_obj_defaults(SceneObject *o, const char *name, ShapeType shape, int parent) {
    memset(o, 0, sizeof(*o));
    snprintf(o->name, sizeof(o->name), "%s", name);
    o->shape = shape;
    o->custom_mesh_id = -1;
    o->pos = v3(0, 0, 0);
    o->rot = v3(0, 0, 0);
    o->scale = v3(1, 1, 1);
    o->color[0] = 0.78f;
    o->color[1] = 0.78f;
    o->color[2] = 0.82f;
    o->visible = true;
    o->expanded = true;
    o->parent = parent;
}

int scene_add(Scene *s, ShapeType shape, const char *name, int parent_idx) {
    if (s->count >= MAX_SCENE_OBJECTS) return -1;
    int idx = s->count++;
    char buf[48];
    if (name && name[0]) {
        snprintf(buf, sizeof(buf), "%s", name);
    } else {
        snprintf(buf, sizeof(buf), "%s_%02d", shape_type_name(shape), s->next_id++);
    }
    if (parent_idx < -1 || parent_idx >= idx) parent_idx = -1;
    set_obj_defaults(&s->objs[idx], buf, shape, parent_idx);
    if (shape == SHAPE_PLANE) {
        s->objs[idx].scale = v3(4.0f, 1.0f, 4.0f);
    }
    scene_sync_object_pose(&s->objs[idx]);
    return idx;
}

void scene_sync_object_pose(SceneObject *o) {
    if (!o) return;
    if (o->pose) {
        pose_free(o->pose);
        o->pose = NULL;
    }
    const Mesh *m = mesh_resolve(o->shape, o->custom_mesh_id);
    if (m && m->skel && m->skel->count > 0) {
        o->pose = pose_create(m->skel);
    }
}

void scene_free(Scene *s) {
    if (!s) return;
    for (int i = 0; i < s->count; i++) {
        if (s->objs[i].pose) {
            pose_free(s->objs[i].pose);
            s->objs[i].pose = NULL;
        }
    }
}

void scene_init_default(Scene *s) {
    memset(s, 0, sizeof(*s));
    s->selected = -1;
    s->next_id = 1;

    /* Permanent Infinite UE5-Style Red Terrain */
    int terr_id = scene_add(s, SHAPE_EMPTY, "Infinite_Terrain", -1);
    s->objs[terr_id].permanent = true;
    s->objs[terr_id].color[0] = 0.72f;
    s->objs[terr_id].color[1] = 0.25f;
    s->objs[terr_id].color[2] = 0.20f;

    /* Central PS2 Pedestal + floating Crystal */
    int ped = scene_add(s, SHAPE_CYLINDER, "Pedestal", -1);
    s->objs[ped].pos = v3(0.0f, 0.4f, 0.0f);
    s->objs[ped].scale = v3(1.8f, 0.8f, 1.8f);
    s->objs[ped].color[0] = 0.42f;
    s->objs[ped].color[1] = 0.45f;
    s->objs[ped].color[2] = 0.52f;

    int crystal = scene_add(s, SHAPE_PYRAMID, "Energy_Crystal", ped);
    s->objs[crystal].pos = v3(0.0f, 1.6f, 0.0f);
    s->objs[crystal].rot = v3(0.0f, 45.0f, 0.0f);
    s->objs[crystal].scale = v3(0.55f, 1.4f, 0.55f);
    s->objs[crystal].color[0] = 0.20f;
    s->objs[crystal].color[1] = 0.82f;
    s->objs[crystal].color[2] = 0.95f;

    int ring = scene_add(s, SHAPE_TORUS, "Halo_Ring", crystal);
    s->objs[ring].pos = v3(0.0f, 0.0f, 0.0f);
    s->objs[ring].rot = v3(65.0f, 0.0f, 0.0f);
    s->objs[ring].scale = v3(1.6f, 1.6f, 1.6f);
    s->objs[ring].color[0] = 0.95f;
    s->objs[ring].color[1] = 0.68f;
    s->objs[ring].color[2] = 0.18f;

    /* Low-poly Crate */
    int crate = scene_add(s, SHAPE_CUBE, "Supply_Crate", -1);
    s->objs[crate].pos = v3(-2.6f, 0.5f, 1.8f);
    s->objs[crate].rot = v3(0.0f, 22.0f, 0.0f);
    s->objs[crate].color[0] = 0.78f;
    s->objs[crate].color[1] = 0.46f;
    s->objs[crate].color[2] = 0.24f;

    /* Sphere Orb */
    int orb = scene_add(s, SHAPE_SPHERE, "Power_Orb", -1);
    s->objs[orb].pos = v3(2.4f, 0.65f, -1.6f);
    s->objs[orb].scale = v3(1.3f, 1.3f, 1.3f);
    s->objs[orb].color[0] = 0.85f;
    s->objs[orb].color[1] = 0.28f;
    s->objs[orb].color[2] = 0.36f;

    /* Cone Pillar */
    int cone = scene_add(s, SHAPE_CONE, "Beacon_Cone", -1);
    s->objs[cone].pos = v3(2.6f, 0.75f, 2.2f);
    s->objs[cone].scale = v3(1.0f, 1.5f, 1.0f);
    s->objs[cone].color[0] = 0.35f;
    s->objs[cone].color[1] = 0.76f;
    s->objs[cone].color[2] = 0.42f;

    s->selected = crystal;
}

bool scene_has_children(const Scene *s, int idx) {
    for (int i = 0; i < s->count; i++) {
        if (s->objs[i].parent == idx) return true;
    }
    return false;
}

bool scene_is_ancestor(const Scene *s, int ancestor, int node) {
    int cur = node;
    for (int depth = 0; depth < s->count && cur >= 0; depth++) {
        if (cur == ancestor) return true;
        cur = s->objs[cur].parent;
    }
    return false;
}

void scene_delete(Scene *s, int idx) {
    if (idx < 0 || idx >= s->count) return;
    if (s->objs[idx].permanent) return;

    bool to_del[MAX_SCENE_OBJECTS] = {false};
    to_del[idx] = true;
    for (int i = 0; i < s->count; i++) {
        if (scene_is_ancestor(s, idx, i) && !s->objs[i].permanent) {
            to_del[i] = true;
        }
    }

    int remap[MAX_SCENE_OBJECTS];
    int new_count = 0;
    for (int i = 0; i < s->count; i++) {
        if (to_del[i]) {
            if (s->objs[i].pose) {
                pose_free(s->objs[i].pose);
                s->objs[i].pose = NULL;
            }
            remap[i] = -1;
        } else {
            remap[i] = new_count;
            if (new_count != i) {
                s->objs[new_count] = s->objs[i];
            }
            new_count++;
        }
    }

    for (int i = 0; i < new_count; i++) {
        int p = s->objs[i].parent;
        s->objs[i].parent = (p >= 0 && p < s->count) ? remap[p] : -1;
    }

    if (s->selected >= 0 && s->selected < s->count) {
        s->selected = remap[s->selected];
    } else {
        s->selected = -1;
    }
    s->count = new_count;
}

int scene_duplicate(Scene *s, int idx) {
    if (idx < 0 || idx >= s->count || s->count >= MAX_SCENE_OBJECTS) return -1;
    if (s->objs[idx].permanent) return -1;
    SceneObject copy = s->objs[idx];
    int new_idx = s->count++;
    s->objs[new_idx] = copy;
    s->objs[new_idx].pose = copy.pose ? pose_clone(copy.pose) : NULL;
    snprintf(s->objs[new_idx].name, sizeof(s->objs[new_idx].name),
             "%.38s_copy", copy.name);
    s->objs[new_idx].pos.x += 0.6f;
    s->selected = new_idx;
    return new_idx;
}

Mat4 scene_local_matrix(const Scene *s, int idx) {
    if (idx < 0 || idx >= s->count) return m4_identity();
    const SceneObject *o = &s->objs[idx];
    return m4_trs(o->pos, o->rot, o->scale);
}

Mat4 scene_parent_world_matrix(const Scene *s, int idx) {
    if (idx < 0 || idx >= s->count) return m4_identity();
    int p = s->objs[idx].parent;
    if (p < 0 || p >= s->count) return m4_identity();
    return scene_world_matrix(s, p);
}

Mat4 scene_world_matrix(const Scene *s, int idx) {
    if (idx < 0 || idx >= s->count) return m4_identity();
    Mat4 m = scene_local_matrix(s, idx);
    int p = s->objs[idx].parent;
    int guard = 0;
    while (p >= 0 && p < s->count && guard < 32) {
        m = m4_mul(scene_local_matrix(s, p), m);
        p = s->objs[p].parent;
        guard++;
    }
    return m;
}

int scene_pick(const Scene *s, Ray world_ray) {
    int best_idx = -1;
    float best_dist = 1e30f;

    for (int i = 0; i < s->count; i++) {
        if (!s->objs[i].visible) continue;
        if (s->objs[i].shape == SHAPE_EMPTY) continue;
        const Mesh *mesh = mesh_resolve(s->objs[i].shape, s->objs[i].custom_mesh_id);
        Mat4 model = scene_world_matrix(s, i);
        float d = 0.0f;
        if (mesh_raycast(mesh, model, world_ray, &d)) {
            if (d < best_dist) {
                best_dist = d;
                best_idx = i;
            }
        }
    }
    return best_idx;
}
