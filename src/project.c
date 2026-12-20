#include "project.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PROJECT_MAGIC "PS2SCN01"
#define PROJECT_VERSION 5u

static void snapshot_free(ProjectSnapshot *s) {
    if (!s) return;
    if (s->objs) {
        for (int i = 0; i < s->count; i++) {
            free(s->objs[i].pos_delta);
            free(s->objs[i].rot_delta);
            free(s->objs[i].ik_target_obj);
            free(s->objs[i].ik_chain_len);
            anim_layer_stack_free(s->objs[i].anim_layers);
            control_rig_free(s->objs[i].ctrl_rig);
        }
        free(s->objs);
        s->objs = NULL;
    }
    free(s->terrain_heights);
    s->terrain_heights = NULL;
    free(s->grass_density);
    s->grass_density = NULL;
    free(s->tree_density);
    s->tree_density = NULL;
    s->count = 0;
}

static bool snapshot_capture(ProjectSnapshot *out, uint64_t id,
                             const Scene *scene, const Terrain *terrain,
                             const SkySystem *sky, const EngineSettings *settings) {
    memset(out, 0, sizeof(*out));
    out->id = id;
    out->count = scene->count;
    out->selected = scene->selected;
    out->next_id = scene->next_id;
    out->selected_bone = settings ? settings->selected_bone : -1;
    out->sun_elevation = sky->sun_elevation;
    out->sun_azimuth = sky->sun_azimuth;
    out->clouds_enabled = sky->clouds_enabled;
    out->shadows_enabled = sky->shadows_enabled;

    size_t th_size = (size_t)TERRAIN_GRID_N * (size_t)TERRAIN_GRID_N * sizeof(float);
    out->terrain_heights = (float *)malloc(th_size);
    if (!out->terrain_heights) return false;
    memcpy(out->terrain_heights, terrain->heights, th_size);

    size_t gd_size = (size_t)TERRAIN_GRID_N * (size_t)TERRAIN_GRID_N;
    out->grass_density = (uint8_t *)malloc(gd_size);
    out->tree_density = (uint8_t *)malloc(gd_size);
    if (!out->grass_density || !out->tree_density) {
        snapshot_free(out);
        return false;
    }
    memcpy(out->grass_density, terrain->grass_density, gd_size);
    memcpy(out->tree_density, terrain->tree_density, gd_size);

    if (out->count > 0) {
        out->objs = (SnapObj *)calloc((size_t)out->count, sizeof(SnapObj));
        if (!out->objs) {
            snapshot_free(out);
            return false;
        }
        for (int i = 0; i < out->count; i++) {
            const SceneObject *src = &scene->objs[i];
            out->objs[i].obj = *src;
            out->objs[i].obj.pose = NULL;
            out->objs[i].obj.anim_layers = NULL;
            out->objs[i].obj.ctrl_rig = NULL;
            out->objs[i].anim_layers = src->anim_layers ? anim_layer_stack_clone(src->anim_layers) : NULL;
            out->objs[i].ctrl_rig = src->ctrl_rig ? control_rig_clone(src->ctrl_rig) : NULL;
            if (src->pose) {
                const Mesh *m = mesh_resolve(src->shape, src->custom_mesh_id);
                int bcnt = (m && m->skel) ? m->skel->count : 0;
                if (bcnt > 0 && bcnt <= MAX_BONES) {
                    out->objs[i].pose_bone_count = bcnt;
                    out->objs[i].pos_delta = (Vec3 *)malloc((size_t)bcnt * sizeof(Vec3));
                    out->objs[i].rot_delta = (Quat *)malloc((size_t)bcnt * sizeof(Quat));
                    out->objs[i].ik_target_obj = (int *)malloc((size_t)bcnt * sizeof(int));
                    out->objs[i].ik_chain_len = (int *)malloc((size_t)bcnt * sizeof(int));
                    if (!out->objs[i].pos_delta || !out->objs[i].rot_delta ||
                        !out->objs[i].ik_target_obj || !out->objs[i].ik_chain_len) {
                        snapshot_free(out);
                        return false;
                    }
                    memcpy(out->objs[i].pos_delta, src->pose->local_pos_delta, (size_t)bcnt * sizeof(Vec3));
                    memcpy(out->objs[i].rot_delta, src->pose->local_rot_delta, (size_t)bcnt * sizeof(Quat));
                    memcpy(out->objs[i].ik_target_obj, src->pose->ik_target_obj, (size_t)bcnt * sizeof(int));
                    memcpy(out->objs[i].ik_chain_len, src->pose->ik_chain_len, (size_t)bcnt * sizeof(int));
                }
            }
        }
    }
    return true;
}

