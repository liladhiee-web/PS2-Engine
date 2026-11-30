#ifndef GIZMO_H
#define GIZMO_H

#include "math3d.h"
#include "scene.h"

typedef enum {
    GIZMO_NONE = 0,
    GIZMO_TRANSLATE,
    GIZMO_ROTATE,
    GIZMO_SCALE
} GizmoMode;

typedef enum {
    GIZMO_WORLD = 0,
    GIZMO_LOCAL
} GizmoSpace;

typedef enum {
    GIZMO_AXIS_NONE = 0,
    GIZMO_AXIS_X,
    GIZMO_AXIS_Y,
    GIZMO_AXIS_Z,
    GIZMO_AXIS_ALL
} GizmoAxis;

typedef struct {
    GizmoMode mode;
    GizmoSpace space;
    GizmoAxis hover_axis;
    GizmoAxis active_axis;
    bool dragging;

    /* Drag state */
    Vec3 drag_origin;
    Vec3 drag_axis_dir;
    float drag_start_param;
    Vec3 drag_start_vec;
    float drag_start_mx;
    Vec3 start_pos;
    Vec3 start_rot;
    Vec3 start_scale;
} GizmoState;

void gizmo_init(GizmoState *g);
float gizmo_compute_scale(Vec3 cam_pos, Vec3 obj_pos);
void gizmo_get_axes(const GizmoState *g, const Scene *s, int obj_idx,
                    Vec3 *out_origin, Vec3 out_axes[3]);
GizmoAxis gizmo_hit_test(const GizmoState *g, const Scene *s, int obj_idx,
                         Vec3 cam_pos, float mx, float my,
                         float vp_x, float vp_y, float vp_w, float vp_h,
                         Mat4 view, Mat4 proj);
bool gizmo_begin_drag(GizmoState *g, const Scene *s, int obj_idx,
                      Vec3 cam_pos, float mx, float my,
                      float vp_x, float vp_y, float vp_w, float vp_h,
                      Mat4 view, Mat4 proj);
void gizmo_update_drag(GizmoState *g, Scene *s, int obj_idx,
                       float mx, float my,
                       float vp_x, float vp_y, float vp_w, float vp_h,
                       Mat4 view, Mat4 proj);
void gizmo_end_drag(GizmoState *g);
void gizmo_draw(const GizmoState *g, const Scene *s, int obj_idx, Vec3 cam_pos);

#endif
