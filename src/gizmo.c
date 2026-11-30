#include "gizmo.h"
#include <windows.h>
#include <GL/gl.h>
#include <math.h>

void gizmo_init(GizmoState *g) {
    g->mode = GIZMO_TRANSLATE;
    g->space = GIZMO_WORLD;
    g->hover_axis = GIZMO_AXIS_NONE;
    g->active_axis = GIZMO_AXIS_NONE;
    g->dragging = false;
}

float gizmo_compute_scale(Vec3 cam_pos, Vec3 obj_pos) {
    float d = v3_len(v3_sub(obj_pos, cam_pos));
    if (d < 0.5f) d = 0.5f;
    return d * 0.17f;
}

void gizmo_get_axes(const GizmoState *g, const Scene *s, int obj_idx,
                    Vec3 *out_origin, Vec3 out_axes[3]) {
    Mat4 world = scene_world_matrix(s, obj_idx);
    *out_origin = v3(world.m[12], world.m[13], world.m[14]);

    if (g->space == GIZMO_LOCAL) {
        out_axes[0] = v3_norm(v3(world.m[0], world.m[1], world.m[2]));
        out_axes[1] = v3_norm(v3(world.m[4], world.m[5], world.m[6]));
        out_axes[2] = v3_norm(v3(world.m[8], world.m[9], world.m[10]));
    } else {
        out_axes[0] = v3(1, 0, 0);
        out_axes[1] = v3(0, 1, 0);
        out_axes[2] = v3(0, 0, 1);
    }
}

static void get_ring_basis(int axis, const Vec3 axes[3], Vec3 *u, Vec3 *v) {
    if (axis == 0) { *u = axes[1]; *v = axes[2]; }
    else if (axis == 1) { *u = axes[2]; *v = axes[0]; }
    else { *u = axes[0]; *v = axes[1]; }
}

GizmoAxis gizmo_hit_test(const GizmoState *g, const Scene *s, int obj_idx,
                         Vec3 cam_pos, float mx, float my,
                         float vp_x, float vp_y, float vp_w, float vp_h,
                         Mat4 view, Mat4 proj) {
    if (g->mode == GIZMO_NONE || obj_idx < 0 || obj_idx >= s->count) {
        return GIZMO_AXIS_NONE;
    }

    Vec3 origin, axes[3];
    gizmo_get_axes(g, s, obj_idx, &origin, axes);
    float sc = gizmo_compute_scale(cam_pos, origin);
    Vec2 mouse = {mx, my};

    Vec2 o2;
    if (!world_to_screen(origin, vp_x, vp_y, vp_w, vp_h, view, proj, &o2)) {
        return GIZMO_AXIS_NONE;
    }

    if (g->mode == GIZMO_SCALE) {
        float dx = mouse.x - o2.x, dy = mouse.y - o2.y;
        if (dx*dx + dy*dy < 12.0f * 12.0f) {
            return GIZMO_AXIS_ALL;
        }
    }

    float best_dist = 12.0f;
    GizmoAxis best = GIZMO_AXIS_NONE;

    if (g->mode == GIZMO_TRANSLATE || g->mode == GIZMO_SCALE) {
        for (int i = 0; i < 3; i++) {
            Vec3 tip = v3_add(origin, v3_scale(axes[i], sc * 1.15f));
            Vec2 t2;
            if (world_to_screen(tip, vp_x, vp_y, vp_w, vp_h, view, proj, &t2)) {
                float d = dist_point_to_segment_2d(mouse, o2, t2);
                if (d < best_dist) {
                    best_dist = d;
                    best = (GizmoAxis)(GIZMO_AXIS_X + i);
                }
            }
        }
    } else if (g->mode == GIZMO_ROTATE) {
        const int segs = 32;
        float r = sc * 1.0f;
        for (int a = 0; a < 3; a++) {
            Vec3 u, v;
            get_ring_basis(a, axes, &u, &v);
            for (int k = 0; k < segs; k++) {
                float th0 = 2.0f * (float)M_PI * (float)k / (float)segs;
                float th1 = 2.0f * (float)M_PI * (float)(k + 1) / (float)segs;
                Vec3 p0 = v3_add(origin, v3_add(v3_scale(u, r * cosf(th0)), v3_scale(v, r * sinf(th0))));
                Vec3 p1 = v3_add(origin, v3_add(v3_scale(u, r * cosf(th1)), v3_scale(v, r * sinf(th1))));
                Vec2 s0, s1;
                if (world_to_screen(p0, vp_x, vp_y, vp_w, vp_h, view, proj, &s0) &&
                    world_to_screen(p1, vp_x, vp_y, vp_w, vp_h, view, proj, &s1)) {
                    float d = dist_point_to_segment_2d(mouse, s0, s1);
                    if (d < best_dist) {
                        best_dist = d;
                        best = (GizmoAxis)(GIZMO_AXIS_X + a);
                    }
                }
            }
        }
    }

    return best;
}