static bool snapshot_matches_live(const ProjectSnapshot *s, const Scene *scene,
                                  const Terrain *terrain, const SkySystem *sky) {
    if (s->count != scene->count) return false;
    if (s->sun_elevation != sky->sun_elevation) return false;
    if (s->sun_azimuth != sky->sun_azimuth) return false;
    if (s->clouds_enabled != sky->clouds_enabled) return false;
    if (s->shadows_enabled != sky->shadows_enabled) return false;

    size_t th_size = (size_t)TERRAIN_GRID_N * (size_t)TERRAIN_GRID_N * sizeof(float);
    if (memcmp(s->terrain_heights, terrain->heights, th_size) != 0) return false;
    size_t gd_size = (size_t)TERRAIN_GRID_N * (size_t)TERRAIN_GRID_N;
    if (s->grass_density && memcmp(s->grass_density, terrain->grass_density, gd_size) != 0) return false;
    if (s->tree_density && memcmp(s->tree_density, terrain->tree_density, gd_size) != 0) return false;

    for (int i = 0; i < s->count; i++) {
        const SceneObject *a = &s->objs[i].obj;
        const SceneObject *b = &scene->objs[i];
        if (strcmp(a->name, b->name) != 0) return false;
        if (a->shape != b->shape || a->custom_mesh_id != b->custom_mesh_id) return false;
        if (a->visible != b->visible || a->expanded != b->expanded ||
            a->permanent != b->permanent || a->parent != b->parent ||
            a->parent_bone != b->parent_bone) return false;
        if (a->anim.clip_idx != b->anim.clip_idx || a->anim.loop != b->anim.loop ||
            a->anim.disable_hands != b->anim.disable_hands ||
            a->anim.disable_ground_ik != b->anim.disable_ground_ik ||
            a->anim.speed != b->anim.speed || a->anim.time != b->anim.time) return false;
        if (memcmp(&a->pos, &b->pos, sizeof(Vec3)) != 0) return false;
        if (memcmp(&a->rot, &b->rot, sizeof(Vec3)) != 0) return false;
        if (memcmp(&a->scale, &b->scale, sizeof(Vec3)) != 0) return false;
        if (memcmp(a->color, b->color, sizeof(a->color)) != 0) return false;

        int bcnt = s->objs[i].pose_bone_count;
        const Mesh *m = mesh_resolve(b->shape, b->custom_mesh_id);
        int live_bcnt = (b->pose && m && m->skel) ? m->skel->count : 0;
        if (bcnt != live_bcnt) return false;
        if (bcnt > 0) {
            if (memcmp(s->objs[i].pos_delta, b->pose->local_pos_delta, (size_t)bcnt * sizeof(Vec3)) != 0)
                return false;
            if (memcmp(s->objs[i].rot_delta, b->pose->local_rot_delta, (size_t)bcnt * sizeof(Quat)) != 0)
                return false;
            if (memcmp(s->objs[i].ik_target_obj, b->pose->ik_target_obj, (size_t)bcnt * sizeof(int)) != 0)
                return false;
            if (memcmp(s->objs[i].ik_chain_len, b->pose->ik_chain_len, (size_t)bcnt * sizeof(int)) != 0)
                return false;
        }
        if ((s->objs[i].anim_layers == NULL) != (b->anim_layers == NULL)) return false;
        if (s->objs[i].anim_layers && b->anim_layers &&
            memcmp(s->objs[i].anim_layers, b->anim_layers, sizeof(AnimLayerStack)) != 0)
            return false;
        if ((s->objs[i].ctrl_rig == NULL) != (b->ctrl_rig == NULL)) return false;
        if (s->objs[i].ctrl_rig && b->ctrl_rig &&
            memcmp(s->objs[i].ctrl_rig, b->ctrl_rig, sizeof(ControlRig)) != 0)
            return false;
    }
    return true;
}

