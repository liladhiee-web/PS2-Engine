#include "ui.h"
#include <GL/gl.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void ui_init(UIState *ui, HDC hdc) {
  memset(ui, 0, sizeof(*ui));
  ui->active_field_id = -1;
  ui->scrub_field_id = -1;
  ui->char_w = 7;
  ui->char_h = 14;

  ui->font_base = glGenLists(96);
  HFONT font =
      CreateFontA(-13, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, ANSI_CHARSET,
                  OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY,
                  FIXED_PITCH | FF_MODERN, "Consolas");
  HFONT old = (HFONT)SelectObject(hdc, font);
  TEXTMETRICA tm;
  if (GetTextMetricsA(hdc, &tm)) {
    ui->char_w = tm.tmAveCharWidth;
    ui->char_h = tm.tmHeight;
  }
  wglUseFontBitmapsA(hdc, 32, 96, ui->font_base);
  SelectObject(hdc, old);
  DeleteObject(font);
}

void ui_shutdown(UIState *ui) {
  if (ui->font_base) {
    glDeleteLists(ui->font_base, 96);
    ui->font_base = 0;
  }
}

void ui_get_viewport(const UIState *ui, int *vx, int *vy, int *vw, int *vh) {
  *vx = UI_LEFT_W;
  *vy = UI_TOP_H;
  *vw = ui->win_w - UI_LEFT_W - UI_RIGHT_W;
  *vh = ui->win_h - UI_TOP_H - UI_BOT_H;
  if (*vw < 64)
    *vw = 64;
  if (*vh < 64)
    *vh = 64;
}

bool ui_mouse_in_viewport(const UIState *ui) {
  int vx, vy, vw, vh;
  ui_get_viewport(ui, &vx, &vy, &vw, &vh);
  return ui->mx >= vx && ui->mx < vx + vw && ui->my >= vy && ui->my < vy + vh;
}

bool ui_mouse_over_vp_nav(const UIState *ui) {
  if (ui->nav_drag_mode != 0)
    return true;
  int vx, vy, vw, vh;
  ui_get_viewport(ui, &vx, &vy, &vw, &vh);
  float cx = (float)(vx + vw) - 40.0f;
  float orb_cy = (float)vy + 42.0f;
  float dx = ui->mx - cx;
  float dy = ui->my - orb_cy;
  if (dx * dx + dy * dy <= 30.0f * 30.0f)
    return true;

  /* Vertical stack of 4 buttons below orb */
  for (int i = 0; i < 4; i++) {
    float by = orb_cy + 48.0f + (float)i * 38.0f;
    float bdx = ui->mx - cx;
    float bdy = ui->my - by;
    if (bdx * bdx + bdy * bdy <= 16.0f * 16.0f)
      return true;
  }
  return false;
}

static bool pt_in_rect(float px, float py, float x, float y, float w, float h) {
  return px >= x && px < x + w && py >= y && py < y + h;
}

static void draw_rect(float x, float y, float w, float h, float r, float g,
                      float b, float a) {
  glColor4f(r, g, b, a);
  glBegin(GL_QUADS);
  glVertex2f(x, y);
  glVertex2f(x + w, y);
  glVertex2f(x + w, y + h);
  glVertex2f(x, y + h);
  glEnd();
}

static void draw_rect_outline(float x, float y, float w, float h, float r,
                              float g, float b, float a) {
  glColor4f(r, g, b, a);
  glBegin(GL_LINE_LOOP);
  glVertex2f(x + 0.5f, y + 0.5f);
  glVertex2f(x + w - 0.5f, y + 0.5f);
  glVertex2f(x + w - 0.5f, y + h - 0.5f);
  glVertex2f(x + 0.5f, y + h - 0.5f);
  glEnd();
}

static void draw_text(const UIState *ui, float x, float y, float r, float g,
                      float b, const char *txt) {
  if (!txt || !txt[0])
    return;
  glColor3f(r, g, b);
  glRasterPos2f(x, y + (float)ui->char_h - 3.0f);
  glPushAttrib(GL_LIST_BIT);
  glListBase(ui->font_base - 32);
  glCallLists((GLsizei)strlen(txt), GL_UNSIGNED_BYTE, txt);
  glPopAttrib();
}

static bool ui_button_ex(UIState *ui, float x, float y, float w, float h,
                         const char *label, bool active, bool enabled) {
  bool hover = enabled && pt_in_rect(ui->mx, ui->my, x, y, w, h);
  if (!enabled) {
    draw_rect(x, y, w, h, 0.15f, 0.16f, 0.19f, 1.0f);
    draw_rect_outline(x, y, w, h, 0.22f, 0.24f, 0.28f, 1.0f);
  } else if (active) {
    draw_rect(x, y, w, h, 0.22f, 0.45f, 0.78f, 1.0f);
    draw_rect_outline(x, y, w, h, 0.42f, 0.68f, 0.98f, 1.0f);
  } else if (hover) {
    draw_rect(x, y, w, h, 0.26f, 0.28f, 0.33f, 1.0f);
    draw_rect_outline(x, y, w, h, 0.42f, 0.45f, 0.52f, 1.0f);
  } else {
    draw_rect(x, y, w, h, 0.19f, 0.20f, 0.24f, 1.0f);
    draw_rect_outline(x, y, w, h, 0.28f, 0.30f, 0.35f, 1.0f);
  }
  int len = (int)strlen(label);
  float tx = x + (w - (float)(len * ui->char_w)) * 0.5f;
  float ty = y + (h - (float)ui->char_h) * 0.5f;
  if (enabled) {
    draw_text(ui, tx, ty, 0.92f, 0.94f, 0.97f, label);
  } else {
    draw_text(ui, tx, ty, 0.44f, 0.47f, 0.52f, label);
  }
  return hover && ui->lmb_pressed;
}

static bool ui_button(UIState *ui, float x, float y, float w, float h,
                      const char *label, bool active) {
  return ui_button_ex(ui, x, y, w, h, label, active, true);
}

static void commit_edit(UIState *ui, Scene *scene) {
  if (!ui->editing_text) {
    ui->active_field_id = -1;
    ui->active_float_ptr = NULL;
    return;
  }
  if (ui->active_field_id == 100) {
    if (scene->selected >= 0 && scene->selected < scene->count &&
        ui->edit_buf[0]) {
      SceneObject *o = &scene->objs[scene->selected];
      snprintf(o->name, sizeof(o->name), "%.47s", ui->edit_buf);
    }
  } else if (ui->active_float_ptr) {
    float v = (float)atof(ui->edit_buf);
    if (ui->active_min_v < ui->active_max_v) {
      if (v < ui->active_min_v)
        v = ui->active_min_v;
      if (v > ui->active_max_v)
        v = ui->active_max_v;
    }
    *ui->active_float_ptr = v;
  }
  ui->editing_text = false;
  ui->active_field_id = -1;
  ui->active_float_ptr = NULL;
}

void ui_handle_char(UIState *ui, Scene *scene, char ch) {
  if (!ui->editing_text)
    return;
  if (ch == '\r' || ch == '\n') {
    commit_edit(ui, scene);
    return;
  }
  if (ch == 27) { /* ESC */
    ui->editing_text = false;
    ui->active_field_id = -1;
    return;
  }
  if (ch == '\b') {
    if (ui->edit_len > 0) {
      ui->edit_buf[--ui->edit_len] = '\0';
    }
    return;
  }
  if (ch >= 32 && ch < 127 && ui->edit_len < (int)sizeof(ui->edit_buf) - 1) {
    if (ui->active_field_id != 100) {
      if (!((ch >= '0' && ch <= '9') || ch == '.' || ch == '-'))
        return;
    }
    ui->edit_buf[ui->edit_len++] = ch;
    ui->edit_buf[ui->edit_len] = '\0';
  }
}

void ui_handle_key(UIState *ui, Scene *scene, int vkey) {
  if (!ui->editing_text)
    return;
  if (vkey == VK_RETURN)
    commit_edit(ui, scene);
  else if (vkey == VK_ESCAPE) {
    ui->editing_text = false;
    ui->active_field_id = -1;
  }
}

static void ui_float_field(UIState *ui, Scene *scene, int field_id, float x,
                           float y, float w, float h, const char *axis_lbl,
                           float ar, float ag, float ab, float *val,
                           float speed, float min_v, float max_v) {
  bool is_editing = (ui->editing_text && ui->active_field_id == field_id);
  bool hover = pt_in_rect(ui->mx, ui->my, x, y, w, h);

  if (axis_lbl) {
    draw_rect(x, y, 16, h, ar * 0.35f, ag * 0.35f, ab * 0.35f, 1.0f);
    draw_text(ui, x + 4, y + 3, ar, ag, ab, axis_lbl);
    x += 16;
    w -= 16;
  }

  draw_rect(x, y, w, h, is_editing ? 0.12f : (hover ? 0.22f : 0.16f),
            is_editing ? 0.16f : (hover ? 0.24f : 0.17f),
            is_editing ? 0.24f : (hover ? 0.29f : 0.21f), 1.0f);
  draw_rect_outline(x, y, w, h, is_editing ? 0.45f : 0.28f,
                    is_editing ? 0.72f : 0.30f, is_editing ? 0.98f : 0.36f,
                    1.0f);

  if (hover && ui->lmb_pressed) {
    if (ui->editing_text && ui->active_field_id != field_id) {
      commit_edit(ui, scene);
    }
    ui->scrub_field_id = field_id;
    ui->scrub_start_mx = ui->mx;
    ui->scrub_start_val = *val;
    ui->scrub_moved = false;
  }

  if (ui->scrub_field_id == field_id) {
    if (ui->lmb_down) {
      float dx = ui->mx - ui->scrub_start_mx;
      if (fabsf(dx) > 3.0f)
        ui->scrub_moved = true;
      if (ui->scrub_moved) {
        float nv = ui->scrub_start_val + dx * speed;
        if (min_v < max_v) {
          if (nv < min_v)
            nv = min_v;
          if (nv > max_v)
            nv = max_v;
        }
        *val = nv;
      }
    } else {
      if (!ui->scrub_moved) {
        ui->editing_text = true;
        ui->active_field_id = field_id;
        ui->active_float_ptr = val;
        ui->active_min_v = min_v;
        ui->active_max_v = max_v;
        snprintf(ui->edit_buf, sizeof(ui->edit_buf), "%.2f", *val);
        ui->edit_len = (int)strlen(ui->edit_buf);
      }
      ui->scrub_field_id = -1;
    }
  }

  char txt[32];
  if (is_editing) {
    snprintf(txt, sizeof(txt), "%.30s_", ui->edit_buf);
  } else {
    snprintf(txt, sizeof(txt), "%.2f", *val);
  }
  draw_text(ui, x + 4, y + 3, 0.92f, 0.94f, 0.97f, txt);
}

