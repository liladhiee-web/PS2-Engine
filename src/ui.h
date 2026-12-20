#ifndef UI_H
#define UI_H

#include <windows.h>
#include "scene.h"
#include "gizmo.h"
#include "terrain.h"
#include "sky_shadow.h"

#define UI_TOP_H    38
#define UI_BOT_H    24
#define UI_LEFT_W   240
#define UI_RIGHT_W  270

typedef struct {
    Vec3 target;
    float yaw;
    float pitch;
    float dist;
} ViewportCam;

typedef struct {
    bool ps2_fx;
    bool wireframe;
    bool show_grid;
    bool show_bones;
    bool pose_mode;
    int  selected_bone;
    int  hover_bone;
    int  ik_chain_len;
    int  selected_layer;
    int  selected_crig_ik;
    bool show_mask_preview;
    bool reset_cam_req;
    bool frame_sel_req;
    bool import_model_req;
    bool load_tex_req;
    bool add_anim_req;
    bool video_anim_req;
    bool gvhmr_sync_req;
    bool gvhmr_online;
    bool gvhmr_busy;
    char gvhmr_status[128];
    char gvhmr_detail[160];
    bool save_req;
    bool save_as_req;
    bool load_req;
    bool undo_req;
    bool redo_req;
    bool can_undo;
    bool can_redo;
    bool project_dirty;
} EngineSettings;

typedef struct {
    unsigned int font_base;
    int char_w;
    int char_h;

    int win_w;
    int win_h;
    float mx, my;
    bool lmb_down;
    bool lmb_pressed;
    bool lmb_released;
    int wheel_delta;

    /* Hierarchy & Inspector scroll */
    float hier_scroll;
    float insp_scroll;
    float insp_max_scroll;

    /* Active numeric/text field editing */
    int active_field_id; /* -1 = none, 100 = name */
    float *active_float_ptr;
    float active_min_v;
    float active_max_v;
    bool editing_text;
    char edit_buf[64];
    int edit_len;

    /* Scrubbing state */
    int scrub_field_id;
    float scrub_start_mx;
    float scrub_start_val;
    bool scrub_moved;

    /* Blender-style viewport nav buttons state */
    int nav_drag_mode; /* 0=none, 1=orbit, 2=pan, 3=zoom */
    float nav_prev_mx;
    float nav_prev_my;
    bool nav_moved;

    bool sky_panel_open;
} UIState;

void ui_init(UIState *ui, HDC hdc);
void ui_shutdown(UIState *ui);

void ui_get_viewport(const UIState *ui, int *vx, int *vy, int *vw, int *vh);
bool ui_mouse_in_viewport(const UIState *ui);
bool ui_mouse_over_vp_nav(const UIState *ui);

void ui_handle_char(UIState *ui, Scene *scene, char ch);
void ui_handle_key(UIState *ui, Scene *scene, int vkey);

void ui_draw_and_update(UIState *ui, Scene *scene, GizmoState *gizmo,
                        Terrain *terrain, SkySystem *sky, EngineSettings *settings,
                        float fps, ViewportCam *cam);

#endif