bool gizmo_begin_drag(GizmoState *g, const Scene *s, int obj_idx,
                      Vec3 cam_pos, float mx, float my,
                      float vp_x, float vp_y, float vp_w, float vp_h,
                      Mat4 view, Mat4 proj) {
    GizmoAxis hit = gizmo_hit_test(g, s, obj_idx, cam_pos, mx, my, vp_x, vp_y, vp_w, vp_h, view, proj);
    if (hit == GIZMO_AXIS_NONE) return false;

    g->active_axis = hit;
    g->dragging = true;
    g->drag_start_mx = mx;
    g->start_pos = s->objs[obj_idx].pos;
    g->start_rot = s->objs[obj_idx].rot;
    g->start_scale = s->objs[obj_idx].scale;

    Vec3 origin, axes[3];
    gizmo_get_axes(g, s, obj_idx, &origin, axes);
    g->drag_origin = origin;

    int aidx = (int)(hit - GIZMO_AXIS_X);
    if (aidx >= 0 && aidx < 3) {
        g->drag_axis_dir = axes[aidx];
    } else {
        g->drag_axis_dir = v3(1, 0, 0);
    }

    Ray r = screen_to_ray(mx, my, vp_x, vp_y, vp_w, vp_h, view, proj);
    if (g->mode == GIZMO_TRANSLATE || g->mode == GIZMO_SCALE) {
        g->drag_start_param = closest_param_line_to_ray(origin, g->drag_axis_dir, r);
    } else if (g->mode == GIZMO_ROTATE) {
        float t;
        if (ray_plane_intersect(r, origin, g->drag_axis_dir, &t)) {
            Vec3 hit_pt = v3_add(r.origin, v3_scale(r.dir, t));
            g->drag_start_vec = v3_norm(v3_sub(hit_pt, origin));
        } else {
            g->drag_start_vec = v3(0, 0, 0);
        }
    }
    return true;
}