static void draw_hierarchy_subtree(UIState *ui, Scene *scene, int parent_idx,
                                   int depth, float x, float *cur_y, float w,
                                   float min_y, float max_y) {
  for (int i = 0; i < scene->count; i++) {
    if (scene->objs[i].parent != parent_idx)
      continue;

    float row_h = 22.0f;
    float y = *cur_y;
    *cur_y += row_h;

    if (y + row_h >= min_y && y < max_y) {
      bool sel = (scene->selected == i);
      bool hover = pt_in_rect(ui->mx, ui->my, x + 2, y, w - 4, row_h - 1);
      if (sel) {
        draw_rect(x + 2, y, w - 4, row_h - 1, 0.20f, 0.42f, 0.72f, 1.0f);
      } else if (hover) {
        draw_rect(x + 2, y, w - 4, row_h - 1, 0.22f, 0.24f, 0.29f, 1.0f);
      }

      float indent = 8.0f + (float)depth * 14.0f;
      bool has_ch = scene_has_children(scene, i);
      if (has_ch) {
        float ex = x + indent;
        bool exp_hover =
            pt_in_rect(ui->mx, ui->my, ex - 2, y + 2, 14, row_h - 4);
        draw_text(ui, ex, y + 3, exp_hover ? 1.0f : 0.75f, 0.8f, 0.88f,
                  scene->objs[i].expanded ? "v" : ">");
        if (exp_hover && ui->lmb_pressed) {
          scene->objs[i].expanded = !scene->objs[i].expanded;
        }
      }

      /* Visibility toggle */
      float vx = x + w - 24.0f;
      bool vis_hover = pt_in_rect(ui->mx, ui->my, vx, y + 2, 20, row_h - 4);
      draw_text(ui, vx, y + 3,
                scene->objs[i].visible ? (vis_hover ? 1.0f : 0.65f) : 0.35f,
                scene->objs[i].visible ? 0.85f : 0.35f,
                scene->objs[i].visible ? 0.95f : 0.38f,
                scene->objs[i].visible ? "O" : "-");
      if (vis_hover && ui->lmb_pressed) {
        scene->objs[i].visible = !scene->objs[i].visible;
      } else if (hover && ui->lmb_pressed) {
        if (ui->editing_text)
          commit_edit(ui, scene);
        scene->selected = i;
        ui->sky_panel_open = false;
      }

      char label[48];
      if (scene->objs[i].permanent) {
        snprintf(label, sizeof(label), "[LOCK] %.16s", scene->objs[i].name);
      } else {
        snprintf(label, sizeof(label), "%.22s", scene->objs[i].name);
      }
      draw_text(
          ui, x + indent + 12.0f, y + 3,
          scene->objs[i].permanent ? 0.95f
                                   : (scene->objs[i].visible ? 0.92f : 0.50f),
          scene->objs[i].permanent ? 0.55f
                                   : (scene->objs[i].visible ? 0.93f : 0.52f),
          scene->objs[i].permanent ? 0.45f
                                   : (scene->objs[i].visible ? 0.96f : 0.56f),
          label);
    }

    if (scene->objs[i].expanded) {
      draw_hierarchy_subtree(ui, scene, i, depth + 1, x, cur_y, w, min_y,
                             max_y);
    }
  }
}

static void draw_circle_filled(float cx, float cy, float r, int segs, float cr,
                               float cg, float cb, float ca) {
  glColor4f(cr, cg, cb, ca);
  glBegin(GL_TRIANGLE_FAN);
  glVertex2f(cx, cy);
  for (int i = 0; i <= segs; i++) {
    float a = 2.0f * (float)M_PI * (float)i / (float)segs;
    glVertex2f(cx + cosf(a) * r, cy + sinf(a) * r);
  }
  glEnd();
}

static void draw_circle_outline(float cx, float cy, float r, int segs, float cr,
                                float cg, float cb, float ca) {
  glColor4f(cr, cg, cb, ca);
  glBegin(GL_LINE_LOOP);
  for (int i = 0; i < segs; i++) {
    float a = 2.0f * (float)M_PI * (float)i / (float)segs;
    glVertex2f(cx + cosf(a) * r, cy + sinf(a) * r);
  }
  glEnd();
}

static void nav_pan_cam(ViewportCam *cam, float dx, float dy) {
  float yr = DEG2RAD(cam->yaw);
  float pr = DEG2RAD(cam->pitch);
  float cp = cosf(pr);
  Vec3 eye = v3(cam->target.x + cam->dist * cp * sinf(yr),
                cam->target.y + cam->dist * sinf(pr),
                cam->target.z + cam->dist * cp * cosf(yr));
  Vec3 fwd = v3_norm(v3_sub(cam->target, eye));
  Vec3 right = v3_norm(v3_cross(fwd, v3(0, 1, 0)));
  Vec3 up = v3_cross(right, fwd);
  float speed = cam->dist * 0.0014f;
  cam->target = v3_sub(cam->target, v3_scale(right, dx * speed));
  cam->target = v3_add(cam->target, v3_scale(up, dy * speed));
}

static void draw_vp_nav_tooltip(const UIState *ui, float cx, float cy,
                                const char *tip) {
  int len = (int)strlen(tip);
  float tw = (float)(len * ui->char_w) + 12.0f;
  float tx = cx - 22.0f - tw;
  float ty = cy - 10.0f;
  draw_rect(tx, ty, tw, 20.0f, 0.09f, 0.10f, 0.13f, 0.90f);
  draw_rect_outline(tx, ty, tw, 20.0f, 0.30f, 0.34f, 0.42f, 0.95f);
  draw_text(ui, tx + 6.0f, ty + 2.0f, 0.90f, 0.93f, 0.98f, tip);
}

static void draw_viewport_nav_controls(UIState *ui, EngineSettings *settings,
                                       ViewportCam *cam) {
  int vx, vy, vw, vh;
  ui_get_viewport(ui, &vx, &vy, &vw, &vh);
  float cx = (float)(vx + vw) - 40.0f;
  float orb_cy = (float)vy + 42.0f;
  float orb_r = 28.0f;

  /* Handle active drag */
  if (ui->nav_drag_mode != 0) {
    if (ui->lmb_down) {
      float dx = ui->mx - ui->nav_prev_mx;
      float dy = ui->my - ui->nav_prev_my;
      if (fabsf(dx) > 0.5f || fabsf(dy) > 0.5f) {
        ui->nav_moved = true;
      }
      if (ui->nav_drag_mode == 1) { /* Orbit / Rotate */
        cam->yaw -= dx * 0.55f;
        cam->pitch += dy * 0.55f;
        if (cam->pitch > 89.0f)
          cam->pitch = 89.0f;
        if (cam->pitch < -89.0f)
          cam->pitch = -89.0f;
      } else if (ui->nav_drag_mode == 2) { /* Pan / Move */
        nav_pan_cam(cam, dx, dy);
      } else if (ui->nav_drag_mode == 3) { /* Zoom */
        cam->dist *= (1.0f + dy * 0.01f);
        if (cam->dist < 1.0f)
          cam->dist = 1.0f;
        if (cam->dist > 120.0f)
          cam->dist = 120.0f;
      }
      ui->nav_prev_mx = ui->mx;
      ui->nav_prev_my = ui->my;
    } else {
      if (!ui->nav_moved && ui->nav_drag_mode == 3) {
        /* Single click on Zoom button zooms in slightly */
        cam->dist *= 0.85f;
        if (cam->dist < 1.0f)
          cam->dist = 1.0f;
      }
      ui->nav_drag_mode = 0;
    }
  }

  /* 1. Blender-style 3D Navigation Axis Orb */
  float odx = ui->mx - cx;
  float ody = ui->my - orb_cy;
  bool orb_hover = (odx * odx + ody * ody <= orb_r * orb_r);
  draw_circle_filled(cx, orb_cy, orb_r, 28, 0.12f, 0.14f, 0.18f,
                     (orb_hover || ui->nav_drag_mode == 1) ? 0.80f : 0.45f);
  if (orb_hover || ui->nav_drag_mode == 1) {
    draw_circle_outline(cx, orb_cy, orb_r, 28, 0.42f, 0.65f, 0.95f, 0.75f);
  }

  float yr = DEG2RAD(cam->yaw);
  float pr = DEG2RAD(cam->pitch);
  Mat4 rot_cam = m4_mul(m4_rotate_x(pr), m4_rotate_y(-yr));
  Vec3 axis_vecs[3] = {v3(1, 0, 0), v3(0, 1, 0), v3(0, 0, 1)};
  const float axis_cols[3][3] = {
      {0.95f, 0.30f, 0.30f}, {0.34f, 0.90f, 0.40f}, {0.30f, 0.60f, 0.98f}};
  const char *axis_lbls[3] = {"X", "Y", "Z"};
  Vec3 proj_axes[3];
  for (int i = 0; i < 3; i++) {
    proj_axes[i] = m4_mul_dir(rot_cam, axis_vecs[i]);
  }
  /* Sort back-to-front by z */
  int order[3] = {0, 1, 2};
  for (int a = 0; a < 2; a++) {
    for (int b = a + 1; b < 3; b++) {
      if (proj_axes[order[a]].z > proj_axes[order[b]].z) {
        int tmp = order[a];
        order[a] = order[b];
        order[b] = tmp;
      }
    }
  }

  float tip_r = 20.0f;
  int clicked_axis = -1;
  for (int k = 0; k < 3; k++) {
    int i = order[k];
    float tx = cx + proj_axes[i].x * tip_r;
    float ty = orb_cy - proj_axes[i].y * tip_r;
    float alpha = (proj_axes[i].z >= -0.1f) ? 1.0f : 0.5f;

    glLineWidth(2.0f);
    glColor4f(axis_cols[i][0], axis_cols[i][1], axis_cols[i][2], alpha);
    glBegin(GL_LINES);
    glVertex2f(cx, orb_cy);
    glVertex2f(tx, ty);
    glEnd();
    glLineWidth(1.0f);

    draw_circle_filled(tx, ty, 6.5f, 14, axis_cols[i][0], axis_cols[i][1],
                       axis_cols[i][2], alpha);
    draw_text(ui, tx - 3.0f, ty - 6.0f, 0.08f, 0.09f, 0.11f, axis_lbls[i]);

    float adx = ui->mx - tx, ady = ui->my - ty;
    if (adx * adx + ady * ady <= 8.0f * 8.0f) {
      clicked_axis = i;
    }
  }

  if (orb_hover && ui->lmb_pressed) {
    if (clicked_axis == 0) {
      cam->yaw = 90.0f;
      cam->pitch = 0.0f;
    } else if (clicked_axis == 1) {
      cam->yaw = 0.0f;
      cam->pitch = 89.0f;
    } else if (clicked_axis == 2) {
      cam->yaw = 0.0f;
      cam->pitch = 0.0f;
    } else {
      ui->nav_drag_mode = 1;
      ui->nav_prev_mx = ui->mx;
      ui->nav_prev_my = ui->my;
      ui->nav_moved = false;
    }
  }
  if (orb_hover && ui->nav_drag_mode == 0) {
    draw_vp_nav_tooltip(ui, cx, orb_cy,
                        clicked_axis >= 0 ? "Click: Snap View"
                                          : "Drag: Rotate View");
  }

  /* 2. Blender-style Vertical Navigation Buttons: Zoom, Move, Rotate, Focus */
  const float btn_r = 14.5f;
  const char *tips[4] = {"Zoom (Drag)", "Move / Pan (Drag)",
                         "Rotate / Orbit (Drag)", "Focus Selected [F]"};
  for (int i = 0; i < 4; i++) {
    float by = orb_cy + 48.0f + (float)i * 38.0f;
    float bdx = ui->mx - cx;
    float bdy = ui->my - by;
    bool hover = (bdx * bdx + bdy * bdy <= btn_r * btn_r);
    bool active = (i == 0 && ui->nav_drag_mode == 3) ||
                  (i == 1 && ui->nav_drag_mode == 2) ||
                  (i == 2 && ui->nav_drag_mode == 1);

    draw_circle_filled(cx, by, btn_r, 20,
                       active ? 0.24f : (hover ? 0.25f : 0.15f),
                       active ? 0.46f : (hover ? 0.28f : 0.17f),
                       active ? 0.78f : (hover ? 0.34f : 0.22f), 0.85f);
    draw_circle_outline(cx, by, btn_r, 20,
                        active ? 0.45f : (hover ? 0.50f : 0.30f),
                        active ? 0.72f : (hover ? 0.54f : 0.33f),
                        active ? 0.98f : (hover ? 0.62f : 0.40f), 0.95f);

    glColor3f(0.92f, 0.94f, 0.98f);
    glLineWidth(1.6f);
    if (i == 0) {
      /* Magnifying glass + */
      draw_circle_outline(cx - 1.5f, by - 1.5f, 5.5f, 14, 0.92f, 0.94f, 0.98f,
                          1.0f);
      glBegin(GL_LINES);
      glVertex2f(cx + 2.5f, by + 2.5f);
      glVertex2f(cx + 7.0f, by + 7.0f);
      glVertex2f(cx - 4.0f, by - 1.5f);
      glVertex2f(cx + 1.0f, by - 1.5f);
      glVertex2f(cx - 1.5f, by - 4.0f);
      glVertex2f(cx - 1.5f, by + 1.0f);
      glEnd();
    } else if (i == 1) {
      /* 4-way Move/Pan arrows */
      glBegin(GL_LINES);
      glVertex2f(cx - 7.0f, by);
      glVertex2f(cx + 7.0f, by);
      glVertex2f(cx, by - 7.0f);
      glVertex2f(cx, by + 7.0f);
      glVertex2f(cx - 7.0f, by);
      glVertex2f(cx - 4.5f, by - 2.5f);
      glVertex2f(cx - 7.0f, by);
      glVertex2f(cx - 4.5f, by + 2.5f);
      glVertex2f(cx + 7.0f, by);
      glVertex2f(cx + 4.5f, by - 2.5f);
      glVertex2f(cx + 7.0f, by);
      glVertex2f(cx + 4.5f, by + 2.5f);
      glVertex2f(cx, by - 7.0f);
      glVertex2f(cx - 2.5f, by - 4.5f);
      glVertex2f(cx, by - 7.0f);
      glVertex2f(cx + 2.5f, by - 4.5f);
      glVertex2f(cx, by + 7.0f);
      glVertex2f(cx - 2.5f, by + 4.5f);
      glVertex2f(cx, by + 7.0f);
      glVertex2f(cx + 2.5f, by + 4.5f);
      glEnd();
    } else if (i == 2) {
      /* Orbit / Rotate circular arc */
      glBegin(GL_LINE_STRIP);
      for (int s = 0; s <= 14; s++) {
        float a = -0.3f + 4.8f * (float)s / 14.0f;
        glVertex2f(cx + cosf(a) * 6.5f, by + sinf(a) * 6.5f);
      }
      glEnd();
      glBegin(GL_LINES);
      glVertex2f(cx + 6.2f, by - 1.8f);
      glVertex2f(cx + 8.8f, by - 4.5f);
      glVertex2f(cx + 6.2f, by - 1.8f);
      glVertex2f(cx + 3.0f, by - 3.8f);
      glEnd();
    } else {
      /* Focus / Frame corners */
      glBegin(GL_LINES);
      glVertex2f(cx - 6, by - 3);
      glVertex2f(cx - 6, by - 6);
      glVertex2f(cx - 6, by - 6);
      glVertex2f(cx - 3, by - 6);
      glVertex2f(cx + 6, by - 3);
      glVertex2f(cx + 6, by - 6);
      glVertex2f(cx + 6, by - 6);
      glVertex2f(cx + 3, by - 6);
      glVertex2f(cx - 6, by + 3);
      glVertex2f(cx - 6, by + 6);
      glVertex2f(cx - 6, by + 6);
      glVertex2f(cx - 3, by + 6);
      glVertex2f(cx + 6, by + 3);
      glVertex2f(cx + 6, by + 6);
      glVertex2f(cx + 6, by + 6);
      glVertex2f(cx + 3, by + 6);
      glEnd();
      draw_circle_filled(cx, by, 2.0f, 8, 0.92f, 0.94f, 0.98f, 1.0f);
    }
    glLineWidth(1.0f);

    if (hover && ui->lmb_pressed) {
      if (i == 0)
        ui->nav_drag_mode = 3;
      else if (i == 1)
        ui->nav_drag_mode = 2;
      else if (i == 2)
        ui->nav_drag_mode = 1;
      else if (i == 3)
        settings->frame_sel_req = true;

      if (i < 3) {
        ui->nav_prev_mx = ui->mx;
        ui->nav_prev_my = ui->my;
        ui->nav_moved = false;
      }
    }
    if (hover && ui->nav_drag_mode == 0) {
      draw_vp_nav_tooltip(ui, cx, by, tips[i]);
    }
  }
}