static void snapshot_restore(const ProjectSnapshot *s, Scene *scene, Terrain *terrain,
                             SkySystem *sky, EngineSettings *settings) {
    scene_free(scene);
    memset(scene, 0, sizeof(*scene));
    scene->count = s->count;
    scene->selected = (s->selected >= 0 && s->selected < s->count) ? s->selected : -1;
    scene->next_id = s->next_id;

    for (int i = 0; i < s->count; i++) {
        AnimPlayer saved_anim = s->objs[i].obj.anim;
        scene->objs[i] = s->objs[i].obj;
        scene->objs[i].pose = NULL;
        scene->objs[i].anim_layers = NULL;
        scene->objs[i].ctrl_rig = NULL;
        scene_sync_object_pose(&scene->objs[i]);
        scene->objs[i].anim = saved_anim;
        scene->objs[i].anim.playing = false;
        if (s->objs[i].anim_layers) {
            anim_layer_stack_free(scene->objs[i].anim_layers);
            scene->objs[i].anim_layers = anim_layer_stack_clone(s->objs[i].anim_layers);
        }
        if (s->objs[i].ctrl_rig) {
            control_rig_free(scene->objs[i].ctrl_rig);
            scene->objs[i].ctrl_rig = control_rig_clone(s->objs[i].ctrl_rig);
        }
        if (scene->objs[i].pose && s->objs[i].pose_bone_count > 0) {
            const Mesh *m = mesh_resolve(scene->objs[i].shape, scene->objs[i].custom_mesh_id);
            int bcnt = (m && m->skel) ? m->skel->count : 0;
            int n = (s->objs[i].pose_bone_count < bcnt) ? s->objs[i].pose_bone_count : bcnt;
            if (n > 0) {
                memcpy(scene->objs[i].pose->local_pos_delta, s->objs[i].pos_delta, (size_t)n * sizeof(Vec3));
                memcpy(scene->objs[i].pose->local_rot_delta, s->objs[i].rot_delta, (size_t)n * sizeof(Quat));
                memcpy(scene->objs[i].pose->ik_target_obj, s->objs[i].ik_target_obj, (size_t)n * sizeof(int));
                memcpy(scene->objs[i].pose->ik_chain_len, s->objs[i].ik_chain_len, (size_t)n * sizeof(int));
                scene->objs[i].pose->dirty = true;
                pose_compute_matrices(m->skel, scene->objs[i].pose);
            }
        }
    }

    size_t th_size = (size_t)TERRAIN_GRID_N * (size_t)TERRAIN_GRID_N * sizeof(float);
    memcpy(terrain->heights, s->terrain_heights, th_size);
    if (s->grass_density) {
        memcpy(terrain->grass_density, s->grass_density, (size_t)TERRAIN_GRID_N * (size_t)TERRAIN_GRID_N);
        terrain->grass_dirty = true;
    }
    if (s->tree_density) {
        memcpy(terrain->tree_density, s->tree_density, (size_t)TERRAIN_GRID_N * (size_t)TERRAIN_GRID_N);
        terrain->tree_dirty = true;
    }
    terrain_recompute_normals(terrain);
    terrain->vbo_dirty = true;

    sky->sun_elevation = s->sun_elevation;
    sky->sun_azimuth = s->sun_azimuth;
    sky->clouds_enabled = s->clouds_enabled;
    sky->shadows_enabled = s->shadows_enabled;
    sky_update(sky, 0.0f);

    if (settings) {
        settings->selected_bone = s->selected_bone;
        settings->hover_bone = -1;
    }
}

void history_init(HistoryState *h, const Scene *scene, const Terrain *terrain,
                  const SkySystem *sky, const EngineSettings *settings) {
    history_free(h);
    h->next_snap_id = 1;
    if (snapshot_capture(&h->steps[0], h->next_snap_id++, scene, terrain, sky, settings)) {
        h->count = 1;
        h->cur = 0;
        h->saved_snap_id = h->steps[0].id;
    }
}

void history_free(HistoryState *h) {
    if (!h) return;
    for (int i = 0; i < h->count; i++) {
        snapshot_free(&h->steps[i]);
    }
    memset(h, 0, sizeof(*h));
}

