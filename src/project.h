#ifndef PROJECT_H
#define PROJECT_H

#include "ui.h"
#include <stdbool.h>
#include <stdint.h>

#define MAX_HISTORY_STEPS 48

typedef struct {
    SceneObject obj;
    int pose_bone_count;
    Vec3 *pos_delta;
    Quat *rot_delta;
    int  *ik_target_obj;
    int  *ik_chain_len;
    AnimLayerStack *anim_layers;
    ControlRig     *ctrl_rig;
} SnapObj;

typedef struct {
    uint64_t id;
    int count;
    int selected;
    int next_id;
    int selected_bone;
    SnapObj *objs;
    float *terrain_heights;
    uint8_t *grass_density;
    uint8_t *tree_density;
    float sun_elevation;
    float sun_azimuth;
    bool clouds_enabled;
    bool shadows_enabled;
} ProjectSnapshot;

typedef struct {
    ProjectSnapshot steps[MAX_HISTORY_STEPS];
    int count;
    int cur;
    uint64_t next_snap_id;
    uint64_t saved_snap_id;
} HistoryState;

void history_init(HistoryState *h, const Scene *scene, const Terrain *terrain,
                  const SkySystem *sky, const EngineSettings *settings);
void history_free(HistoryState *h);
void history_commit_if_changed(HistoryState *h, const Scene *scene, const Terrain *terrain,
                               const SkySystem *sky, const EngineSettings *settings);
bool history_can_undo(const HistoryState *h);
bool history_can_redo(const HistoryState *h);
bool history_undo(HistoryState *h, Scene *scene, Terrain *terrain,
                  SkySystem *sky, EngineSettings *settings);
bool history_redo(HistoryState *h, Scene *scene, Terrain *terrain,
                  SkySystem *sky, EngineSettings *settings);
void history_mark_saved(HistoryState *h);
bool history_is_dirty(const HistoryState *h);

bool project_save_file(const char *path, const Scene *scene, const Terrain *terrain,
                       const SkySystem *sky, const ViewportCam *cam,
                       const EngineSettings *settings);
bool project_load_file(const char *path, Scene *scene, Terrain *terrain,
                       SkySystem *sky, ViewportCam *cam,
                       EngineSettings *settings);

#endif