void gizmo_update_drag(GizmoState *g, Scene *s, int obj_idx,
                       float mx, float my,
                       float vp_x, float vp_y, float vp_w, float vp_h,
                       Mat4 view, Mat4 proj) {
    if (!g->dragging || obj_idx < 0 || obj_idx >= s->count) return;

    SceneObject *obj = &s->objs[obj_idx];
    Ray r = screen_to_ray(mx, my, vp_x, vp_y, vp_w, vp_h, view, proj);

    if (g->mode == GIZMO_TRANSLATE) {
        float param = closest_param_line_to_ray(g->drag_origin, g->drag_axis_dir, r);
        float delta = param - g->drag_start_param;
        Vec3 world_delta = v3_scale(g->drag_axis_dir, delta);

        /* Convert world delta to parent local space */
        Mat4 parent_w = scene_parent_world_matrix(s, obj_idx);
        Mat4 inv_p;
        Vec3 local_delta = world_delta;
        if (m4_inverse(parent_w, &inv_p)) {
            local_delta = m4_mul_dir(inv_p, world_delta);
        }
        obj->pos = v3_add(g->start_pos, local_delta);
    } else if (g->mode == GIZMO_SCALE) {
        if (g->active_axis == GIZMO_AXIS_ALL) {
            float factor = 1.0f + (mx - g->drag_start_mx) * 0.01f;
            if (factor < 0.05f) factor = 0.05f;
            obj->scale = v3_scale(g->start_scale, factor);
        } else {
            float param = closest_param_line_to_ray(g->drag_origin, g->drag_axis_dir, r);
            float delta = param - g->drag_start_param;
            float factor = 1.0f + delta * 0.8f;
            if (factor < 0.05f) factor = 0.05f;
            obj->scale = g->start_scale;
            if (g->active_axis == GIZMO_AXIS_X) obj->scale.x *= factor;
            if (g->active_axis == GIZMO_AXIS_Y) obj->scale.y *= factor;
            if (g->active_axis == GIZMO_AXIS_Z) obj->scale.z *= factor;
        }
    } else if (g->mode == GIZMO_ROTATE) {
        float deg = 0.0f;
        float t;
        if (v3_len(g->drag_start_vec) > 0.1f &&
            ray_plane_intersect(r, g->drag_origin, g->drag_axis_dir, &t)) {
            Vec3 hit_pt = v3_add(r.origin, v3_scale(r.dir, t));
            Vec3 cur = v3_norm(v3_sub(hit_pt, g->drag_origin));
            float cos_a = v3_dot(g->drag_start_vec, cur);
            if (cos_a > 1.0f) cos_a = 1.0f;
            if (cos_a < -1.0f) cos_a = -1.0f;
            float sin_a = v3_dot(g->drag_axis_dir, v3_cross(g->drag_start_vec, cur));
            deg = RAD2DEG(atan2f(sin_a, cos_a));
        } else {
            deg = (mx - g->drag_start_mx) * 0.6f;
        }
        obj->rot = g->start_rot;
        if (g->active_axis == GIZMO_AXIS_X) obj->rot.x += deg;
        if (g->active_axis == GIZMO_AXIS_Y) obj->rot.y += deg;
        if (g->active_axis == GIZMO_AXIS_Z) obj->rot.z += deg;
    }
}

void gizmo_end_drag(GizmoState *g) {
    g->dragging = false;
    g->active_axis = GIZMO_AXIS_NONE;
}

static void set_axis_color(int axis_idx, GizmoAxis highlight) {
    bool active = (highlight == (GizmoAxis)(GIZMO_AXIS_X + axis_idx));
    if (active) {
        glColor3f(1.0f, 0.92f, 0.25f);
        return;
    }
    if (axis_idx == 0) glColor3f(0.95f, 0.24f, 0.24f);
    if (axis_idx == 1) glColor3f(0.28f, 0.90f, 0.34f);
    if (axis_idx == 2) glColor3f(0.26f, 0.56f, 0.98f);
}

static void draw_cone_tip(Vec3 base, Vec3 dir, float len, float rad) {
    Vec3 up = (fabsf(dir.y) < 0.9f) ? v3(0, 1, 0) : v3(1, 0, 0);
    Vec3 u = v3_norm(v3_cross(dir, up));
    Vec3 v = v3_cross(dir, u);
    Vec3 tip = v3_add(base, v3_scale(dir, len));

    const int segs = 10;
    glBegin(GL_TRIANGLES);
    for (int i = 0; i < segs; i++) {
        float a0 = 2.0f * (float)M_PI * (float)i / (float)segs;
        float a1 = 2.0f * (float)M_PI * (float)(i + 1) / (float)segs;
        Vec3 p0 = v3_add(base, v3_add(v3_scale(u, rad * cosf(a0)), v3_scale(v, rad * sinf(a0))));
        Vec3 p1 = v3_add(base, v3_add(v3_scale(u, rad * cosf(a1)), v3_scale(v, rad * sinf(a1))));
        glVertex3f(p0.x, p0.y, p0.z);
        glVertex3f(p1.x, p1.y, p1.z);
        glVertex3f(tip.x, tip.y, tip.z);
    }
    glEnd();
}