void history_commit_if_changed(HistoryState *h, const Scene *scene, const Terrain *terrain,
                               const SkySystem *sky, const EngineSettings *settings) {
    if (!h) return;
    if (h->count == 0) {
        history_init(h, scene, terrain, sky, settings);
        return;
    }
    if (snapshot_matches_live(&h->steps[h->cur], scene, terrain, sky)) {
        return;
    }

    /* Drop any forward redo steps */
    for (int i = h->cur + 1; i < h->count; i++) {
        snapshot_free(&h->steps[i]);
    }
    h->count = h->cur + 1;

    if (h->count >= MAX_HISTORY_STEPS) {
        snapshot_free(&h->steps[0]);
        memmove(&h->steps[0], &h->steps[1], (size_t)(MAX_HISTORY_STEPS - 1) * sizeof(ProjectSnapshot));
        memset(&h->steps[MAX_HISTORY_STEPS - 1], 0, sizeof(ProjectSnapshot));
        h->count = MAX_HISTORY_STEPS - 1;
        h->cur = h->count - 1;
    }

    if (snapshot_capture(&h->steps[h->count], h->next_snap_id++, scene, terrain, sky, settings)) {
        h->cur = h->count;
        h->count++;
    }
}

bool history_can_undo(const HistoryState *h) {
    return h && h->count > 0 && h->cur > 0;
}

bool history_can_redo(const HistoryState *h) {
    return h && h->cur >= 0 && (h->cur + 1) < h->count;
}

bool history_undo(HistoryState *h, Scene *scene, Terrain *terrain,
                  SkySystem *sky, EngineSettings *settings) {
    if (!history_can_undo(h)) return false;
    h->cur--;
    snapshot_restore(&h->steps[h->cur], scene, terrain, sky, settings);
    return true;
}

bool history_redo(HistoryState *h, Scene *scene, Terrain *terrain,
                  SkySystem *sky, EngineSettings *settings) {
    if (!history_can_redo(h)) return false;
    h->cur++;
    snapshot_restore(&h->steps[h->cur], scene, terrain, sky, settings);
    return true;
}

void history_mark_saved(HistoryState *h) {
    if (!h || h->count == 0 || h->cur < 0 || h->cur >= h->count) return;
    h->saved_snap_id = h->steps[h->cur].id;
}

bool history_is_dirty(const HistoryState *h) {
    if (!h || h->count == 0 || h->cur < 0 || h->cur >= h->count) return false;
    return h->steps[h->cur].id != h->saved_snap_id;
}

static bool write_exact(FILE *f, const void *buf, size_t sz) {
    if (sz == 0) return true;
    return fwrite(buf, 1, sz, f) == sz;
}

static bool read_exact(FILE *f, void *buf, size_t sz) {
    if (sz == 0) return true;
    return fread(buf, 1, sz, f) == sz;
}

static bool write_str(FILE *f, const char *s) {
    uint32_t len = s ? (uint32_t)strlen(s) : 0u;
    if (!write_exact(f, &len, sizeof(len))) return false;
    return write_exact(f, s, (size_t)len);
}

static bool read_str(FILE *f, char *out, size_t cap) {
    uint32_t len = 0;
    if (!read_exact(f, &len, sizeof(len))) return false;
    if (len > 4096u) return false;
    size_t to_read = (size_t)len;
    size_t keep = (to_read < cap - 1) ? to_read : (cap - 1);
    if (keep > 0 && !read_exact(f, out, keep)) return false;
    out[keep] = '\0';
    if (to_read > keep) {
        if (fseek(f, (long)(to_read - keep), SEEK_CUR) != 0) return false;
    }
    return true;
}