void ui_draw_and_update(UIState *ui, Scene *scene, GizmoState *gizmo,
                        Terrain *terrain, SkySystem *sky,
                        EngineSettings *settings, float fps, ViewportCam *cam) {
  /* Setup 2D orthographic projection in pixel coordinates (top-left origin) */
  glDisable(GL_CULL_FACE);
  glDisable(GL_TEXTURE_2D);
  glDisable(GL_ALPHA_TEST);
  glDisable(GL_SCISSOR_TEST);
  glDisable(GL_DEPTH_TEST);
  glDisable(GL_LIGHTING);
  glDisable(GL_FOG);
  glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
  glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
  glEnable(GL_BLEND);
  glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

  glMatrixMode(GL_PROJECTION);
  glLoadIdentity();
  glOrtho(0, (double)ui->win_w, (double)ui->win_h, 0, -1, 1);
  glMatrixMode(GL_MODELVIEW);
  glLoadIdentity();

  /* --- TOP TOOLBAR --- */
  draw_rect(0, 0, (float)ui->win_w, UI_TOP_H, 0.13f, 0.14f, 0.17f, 1.0f);
  draw_rect(0, UI_TOP_H - 1, (float)ui->win_w, 1, 0.06f, 0.07f, 0.09f, 1.0f);
  draw_text(ui, 8, 11, 0.38f, 0.78f, 0.98f, "PS2-ENG");

  float tx = 64.0f;
  if (ui_button_ex(ui, tx, 6, 38, 26,
                   settings->project_dirty ? "Save*" : "Save",
                   settings->project_dirty, true)) {
    if (GetKeyState(VK_SHIFT) & 0x8000)
      settings->save_as_req = true;
    else
      settings->save_req = true;
  }
  tx += 40;
  if (ui_button(ui, tx, 6, 36, 26, "Load", false)) {
    settings->load_req = true;
  }
  tx += 38;
  if (ui_button_ex(ui, tx, 6, 36, 26, "Undo", false, settings->can_undo)) {
    settings->undo_req = true;
  }
  tx += 38;
  if (ui_button_ex(ui, tx, 6, 36, 26, "Redo", false, settings->can_redo)) {
    settings->redo_req = true;
  }
  tx += 42;

  if (ui_button(ui, tx, 6, 30, 26, "Sel",
                !terrain->tool_active && gizmo->mode == GIZMO_NONE)) {
    terrain->tool_active = false;
    gizmo->mode = GIZMO_NONE;
  }
  tx += 32;
  if (ui_button(ui, tx, 6, 36, 26, "Move",
                !terrain->tool_active && gizmo->mode == GIZMO_TRANSLATE)) {
    terrain->tool_active = false;
    gizmo->mode = GIZMO_TRANSLATE;
  }
  tx += 38;
  if (ui_button(ui, tx, 6, 30, 26, "Rot",
                !terrain->tool_active && gizmo->mode == GIZMO_ROTATE)) {
    terrain->tool_active = false;
    gizmo->mode = GIZMO_ROTATE;
  }
  tx += 32;
  if (ui_button(ui, tx, 6, 42, 26, "Scale",
                !terrain->tool_active && gizmo->mode == GIZMO_SCALE)) {
    terrain->tool_active = false;
    gizmo->mode = GIZMO_SCALE;
  }
  tx += 44;
  if (ui_button(ui, tx, 6, 42, 26,
                gizmo->space == GIZMO_WORLD ? "World" : "Local",
                gizmo->space == GIZMO_LOCAL)) {
    gizmo->space = (gizmo->space == GIZMO_WORLD) ? GIZMO_LOCAL : GIZMO_WORLD;
  }
  tx += 44;
  if (ui_button(ui, tx, 6, 56, 26, "Terrain", terrain->tool_active)) {
    terrain->tool_active = !terrain->tool_active;
  }
  tx += 62;

  /* Add Shape buttons */
  draw_text(ui, tx, 11, 0.60f, 0.64f, 0.72f, "Add:");
  tx += 28;
  const ShapeType add_shapes[] = {SHAPE_CUBE,    SHAPE_SPHERE, SHAPE_CYLINDER,
                                  SHAPE_CONE,    SHAPE_PLANE,  SHAPE_PYRAMID,
                                  SHAPE_TORUS,   SHAPE_FIGHTER, SHAPE_GRASS,
                                  SHAPE_TREE};
  const char *add_labels[] = {"Cube", "Sphr", "Cyl",   "Cone", "Pln",
                              "Pyr",  "Torus", "Rig",  "Grs",  "Tree"};
  const float add_widths[] = {34, 34, 28, 34, 28, 28, 40, 28, 28, 34};
  for (int i = 0; i < 10; i++) {
    if (ui_button(ui, tx, 6, add_widths[i], 26, add_labels[i], false)) {
      terrain->tool_active = false;
      ui->sky_panel_open = false;
      int idx = scene_add(scene, add_shapes[i], NULL, -1);
      if (idx >= 0) {
        float ty = terrain_sample_height(terrain, cam->target.x, cam->target.z);
        float y_off = (add_shapes[i] == SHAPE_FIGHTER ||
                       add_shapes[i] == SHAPE_GRASS ||
                       add_shapes[i] == SHAPE_TREE)
                          ? 0.0f
                          : 0.5f;
        scene->objs[idx].pos = v3(cam->target.x, ty + y_off, cam->target.z);
        if (add_shapes[i] == SHAPE_GRASS || add_shapes[i] == SHAPE_TREE) {
          scene->objs[idx].color[0] = 1.0f;
          scene->objs[idx].color[1] = 1.0f;
          scene->objs[idx].color[2] = 1.0f;
        }
        scene->selected = idx;
        if (add_shapes[i] == SHAPE_FIGHTER) {
          settings->show_bones = true;
          settings->pose_mode = true;
          settings->selected_bone = 9; /* R_Hand */
        }
      }
    }
    tx += add_widths[i] + 2.0f;
  }
  tx += 2;
  if (ui_button(ui, tx, 6, 50, 26, "Import", false)) {
    settings->import_model_req = true;
  }
  tx += 52;
  if (ui_button(ui, tx, 6, 36, 26, "Pose", settings->pose_mode)) {
    settings->pose_mode = !settings->pose_mode;
    if (settings->pose_mode) {
      settings->show_bones = true;
      if (scene->selected >= 0 && scene->selected < scene->count &&
          settings->selected_bone < 0) {
        const SceneObject *so = &scene->objs[scene->selected];
        const Mesh *sm = mesh_resolve(so->shape, so->custom_mesh_id);
        if (sm && sm->skel && sm->skel->count > 0) {
          settings->selected_bone =
              (sm->skel->count > 1) ? sm->skel->count - 1 : 0;
        }
      }
    }
  }
  tx += 40;

  /* Right-aligned Render toggles */
  float rx = (float)ui->win_w - 274.0f;
  if (rx < tx + 6.0f)
    rx = tx + 6.0f;
  if (ui_button(ui, rx, 6, 32, 26, "Sky", ui->sky_panel_open)) {
    ui->sky_panel_open = !ui->sky_panel_open;
    if (ui->sky_panel_open)
      terrain->tool_active = false;
  }
  rx += 34;
  if (ui_button(ui, rx, 6, 38, 26, "Shad", sky->shadows_enabled)) {
    sky->shadows_enabled = !sky->shadows_enabled;
  }
  rx += 40;
  if (ui_button(ui, rx, 6, 50, 26, "PS2 FX", settings->ps2_fx))
    settings->ps2_fx = !settings->ps2_fx;
  rx += 52;
  if (ui_button(ui, rx, 6, 36, 26, "Wire", settings->wireframe))
    settings->wireframe = !settings->wireframe;
  rx += 38;
  if (ui_button(ui, rx, 6, 36, 26, "Grid", settings->show_grid))
    settings->show_grid = !settings->show_grid;
  rx += 38;
  if (ui_button(ui, rx, 6, 56, 26, "Cam Rst", false))
    settings->reset_cam_req = true;

  /* --- LEFT PANEL: HIERARCHY --- */
  float panel_h = (float)(ui->win_h - UI_TOP_H - UI_BOT_H);
  draw_rect(0, UI_TOP_H, UI_LEFT_W, panel_h, 0.14f, 0.15f, 0.18f, 1.0f);
  draw_rect(UI_LEFT_W - 1, UI_TOP_H, 1, panel_h, 0.06f, 0.07f, 0.09f, 1.0f);

  draw_rect(0, UI_TOP_H, UI_LEFT_W - 1, 26, 0.17f, 0.18f, 0.22f, 1.0f);
  draw_text(ui, 10, UI_TOP_H + 6, 0.85f, 0.88f, 0.94f, "HIERARCHY");

  float hb_y = UI_TOP_H + 30.0f;
  if (ui_button(ui, 8, hb_y, 58, 22, "+Empty", false)) {
    int idx = scene_add(scene, SHAPE_EMPTY, "Group", -1);
    if (idx >= 0)
      scene->selected = idx;
  }
  if (ui_button(ui, 70, hb_y, 58, 22, "+Child", false)) {
    int p = (scene->selected >= 0 && scene->selected < scene->count &&
             !scene->objs[scene->selected].permanent)
                ? scene->selected
                : -1;
    int idx = scene_add(scene, SHAPE_CUBE, NULL, p);
    if (idx >= 0) {
      if (p >= 0)
        scene->objs[idx].pos = v3(0, 1.0f, 0);
      scene->selected = idx;
    }
  }
  if (ui_button(ui, 132, hb_y, 46, 22, "Dup", false)) {
    if (scene->selected >= 0 && !scene->objs[scene->selected].permanent) {
      scene_duplicate(scene, scene->selected);
    }
  }
  if (ui_button(ui, 182, hb_y, 48, 22, "Del", false)) {
    if (scene->selected >= 0 && !scene->objs[scene->selected].permanent) {
      scene_delete(scene, scene->selected);
    }
  }

  float list_top = hb_y + 28.0f;
  float list_bot = (float)(ui->win_h - UI_BOT_H - 4);
  if (pt_in_rect(ui->mx, ui->my, 0, list_top, UI_LEFT_W, list_bot - list_top) &&
      ui->wheel_delta != 0) {
    ui->hier_scroll -= (float)ui->wheel_delta * 0.2f;
    if (ui->hier_scroll < 0.0f)
      ui->hier_scroll = 0.0f;
  }

  float cur_y = list_top - ui->hier_scroll;
  draw_hierarchy_subtree(ui, scene, -1, 0, 0, &cur_y, UI_LEFT_W - 2, list_top,
                         list_bot);

  /* --- RIGHT PANEL: INSPECTOR --- */
  float ix = (float)(ui->win_w - UI_RIGHT_W);
  draw_rect(ix, UI_TOP_H, UI_RIGHT_W, panel_h, 0.14f, 0.15f, 0.18f, 1.0f);
  draw_rect(ix, UI_TOP_H, 1, panel_h, 0.06f, 0.07f, 0.09f, 1.0f);

  draw_rect(ix + 1, UI_TOP_H, UI_RIGHT_W - 1, 26, 0.17f, 0.18f, 0.22f, 1.0f);
  draw_text(ui, ix + 10, UI_TOP_H + 6, 0.85f, 0.88f, 0.94f, "INSPECTOR");

  float insp_top = (float)UI_TOP_H + 26.0f;
  float insp_bot = (float)(ui->win_h - UI_BOT_H);
  if (insp_bot < insp_top + 20.0f)
    insp_bot = insp_top + 20.0f;
  float insp_view_h = insp_bot - insp_top;

  if (pt_in_rect(ui->mx, ui->my, ix, insp_top, UI_RIGHT_W, insp_view_h) &&
      ui->wheel_delta != 0) {
    ui->insp_scroll -= (float)ui->wheel_delta * 0.28f;
  }
  if (ui->insp_scroll > ui->insp_max_scroll)
    ui->insp_scroll = ui->insp_max_scroll;
  if (ui->insp_scroll < 0.0f)
    ui->insp_scroll = 0.0f;

  /* Interactive scrollbar handle on right edge of Inspector */
  float sb_x = ix + UI_RIGHT_W - 7.0f;
  if (ui->insp_max_scroll > 1.0f) {
    if (pt_in_rect(ui->mx, ui->my, sb_x - 3.0f, insp_top, 10.0f, insp_view_h) &&
        ui->lmb_pressed) {
      ui->scrub_field_id = 402;
    }
    if (ui->scrub_field_id == 402) {
      if (ui->lmb_down) {
        float frac = (ui->my - insp_top) / insp_view_h;
        if (frac < 0.0f)
          frac = 0.0f;
        if (frac > 1.0f)
          frac = 1.0f;
        ui->insp_scroll = frac * ui->insp_max_scroll;
      } else {
        ui->scrub_field_id = -1;
      }
    }
  }

  bool saved_lmb_p = ui->lmb_pressed;
  bool in_insp_body =
      pt_in_rect(ui->mx, ui->my, ix, insp_top, UI_RIGHT_W - 7.0f, insp_view_h);
  if (!in_insp_body)
    ui->lmb_pressed = false;

  int sc_y = ui->win_h - (int)insp_bot;
  if (sc_y < 0)
    sc_y = 0;
  glEnable(GL_SCISSOR_TEST);
  glScissor((int)ix + 1, sc_y, UI_RIGHT_W - 1, (int)insp_view_h);

  float start_iy = insp_top + 10.0f - ui->insp_scroll;
  float iy = start_iy;
  bool sel_is_perm = (scene->selected >= 0 && scene->selected < scene->count &&
                      scene->objs[scene->selected].permanent);
  if (ui->sky_panel_open) {
    draw_text(ui, ix + 10, iy, 0.45f, 0.78f, 0.98f, "SKY & SUNLIGHT");
    iy += 24;

    float fw = (UI_RIGHT_W - 28.0f) * 0.5f;
    draw_text(ui, ix + 10, iy, 0.68f, 0.72f, 0.78f, "Sun Elevation");
    draw_text(ui, ix + 14 + fw, iy, 0.68f, 0.72f, 0.78f, "Azimuth");
    iy += 18;
    ui_float_field(ui, scene, 301, ix + 10, iy, fw, 22, "E", 0.98f, 0.78f,
                   0.32f, &sky->sun_elevation, 0.3f, 5.0f, 85.0f);
    ui_float_field(ui, scene, 302, ix + 14 + fw, iy, fw, 22, "A", 0.55f, 0.82f,
                   0.98f, &sky->sun_azimuth, 0.5f, 0.0f, 360.0f);
    iy += 32;

    draw_text(ui, ix + 10, iy, 0.68f, 0.72f, 0.78f, "Time of Day Presets");
    iy += 20;
    float pw = (UI_RIGHT_W - 28.0f) / 3.0f;
    if (ui_button(ui, ix + 10, iy, pw, 22, "Morning", false)) {
      sky->sun_elevation = 22.0f;
      sky->sun_azimuth = 75.0f;
    }
    if (ui_button(ui, ix + 14 + pw, iy, pw, 22, "Noon", false)) {
      sky->sun_elevation = 62.0f;
      sky->sun_azimuth = 35.0f;
    }
    if (ui_button(ui, ix + 18 + pw * 2, iy, pw, 22, "Sunset", false)) {
      sky->sun_elevation = 9.0f;
      sky->sun_azimuth = 240.0f;
    }
    iy += 32;

    if (ui_button(ui, ix + 10, iy, 120, 24,
                  sky->clouds_enabled ? "Clouds: ON" : "Clouds: OFF",
                  sky->clouds_enabled)) {
      sky->clouds_enabled = !sky->clouds_enabled;
    }
    if (ui_button(ui, ix + 136, iy, 122, 24,
                  sky->shadows_enabled ? "Shadows: ON" : "Shadows: OFF",
                  sky->shadows_enabled)) {
      sky->shadows_enabled = !sky->shadows_enabled;
    }
    iy += 34;
    draw_text(ui, ix + 10, iy, 0.55f, 0.60f, 0.68f,
              sky->shadow_supported ? "Shadow Map: 1024px PCF"
                                    : "Shadow Map: Unsupported");
    iy += 20;
  } else if (terrain->tool_active || sel_is_perm) {
    draw_text(ui, ix + 10, iy, 0.95f, 0.48f, 0.40f, "INFINITE TERRAIN (UE5)");
    iy += 20;
    draw_text(ui, ix + 10, iy, 0.68f, 0.72f, 0.78f,
              "Status: Permanent / Locked");
    iy += 18;
    draw_text(ui, ix + 10, iy, 0.55f, 0.60f, 0.66f,
              "(Cannot delete or duplicate)");
    iy += 24;

    if (scene->count > 0 && scene->objs[0].permanent) {
      if (ui_button(ui, ix + 10, iy, 120, 22,
                    scene->objs[0].visible ? "Visible" : "Hidden",
                    scene->objs[0].visible)) {
        scene->objs[0].visible = !scene->objs[0].visible;
      }
      if (ui_button(ui, ix + 136, iy, 122, 22,
                    terrain->tool_active ? "Sculpt: ON" : "Sculpt: OFF",
                    terrain->tool_active)) {
        terrain->tool_active = !terrain->tool_active;
      }
      iy += 32;
    }

    draw_text(ui, ix + 10, iy, 0.45f, 0.78f, 0.98f, "TERRAIN SCULPT TOOL");
    iy += 22;

    float bw = (UI_RIGHT_W - 28.0f) / 3.0f;
    for (int b = 0; b < BRUSH_COUNT; b++) {
      float bx = ix + 10.0f + (float)(b % 3) * (bw + 4.0f);
      float by2 = iy + (float)(b / 3) * 26.0f;
      if (ui_button(ui, bx, by2, bw, 22,
                    terrain_brush_name((TerrainBrushMode)b),
                    terrain->brush_mode == (TerrainBrushMode)b)) {
        terrain->brush_mode = (TerrainBrushMode)b;
        terrain->tool_active = true;
      }
    }
    iy += ((BRUSH_COUNT + 2) / 3) * 26 + 8;

    float fw = (UI_RIGHT_W - 28.0f) * 0.5f;
    draw_text(ui, ix + 10, iy, 0.68f, 0.72f, 0.78f, "Brush Radius");
    draw_text(ui, ix + 14 + fw, iy, 0.68f, 0.72f, 0.78f, "Strength");
    iy += 18;
    ui_float_field(ui, scene, 201, ix + 10, iy, fw, 22, "R", 0.35f, 0.85f,
                   0.98f, &terrain->brush_radius, 0.05f, 0.5f, 24.0f);
    ui_float_field(ui, scene, 202, ix + 14 + fw, iy, fw, 22, "S", 0.98f, 0.72f,
                   0.32f, &terrain->brush_strength, 0.05f, 0.2f, 20.0f);
    iy += 32;

    if (ui_button(ui, ix + 10, iy, UI_RIGHT_W - 22, 24,
                  "Flatten Terrain (Reset)", false)) {
      terrain_reset(terrain);
    }
    iy += 30;

    draw_text(ui, ix + 10, iy, 0.35f, 0.94f, 0.45f, "3D GRASS FOLIAGE");
    iy += 20;
    float gw = (UI_RIGHT_W - 30.0f) / 3.0f;
    if (ui_button(ui, ix + 10, iy, gw, 22,
                  terrain->grass_enabled ? "Grass:ON" : "Grass:OFF",
                  terrain->grass_enabled)) {
      terrain->grass_enabled = !terrain->grass_enabled;
    }
    if (ui_button(ui, ix + 14 + gw, iy, gw, 22, "Fill Patch", false)) {
      terrain_fill_grass_area(terrain, cam->target, 12.0f, 4);
    }
    if (ui_button(ui, ix + 18 + gw * 2, iy, gw, 22, "Clear All", false)) {
      terrain_clear_grass(terrain);
    }
    iy += 28;

    draw_text(ui, ix + 10, iy, 0.22f, 0.84f, 0.42f, "3D TREE FOLIAGE");
    iy += 20;
    if (ui_button(ui, ix + 10, iy, gw, 22,
                  terrain->trees_enabled ? "Trees:ON" : "Trees:OFF",
                  terrain->trees_enabled)) {
      terrain->trees_enabled = !terrain->trees_enabled;
    }
    if (ui_button(ui, ix + 14 + gw, iy, gw, 22, "Fill Forest", false)) {
      terrain_fill_trees_area(terrain, cam->target, 18.0f, 1);
    }
    if (ui_button(ui, ix + 18 + gw * 2, iy, gw, 22, "Clear Trees", false)) {
      terrain_clear_trees(terrain);
    }
    iy += 28;

    draw_text(ui, ix + 10, iy, 0.55f, 0.60f, 0.68f, "LMB Drag: Sculpt / Paint Foliage");
    iy += 16;
    draw_text(ui, ix + 10, iy, 0.55f, 0.60f, 0.68f,
              "Shift+LMB: Invert / Erase Foliage");
    iy += 16;
    draw_text(ui, ix + 10, iy, 0.55f, 0.60f, 0.68f, "Hotkey [T]: Toggle Tool");
    iy += 20;
  } else if (scene->selected >= 0 && scene->selected < scene->count) {
    SceneObject *obj = &scene->objs[scene->selected];

    /* Name field */
    draw_text(ui, ix + 10, iy + 3, 0.68f, 0.72f, 0.78f, "Name");
    bool name_ed = (ui->editing_text && ui->active_field_id == 100);
    bool name_hov =
        pt_in_rect(ui->mx, ui->my, ix + 62, iy, UI_RIGHT_W - 74, 22);
    draw_rect(ix + 62, iy, UI_RIGHT_W - 74, 22, name_ed ? 0.12f : 0.17f, 0.18f,
              0.23f, 1.0f);
    draw_rect_outline(ix + 62, iy, UI_RIGHT_W - 74, 22, name_ed ? 0.45f : 0.30f,
                      name_ed ? 0.72f : 0.32f, name_ed ? 0.98f : 0.38f, 1.0f);
    if (name_hov && ui->lmb_pressed) {
      ui->editing_text = true;
      ui->active_field_id = 100;
      snprintf(ui->edit_buf, sizeof(ui->edit_buf), "%s", obj->name);
      ui->edit_len = (int)strlen(ui->edit_buf);
    }
    char nbuf[40];
    if (name_ed)
      snprintf(nbuf, sizeof(nbuf), "%.24s_", ui->edit_buf);
    else
      snprintf(nbuf, sizeof(nbuf), "%.25s", obj->name);
    draw_text(ui, ix + 67, iy + 3, 0.94f, 0.95f, 0.98f, nbuf);
    iy += 28;

    /* Shape & Visible */
    char sh_lbl[56];
    if (obj->shape == SHAPE_CUSTOM && obj->custom_mesh_id >= 0) {
      const Mesh *cm = mesh_get_custom(obj->custom_mesh_id);
      snprintf(sh_lbl, sizeof(sh_lbl), "Mesh:%dT", cm->tri_count);
    } else {
      snprintf(sh_lbl, sizeof(sh_lbl), "Shape: %s",
               shape_type_name(obj->shape));
    }
    if (ui_button(ui, ix + 10, iy, 150, 22, sh_lbl, false)) {
      int max_s = (obj->custom_mesh_id >= 0) ? SHAPE_COUNT : SHAPE_CUSTOM;
      obj->shape = (ShapeType)((obj->shape + 1) % max_s);
      scene_sync_object_pose(obj);
      settings->selected_bone = -1;
      settings->hover_bone = -1;
    }
    if (ui_button(ui, ix + 168, iy, 90, 22, obj->visible ? "Visible" : "Hidden",
                  obj->visible)) {
      obj->visible = !obj->visible;
    }
    iy += 28;

    /* Parent cycle */
    char par_lbl[56];
    if (obj->parent >= 0 && obj->parent < scene->count) {
      snprintf(par_lbl, sizeof(par_lbl), "Parent: %.18s",
               scene->objs[obj->parent].name);
    } else {
      snprintf(par_lbl, sizeof(par_lbl), "Parent: None (Root)");
    }
    if (ui_button(ui, ix + 10, iy, UI_RIGHT_W - 22, 22, par_lbl, false)) {
      int next_p = obj->parent + 1;
      while (next_p < scene->count) {
        if (next_p != scene->selected && !scene->objs[next_p].permanent &&
            !scene_is_ancestor(scene, scene->selected, next_p)) {
          break;
        }
        next_p++;
      }
      obj->parent = (next_p < scene->count) ? next_p : -1;
      obj->parent_bone = -1;
    }
    iy += 28;

    /* Parent Bone attachment (when parent has a skeleton) */
    if (obj->parent >= 0 && obj->parent < scene->count) {
      const SceneObject *po = &scene->objs[obj->parent];
      const Mesh *pm = mesh_resolve(po->shape, po->custom_mesh_id);
      if (po->pose && pm && pm->skel && pm->skel->count > 0) {
        if (obj->parent_bone >= pm->skel->count)
          obj->parent_bone = -1;
        char pb_lbl[56];
        if (obj->parent_bone >= 0) {
          snprintf(pb_lbl, sizeof(pb_lbl), "Bone: %.18s",
                   pm->skel->bones[obj->parent_bone].name);
        } else {
          snprintf(pb_lbl, sizeof(pb_lbl), "Bone: None (Origin)");
        }
        if (ui_button(ui, ix + 10, iy, UI_RIGHT_W - 22, 22, pb_lbl,
                      obj->parent_bone >= 0)) {
          obj->parent_bone++;
          if (obj->parent_bone >= pm->skel->count)
            obj->parent_bone = -1;
        }
        iy += 26;
      } else {
        obj->parent_bone = -1;
      }
    }
    iy += 6;

    /* Transform section */
    draw_text(ui, ix + 10, iy, 0.45f, 0.78f, 0.98f, "TRANSFORM");
    if (ui_button(ui, ix + UI_RIGHT_W - 76, iy - 3, 64, 20, "Reset", false)) {
      obj->pos = v3(0, 0, 0);
      obj->rot = v3(0, 0, 0);
      obj->scale = v3(1, 1, 1);
    }
    iy += 24;

    float fw = (UI_RIGHT_W - 28.0f) / 3.0f;
    draw_text(ui, ix + 10, iy, 0.68f, 0.72f, 0.78f, "Position");
    iy += 18;
    ui_float_field(ui, scene, 1, ix + 10, iy, fw, 22, "X", 0.95f, 0.35f, 0.35f,
                   &obj->pos.x, 0.02f, 0, 0);
    ui_float_field(ui, scene, 2, ix + 14 + fw, iy, fw, 22, "Y", 0.35f, 0.90f,
                   0.42f, &obj->pos.y, 0.02f, 0, 0);
    ui_float_field(ui, scene, 3, ix + 18 + fw * 2, iy, fw, 22, "Z", 0.35f,
                   0.62f, 0.98f, &obj->pos.z, 0.02f, 0, 0);
    iy += 28;

    draw_text(ui, ix + 10, iy, 0.68f, 0.72f, 0.78f, "Rotation (deg)");
    iy += 18;
    ui_float_field(ui, scene, 4, ix + 10, iy, fw, 22, "X", 0.95f, 0.35f, 0.35f,
                   &obj->rot.x, 0.5f, 0, 0);
    ui_float_field(ui, scene, 5, ix + 14 + fw, iy, fw, 22, "Y", 0.35f, 0.90f,
                   0.42f, &obj->rot.y, 0.5f, 0, 0);
    ui_float_field(ui, scene, 6, ix + 18 + fw * 2, iy, fw, 22, "Z", 0.35f,
                   0.62f, 0.98f, &obj->rot.z, 0.5f, 0, 0);
    iy += 28;

    draw_text(ui, ix + 10, iy, 0.68f, 0.72f, 0.78f, "Scale");
    iy += 18;
    ui_float_field(ui, scene, 7, ix + 10, iy, fw, 22, "X", 0.95f, 0.35f, 0.35f,
                   &obj->scale.x, 0.01f, 0.01f, 100.0f);
    ui_float_field(ui, scene, 8, ix + 14 + fw, iy, fw, 22, "Y", 0.35f, 0.90f,
                   0.42f, &obj->scale.y, 0.01f, 0.01f, 100.0f);
    ui_float_field(ui, scene, 9, ix + 18 + fw * 2, iy, fw, 22, "Z", 0.35f,
                   0.62f, 0.98f, &obj->scale.z, 0.01f, 0.01f, 100.0f);
    iy += 36;

    /* Material Color */
    draw_text(ui, ix + 10, iy, 0.45f, 0.78f, 0.98f, "MATERIAL COLOR");
    draw_rect(ix + UI_RIGHT_W - 56, iy - 2, 44, 18, obj->color[0],
              obj->color[1], obj->color[2], 1.0f);
    draw_rect_outline(ix + UI_RIGHT_W - 56, iy - 2, 44, 18, 0.5f, 0.5f, 0.55f,
                      1.0f);
    iy += 24;

    ui_float_field(ui, scene, 10, ix + 10, iy, fw, 22, "R", 0.95f, 0.35f, 0.35f,
                   &obj->color[0], 0.005f, 0.0f, 1.0f);
    ui_float_field(ui, scene, 11, ix + 14 + fw, iy, fw, 22, "G", 0.35f, 0.90f,
                   0.42f, &obj->color[1], 0.005f, 0.0f, 1.0f);
    ui_float_field(ui, scene, 12, ix + 18 + fw * 2, iy, fw, 22, "B", 0.35f,
                   0.62f, 0.98f, &obj->color[2], 0.005f, 0.0f, 1.0f);
    iy += 32;

    if (obj->shape == SHAPE_CUSTOM && obj->custom_mesh_id >= 0) {
      const Mesh *cm = mesh_get_custom(obj->custom_mesh_id);
      char tex_st[48];
      snprintf(tex_st, sizeof(tex_st), "Texture: %s",
               cm->tex_id ? "Loaded" : "None");
      draw_text(ui, ix + 10, iy + 3, cm->tex_id ? 0.45f : 0.72f,
                cm->tex_id ? 0.90f : 0.58f, cm->tex_id ? 0.55f : 0.48f, tex_st);
      if (ui_button(ui, ix + 132, iy, UI_RIGHT_W - 144, 22, "Load Texture...",
                    false)) {
        settings->load_tex_req = true;
      }
      iy += 30;
    }

    const Mesh *sel_mesh = mesh_resolve(obj->shape, obj->custom_mesh_id);
    if (sel_mesh && sel_mesh->skel && sel_mesh->skel->count > 0 && obj->pose) {
      const Skeleton *skel = sel_mesh->skel;
      if (settings->selected_bone >= skel->count)
        settings->selected_bone = skel->count - 1;

      char sk_hdr[48];
      snprintf(sk_hdr, sizeof(sk_hdr), "RIG & IK (%d bones)", skel->count);
      draw_text(ui, ix + 10, iy, 0.96f, 0.78f, 0.34f, sk_hdr);
      iy += 20;

      float bw = (UI_RIGHT_W - 26.0f) * 0.5f;
      if (ui_button(ui, ix + 10, iy, bw, 22,
                    settings->show_bones ? "Bones: ON" : "Bones: OFF",
                    settings->show_bones)) {
        settings->show_bones = !settings->show_bones;
      }
      if (ui_button(ui, ix + 14 + bw, iy, bw, 22,
                    settings->pose_mode ? "Pose/IK: ON" : "Pose/IK: OFF",
                    settings->pose_mode)) {
        settings->pose_mode = !settings->pose_mode;
        if (settings->pose_mode) {
          settings->show_bones = true;
          if (settings->selected_bone < 0) {
            settings->selected_bone = (skel->count > 1) ? skel->count - 1 : 0;
          }
        }
      }
      iy += 26;

      /* Bone selector row */
      bool bone_changed = false;
      if (ui_button(ui, ix + 10, iy, 24, 22, "<", false)) {
        if (settings->selected_bone <= 0)
          settings->selected_bone = skel->count - 1;
        else
          settings->selected_bone--;
        bone_changed = true;
      }
      char b_lbl[48];
      if (settings->selected_bone >= 0 &&
          settings->selected_bone < skel->count) {
        snprintf(b_lbl, sizeof(b_lbl), "Bone: %.14s",
                 skel->bones[settings->selected_bone].name);
      } else {
        snprintf(b_lbl, sizeof(b_lbl), "Bone: (Click Joint)");
      }
      if (ui_button(ui, ix + 38, iy, UI_RIGHT_W - 88, 22, b_lbl,
                    settings->selected_bone >= 0)) {
        if (settings->selected_bone < 0)
          settings->selected_bone = 0;
        else
          settings->selected_bone = (settings->selected_bone + 1) % skel->count;
        bone_changed = true;
      }
      if (ui_button(ui, ix + UI_RIGHT_W - 46, iy, 24, 22, ">", false)) {
        settings->selected_bone = (settings->selected_bone + 1) % skel->count;
        bone_changed = true;
      }
      if (bone_changed && settings->selected_bone >= 0 &&
          settings->selected_bone < skel->count &&
          obj->pose->ik_target_obj[settings->selected_bone] >= 0) {
        int ch = obj->pose->ik_chain_len[settings->selected_bone];
        if (ch >= 1 && ch <= 12)
          settings->ik_chain_len = ch;
      }
      iy += 26;

      /* IK Chain Length + Reset Pose */
      if (settings->ik_chain_len < 1)
        settings->ik_chain_len = 1;
      if (settings->ik_chain_len > 12)
        settings->ik_chain_len = 12;
      char ch_lbl[24];
      snprintf(ch_lbl, sizeof(ch_lbl), "IK Chain:%d", settings->ik_chain_len);
      if (ui_button(ui, ix + 10, iy, 22, 22, "-", false)) {
        if (settings->ik_chain_len > 1)
          settings->ik_chain_len--;
        if (settings->selected_bone >= 0 &&
            settings->selected_bone < skel->count) {
          obj->pose->ik_chain_len[settings->selected_bone] =
              settings->ik_chain_len;
        }
      }
      draw_rect(ix + 34, iy, 82, 22, 0.10f, 0.11f, 0.14f, 1.0f);
      draw_rect_outline(ix + 34, iy, 82, 22, 0.28f, 0.30f, 0.36f, 1.0f);
      draw_text(ui, ix + 39, iy + 4, 0.85f, 0.88f, 0.94f, ch_lbl);
      if (ui_button(ui, ix + 118, iy, 22, 22, "+", false)) {
        if (settings->ik_chain_len < 12)
          settings->ik_chain_len++;
        if (settings->selected_bone >= 0 &&
            settings->selected_bone < skel->count) {
          obj->pose->ik_chain_len[settings->selected_bone] =
              settings->ik_chain_len;
        }
      }
      if (ui_button(ui, ix + 146, iy, UI_RIGHT_W - 158, 22, "Reset Pose",
                    false)) {
        pose_reset(obj->pose);
        pose_compute_matrices(skel, obj->pose);
      }
      iy += 26;

      /* Bind Selected Bone IK to a Scene Object */
      if (settings->selected_bone >= 0 &&
          settings->selected_bone < skel->count) {
        int sb = settings->selected_bone;
        int cur_tgt = obj->pose->ik_target_obj[sb];
        if (cur_tgt >= scene->count || cur_tgt == scene->selected) {
          cur_tgt = -1;
          obj->pose->ik_target_obj[sb] = -1;
        }
        char iko_lbl[48];
        if (cur_tgt >= 0) {
          snprintf(iko_lbl, sizeof(iko_lbl), "IK Obj: %.10s",
                   scene->objs[cur_tgt].name);
        } else {
          snprintf(iko_lbl, sizeof(iko_lbl), "IK Obj: None");
        }
        if (ui_button(ui, ix + 10, iy, 160, 22, iko_lbl, cur_tgt >= 0)) {
          int nt = cur_tgt + 1;
          while (nt < scene->count) {
            if (nt != scene->selected && !scene->objs[nt].permanent &&
                !scene_is_ancestor(scene, scene->selected, nt)) {
              break;
            }
            nt++;
          }
          obj->pose->ik_target_obj[sb] = (nt < scene->count) ? nt : -1;
          if (obj->pose->ik_target_obj[sb] >= 0) {
            obj->pose->ik_chain_len[sb] = settings->ik_chain_len;
            scene_update_ik_constraints(scene);
          }
        }
        if (cur_tgt >= 0) {
          if (ui_button(ui, ix + 174, iy, UI_RIGHT_W - 186, 22, "Unpin",
                        false)) {
            obj->pose->ik_target_obj[sb] = -1;
          }
        } else {
          if (ui_button(ui, ix + 174, iy, UI_RIGHT_W - 186, 22, "Pin New",
                        false)) {
            int char_idx = scene->selected;
            pose_compute_matrices(skel, obj->pose);
            Mat4 bw = m4_mul(scene_world_matrix(scene, char_idx),
                             obj->pose->bone_model[sb]);
            char hname[48];
            snprintf(hname, sizeof(hname), "IK_%.36s", skel->bones[sb].name);
            int hidx = scene_add(scene, SHAPE_SPHERE, hname, -1);
            if (hidx >= 0) {
              scene->objs[hidx].pos = v3(bw.m[12], bw.m[13], bw.m[14]);
              scene->objs[hidx].scale = v3(0.20f, 0.20f, 0.20f);
              scene->objs[hidx].color[0] = 0.22f;
              scene->objs[hidx].color[1] = 0.98f;
              scene->objs[hidx].color[2] = 0.56f;
              scene->objs[char_idx].pose->ik_target_obj[sb] = hidx;
              scene->objs[char_idx].pose->ik_chain_len[sb] =
                  settings->ik_chain_len;
              scene->selected = hidx;
              gizmo->mode = GIZMO_TRANSLATE;
              terrain->tool_active = false;
            }
          }
        }
        iy += 26;
      }

      /* --- ANIMATION PLAYER & FILE LOADER --- */
      char an_hdr[48];
      snprintf(an_hdr, sizeof(an_hdr), "ANIM (%d)",
               sel_mesh->anims.count);
      draw_text(ui, ix + 10, iy + 2, 0.45f, 0.88f, 0.96f, an_hdr);
      bool gik_on = !obj->anim.disable_ground_ik;
      if (ui_button(ui, ix + 86, iy - 1, 102, 20,
                    gik_on ? "GroundIK:ON" : "GroundIK:OFF", gik_on)) {
        obj->anim.disable_ground_ik = !obj->anim.disable_ground_ik;
        if (obj->anim.clip_idx >= 0 && obj->anim.clip_idx < sel_mesh->anims.count) {
          scene_evaluate_character_pose(scene, scene->selected, terrain, 0.0f);
        }
      }
      if (ui_button(ui, ix + UI_RIGHT_W - 76, iy - 1, 64, 20, "+Anim...",
                    false)) {
        settings->add_anim_req = true;
      }
      iy += 22;

      int ccnt = sel_mesh->anims.count;
      if (ccnt > 0) {
        if (obj->anim.clip_idx >= ccnt)
          obj->anim.clip_idx = 0;
        bool clip_changed = false;
        if (ui_button(ui, ix + 10, iy, 24, 22, "<", false)) {
          if (obj->anim.clip_idx <= 0)
            obj->anim.clip_idx = ccnt - 1;
          else
            obj->anim.clip_idx--;
          clip_changed = true;
        }
        char cl_lbl[48];
        if (obj->anim.clip_idx >= 0) {
          snprintf(cl_lbl, sizeof(cl_lbl), "%.19s",
                   sel_mesh->anims.clips[obj->anim.clip_idx].name);
        } else {
          snprintf(cl_lbl, sizeof(cl_lbl), "(No Clip Active)");
        }
        if (ui_button(ui, ix + 38, iy, UI_RIGHT_W - 88, 22, cl_lbl,
                      obj->anim.clip_idx >= 0)) {
          obj->anim.clip_idx = (obj->anim.clip_idx + 1) % ccnt;
          clip_changed = true;
        }
        if (ui_button(ui, ix + UI_RIGHT_W - 46, iy, 24, 22, ">", false)) {
          obj->anim.clip_idx = (obj->anim.clip_idx + 1) % ccnt;
          clip_changed = true;
        }
        if (clip_changed && obj->anim.clip_idx >= 0) {
          obj->anim.time = 0.0f;
          scene_evaluate_character_pose(scene, scene->selected, terrain, 0.0f);
        }
        iy += 25;

        if (obj->anim.clip_idx >= 0) {
          const AnimClip *ac = &sel_mesh->anims.clips[obj->anim.clip_idx];
          if (ui_button(ui, ix + 10, iy, 54, 22,
                        obj->anim.playing ? "Pause" : "Play",
                        obj->anim.playing)) {
            obj->anim.playing = !obj->anim.playing;
          }
          if (ui_button(ui, ix + 68, iy, 46, 22, "Stop", false)) {
            obj->anim.playing = false;
            obj->anim.time = 0.0f;
            scene_evaluate_character_pose(scene, scene->selected, terrain, 0.0f);
          }
          if (ui_button(ui, ix + 118, iy, 46, 22,
                        obj->anim.loop ? "Loop" : "Once", obj->anim.loop)) {
            obj->anim.loop = !obj->anim.loop;
          }
          if (obj->anim.speed <= 0.0f)
            obj->anim.speed = 1.0f;
          ui_float_field(ui, scene, 401, ix + 168, iy, UI_RIGHT_W - 180, 22,
                         "x", 0.55f, 0.85f, 0.96f, &obj->anim.speed, 0.01f,
                         0.1f, 4.0f);
          iy += 25;

          /* Interactive timeline scrub bar */
          float bar_x = ix + 10.0f;
          float bar_w = UI_RIGHT_W - 22.0f;
          float bar_h = 18.0f;
          bool bar_hov = pt_in_rect(ui->mx, ui->my, bar_x, iy, bar_w, bar_h);
          if (bar_hov && ui->lmb_pressed) {
            ui->scrub_field_id = 400;
            obj->anim.playing = false;
          }
          if (ui->scrub_field_id == 400) {
            if (ui->lmb_down) {
              float frac = (ui->mx - bar_x) / bar_w;
              if (frac < 0.0f)
                frac = 0.0f;
              if (frac > 1.0f)
                frac = 1.0f;
              obj->anim.time = frac * ac->duration;
              scene_evaluate_character_pose(scene, scene->selected, terrain, 0.0f);
            } else {
              ui->scrub_field_id = -1;
            }
          }

          float prog =
              (ac->duration > 1e-5f) ? (obj->anim.time / ac->duration) : 0.0f;
          if (prog < 0.0f)
            prog = 0.0f;
          if (prog > 1.0f)
            prog = 1.0f;
          draw_rect(bar_x, iy, bar_w, bar_h, 0.10f, 0.11f, 0.14f, 1.0f);
          draw_rect(bar_x + 1, iy + 1, (bar_w - 2.0f) * prog, bar_h - 2.0f,
                    0.22f, 0.58f, 0.82f, 0.85f);
          draw_rect_outline(bar_x, iy, bar_w, bar_h, bar_hov ? 0.50f : 0.28f,
                            bar_hov ? 0.78f : 0.30f, bar_hov ? 0.98f : 0.36f,
                            1.0f);
          char tm_lbl[32];
          snprintf(tm_lbl, sizeof(tm_lbl), "%.2fs / %.2fs", obj->anim.time,
                   ac->duration);
          draw_text(ui, bar_x + 8, iy + 2, 0.92f, 0.95f, 0.98f, tm_lbl);
          iy += 23;
        }
      } else {
        draw_text(ui, ix + 10, iy, 0.58f, 0.62f, 0.68f,
                  "No clips yet. Click +Anim...");
        iy += 20;
      }

      /* --- ANIMATION LAYERS (LAYERED BLEND PER BONE) --- */
      if (obj->anim_layers && ccnt > 0) {
        AnimLayerStack *ls = obj->anim_layers;
        iy += 4;
        draw_rect(ix + 10, iy, UI_RIGHT_W - 22, 1, 0.24f, 0.26f, 0.32f, 1.0f);
        iy += 6;
        char al_hdr[48];
        snprintf(al_hdr, sizeof(al_hdr), "LAYERS (%d)", ls->count);
        draw_text(ui, ix + 10, iy + 2, 0.45f, 0.92f, 0.85f, al_hdr);
        if (ui_button(ui, ix + 96, iy - 1, 68, 20,
                      settings->show_mask_preview ? "MaskVis" : "MaskOff",
                      settings->show_mask_preview)) {
          settings->show_mask_preview = !settings->show_mask_preview;
          if (settings->show_mask_preview) settings->show_bones = true;
        }
        if (ui_button(ui, ix + UI_RIGHT_W - 86, iy - 1, 74, 20, "+Layer", false)) {
          char lnm[32];
          snprintf(lnm, sizeof(lnm), "Layer_%d", ls->count);
          int nli = anim_layer_add(ls, skel, lnm);
          if (nli >= 0) {
            settings->selected_layer = nli;
            anim_layer_set_clip(ls, nli, (obj->anim.clip_idx >= 0) ? obj->anim.clip_idx : 0);
            anim_layer_set_mask_preset(ls, nli, skel, BONE_MASK_UPPER_BODY);
            scene_evaluate_character_pose(scene, scene->selected, terrain, 0.0f);
          }
        }
        iy += 23;

        if (ls->count > 0) {
          if (settings->selected_layer < 0 || settings->selected_layer >= ls->count)
            settings->selected_layer = 0;
          int li = settings->selected_layer;
          AnimLayer *cur_l = &ls->layers[li];

          if (ui_button(ui, ix + 10, iy, 22, 20, "<", false)) {
            settings->selected_layer = (li + ls->count - 1) % ls->count;
            li = settings->selected_layer;
            cur_l = &ls->layers[li];
          }
          char llbl[48];
          snprintf(llbl, sizeof(llbl), "L%d:%.11s", li, cur_l->name);
          draw_rect(ix + 34, iy, 108, 20, 0.13f, 0.14f, 0.18f, 1.0f);
          draw_text(ui, ix + 39, iy + 3, 0.90f, 0.94f, 0.98f, llbl);
          if (ui_button(ui, ix + 144, iy, 22, 20, ">", false)) {
            settings->selected_layer = (li + 1) % ls->count;
            li = settings->selected_layer;
            cur_l = &ls->layers[li];
          }
          if (ui_button(ui, ix + 170, iy, 40, 20, cur_l->enabled ? "ON" : "OFF", cur_l->enabled)) {
            cur_l->enabled = !cur_l->enabled;
            scene_evaluate_character_pose(scene, scene->selected, terrain, 0.0f);
          }
          if (ui_button(ui, ix + 214, iy, UI_RIGHT_W - 226, 20, "Del", false)) {
            anim_layer_remove(ls, li);
            if (settings->selected_layer >= ls->count) settings->selected_layer = ls->count - 1;
            scene_evaluate_character_pose(scene, scene->selected, terrain, 0.0f);
          } else {
            iy += 23;
            char lc_lbl[48];
            if (cur_l->clip_idx >= 0 && cur_l->clip_idx < ccnt) {
              snprintf(lc_lbl, sizeof(lc_lbl), "Clip: %.12s", sel_mesh->anims.clips[cur_l->clip_idx].name);
            } else {
              snprintf(lc_lbl, sizeof(lc_lbl), "Clip: None");
            }
            if (ui_button(ui, ix + 10, iy, 152, 20, lc_lbl, cur_l->clip_idx >= 0)) {
              int nc = (cur_l->clip_idx + 1) % ccnt;
              anim_layer_set_clip(ls, li, nc);
              scene_evaluate_character_pose(scene, scene->selected, terrain, 0.0f);
            }
            if (ui_button(ui, ix + 166, iy, UI_RIGHT_W - 178, 20,
                          cur_l->playing ? "Playing" : "Paused", cur_l->playing)) {
              cur_l->playing = !cur_l->playing;
            }
            iy += 23;

            char pm_lbl[48];
            snprintf(pm_lbl, sizeof(pm_lbl), "Mask: %.11s", bone_mask_preset_name(cur_l->mask.preset));
            if (ui_button(ui, ix + 10, iy, 146, 20, pm_lbl, true)) {
              BoneMaskPreset nxt = (BoneMaskPreset)(((int)cur_l->mask.preset + 1) % BONE_MASK_CUSTOM);
              anim_layer_set_mask_preset(ls, li, skel, nxt);
              scene_evaluate_character_pose(scene, scene->selected, terrain, 0.0f);
            }
            if (ui_button(ui, ix + 160, iy, UI_RIGHT_W - 172, 20, "Sel+Ch Mask", false)) {
              if (settings->selected_bone >= 0 && settings->selected_bone < skel->count) {
                float nw = (cur_l->mask.weights[settings->selected_bone] > 0.5f) ? 0.0f : 1.0f;
                anim_layer_set_bone_weight(ls, li, skel, settings->selected_bone, nw, true);
                scene_evaluate_character_pose(scene, scene->selected, terrain, 0.0f);
              }
            }
            iy += 23;

            float prev_w = cur_l->weight;
            ui_float_field(ui, scene, 410, ix + 10, iy, UI_RIGHT_W - 22, 20,
                           "Blend Weight", 0.45f, 0.92f, 0.85f, &cur_l->weight, 0.01f, 0.0f, 1.0f);
            if (fabsf(cur_l->weight - prev_w) > 1e-5f) {
              scene_evaluate_character_pose(scene, scene->selected, terrain, 0.0f);
            }
            iy += 24;
          }
        }
      }

      /* --- CONTROL RIG & TWO-BONE IK --- */
      if (obj->ctrl_rig) {
        ControlRig *cr = obj->ctrl_rig;
        iy += 4;
        draw_rect(ix + 10, iy, UI_RIGHT_W - 22, 1, 0.24f, 0.26f, 0.32f, 1.0f);
        iy += 6;
        draw_text(ui, ix + 10, iy + 2, 0.98f, 0.72f, 0.38f, "CONTROL RIG");
        if (ui_button(ui, ix + 106, iy - 1, 76, 20,
                      cr->enabled ? "Rig:ON" : "Rig:OFF", cr->enabled)) {
          cr->enabled = !cr->enabled;
          scene_evaluate_character_pose(scene, scene->selected, terrain, 0.0f);
        }
        if (ui_button(ui, ix + UI_RIGHT_W - 82, iy - 1, 70, 20, "ResetAll", false)) {
          control_rig_reset_all(cr);
          scene_evaluate_character_pose(scene, scene->selected, terrain, 0.0f);
        }
        iy += 23;

        /* Procedural bone nudges on selected bone + reset bone */
        if (settings->selected_bone >= 0 && settings->selected_bone < skel->count) {
          int sb = settings->selected_bone;
          Quat add15 = q_ident();
          bool nudge = false;
          if (ui_button(ui, ix + 10, iy, 46, 20, "Pitch+", false)) {
            add15 = q_from_axis_angle(v3(1, 0, 0), DEG2RAD(15.0f)); nudge = true;
          }
          if (ui_button(ui, ix + 60, iy, 46, 20, "Yaw+", false)) {
            add15 = q_from_axis_angle(v3(0, 1, 0), DEG2RAD(15.0f)); nudge = true;
          }
          if (ui_button(ui, ix + 110, iy, 46, 20, "Roll+", false)) {
            add15 = q_from_axis_angle(v3(0, 0, 1), DEG2RAD(15.0f)); nudge = true;
          }
          if (ui_button(ui, ix + 160, iy, UI_RIGHT_W - 172, 20, "ResetBone",
                        cr->bones[sb].active)) {
            control_rig_reset_bone(cr, sb);
            scene_evaluate_character_pose(scene, scene->selected, terrain, 0.0f);
          }
          if (nudge) {
            Quat cur_r = cr->bones[sb].has_rot ? cr->bones[sb].rot_value : q_ident();
            control_rig_set_bone_rotation(cr, skel, sb, CRIG_SPACE_LOCAL, true,
                                          q_norm(q_mul(cur_r, add15)), 1.0f);
            scene_evaluate_character_pose(scene, scene->selected, terrain, 0.0f);
          }
          iy += 23;
        }

        if (ui_button(ui, ix + 10, iy, 120, 20, "+2B IK (Sel Bone)", false)) {
          if (settings->selected_bone >= 0 && settings->selected_bone < skel->count) {
            int char_idx = scene->selected;
            Mat4 obj_w = scene_world_matrix(scene, char_idx);
            pose_compute_matrices(skel, obj->pose);
            Vec3 comp_pos = v3(obj->pose->bone_model[settings->selected_bone].m[12],
                               obj->pose->bone_model[settings->selected_bone].m[13],
                               obj->pose->bone_model[settings->selected_bone].m[14]);
            int iki = control_rig_add_ik_chain(cr, skel, skel->bones[settings->selected_bone].name,
                                               -1, -1, settings->selected_bone);
            if (iki >= 0) {
              Vec3 wpos = m4_mul_point(obj_w, comp_pos);
              control_rig_set_ik_target(cr, iki, CRIG_SPACE_WORLD, wpos, NULL, v3(0, 0, -1), false, 1.0f);
              settings->selected_crig_ik = iki;
              scene_evaluate_character_pose(scene, char_idx, terrain, 0.0f);
            }
          }
        }
        if (cr->ik_count > 0) {
          if (settings->selected_crig_ik < 0 || settings->selected_crig_ik >= cr->ik_count)
            settings->selected_crig_ik = 0;
          int ki = settings->selected_crig_ik;
          if (ui_button(ui, ix + 134, iy, 64, 20, "PinTgt", cr->ik[ki].scene_target_obj >= 0)) {
            int char_idx = scene->selected;
            Mat4 obj_w = scene_world_matrix(scene, char_idx);
            pose_compute_matrices(skel, obj->pose);
            Mat4 bw = m4_mul(obj_w, obj->pose->bone_model[cr->ik[ki].eff_bone]);
            char knm[48];
            snprintf(knm, sizeof(knm), "IK2B_%.30s", cr->ik[ki].name);
            int hi = scene_add(scene, SHAPE_SPHERE, knm, -1);
            if (hi >= 0) {
              scene->objs[hi].pos = v3(bw.m[12], bw.m[13], bw.m[14]);
              scene->objs[hi].scale = v3(0.18f, 0.18f, 0.18f);
              scene->objs[hi].color[0] = 0.98f;
              scene->objs[hi].color[1] = 0.65f;
              scene->objs[hi].color[2] = 0.18f;
              cr->ik[ki].scene_target_obj = hi;
              cr->ik[ki].space = CRIG_SPACE_WORLD;
              scene->selected = hi;
              gizmo->mode = GIZMO_TRANSLATE;
              terrain->tool_active = false;
            }
          }
          if (ui_button(ui, ix + 202, iy, UI_RIGHT_W - 214, 20, "DelIK", false)) {
            control_rig_remove_ik(cr, ki);
            if (settings->selected_crig_ik >= cr->ik_count) settings->selected_crig_ik = cr->ik_count - 1;
            scene_evaluate_character_pose(scene, scene->selected, terrain, 0.0f);
          }
          iy += 23;
          if (cr->ik_count > 0) {
            ki = (settings->selected_crig_ik >= 0 && settings->selected_crig_ik < cr->ik_count)
                 ? settings->selected_crig_ik : 0;
            float pw = cr->ik[ki].weight;
            char ik_lbl[40];
            snprintf(ik_lbl, sizeof(ik_lbl), "IK %s W", cr->ik[ki].name);
            ui_float_field(ui, scene, 421, ix + 10, iy, UI_RIGHT_W - 86, 20,
                           ik_lbl, 0.98f, 0.72f, 0.38f, &cr->ik[ki].weight, 0.01f, 0.0f, 1.0f);
            if (fabsf(cr->ik[ki].weight - pw) > 1e-5f) {
              scene_evaluate_character_pose(scene, scene->selected, terrain, 0.0f);
            }
            if (ui_button(ui, ix + UI_RIGHT_W - 72, iy, 60, 20,
                          cr->ik[ki].enabled ? "IK:ON" : "IK:OFF", cr->ik[ki].enabled)) {
              cr->ik[ki].enabled = !cr->ik[ki].enabled;
              scene_evaluate_character_pose(scene, scene->selected, terrain, 0.0f);
            }
            iy += 23;
          }
        } else {
          iy += 23;
        }
      }

      /* --- VIDEO TO ANIMATION (GVHMR COLAB + FIREBASE) --- */
      iy += 4;
      draw_rect(ix + 10, iy, UI_RIGHT_W - 22, 1, 0.24f, 0.26f, 0.32f, 1.0f);
      iy += 7;
      draw_text(ui, ix + 10, iy, 0.50f, 0.92f, 0.70f, "VIDEO -> ANIM");
      bool hands_on = !obj->anim.disable_hands;
      if (ui_button(ui, ix + UI_RIGHT_W - 126, iy - 2, 68, 18,
                    hands_on ? "Hands:ON" : "Hands:OFF", hands_on)) {
        obj->anim.disable_hands = !obj->anim.disable_hands;
        if (obj->anim.clip_idx >= 0 && obj->anim.clip_idx < ccnt) {
          anim_sample_clip_ex(&sel_mesh->anims.clips[obj->anim.clip_idx], skel,
                              sel_mesh->norm_scale, obj->anim.time,
                              !obj->anim.disable_hands, obj->pose);
          scene_apply_ground_ik(scene, scene->selected, terrain, 0.0f);
        } else if (obj->anim.disable_hands) {
          anim_clear_hand_pose(skel, obj->pose);
        }
      }
      if (ui_button_ex(ui, ix + UI_RIGHT_W - 54, iy - 2, 42, 18, "Sync",
                       false, !settings->gvhmr_busy)) {
        settings->gvhmr_sync_req = true;
      }
      iy += 19;

      float st_r = settings->gvhmr_online ? 0.42f : (settings->gvhmr_busy ? 0.96f : 0.92f);
      float st_g = settings->gvhmr_online ? 0.92f : (settings->gvhmr_busy ? 0.78f : 0.54f);
      float st_b = settings->gvhmr_online ? 0.56f : (settings->gvhmr_busy ? 0.32f : 0.45f);
      draw_text(ui, ix + 10, iy, st_r, st_g, st_b,
                settings->gvhmr_status[0] ? settings->gvhmr_status : "Checking Colab...");
      iy += 16;
      if (settings->gvhmr_detail[0]) {
        char det[36];
        snprintf(det, sizeof(det), "%.34s", settings->gvhmr_detail);
        draw_text(ui, ix + 10, iy, 0.58f, 0.64f, 0.72f, det);
        iy += 16;
      }
      if (ui_button_ex(ui, ix + 10, iy, UI_RIGHT_W - 22, 24,
                       settings->gvhmr_busy ? "Processing Video (GVHMR)..."
                                            : "Upload Video -> Character Anim...",
                       settings->gvhmr_busy, !settings->gvhmr_busy)) {
        settings->video_anim_req = true;
      }
      iy += 28;
    }

    if (ui_button(ui, ix + 10, iy, UI_RIGHT_W - 22, 24, "Focus Selected [F]",
                  false)) {
      settings->frame_sel_req = true;
    }
    iy += 30;
  } else {
    draw_text(ui, ix + 10, iy, 0.45f, 0.78f, 0.98f, "WORLD SKY & SUNLIGHT");
    iy += 24;
    float fw = (UI_RIGHT_W - 28.0f) * 0.5f;
    draw_text(ui, ix + 10, iy, 0.68f, 0.72f, 0.78f, "Sun Elevation");
    draw_text(ui, ix + 14 + fw, iy, 0.68f, 0.72f, 0.78f, "Azimuth");
    iy += 18;
    ui_float_field(ui, scene, 301, ix + 10, iy, fw, 22, "E", 0.98f, 0.78f,
                   0.32f, &sky->sun_elevation, 0.3f, 5.0f, 85.0f);
    ui_float_field(ui, scene, 302, ix + 14 + fw, iy, fw, 22, "A", 0.55f, 0.82f,
                   0.98f, &sky->sun_azimuth, 0.5f, 0.0f, 360.0f);
    iy += 30;
    if (ui_button(ui, ix + 10, iy, 120, 22,
                  sky->clouds_enabled ? "Clouds: ON" : "Clouds: OFF",
                  sky->clouds_enabled)) {
      sky->clouds_enabled = !sky->clouds_enabled;
    }
    if (ui_button(ui, ix + 136, iy, 122, 22,
                  sky->shadows_enabled ? "Shadows: ON" : "Shadows: OFF",
                  sky->shadows_enabled)) {
      sky->shadows_enabled = !sky->shadows_enabled;
    }
    iy += 34;
    draw_text(ui, ix + 10, iy, 0.55f, 0.58f, 0.65f, "Click an object to edit");
    draw_text(ui, ix + 10, iy + 18, 0.55f, 0.58f, 0.65f,
              "its Transform & Material.");
    iy += 36;
  }

  glDisable(GL_SCISSOR_TEST);
  ui->lmb_pressed = saved_lmb_p;

  {
    float content_h = (iy - start_iy) + 18.0f;
    ui->insp_max_scroll =
        (content_h > insp_view_h) ? (content_h - insp_view_h) : 0.0f;
    if (ui->insp_scroll > ui->insp_max_scroll)
      ui->insp_scroll = ui->insp_max_scroll;
    if (ui->insp_scroll < 0.0f)
      ui->insp_scroll = 0.0f;

    if (ui->insp_max_scroll > 1.0f) {
      draw_rect(sb_x, insp_top + 2.0f, 4.0f, insp_view_h - 4.0f, 0.09f, 0.10f,
                0.13f, 0.9f);
      float thumb_h = insp_view_h * (insp_view_h / content_h);
      if (thumb_h < 22.0f)
        thumb_h = 22.0f;
      float thumb_y = insp_top + 2.0f +
                      (insp_view_h - 4.0f - thumb_h) *
                          (ui->insp_scroll / ui->insp_max_scroll);
      bool sb_hl =
          (ui->scrub_field_id == 402) ||
          pt_in_rect(ui->mx, ui->my, sb_x - 3.0f, insp_top, 10.0f, insp_view_h);
      draw_rect(sb_x, thumb_y, 4.0f, thumb_h, sb_hl ? 0.45f : 0.30f,
                sb_hl ? 0.75f : 0.36f, sb_hl ? 0.95f : 0.45f, 0.95f);
    }
  }

  /* --- BLENDER-STYLE VIEWPORT NAV CONTROLS (RIGHT SIDE) --- */
  draw_viewport_nav_controls(ui, settings, cam);

  /* --- BOTTOM STATUS BAR --- */
  float by = (float)(ui->win_h - UI_BOT_H);
  draw_rect(0, by, (float)ui->win_w, UI_BOT_H, 0.11f, 0.12f, 0.15f, 1.0f);
  draw_rect(0, by, (float)ui->win_w, 1, 0.06f, 0.07f, 0.09f, 1.0f);

  draw_text(ui, 10, by + 5, 0.65f, 0.70f, 0.78f,
            "Ctrl+S:Save | Ctrl+O:Load | Ctrl+Z/Y:Undo/Redo | Q/G/R/S:Gizmo | "
            "P:Pose | T:Terrain | F:Focus");

  char stats[64];
  snprintf(stats, sizeof(stats), "FPS:%3.0f  Objs:%d  %s", fps, scene->count,
           settings->ps2_fx ? "PS2-RETRO" : "CRISP");
  draw_text(ui, (float)ui->win_w - 205.0f, by + 5, 0.45f, 0.82f, 0.96f, stats);

  glDisable(GL_BLEND);
  glEnable(GL_DEPTH_TEST);
}