static void draw_cube_tip(Vec3 center, float half) {
    float x0 = center.x - half, x1 = center.x + half;
    float y0 = center.y - half, y1 = center.y + half;
    float z0 = center.z - half, z1 = center.z + half;
    glBegin(GL_QUADS);
    glVertex3f(x0,y0,z1); glVertex3f(x1,y0,z1); glVertex3f(x1,y1,z1); glVertex3f(x0,y1,z1);
    glVertex3f(x1,y0,z0); glVertex3f(x0,y0,z0); glVertex3f(x0,y1,z0); glVertex3f(x1,y1,z0);
    glVertex3f(x0,y1,z1); glVertex3f(x1,y1,z1); glVertex3f(x1,y1,z0); glVertex3f(x0,y1,z0);
    glVertex3f(x0,y0,z0); glVertex3f(x1,y0,z0); glVertex3f(x1,y0,z1); glVertex3f(x0,y0,z1);
    glVertex3f(x1,y0,z1); glVertex3f(x1,y0,z0); glVertex3f(x1,y1,z0); glVertex3f(x1,y1,z1);
    glVertex3f(x0,y0,z0); glVertex3f(x0,y0,z1); glVertex3f(x0,y1,z1); glVertex3f(x0,y1,z0);
    glEnd();
}

void gizmo_draw(const GizmoState *g, const Scene *s, int obj_idx, Vec3 cam_pos) {
    if (g->mode == GIZMO_NONE || obj_idx < 0 || obj_idx >= s->count) return;

    Vec3 origin, axes[3];
    gizmo_get_axes(g, s, obj_idx, &origin, axes);
    float sc = gizmo_compute_scale(cam_pos, origin);
    GizmoAxis hl = g->dragging ? g->active_axis : g->hover_axis;

    glDisable(GL_LIGHTING);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_FOG);

    if (g->mode == GIZMO_TRANSLATE || g->mode == GIZMO_SCALE) {
        glLineWidth(2.8f);
        for (int i = 0; i < 3; i++) {
            set_axis_color(i, hl);
            Vec3 end = v3_add(origin, v3_scale(axes[i], sc));
            glBegin(GL_LINES);
            glVertex3f(origin.x, origin.y, origin.z);
            glVertex3f(end.x, end.y, end.z);
            glEnd();

            if (g->mode == GIZMO_TRANSLATE) {
                draw_cone_tip(end, axes[i], sc * 0.24f, sc * 0.08f);
            } else {
                draw_cube_tip(end, sc * 0.07f);
            }
        }
        if (g->mode == GIZMO_SCALE) {
            if (hl == GIZMO_AXIS_ALL) glColor3f(1.0f, 0.92f, 0.25f);
            else glColor3f(0.92f, 0.92f, 0.95f);
            draw_cube_tip(origin, sc * 0.09f);
        }
        glLineWidth(1.0f);
    } else if (g->mode == GIZMO_ROTATE) {
        const int segs = 48;
        float r = sc * 1.0f;
        glLineWidth(2.6f);
        for (int a = 0; a < 3; a++) {
            set_axis_color(a, hl);
            Vec3 u, v;
            get_ring_basis(a, axes, &u, &v);
            glBegin(GL_LINE_LOOP);
            for (int k = 0; k < segs; k++) {
                float th = 2.0f * (float)M_PI * (float)k / (float)segs;
                Vec3 p = v3_add(origin, v3_add(v3_scale(u, r * cosf(th)), v3_scale(v, r * sinf(th))));
                glVertex3f(p.x, p.y, p.z);
            }
            glEnd();
        }
        glLineWidth(1.0f);
    }

    glEnable(GL_DEPTH_TEST);
}