bool project_save_file(const char *path, const Scene *scene, const Terrain *terrain,
                       const SkySystem *sky, const ViewportCam *cam,
                       const EngineSettings *settings) {
    if (!path || !path[0] || !scene || !terrain || !sky || !cam) return false;
    FILE *f = fopen(path, "wb");
    if (!f) return false;

    bool ok = true;
    uint32_t ver = PROJECT_VERSION;
    ok = ok && write_exact(f, PROJECT_MAGIC, 8);
    ok = ok && write_exact(f, &ver, sizeof(ver));

    /* Settings & camera */
    int32_t sb = settings ? (int32_t)settings->selected_bone : -1;
    int32_t ik = settings ? (int32_t)settings->ik_chain_len : 3;
    uint8_t flags[5] = {
        settings ? (uint8_t)settings->show_bones : 1u,
        settings ? (uint8_t)settings->pose_mode : 0u,
        settings ? (uint8_t)settings->wireframe : 0u,
        settings ? (uint8_t)settings->show_grid : 0u,
        settings ? (uint8_t)settings->ps2_fx : 1u
    };
    ok = ok && write_exact(f, &sb, sizeof(sb));
    ok = ok && write_exact(f, &ik, sizeof(ik));
    ok = ok && write_exact(f, flags, sizeof(flags));
    ok = ok && write_exact(f, cam, sizeof(*cam));

    /* Sky */
    uint8_t sky_flags[2] = {
        (uint8_t)(sky->clouds_enabled ? 1 : 0),
        (uint8_t)(sky->shadows_enabled ? 1 : 0)
    };
    ok = ok && write_exact(f, &sky->sun_elevation, sizeof(float));
    ok = ok && write_exact(f, &sky->sun_azimuth, sizeof(float));
    ok = ok && write_exact(f, sky_flags, sizeof(sky_flags));

    /* Terrain + Grass + Tree density */
    ok = ok && write_exact(f, terrain->heights, (size_t)TERRAIN_GRID_N * TERRAIN_GRID_N * sizeof(float));
    ok = ok && write_exact(f, terrain->grass_density, (size_t)TERRAIN_GRID_N * TERRAIN_GRID_N);
    ok = ok && write_exact(f, terrain->tree_density, (size_t)TERRAIN_GRID_N * TERRAIN_GRID_N);

    /* Custom mesh asset paths */
    int32_t asset_cnt = (int32_t)mesh_custom_count();
    ok = ok && write_exact(f, &asset_cnt, sizeof(asset_cnt));
    for (int i = 0; i < asset_cnt && ok; i++) {
        ok = ok && write_str(f, mesh_custom_path(i));
        ok = ok && write_str(f, mesh_custom_tex_path(i));
    }

    /* Scene objects */
    int32_t cnt = (int32_t)scene->count;
    int32_t sel = (int32_t)scene->selected;
    int32_t nid = (int32_t)scene->next_id;
    ok = ok && write_exact(f, &cnt, sizeof(cnt));
    ok = ok && write_exact(f, &sel, sizeof(sel));
    ok = ok && write_exact(f, &nid, sizeof(nid));

    for (int i = 0; i < scene->count && ok; i++) {
        const SceneObject *o = &scene->objs[i];
        int32_t shape = (int32_t)o->shape;
        int32_t cmid = (int32_t)o->custom_mesh_id;
        int32_t par = (int32_t)o->parent;
        int32_t pbone = (int32_t)o->parent_bone;
        uint8_t oflags[3] = {
            (uint8_t)(o->visible ? 1 : 0),
            (uint8_t)(o->expanded ? 1 : 0),
            (uint8_t)(o->permanent ? 1 : 0)
        };
        ok = ok && write_exact(f, o->name, sizeof(o->name));
        ok = ok && write_exact(f, &shape, sizeof(shape));
        ok = ok && write_exact(f, &cmid, sizeof(cmid));
        ok = ok && write_exact(f, &o->pos, sizeof(Vec3));
        ok = ok && write_exact(f, &o->rot, sizeof(Vec3));
        ok = ok && write_exact(f, &o->scale, sizeof(Vec3));
        ok = ok && write_exact(f, o->color, sizeof(o->color));
        ok = ok && write_exact(f, oflags, sizeof(oflags));
        ok = ok && write_exact(f, &par, sizeof(par));
        ok = ok && write_exact(f, &pbone, sizeof(pbone));

        const Mesh *m = mesh_resolve(o->shape, o->custom_mesh_id);
        int32_t bcnt = (o->pose && m && m->skel) ? (int32_t)m->skel->count : 0;
        if (bcnt > MAX_BONES) bcnt = MAX_BONES;
        ok = ok && write_exact(f, &bcnt, sizeof(bcnt));
        if (bcnt > 0) {
            ok = ok && write_exact(f, o->pose->local_pos_delta, (size_t)bcnt * sizeof(Vec3));
            ok = ok && write_exact(f, o->pose->local_rot_delta, (size_t)bcnt * sizeof(Quat));
            ok = ok && write_exact(f, o->pose->ik_target_obj, (size_t)bcnt * sizeof(int));
            ok = ok && write_exact(f, o->pose->ik_chain_len, (size_t)bcnt * sizeof(int));
        }

        /* v3: Object animation player & external animation files */
        int32_t aclip = (int32_t)o->anim.clip_idx;
        uint8_t aflags[2] = {
            (uint8_t)(o->anim.playing ? 1 : 0),
            (uint8_t)((o->anim.loop ? 1 : 0) |
                      (o->anim.disable_hands ? 2 : 0) |
                      (o->anim.disable_ground_ik ? 4 : 0))
        };
        ok = ok && write_exact(f, &aclip, sizeof(aclip));
        ok = ok && write_exact(f, aflags, sizeof(aflags));
        ok = ok && write_exact(f, &o->anim.time, sizeof(float));
        ok = ok && write_exact(f, &o->anim.speed, sizeof(float));

        const char *ext_paths[64];
        int32_t ext_cnt = 0;
        if (m && m->anims.count > 0) {
            for (int ac = 0; ac < m->anims.count && ext_cnt < 64; ac++) {
                const char *sp = m->anims.clips[ac].source_path;
                if (!sp || !sp[0]) continue;
                bool dup = false;
                for (int k = 0; k < ext_cnt; k++) {
                    if (_stricmp(ext_paths[k], sp) == 0) { dup = true; break; }
                }
                if (!dup) ext_paths[ext_cnt++] = sp;
            }
        }
        ok = ok && write_exact(f, &ext_cnt, sizeof(ext_cnt));
        for (int k = 0; k < ext_cnt && ok; k++) {
            ok = ok && write_str(f, ext_paths[k]);
        }
    }

    fclose(f);
    return ok;
}

