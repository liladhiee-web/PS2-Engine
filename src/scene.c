#include "scene.h"
#include "terrain.h"
#include <math.h>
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
    o->parent_bone = -1;
    o->anim.clip_idx = -1;
    o->anim.playing = false;
    o->anim.loop = true;
    o->anim.time = 0.0f;
    o->anim.speed = 1.0f;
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
    if (o->anim_layers) {
        anim_layer_stack_free(o->anim_layers);
        o->anim_layers = NULL;
    }
    if (o->ctrl_rig) {
        control_rig_free(o->ctrl_rig);
        o->ctrl_rig = NULL;
    }
    const Mesh *m = mesh_resolve(o->shape, o->custom_mesh_id);
    if (m && m->skel && m->skel->count > 0) {
        o->pose = pose_create(m->skel);
        o->anim_layers = anim_layer_stack_create();
        o->ctrl_rig = control_rig_create();
        o->anim.clip_idx = (m->anims.count > 0) ? 0 : -1;
        o->anim.playing = false;
        o->anim.time = 0.0f;
    } else {
        o->anim.clip_idx = -1;
        o->anim.playing = false;
        o->anim.time = 0.0f;
    }
}

void scene_free(Scene *s) {
    if (!s) return;
    for (int i = 0; i < s->count; i++) {
        if (s->objs[i].pose) {
            pose_free(s->objs[i].pose);
            s->objs[i].pose = NULL;
        }
        if (s->objs[i].anim_layers) {
            anim_layer_stack_free(s->objs[i].anim_layers);
            s->objs[i].anim_layers = NULL;
        }
        if (s->objs[i].ctrl_rig) {
            control_rig_free(s->objs[i].ctrl_rig);
            s->objs[i].ctrl_rig = NULL;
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
            if (s->objs[i].anim_layers) {
                anim_layer_stack_free(s->objs[i].anim_layers);
                s->objs[i].anim_layers = NULL;
            }
            if (s->objs[i].ctrl_rig) {
                control_rig_free(s->objs[i].ctrl_rig);
                s->objs[i].ctrl_rig = NULL;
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
        if (s->objs[i].parent < 0) s->objs[i].parent_bone = -1;
        if (s->objs[i].pose) {
            for (int b = 0; b < MAX_BONES; b++) {
                int tgt = s->objs[i].pose->ik_target_obj[b];
                if (tgt >= 0) {
                    s->objs[i].pose->ik_target_obj[b] = (tgt < s->count) ? remap[tgt] : -1;
                }
            }
        }
        if (s->objs[i].ctrl_rig) {
            for (int k = 0; k < s->objs[i].ctrl_rig->ik_count; k++) {
                int tgt = s->objs[i].ctrl_rig->ik[k].scene_target_obj;
                if (tgt >= 0) {
                    s->objs[i].ctrl_rig->ik[k].scene_target_obj = (tgt < s->count) ? remap[tgt] : -1;
                }
            }
        }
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
    s->objs[new_idx].anim_layers = copy.anim_layers ? anim_layer_stack_clone(copy.anim_layers) : NULL;
    s->objs[new_idx].ctrl_rig = copy.ctrl_rig ? control_rig_clone(copy.ctrl_rig) : NULL;
    snprintf(s->objs[new_idx].name, sizeof(s->objs[new_idx].name),
             "%.38s_copy", copy.name);
    s->objs[new_idx].pos.x += 0.6f;
    s->selected = new_idx;
    return new_idx;
}

static Mat4 scene_bone_offset_matrix(const Scene *s, int child_idx) {
    if (child_idx < 0 || child_idx >= s->count) return m4_identity();
    int p = s->objs[child_idx].parent;
    int pb = s->objs[child_idx].parent_bone;
    if (p < 0 || p >= s->count || pb < 0) return m4_identity();
    const SceneObject *po = &s->objs[p];
    if (!po->pose) return m4_identity();
    const Mesh *pm = mesh_resolve(po->shape, po->custom_mesh_id);
    if (!pm || !pm->skel || pb >= pm->skel->count) return m4_identity();
    pose_compute_matrices(pm->skel, po->pose);
    return po->pose->bone_model[pb];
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
    Mat4 pw = scene_world_matrix(s, p);
    return m4_mul(pw, scene_bone_offset_matrix(s, idx));
}

Mat4 scene_world_matrix(const Scene *s, int idx) {
    if (idx < 0 || idx >= s->count) return m4_identity();
    Mat4 m = scene_local_matrix(s, idx);
    int cur = idx;
    int p = s->objs[idx].parent;
    int guard = 0;
    while (p >= 0 && p < s->count && guard < 32) {
        m = m4_mul(scene_bone_offset_matrix(s, cur), m);
        m = m4_mul(scene_local_matrix(s, p), m);
        cur = p;
        p = s->objs[p].parent;
        guard++;
    }
    return m;
}

void scene_update_ik_constraints(Scene *s) {
    if (!s) return;
    for (int i = 0; i < s->count; i++) {
        SceneObject *o = &s->objs[i];
        if (!o->visible || !o->pose) continue;
        const Mesh *m = mesh_resolve(o->shape, o->custom_mesh_id);
        if (!m || !m->skel || m->skel->count <= 0) continue;

        Mat4 obj_w = scene_world_matrix(s, i);
        for (int b = 0; b < m->skel->count; b++) {
            int tgt = o->pose->ik_target_obj[b];
            if (tgt < 0) continue;
            if (tgt >= s->count || tgt == i) {
                o->pose->ik_target_obj[b] = -1;
                continue;
            }
            if (scene_is_ancestor(s, i, tgt)) continue;

            Mat4 tgt_w = scene_world_matrix(s, tgt);
            Vec3 target_world = v3(tgt_w.m[12], tgt_w.m[13], tgt_w.m[14]);
            int ch = o->pose->ik_chain_len[b];
            if (ch < 1) ch = 1;
            if (ch > 12) ch = 12;
            pose_solve_ik(m->skel, o->pose, obj_w, b, target_world, ch);
        }
    }
}

bool scene_any_anim_playing(const Scene *s) {
    if (!s) return false;
    for (int i = 0; i < s->count; i++) {
        const SceneObject *o = &s->objs[i];
        if (!o->pose) continue;
        if (o->anim.playing && o->anim.clip_idx >= 0) return true;
        if (anim_layers_any_playing(o->anim_layers)) return true;
    }
    return false;
}

static RigGroundSample scene_terrain_ground_sample(const void *ctx, float wx, float wz) {
    const Terrain *t = (const Terrain *)ctx;
    RigGroundSample gs;
    gs.y = t ? terrain_sample_height(t, wx, wz) : 0.0f;
    gs.normal = t ? terrain_sample_normal(t, wx, wz) : v3(0.0f, 1.0f, 0.0f);
    return gs;
}

void scene_apply_ground_ik(const Scene *s, int obj_idx, const struct Terrain *t, float dt) {
    if (!s || obj_idx < 0 || obj_idx >= s->count) return;
    const SceneObject *o = &s->objs[obj_idx];
    if (!o->pose || o->anim.disable_ground_ik) return;
    const Mesh *m = mesh_resolve(o->shape, o->custom_mesh_id);
    if (!m || !m->skel || m->skel->count <= 0) return;
    Mat4 obj_world = scene_world_matrix(s, obj_idx);
    pose_solve_aaa_ground_ik(m->skel, o->pose, obj_world, m->bounds_min.y, dt,
                             scene_terrain_ground_sample, t);
}

static bool crig_has_active_controls(const ControlRig *cr) {
    if (!cr || !cr->enabled) return false;
    for (int k = 0; k < cr->ik_count; k++) {
        if (cr->ik[k].enabled && cr->ik[k].weight > 1e-4f) return true;
    }
    for (int b = 0; b < MAX_BONES; b++) {
        if (cr->bones[b].active && cr->bones[b].weight > 1e-4f) return true;
    }
    return false;
}

static void sync_crig_scene_ik_targets(const Scene *s, int obj_idx, ControlRig *cr) {
    if (!s || !cr) return;
    for (int k = 0; k < cr->ik_count; k++) {
        int tgt = cr->ik[k].scene_target_obj;
        if (tgt >= 0 && tgt < s->count && tgt != obj_idx && !scene_is_ancestor(s, obj_idx, tgt)) {
            Mat4 tw = scene_world_matrix(s, tgt);
            cr->ik[k].space = CRIG_SPACE_WORLD;
            cr->ik[k].target_pos = v3(tw.m[12], tw.m[13], tw.m[14]);
        }
    }
}

void scene_evaluate_character_pose(const Scene *s, int obj_idx, const struct Terrain *t, float dt) {
    if (!s || obj_idx < 0 || obj_idx >= s->count) return;
    const SceneObject *o = &s->objs[obj_idx];
    if (!o->pose) return;
    const Mesh *m = mesh_resolve(o->shape, o->custom_mesh_id);
    if (!m || !m->skel || m->skel->count <= 0) return;

    anim_layers_evaluate(&m->anims, m->skel, m->norm_scale, &o->anim, o->anim_layers, o->pose);

    Mat4 obj_world = scene_world_matrix(s, obj_idx);
    bool run_crig_before = (o->ctrl_rig && o->ctrl_rig->enabled &&
                            o->ctrl_rig->eval_order == CRIG_ORDER_BEFORE_GROUND_IK);

    if (o->ctrl_rig) {
        sync_crig_scene_ik_targets(s, obj_idx, o->ctrl_rig);
    }
    if (run_crig_before) {
        control_rig_evaluate(o->ctrl_rig, m->skel, o->pose, obj_world);
    }
    if (!o->anim.disable_ground_ik) {
        pose_solve_aaa_ground_ik(m->skel, o->pose, obj_world, m->bounds_min.y, dt,
                                 scene_terrain_ground_sample, t);
    }
    if (!run_crig_before && o->ctrl_rig && o->ctrl_rig->enabled) {
        control_rig_evaluate(o->ctrl_rig, m->skel, o->pose, obj_world);
    }
    o->pose->dirty = true;
    pose_compute_matrices(m->skel, o->pose);
}

static bool has_enabled_layer_with_clip(const AnimLayerStack *st, int clip_count) {
    if (!st) return false;
    for (int i = 0; i < st->count; i++) {
        const AnimLayer *l = &st->layers[i];
        if (l->enabled && l->weight > 1e-4f && l->clip_idx >= 0 && l->clip_idx < clip_count) {
            return true;
        }
    }
    return false;
}

void scene_update_animations_ex(Scene *s, const struct Terrain *t, float dt) {
    if (!s) return;
    for (int i = 0; i < s->count; i++) {
        SceneObject *o = &s->objs[i];
        if (!o->pose) continue;
        const Mesh *m = mesh_resolve(o->shape, o->custom_mesh_id);
        if (!m || !m->skel || m->skel->count <= 0) {
            o->anim.clip_idx = -1;
            o->anim.playing = false;
            continue;
        }
        if (o->anim.clip_idx >= m->anims.count) {
            o->anim.clip_idx = -1;
            o->anim.playing = false;
        }

        bool base_playing = (o->anim.clip_idx >= 0 && o->anim.playing);
        bool layer_playing = anim_layers_any_playing(o->anim_layers);
        bool crig_live = crig_has_active_controls(o->ctrl_rig);
        bool any_layer_clip = has_enabled_layer_with_clip(o->anim_layers, m->anims.count);
        if (!base_playing && !layer_playing && !crig_live) continue;

        float spd = (o->anim.speed != 0.0f) ? o->anim.speed : 1.0f;
        if (base_playing) {
            const AnimClip *clip = &m->anims.clips[o->anim.clip_idx];
            o->anim.time += dt * spd;
            if (clip->duration > 1e-4f) {
                if (o->anim.time > clip->duration) {
                    if (o->anim.loop) {
                        o->anim.time = fmodf(o->anim.time, clip->duration);
                    } else {
                        o->anim.time = clip->duration;
                        o->anim.playing = false;
                    }
                } else if (o->anim.time < 0.0f) {
                    if (o->anim.loop) {
                        o->anim.time = clip->duration + fmodf(o->anim.time, clip->duration);
                    } else {
                        o->anim.time = 0.0f;
                        o->anim.playing = false;
                    }
                }
            } else {
                o->anim.time = 0.0f;
            }
        }
        if (o->anim_layers) {
            anim_layers_advance(o->anim_layers, &m->anims, dt);
        }

        if (base_playing || layer_playing || any_layer_clip || o->anim.clip_idx >= 0) {
            scene_evaluate_character_pose(s, i, t, (base_playing || layer_playing) ? fabsf(dt * spd) : 0.0f);
        } else if (crig_live && o->ctrl_rig) {
            Mat4 obj_w = scene_world_matrix(s, i);
            sync_crig_scene_ik_targets(s, i, o->ctrl_rig);
            pose_reset(o->pose);
            control_rig_evaluate(o->ctrl_rig, m->skel, o->pose, obj_w);
        }
    }
}

void scene_update_animations(Scene *s, float dt) {
    scene_update_animations_ex(s, NULL, dt);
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
        bool hit = false;

        if (s->objs[i].pose && s->objs[i].pose->skin_buf &&
            s->objs[i].pose->skin_vert_count == mesh->tri_count * 3 &&
            mesh->tri_count > 0) {
            Mat4 inv;
            if (m4_inverse(model, &inv)) {
                Ray lr;
                lr.origin = m4_mul_point(inv, world_ray.origin);
                lr.dir = m4_mul_dir(inv, world_ray.dir);
                float dlen = v3_len(lr.dir);
                if (dlen > 1e-6f) {
                    lr.dir = v3_scale(lr.dir, 1.0f / dlen);
                    float best_t = 1e30f;
                    const float *sb = s->objs[i].pose->skin_buf;
                    for (int t = 0; t < mesh->tri_count; t++) {
                        int o0 = (t * 3 + 0) * 8;
                        int o1 = (t * 3 + 1) * 8;
                        int o2 = (t * 3 + 2) * 8;
                        Vec3 v0 = v3(sb[o0], sb[o0 + 1], sb[o0 + 2]);
                        Vec3 v1 = v3(sb[o1], sb[o1 + 1], sb[o1 + 2]);
                        Vec3 v2 = v3(sb[o2], sb[o2 + 1], sb[o2 + 2]);
                        float ht;
                        if (ray_triangle(lr, v0, v1, v2, &ht) && ht < best_t) {
                            best_t = ht;
                            hit = true;
                        }
                    }
                    if (hit) {
                        Vec3 wh = m4_mul_point(model, v3_add(lr.origin, v3_scale(lr.dir, best_t)));
                        d = v3_len(v3_sub(wh, world_ray.origin));
                    }
                }
            }
        } else {
            hit = mesh_raycast(mesh, model, world_ray, &d);
        }

        if (hit && d < best_dist) {
            best_dist = d;
            best_idx = i;
        }
    }
    return best_idx;
}