bool project_load_file(const char *path, Scene *scene, Terrain *terrain,
                       SkySystem *sky, ViewportCam *cam,
                       EngineSettings *settings) {
    if (!path || !path[0] || !scene || !terrain || !sky || !cam) return false;
    FILE *f = fopen(path, "rb");
    if (!f) return false;

    char magic[8] = {0};
    uint32_t ver = 0;
    if (!read_exact(f, magic, 8) || memcmp(magic, PROJECT_MAGIC, 8) != 0 ||
        !read_exact(f, &ver, sizeof(ver)) || (ver < 1u || ver > PROJECT_VERSION)) {
        fclose(f);
        return false;
    }

    int32_t sb = -1, ik = 3;
    uint8_t flags[5] = {1, 0, 0, 0, 1};
    ViewportCam loaded_cam;
    float elev = 35.0f, azim = 140.0f;
    uint8_t sky_flags[2] = {1, 1};
    size_t th_size = (size_t)TERRAIN_GRID_N * (size_t)TERRAIN_GRID_N * sizeof(float);
    size_t gd_size = (size_t)TERRAIN_GRID_N * (size_t)TERRAIN_GRID_N;
    float *loaded_heights = (float *)malloc(th_size);
    uint8_t *loaded_grass = (uint8_t *)calloc(gd_size, 1);
    uint8_t *loaded_trees = (uint8_t *)calloc(gd_size, 1);
    if (!loaded_heights || !loaded_grass || !loaded_trees) {
        free(loaded_heights);
        free(loaded_grass);
        free(loaded_trees);
        fclose(f);
        return false;
    }

    bool ok = true;
    ok = ok && read_exact(f, &sb, sizeof(sb));
    ok = ok && read_exact(f, &ik, sizeof(ik));
    ok = ok && read_exact(f, flags, sizeof(flags));
    ok = ok && read_exact(f, &loaded_cam, sizeof(loaded_cam));
    ok = ok && read_exact(f, &elev, sizeof(float));
    ok = ok && read_exact(f, &azim, sizeof(float));
    ok = ok && read_exact(f, sky_flags, sizeof(sky_flags));
    ok = ok && read_exact(f, loaded_heights, th_size);
    if (ver >= 4u) {
        ok = ok && read_exact(f, loaded_grass, gd_size);
    }
    if (ver >= 5u) {
        ok = ok && read_exact(f, loaded_trees, gd_size);
    }

    int32_t asset_cnt = 0;
    ok = ok && read_exact(f, &asset_cnt, sizeof(asset_cnt));
    if (!ok || asset_cnt < 0 || asset_cnt > MAX_CUSTOM_MESHES) {
        free(loaded_heights);
        free(loaded_grass);
        free(loaded_trees);
        fclose(f);
        return false;
    }

    int remap[MAX_CUSTOM_MESHES];
    for (int i = 0; i < MAX_CUSTOM_MESHES; i++) remap[i] = -1;
    for (int i = 0; i < asset_cnt && ok; i++) {
        char mpath[MAX_PATH] = {0};
        char tpath[MAX_PATH] = {0};
        ok = ok && read_str(f, mpath, sizeof(mpath));
        ok = ok && read_str(f, tpath, sizeof(tpath));
        if (!ok) break;
        if (mpath[0]) {
            int cid = mesh_find_custom_by_path(mpath);
            if (cid < 0) {
                char tmp_name[48];
                cid = mesh_import_file(mpath, tmp_name, sizeof(tmp_name));
            }
            if (cid >= 0 && tpath[0]) {
                const char *cur_tex = mesh_custom_tex_path(cid);
                if (!cur_tex[0] || _stricmp(cur_tex, tpath) != 0) {
                    mesh_set_custom_texture(cid, tpath);
                }
            }
            remap[i] = cid;
        }
    }

    int32_t cnt = 0, sel = -1, nid = 1;
    ok = ok && read_exact(f, &cnt, sizeof(cnt));
    ok = ok && read_exact(f, &sel, sizeof(sel));
    ok = ok && read_exact(f, &nid, sizeof(nid));
    if (!ok || cnt < 0 || cnt > MAX_SCENE_OBJECTS) {
        free(loaded_heights);
        free(loaded_grass);
        free(loaded_trees);
        fclose(f);
        return false;
    }

    Scene new_scene;
    memset(&new_scene, 0, sizeof(new_scene));
    new_scene.count = cnt;
    new_scene.selected = (sel >= 0 && sel < cnt) ? sel : -1;
    new_scene.next_id = nid;

    for (int i = 0; i < cnt && ok; i++) {
        SceneObject *o = &new_scene.objs[i];
        int32_t shape = 0, cmid = -1, par = -1, pbone = -1, bcnt = 0;
        uint8_t oflags[3] = {1, 1, 0};

        ok = ok && read_exact(f, o->name, sizeof(o->name));
        o->name[sizeof(o->name) - 1] = '\0';
        ok = ok && read_exact(f, &shape, sizeof(shape));
        ok = ok && read_exact(f, &cmid, sizeof(cmid));
        ok = ok && read_exact(f, &o->pos, sizeof(Vec3));
        ok = ok && read_exact(f, &o->rot, sizeof(Vec3));
        ok = ok && read_exact(f, &o->scale, sizeof(Vec3));
        ok = ok && read_exact(f, o->color, sizeof(o->color));
        ok = ok && read_exact(f, oflags, sizeof(oflags));
        ok = ok && read_exact(f, &par, sizeof(par));
        if (ver >= 2u) {
            ok = ok && read_exact(f, &pbone, sizeof(pbone));
        }
        ok = ok && read_exact(f, &bcnt, sizeof(bcnt));
        if (!ok || bcnt < 0 || bcnt > MAX_BONES) {
            ok = false;
            break;
        }

        if (ver < 4u && shape == 9) shape = SHAPE_CUSTOM;
        else if (ver < 5u && shape == 10) shape = SHAPE_CUSTOM;
        o->shape = (shape >= 0 && shape < SHAPE_COUNT) ? (ShapeType)shape : SHAPE_CUBE;
        o->custom_mesh_id = (cmid >= 0 && cmid < asset_cnt) ? remap[cmid] : -1;
        if (o->shape == SHAPE_CUSTOM && o->custom_mesh_id < 0) {
            o->shape = SHAPE_CUBE;
        }
        o->visible = oflags[0] != 0;
        o->expanded = oflags[1] != 0;
        o->permanent = oflags[2] != 0;
        o->parent = (par >= -1 && par < cnt && par != i) ? par : -1;
        o->parent_bone = (o->parent >= 0 && pbone >= -1 && pbone < MAX_BONES) ? pbone : -1;

        scene_sync_object_pose(o);
        if (bcnt > 0) {
            Vec3 pbuf[MAX_BONES];
            Quat qbuf[MAX_BONES];
            int tbuf[MAX_BONES];
            int cbuf[MAX_BONES];
            for (int k = 0; k < MAX_BONES; k++) { tbuf[k] = -1; cbuf[k] = 3; }
            ok = ok && read_exact(f, pbuf, (size_t)bcnt * sizeof(Vec3));
            ok = ok && read_exact(f, qbuf, (size_t)bcnt * sizeof(Quat));
            if (ver >= 2u) {
                ok = ok && read_exact(f, tbuf, (size_t)bcnt * sizeof(int));
                ok = ok && read_exact(f, cbuf, (size_t)bcnt * sizeof(int));
            }
            if (ok && o->pose) {
                const Mesh *m = mesh_resolve(o->shape, o->custom_mesh_id);
                int mbcnt = (m && m->skel) ? m->skel->count : 0;
                int n = (bcnt < mbcnt) ? bcnt : mbcnt;
                if (n > 0) {
                    memcpy(o->pose->local_pos_delta, pbuf, (size_t)n * sizeof(Vec3));
                    memcpy(o->pose->local_rot_delta, qbuf, (size_t)n * sizeof(Quat));
                    memcpy(o->pose->ik_target_obj, tbuf, (size_t)n * sizeof(int));
                    memcpy(o->pose->ik_chain_len, cbuf, (size_t)n * sizeof(int));
                    o->pose->dirty = true;
                    pose_compute_matrices(m->skel, o->pose);
                }
            }
        }
        if (ver >= 3u && ok) {
            int32_t aclip = -1, ext_cnt = 0;
            uint8_t aflags[2] = {0, 1};
            float atime = 0.0f, aspeed = 1.0f;
            ok = ok && read_exact(f, &aclip, sizeof(aclip));
            ok = ok && read_exact(f, aflags, sizeof(aflags));
            ok = ok && read_exact(f, &atime, sizeof(float));
            ok = ok && read_exact(f, &aspeed, sizeof(float));
            ok = ok && read_exact(f, &ext_cnt, sizeof(ext_cnt));
            if (ok && ext_cnt >= 0 && ext_cnt <= 64) {
                for (int k = 0; k < ext_cnt && ok; k++) {
                    char apath[MAX_PATH] = {0};
                    ok = ok && read_str(f, apath, sizeof(apath));
                    if (ok && apath[0]) {
                        const Mesh *cm = mesh_resolve(o->shape, o->custom_mesh_id);
                        bool loaded = false;
                        if (cm) {
                            for (int ac = 0; ac < cm->anims.count; ac++) {
                                if (cm->anims.clips[ac].source_path[0] &&
                                    _stricmp(cm->anims.clips[ac].source_path, apath) == 0) {
                                    loaded = true;
                                    break;
                                }
                            }
                        }
                        if (!loaded) {
                            mesh_add_anim_file(o->shape, o->custom_mesh_id, apath);
                        }
                    }
                }
            } else {
                ok = false;
            }
            if (ok) {
                const Mesh *cm = mesh_resolve(o->shape, o->custom_mesh_id);
                o->anim.clip_idx = (cm && aclip >= 0 && aclip < cm->anims.count) ? aclip : -1;
                o->anim.playing = (o->anim.clip_idx >= 0) && (aflags[0] != 0);
                o->anim.loop = (aflags[1] & 1) != 0;
                o->anim.disable_hands = (aflags[1] & 2) != 0;
                o->anim.disable_ground_ik = (aflags[1] & 4) != 0;
                o->anim.time = atime;
                o->anim.speed = (aspeed != 0.0f) ? aspeed : 1.0f;
            }
        }
    }

    fclose(f);
    if (!ok) {
        scene_free(&new_scene);
        free(loaded_heights);
        free(loaded_grass);
        free(loaded_trees);
        return false;
    }

    scene_free(scene);
    *scene = new_scene;

    memcpy(terrain->heights, loaded_heights, th_size);
    memcpy(terrain->grass_density, loaded_grass, gd_size);
    memcpy(terrain->tree_density, loaded_trees, gd_size);
    free(loaded_heights);
    free(loaded_grass);
    free(loaded_trees);
    terrain_recompute_normals(terrain);
    terrain->vbo_dirty = true;
    terrain->grass_dirty = true;
    terrain->tree_dirty = true;

    sky->sun_elevation = elev;
    sky->sun_azimuth = azim;
    sky->clouds_enabled = sky_flags[0] != 0;
    sky->shadows_enabled = sky_flags[1] != 0;
    sky_update(sky, 0.0f);

    *cam = loaded_cam;

    if (settings) {
        settings->show_bones = flags[0] != 0;
        settings->pose_mode = flags[1] != 0;
        settings->wireframe = flags[2] != 0;
        settings->show_grid = flags[3] != 0;
        settings->ps2_fx = flags[4] != 0;
        settings->selected_bone = sb;
        settings->hover_bone = -1;
        settings->ik_chain_len = (ik >= 1 && ik <= 12) ? ik : 3;
    }
    return true;
}
