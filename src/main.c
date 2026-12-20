#define WIN32_LEAN_AND_MEAN
#include <GL/gl.h>
#include <commdlg.h>
#include <ctype.h>
#include <math.h>
#include <shellapi.h>
#include <stdbool.h>
#include <stdio.h>
#include <windows.h>
#include <windowsx.h>

#include "gizmo.h"
#include "gvhmr_net.h"
#include "math3d.h"
#include "mesh.h"
#include "project.h"
#include "rig.h"
#include "scene.h"
#include "sky_shadow.h"
#include "terrain.h"
#include "ui.h"

static ViewportCam g_cam;
static Scene g_scene;
static GizmoState g_gizmo;
static Terrain g_terrain;
static SkySystem g_sky;
static UIState g_ui;
static HistoryState g_history;
static GvhmrClient *g_gvhmr = NULL;
static char g_project_path[MAX_PATH] = "";
static bool g_last_title_dirty = false;
static char g_last_title_path[MAX_PATH] = "";
static EngineSettings g_settings = {.ps2_fx = true,
                                    .wireframe = false,
                                    .show_grid = false,
                                    .show_bones = true,
                                    .pose_mode = false,
                                    .selected_bone = -1,
                                    .hover_bone = -1,
                                    .ik_chain_len = 3,
                                    .reset_cam_req = false,
                                    .frame_sel_req = false,
                                    .import_model_req = false,
                                    .load_tex_req = false,
                                    .save_req = false,
                                    .save_as_req = false,
                                    .load_req = false,
                                    .undo_req = false,
                                    .redo_req = false,
                                    .can_undo = false,
                                    .can_redo = false,
                                    .project_dirty = false};

static Scene g_bone_gizmo_scene;
static bool g_bone_gizmo_dragging = false;
static bool g_bone_direct_ik = false;
static Vec3 g_ik_plane_normal = {0, 0, 1};
static Vec3 g_ik_plane_origin = {0, 0, 0};
static Vec3 g_ik_drag_offset = {0, 0, 0};
static Quat g_bone_fk_start_delta = {0, 0, 0, 1};
static int g_bone_fk_idx = -1;

static bool g_mmb_down = false;
static bool g_rmb_down = false;
static bool g_alt_orbit = false;
static float g_last_mx = 0, g_last_my = 0;

/* PS2 retro framebuffer texture */
static GLuint g_ps2_tex = 0;
static int g_ps2_tex_w = 0;
static int g_ps2_tex_h = 0;

static void cam_reset(void) {
  g_cam.target = v3(0.0f, 0.8f, 0.0f);
  g_cam.yaw = 38.0f;
  g_cam.pitch = 24.0f;
  g_cam.dist = 9.5f;
}

static Vec3 cam_get_pos(const ViewportCam *c) {
  float yr = DEG2RAD(c->yaw);
  float pr = DEG2RAD(c->pitch);
  float cp = cosf(pr);
  return v3(c->target.x + c->dist * cp * sinf(yr),
            c->target.y + c->dist * sinf(pr),
            c->target.z + c->dist * cp * cosf(yr));
}

static void cam_pan(ViewportCam *c, float dx, float dy) {
  Vec3 eye = cam_get_pos(c);
  Vec3 fwd = v3_norm(v3_sub(c->target, eye));
  Vec3 right = v3_norm(v3_cross(fwd, v3(0, 1, 0)));
  Vec3 up = v3_cross(right, fwd);
  float speed = c->dist * 0.0014f;
  c->target = v3_sub(c->target, v3_scale(right, dx * speed));
  c->target = v3_add(c->target, v3_scale(up, dy * speed));
}

static void draw_grid(void) {
  glDisable(GL_LIGHTING);
  glBegin(GL_LINES);
  for (int i = -12; i <= 12; i++) {
    if (i == 0)
      continue;
    float c = (i % 4 == 0) ? 0.34f : 0.23f;
    glColor3f(c, c + 0.02f, c + 0.05f);
    glVertex3f((float)i, 0.001f, -12.0f);
    glVertex3f((float)i, 0.001f, 12.0f);
    glVertex3f(-12.0f, 0.001f, (float)i);
    glVertex3f(12.0f, 0.001f, (float)i);
  }
  /* X axis (red) */
  glColor3f(0.85f, 0.25f, 0.25f);
  glVertex3f(-12.0f, 0.002f, 0.0f);
  glVertex3f(12.0f, 0.002f, 0.0f);
  /* Z axis (blue) */
  glColor3f(0.25f, 0.52f, 0.92f);
  glVertex3f(0.0f, 0.002f, -12.0f);
  glVertex3f(0.0f, 0.002f, 12.0f);
  glEnd();
}

static float mat_max_scale(Mat4 m) {
  float sx = sqrtf(m.m[0] * m.m[0] + m.m[1] * m.m[1] + m.m[2] * m.m[2]);
  float sy = sqrtf(m.m[4] * m.m[4] + m.m[5] * m.m[5] + m.m[6] * m.m[6]);
  float sz = sqrtf(m.m[8] * m.m[8] + m.m[9] * m.m[9] + m.m[10] * m.m[10]);
  float r = sx;
  if (sy > r)
    r = sy;
  if (sz > r)
    r = sz;
  return r;
}

static bool get_selected_rig(SceneObject **out_obj, const Mesh **out_mesh,
                             Mat4 *out_world) {
  if (g_scene.selected < 0 || g_scene.selected >= g_scene.count)
    return false;
  SceneObject *o = &g_scene.objs[g_scene.selected];
  if (o->permanent || !o->visible || o->shape == SHAPE_EMPTY || !o->pose)
    return false;
  const Mesh *m = mesh_resolve(o->shape, o->custom_mesh_id);
  if (!m || !m->skel || m->skel->count <= 0)
    return false;
  if (g_settings.selected_bone >= m->skel->count) {
    g_settings.selected_bone = m->skel->count - 1;
  }
  if (g_settings.hover_bone >= m->skel->count) {
    g_settings.hover_bone = -1;
  }
  pose_compute_matrices(m->skel, o->pose);
  if (out_obj)
    *out_obj = o;
  if (out_mesh)
    *out_mesh = m;
  if (out_world)
    *out_world = scene_world_matrix(&g_scene, g_scene.selected);
  return true;
}

static void sync_bone_gizmo_proxy(const SceneObject *sel, const BonePose *pose,
                                  Mat4 obj_world, int bone_idx) {
  Mat4 bw = m4_mul(obj_world, pose->bone_model[bone_idx]);
  memset(&g_bone_gizmo_scene.objs[0], 0, sizeof(SceneObject));
  g_bone_gizmo_scene.count = 1;
  g_bone_gizmo_scene.objs[0].parent = -1;
  g_bone_gizmo_scene.objs[0].pos = v3(bw.m[12], bw.m[13], bw.m[14]);
  g_bone_gizmo_scene.objs[0].rot = sel->rot;
  g_bone_gizmo_scene.objs[0].scale = v3(1.0f, 1.0f, 1.0f);
  g_bone_gizmo_scene.objs[0].visible = true;
}

static void draw_world_geometry(bool wireframe, bool depth_only, const Mat4 *world_mats,
                                const Frustum *frustum) {
  if (g_scene.count > 0 && g_scene.objs[0].visible) {
    terrain_draw(&g_terrain, g_cam.target, wireframe);
    terrain_draw_grass(&g_terrain, wireframe, depth_only);
    terrain_draw_trees(&g_terrain, wireframe, depth_only);
  }

  for (int i = 0; i < g_scene.count; i++) {
    SceneObject *o = &g_scene.objs[i];
    if (!o->visible)
      continue;
    if (o->shape == SHAPE_EMPTY)
      continue;
    const Mesh *m = mesh_resolve(o->shape, o->custom_mesh_id);
    if (m->tri_count == 0)
      continue;

    Mat4 model = world_mats[i];
    if (frustum) {
      Vec3 wcenter = m4_mul_point(model, m->bounds_center);
      float wradius = m->bound_radius * mat_max_scale(model);
      if (!frustum_sphere_visible(frustum, wcenter, wradius)) {
        continue;
      }
    }

    glPushMatrix();
    glMultMatrixf(model.m);
    glColor3f(o->color[0], o->color[1], o->color[2]);
    if (o->pose && m->skel && m->skin_verts) {
      rig_draw_skinned_mesh(m, o->pose, wireframe, o->color);
    } else {
      mesh_draw_tinted(m, wireframe, o->color);
    }
    glPopMatrix();
  }
}

static void render_scene_3d(int vx, int vy_top, int vw, int vh, Mat4 view,
                            Mat4 proj, Vec3 cam_pos) {
  /* Cache world matrices once per frame */
  Mat4 world_mats[MAX_SCENE_OBJECTS];
  for (int i = 0; i < g_scene.count; i++) {
    if (g_scene.objs[i].visible && g_scene.objs[i].shape != SHAPE_EMPTY) {
      world_mats[i] = scene_world_matrix(&g_scene, i);
    }
  }

  Frustum cam_frustum = frustum_from_vp(m4_mul(proj, view));

  /* 0. Shadow Map Depth Pass */
  bool have_shadows = sky_shadow_begin(&g_sky, g_cam.target);
  if (have_shadows) {
    Frustum shad_frustum = frustum_from_vp(g_sky.light_vp);
    draw_world_geometry(false, true, world_mats, &shad_frustum);
    sky_shadow_end(&g_sky);
  }

  /* Clear full window first so no stale or low-res pixels ever leak */
  glDisable(GL_SCISSOR_TEST);
  glViewport(0, 0, g_ui.win_w, g_ui.win_h);
  glClearColor(0.08f, 0.09f, 0.11f, 1.0f);
  glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

  /* OpenGL glViewport uses bottom-left origin */
  int gl_y = g_ui.win_h - (vy_top + vh);
  int rw = vw;
  int rh = vh;

  if (g_settings.ps2_fx) {
    rw = vw / 2;
    rh = vh / 2;
    if (rw < 160)
      rw = 160;
    if (rh < 120)
      rh = 120;
    glViewport(0, 0, rw, rh);
    glScissor(0, 0, rw, rh);
  } else {
    glViewport(vx, gl_y, vw, vh);
    glScissor(vx, gl_y, vw, vh);
  }

  glEnable(GL_SCISSOR_TEST);
  glClearColor(g_sky.horizon_color.x, g_sky.horizon_color.y,
               g_sky.horizon_color.z, 1.0f);
  glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

  glMatrixMode(GL_PROJECTION);
  glLoadMatrixf(proj.m);
  glMatrixMode(GL_MODELVIEW);
  glLoadMatrixf(view.m);

  /* 1. Realistic 3D Atmospheric Sky Dome + Sun + Clouds */
  sky_draw_dome_and_clouds(&g_sky, cam_pos);

  if (g_settings.show_grid) {
    draw_grid();
  }

  /* 2. Pass A: Sky Ambient & Hemisphere Fill + Fog */
  sky_setup_ambient_pass(&g_sky);
  draw_world_geometry(g_settings.wireframe, false, world_mats, &cam_frustum);

  /* 3. Pass B: Direct Sunlight Masked by Shadow Map */
  if (have_shadows) {
    glDepthFunc(GL_LEQUAL);
    glDepthMask(GL_FALSE);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE);

    sky_setup_sun_pass(&g_sky);
    sky_shadow_bind_unit1(&g_sky, view);
    draw_world_geometry(g_settings.wireframe, false, world_mats, &cam_frustum);
    sky_shadow_unbind_unit1(&g_sky);

    glDisable(GL_BLEND);
    glDepthMask(GL_TRUE);
    glDepthFunc(GL_LESS);
  }

  glDisable(GL_LIGHT1);
  glDisable(GL_LIGHT0);
  glDisable(GL_LIGHTING);
  glDisable(GL_FOG);

  /* If PS2 FX is enabled, copy low-res render to texture and blit pixelated */
  if (g_settings.ps2_fx) {
    if (!g_ps2_tex) {
      glGenTextures(1, &g_ps2_tex);
    }
    glBindTexture(GL_TEXTURE_2D, g_ps2_tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP);

    if (rw != g_ps2_tex_w || rh != g_ps2_tex_h) {
      glCopyTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, 0, 0, rw, rh, 0);
      g_ps2_tex_w = rw;
      g_ps2_tex_h = rh;
    } else {
      glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 0, 0, rw, rh);
    }

    /* Blit pixelated buffer to actual viewport */
    glViewport(vx, gl_y, vw, vh);
    glScissor(vx, gl_y, vw, vh);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glDisable(GL_DEPTH_TEST);

    glEnable(GL_TEXTURE_2D);
    glColor3f(1.0f, 1.0f, 1.0f);
    glBegin(GL_QUADS);
    glTexCoord2f(0, 0);
    glVertex2f(-1.0f, -1.0f);
    glTexCoord2f(1, 0);
    glVertex2f(1.0f, -1.0f);
    glTexCoord2f(1, 1);
    glVertex2f(1.0f, 1.0f);
    glTexCoord2f(0, 1);
    glVertex2f(-1.0f, 1.0f);
    glEnd();
    glDisable(GL_TEXTURE_2D);

    /* Subtle PS2 scanlines */
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glColor4f(0.0f, 0.0f, 0.0f, 0.08f);
    glBegin(GL_LINES);
    for (int sy = 0; sy < vh; sy += 3) {
      float ny = -1.0f + 2.0f * (float)sy / (float)vh;
      glVertex2f(-1.0f, ny);
      glVertex2f(1.0f, ny);
    }
    glEnd();
    glDisable(GL_BLEND);

    /* Restore 3D matrices for crisp selection outline + gizmo */
    glMatrixMode(GL_PROJECTION);
    glLoadMatrixf(proj.m);
    glMatrixMode(GL_MODELVIEW);
    glLoadMatrixf(view.m);
  }

  /* Crisp selection wireframe overlay + Rig bones + Gizmo */
  if (!g_terrain.tool_active && g_scene.selected >= 0 &&
      g_scene.selected < g_scene.count) {
    SceneObject *sel = &g_scene.objs[g_scene.selected];
    if (!sel->permanent) {
      const Mesh *sel_m = mesh_resolve(sel->shape, sel->custom_mesh_id);
      bool is_rigged =
          (sel->pose && sel_m && sel_m->skel && sel_m->skel->count > 0);
      Mat4 model = scene_world_matrix(&g_scene, g_scene.selected);

      if (sel->visible && sel->shape != SHAPE_EMPTY &&
          !(is_rigged && (g_settings.show_bones || g_settings.pose_mode))) {
        glPushMatrix();
        glMultMatrixf(model.m);
        glDisable(GL_DEPTH_TEST);
        glColor3f(1.0f, 0.72f, 0.20f);
        glLineWidth(1.2f);
        if (is_rigged && sel_m->skin_verts) {
          const float sel_col[3] = {1.0f, 0.72f, 0.20f};
          rig_draw_skinned_mesh(sel_m, sel->pose, true, sel_col);
        } else {
          mesh_draw(sel_m, true);
        }
        glLineWidth(1.0f);
        glPopMatrix();
      }

      if (is_rigged && (g_settings.show_bones || g_settings.pose_mode)) {
        pose_compute_matrices(sel_m->skel, sel->pose);
        const float *mask_w = NULL;
        if (g_settings.show_mask_preview && sel->anim_layers &&
            g_settings.selected_layer >= 0 &&
            g_settings.selected_layer < sel->anim_layers->count) {
          mask_w = sel->anim_layers->layers[g_settings.selected_layer].mask.weights;
        }
        rig_draw_bones_masked(sel_m->skel, sel->pose, model, g_settings.selected_bone,
                              g_settings.hover_bone, g_settings.ik_chain_len, mask_w);
      }

      /* Draw active Control Rig Two-Bone IK target tethers */
      if (is_rigged && sel->ctrl_rig && sel->ctrl_rig->enabled) {
        for (int k = 0; k < sel->ctrl_rig->ik_count; k++) {
          const CRigTwoBoneIK *ik = &sel->ctrl_rig->ik[k];
          if (!ik->enabled || ik->eff_bone < 0 || ik->eff_bone >= sel_m->skel->count) continue;
          Mat4 bw = m4_mul(model, sel->pose->bone_model[ik->eff_bone]);
          Vec3 tw = ik->target_pos;
          if (ik->space == CRIG_SPACE_COMPONENT) tw = m4_mul_point(model, ik->target_pos);
          else if (ik->space == CRIG_SPACE_LOCAL) {
            int rpar = (ik->root_bone >= 0) ? sel_m->skel->bones[ik->root_bone].parent : -1;
            Mat4 pm = (rpar >= 0) ? m4_mul(model, sel->pose->bone_model[rpar]) : model;
            tw = m4_mul_point(pm, ik->target_pos);
          }
          rig_draw_ik_tether(v3(bw.m[12], bw.m[13], bw.m[14]), tw);
        }
      }

      /* Draw active IK target tethers involving selected character or target object */
      for (int ri = 0; ri < g_scene.count; ri++) {
        SceneObject *ro = &g_scene.objs[ri];
        if (!ro->visible || !ro->pose) continue;
        const Mesh *rm = mesh_resolve(ro->shape, ro->custom_mesh_id);
        if (!rm || !rm->skel) continue;
        Mat4 rw = scene_world_matrix(&g_scene, ri);
        for (int b = 0; b < rm->skel->count; b++) {
          int tgt = ro->pose->ik_target_obj[b];
          if (tgt >= 0 && tgt < g_scene.count &&
              (ri == g_scene.selected || tgt == g_scene.selected)) {
            Mat4 bw = m4_mul(rw, ro->pose->bone_model[b]);
            Mat4 tw = scene_world_matrix(&g_scene, tgt);
            rig_draw_ik_tether(v3(bw.m[12], bw.m[13], bw.m[14]),
                               v3(tw.m[12], tw.m[13], tw.m[14]));
          }
        }
      }

      if (is_rigged && g_settings.pose_mode && g_settings.selected_bone >= 0 &&
          g_settings.selected_bone < sel_m->skel->count) {
        if (g_gizmo.mode != GIZMO_NONE && g_gizmo.mode != GIZMO_SCALE) {
          if (!g_bone_gizmo_dragging) {
            sync_bone_gizmo_proxy(sel, sel->pose, model,
                                  g_settings.selected_bone);
          }
          gizmo_draw(&g_gizmo, &g_bone_gizmo_scene, 0, cam_pos);
        }
      } else {
        gizmo_draw(&g_gizmo, &g_scene, g_scene.selected, cam_pos);
      }
    }
  }

  terrain_draw_brush(&g_terrain);

  glDisable(GL_SCISSOR_TEST);
  glViewport(0, 0, g_ui.win_w, g_ui.win_h);
}

static bool add_anim_to_selected(HWND hwnd, const char *anim_path) {
  if (g_scene.selected < 0 || g_scene.selected >= g_scene.count)
    return false;
  SceneObject *o = &g_scene.objs[g_scene.selected];
  const Mesh *m = mesh_resolve(o->shape, o->custom_mesh_id);
  if (!o->pose || !m || !m->skel || m->skel->count <= 0)
    return false;

  int first_new = mesh_add_anim_file(o->shape, o->custom_mesh_id, anim_path);
  if (first_new < 0)
    return false;

  o->anim.clip_idx = first_new;
  o->anim.time = 0.0f;
  o->anim.loop = true;
  if (o->anim.speed <= 0.0f)
    o->anim.speed = 1.0f;
  o->anim.playing = true;
  if (first_new < m->anims.count) {
    anim_sample_clip_ex(&m->anims.clips[first_new], m->skel, m->norm_scale, 0.0f,
                        !o->anim.disable_hands, o->pose);
  }
  (void)hwnd;
  return true;
}

static void open_anim_dialog(HWND hwnd) {
  if (g_scene.selected < 0 || g_scene.selected >= g_scene.count)
    return;
  SceneObject *o = &g_scene.objs[g_scene.selected];
  const Mesh *m = mesh_resolve(o->shape, o->custom_mesh_id);
  if (!o->pose || !m || !m->skel) {
    MessageBoxA(hwnd, "Select a rigged character first to add animations.",
                "Add Animation", MB_OK | MB_ICONINFORMATION);
    return;
  }

  char file_buf[MAX_PATH] = {0};
  OPENFILENAMEA ofn;
  memset(&ofn, 0, sizeof(ofn));
  ofn.lStructSize = sizeof(ofn);
  ofn.hwndOwner = hwnd;
  ofn.lpstrFilter = "Animations (*.fbx;*.glb;*.ps2anim)\0*.fbx;*.glb;*.ps2anim\0"
                    "Autodesk FBX (*.fbx)\0*.fbx\0glTF Binary (*.glb)\0*.glb\0"
                    "PS2 Anim (*.ps2anim)\0*.ps2anim\0All Files (*.*)\0*.*\0";
  ofn.lpstrFile = file_buf;
  ofn.nMaxFile = sizeof(file_buf);
  ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
  ofn.lpstrTitle = "Add Character Animation File";

  if (GetOpenFileNameA(&ofn)) {
    if (!add_anim_to_selected(hwnd, file_buf)) {
      MessageBoxA(hwnd,
                  "No animation tracks found in file.\nSupported: Binary FBX "
                  "(.fbx), GLB (.glb), PS2 Anim (.ps2anim).",
                  "Animation Load Error", MB_OK | MB_ICONWARNING);
    }
  }
}

static bool str_ends_ci(const char *s, const char *ext);

static bool is_video_file(const char *path) {
  return str_ends_ci(path, ".mp4") || str_ends_ci(path, ".mov") ||
         str_ends_ci(path, ".avi") || str_ends_ci(path, ".webm") ||
         str_ends_ci(path, ".mkv");
}

static void make_clip_name_from_path(const char *path, char *out, int cap) {
  const char *a = strrchr(path, '\\');
  const char *b = strrchr(path, '/');
  const char *base = (a && b) ? ((a > b) ? a + 1 : b + 1) : (a ? a + 1 : (b ? b + 1 : path));
  snprintf(out, (size_t)cap, "%s", base);
  char *dot = strrchr(out, '.');
  if (dot) *dot = '\0';
  for (int i = 0; out[i]; i++) {
    if (!isalnum((unsigned char)out[i]) && out[i] != '_' && out[i] != '-') out[i] = '_';
  }
  if (!out[0]) snprintf(out, (size_t)cap, "Video_MoCap");
}

static bool submit_video_to_selected(HWND hwnd, const char *video_path) {
  if (!g_gvhmr || g_scene.selected < 0 || g_scene.selected >= g_scene.count) return false;
  SceneObject *o = &g_scene.objs[g_scene.selected];
  const Mesh *m = mesh_resolve(o->shape, o->custom_mesh_id);
  if (!o->pose || !m || !m->skel || m->skel->count <= 0) {
    MessageBoxA(hwnd, "Select a rigged character (Mixamo FBX/GLB or Fighter) first.",
                "Video to Animation", MB_OK | MB_ICONINFORMATION);
    return false;
  }
  char cname[48];
  make_clip_name_from_path(video_path, cname, sizeof(cname));
  if (!gvhmr_submit_video_async(g_gvhmr, g_scene.selected, video_path, cname, !o->anim.disable_hands)) {
    MessageBoxA(hwnd, "A Video -> Anim GVHMR job is already running.",
                "Video to Animation", MB_OK | MB_ICONINFORMATION);
    return false;
  }
  return true;
}

static void open_video_anim_dialog(HWND hwnd) {
  if (g_scene.selected < 0 || g_scene.selected >= g_scene.count) return;
  SceneObject *o = &g_scene.objs[g_scene.selected];
  const Mesh *m = mesh_resolve(o->shape, o->custom_mesh_id);
  if (!o->pose || !m || !m->skel) {
    MessageBoxA(hwnd, "Select a rigged character first to convert a video to animation.",
                "Video to Animation", MB_OK | MB_ICONINFORMATION);
    return;
  }

  char file_buf[MAX_PATH] = {0};
  OPENFILENAMEA ofn;
  memset(&ofn, 0, sizeof(ofn));
  ofn.lStructSize = sizeof(ofn);
  ofn.hwndOwner = hwnd;
  ofn.lpstrFilter = "Videos (*.mp4;*.mov;*.avi;*.webm;*.mkv)\0*.mp4;*.mov;*.avi;*.webm;*.mkv\0"
                    "All Files (*.*)\0*.*\0";
  ofn.lpstrFile = file_buf;
  ofn.nMaxFile = sizeof(file_buf);
  ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
  ofn.lpstrTitle = "Select Video for GVHMR Character Animation";

  if (GetOpenFileNameA(&ofn)) {
    submit_video_to_selected(hwnd, file_buf);
  }
}

static void import_model_from_path(HWND hwnd, const char *path) {
  char name[48] = {0};
  int cid = mesh_import_file(path, name, sizeof(name));
  if (cid < 0) {
    /* If user dropped an animation-only FBX/GLB while a rigged character is selected, load it as animation */
    if (add_anim_to_selected(hwnd, path)) {
      return;
    }
    MessageBoxA(hwnd,
                "Could not import 3D model.\nSupported formats: GLB (.glb), "
                "FBX (.fbx), OBJ (.obj), STL (.stl).",
                "Import Error", MB_OK | MB_ICONWARNING);
    return;
  }

  int idx = scene_add(&g_scene, SHAPE_CUSTOM, name, -1);
  if (idx >= 0) {
    const Mesh *cm = mesh_get_custom(cid);
    float ty =
        terrain_sample_height(&g_terrain, g_cam.target.x, g_cam.target.z);
    g_scene.objs[idx].custom_mesh_id = cid;
    scene_sync_object_pose(&g_scene.objs[idx]);
    g_scene.objs[idx].pos =
        v3(g_cam.target.x, ty - cm->bounds_min.y, g_cam.target.z);
    if (cm->tex_id != 0) {
      g_scene.objs[idx].color[0] = 1.0f;
      g_scene.objs[idx].color[1] = 1.0f;
      g_scene.objs[idx].color[2] = 1.0f;
    } else {
      g_scene.objs[idx].color[0] = 0.84f;
      g_scene.objs[idx].color[1] = 0.80f;
      g_scene.objs[idx].color[2] = 0.74f;
    }
    g_scene.selected = idx;
    g_terrain.tool_active = false;
    g_ui.sky_panel_open = false;
    if (cm->skel && cm->skel->count > 0) {
      g_settings.show_bones = true;
      g_settings.pose_mode = true;
      g_settings.selected_bone =
          (cm->skel->count > 1) ? cm->skel->count - 1 : 0;
    } else {
      g_settings.selected_bone = -1;
      g_settings.hover_bone = -1;
    }
  }
}

static bool str_ends_ci(const char *s, const char *ext) {
  size_t sl = strlen(s), el = strlen(ext);
  if (sl < el)
    return false;
  const char *p = s + (sl - el);
  for (size_t i = 0; i < el; i++) {
    if (tolower((unsigned char)p[i]) != tolower((unsigned char)ext[i]))
      return false;
  }
  return true;
}

static bool is_image_file(const char *path) {
  return str_ends_ci(path, ".png") || str_ends_ci(path, ".jpg") ||
         str_ends_ci(path, ".jpeg") || str_ends_ci(path, ".bmp") ||
         str_ends_ci(path, ".tga");
}

static void apply_texture_to_selected(HWND hwnd, const char *img_path) {
  if (g_scene.selected < 0 || g_scene.selected >= g_scene.count)
    return;
  SceneObject *o = &g_scene.objs[g_scene.selected];
  if (o->shape != SHAPE_CUSTOM || o->custom_mesh_id < 0)
    return;

  if (mesh_set_custom_texture(o->custom_mesh_id, img_path)) {
    o->color[0] = 1.0f;
    o->color[1] = 1.0f;
    o->color[2] = 1.0f;
  } else {
    MessageBoxA(hwnd, "Could not load texture image.", "Texture Error",
                MB_OK | MB_ICONWARNING);
  }
}

static void open_texture_dialog(HWND hwnd) {
  char file_buf[MAX_PATH] = {0};
  OPENFILENAMEA ofn;
  memset(&ofn, 0, sizeof(ofn));
  ofn.lStructSize = sizeof(ofn);
  ofn.hwndOwner = hwnd;
  ofn.lpstrFilter = "Images "
                    "(*.png;*.jpg;*.jpeg;*.bmp;*.tga)\0*.png;*.jpg;*.jpeg;*."
                    "bmp;*.tga\0All Files (*.*)\0*.*\0";
  ofn.lpstrFile = file_buf;
  ofn.nMaxFile = sizeof(file_buf);
  ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
  ofn.lpstrTitle = "Select Model Texture";

  if (GetOpenFileNameA(&ofn)) {
    apply_texture_to_selected(hwnd, file_buf);
  }
}

static void open_import_dialog(HWND hwnd) {
  char file_buf[MAX_PATH] = {0};
  OPENFILENAMEA ofn;
  memset(&ofn, 0, sizeof(ofn));
  ofn.lStructSize = sizeof(ofn);
  ofn.hwndOwner = hwnd;
  ofn.lpstrFilter =
      "3D Models (*.glb;*.fbx;*.obj;*.stl)\0*.glb;*.fbx;*.obj;*.stl\0glTF "
      "Binary (*.glb)\0*.glb\0Autodesk FBX (*.fbx)\0*.fbx\0Wavefront OBJ "
      "(*.obj)\0*.obj\0STL Mesh (*.stl)\0*.stl\0All Files (*.*)\0*.*\0";
  ofn.lpstrFile = file_buf;
  ofn.nMaxFile = sizeof(file_buf);
  ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
  ofn.lpstrTitle = "Import 3D Model";

  if (GetOpenFileNameA(&ofn)) {
    import_model_from_path(hwnd, file_buf);
  }
}

static void sync_history_flags(HWND hwnd) {
  g_settings.can_undo = history_can_undo(&g_history);
  g_settings.can_redo = history_can_redo(&g_history);
  g_settings.project_dirty = history_is_dirty(&g_history);

  if (hwnd && (g_settings.project_dirty != g_last_title_dirty ||
               strcmp(g_project_path, g_last_title_path) != 0)) {
    g_last_title_dirty = g_settings.project_dirty;
    snprintf(g_last_title_path, sizeof(g_last_title_path), "%s",
             g_project_path);

    const char *fname = "Untitled";
    if (g_project_path[0]) {
      const char *s1 = strrchr(g_project_path, '\\');
      const char *s2 = strrchr(g_project_path, '/');
      fname = g_project_path;
      if (s1 && s1 + 1 > fname)
        fname = s1 + 1;
      if (s2 && s2 + 1 > fname)
        fname = s2 + 1;
    }
    char title[MAX_PATH + 64];
    snprintf(title, sizeof(title), "PS2-Engine - %s%s (C99 / OpenGL)", fname,
             g_settings.project_dirty ? "*" : "");
    SetWindowTextA(hwnd, title);
  }
}

static void save_project_action(HWND hwnd, bool force_dialog) {
  char file_buf[MAX_PATH] = {0};
  if (!force_dialog && g_project_path[0]) {
    snprintf(file_buf, sizeof(file_buf), "%s", g_project_path);
  } else {
    if (g_project_path[0]) {
      snprintf(file_buf, sizeof(file_buf), "%s", g_project_path);
    } else {
      snprintf(file_buf, sizeof(file_buf), "scene.ps2scene");
    }
    OPENFILENAMEA ofn;
    memset(&ofn, 0, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = hwnd;
    ofn.lpstrFilter =
        "PS2 Scene (*.ps2scene)\0*.ps2scene\0All Files (*.*)\0*.*\0";
    ofn.lpstrFile = file_buf;
    ofn.nMaxFile = sizeof(file_buf);
    ofn.lpstrDefExt = "ps2scene";
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    ofn.lpstrTitle = "Save Scene Project";
    if (!GetSaveFileNameA(&ofn))
      return;
  }

  if (project_save_file(file_buf, &g_scene, &g_terrain, &g_sky, &g_cam,
                        &g_settings)) {
    snprintf(g_project_path, sizeof(g_project_path), "%s", file_buf);
    history_commit_if_changed(&g_history, &g_scene, &g_terrain, &g_sky,
                              &g_settings);
    history_mark_saved(&g_history);
    sync_history_flags(hwnd);
  } else {
    MessageBoxA(hwnd, "Could not save project file.", "Save Error",
                MB_OK | MB_ICONWARNING);
  }
}

static void load_project_from_path(HWND hwnd, const char *path) {
  if (!path || !path[0])
    return;
  if (project_load_file(path, &g_scene, &g_terrain, &g_sky, &g_cam,
                        &g_settings)) {
    g_bone_direct_ik = false;
    g_bone_gizmo_dragging = false;
    gizmo_end_drag(&g_gizmo);
    g_terrain.stroke_active = false;
    g_terrain.tool_active = false;
    g_ui.editing_text = false;
    g_ui.scrub_field_id = -1;
    snprintf(g_project_path, sizeof(g_project_path), "%s", path);
    history_commit_if_changed(&g_history, &g_scene, &g_terrain, &g_sky,
                              &g_settings);
    history_mark_saved(&g_history);
    sync_history_flags(hwnd);
  } else {
    MessageBoxA(
        hwnd, "Could not load .ps2scene file (invalid or unsupported format).",
        "Load Error", MB_OK | MB_ICONWARNING);
  }
}

static void open_project_dialog(HWND hwnd) {
  char file_buf[MAX_PATH] = {0};
  OPENFILENAMEA ofn;
  memset(&ofn, 0, sizeof(ofn));
  ofn.lStructSize = sizeof(ofn);
  ofn.hwndOwner = hwnd;
  ofn.lpstrFilter =
      "PS2 Scene (*.ps2scene)\0*.ps2scene\0All Files (*.*)\0*.*\0";
  ofn.lpstrFile = file_buf;
  ofn.nMaxFile = sizeof(file_buf);
  ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
  ofn.lpstrTitle = "Load Scene Project";

  if (GetOpenFileNameA(&ofn)) {
    load_project_from_path(hwnd, file_buf);
  }
}

static void perform_undo(HWND hwnd) {
  g_ui.editing_text = false;
  g_ui.scrub_field_id = -1;
  g_bone_direct_ik = false;
  g_bone_gizmo_dragging = false;
  gizmo_end_drag(&g_gizmo);
  g_terrain.stroke_active = false;
  history_undo(&g_history, &g_scene, &g_terrain, &g_sky, &g_settings);
  sync_history_flags(hwnd);
}

static void perform_redo(HWND hwnd) {
  g_ui.editing_text = false;
  g_ui.scrub_field_id = -1;
  g_bone_direct_ik = false;
  g_bone_gizmo_dragging = false;
  gizmo_end_drag(&g_gizmo);
  g_terrain.stroke_active = false;
  history_redo(&g_history, &g_scene, &g_terrain, &g_sky, &g_settings);
  sync_history_flags(hwnd);
}

static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam,
                                LPARAM lParam) {
  switch (msg) {
  case WM_SIZE:
    g_ui.win_w = LOWORD(lParam);
    g_ui.win_h = HIWORD(lParam);
    return 0;

  case WM_MOUSEMOVE: {
    float mx = (float)GET_X_LPARAM(lParam);
    float my = (float)GET_Y_LPARAM(lParam);
    float dx = mx - g_last_mx;
    float dy = my - g_last_my;
    g_ui.mx = mx;
    g_ui.my = my;

    bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
    bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;

    if (g_mmb_down || g_alt_orbit) {
      if (ctrl) {
        g_cam.dist *= (1.0f + dy * 0.008f);
        if (g_cam.dist < 1.0f)
          g_cam.dist = 1.0f;
        if (g_cam.dist > 120.0f)
          g_cam.dist = 120.0f;
      } else if (shift) {
        cam_pan(&g_cam, dx, dy);
      } else {
        g_cam.yaw -= dx * 0.45f;
        g_cam.pitch += dy * 0.45f;
        if (g_cam.pitch > 89.0f)
          g_cam.pitch = 89.0f;
        if (g_cam.pitch < -89.0f)
          g_cam.pitch = -89.0f;
      }
    } else if (g_rmb_down) {
      cam_pan(&g_cam, dx, dy);
    }

    g_last_mx = mx;
    g_last_my = my;
    return 0;
  }

  case WM_LBUTTONDOWN: {
    SetCapture(hwnd);
    g_ui.mx = (float)GET_X_LPARAM(lParam);
    g_ui.my = (float)GET_Y_LPARAM(lParam);
    g_last_mx = g_ui.mx;
    g_last_my = g_ui.my;

    bool alt = (GetKeyState(VK_MENU) & 0x8000) != 0;
    if (alt && ui_mouse_in_viewport(&g_ui)) {
      g_alt_orbit = true;
    } else {
      g_ui.lmb_down = true;
      g_ui.lmb_pressed = true;
    }
    return 0;
  }

  case WM_LBUTTONUP:
    ReleaseCapture();
    g_ui.lmb_down = false;
    g_ui.lmb_released = true;
    g_alt_orbit = false;
    return 0;

  case WM_MBUTTONDOWN:
    SetCapture(hwnd);
    g_last_mx = (float)GET_X_LPARAM(lParam);
    g_last_my = (float)GET_Y_LPARAM(lParam);
    if (ui_mouse_in_viewport(&g_ui)) {
      g_mmb_down = true;
    }
    return 0;

  case WM_MBUTTONUP:
    ReleaseCapture();
    g_mmb_down = false;
    return 0;

  case WM_RBUTTONDOWN:
    SetCapture(hwnd);
    g_last_mx = (float)GET_X_LPARAM(lParam);
    g_last_my = (float)GET_Y_LPARAM(lParam);
    if (ui_mouse_in_viewport(&g_ui)) {
      g_rmb_down = true;
    }
    return 0;

  case WM_RBUTTONUP:
    ReleaseCapture();
    g_rmb_down = false;
    return 0;

  case WM_MOUSEWHEEL: {
    int delta = GET_WHEEL_DELTA_WPARAM(wParam);
    if (ui_mouse_in_viewport(&g_ui)) {
      float factor = (delta > 0) ? 0.88f : 1.13f;
      g_cam.dist *= factor;
      if (g_cam.dist < 1.0f)
        g_cam.dist = 1.0f;
      if (g_cam.dist > 120.0f)
        g_cam.dist = 120.0f;
    } else {
      g_ui.wheel_delta += delta;
    }
    return 0;
  }

  case WM_CHAR:
    ui_handle_char(&g_ui, &g_scene, (char)wParam);
    return 0;

  case WM_KEYDOWN:
    if (g_ui.editing_text) {
      ui_handle_key(&g_ui, &g_scene, (int)wParam);
      return 0;
    }
    bool ctrl_held = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
    bool shift_held = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
    switch (wParam) {
    case 'Q':
      g_terrain.tool_active = false;
      g_gizmo.mode = GIZMO_NONE;
      break;
    case 'G':
    case 'W':
      g_terrain.tool_active = false;
      g_gizmo.mode = GIZMO_TRANSLATE;
      break;
    case 'R':
    case 'E':
      g_terrain.tool_active = false;
      g_gizmo.mode = GIZMO_ROTATE;
      break;
    case 'S':
      if (ctrl_held) {
        if (shift_held)
          g_settings.save_as_req = true;
        else
          g_settings.save_req = true;
      } else {
        g_terrain.tool_active = false;
        g_gizmo.mode = GIZMO_SCALE;
      }
      break;
    case 'O':
      if (ctrl_held)
        g_settings.load_req = true;
      break;
    case 'Z':
      if (ctrl_held) {
        if (shift_held)
          g_settings.redo_req = true;
        else
          g_settings.undo_req = true;
      }
      break;
    case 'Y':
      if (ctrl_held)
        g_settings.redo_req = true;
      break;
    case 'T':
      g_terrain.tool_active = !g_terrain.tool_active;
      break;
    case 'P':
      g_settings.pose_mode = !g_settings.pose_mode;
      if (g_settings.pose_mode) {
        g_settings.show_bones = true;
        SceneObject *so = NULL;
        const Mesh *sm = NULL;
        if (get_selected_rig(&so, &sm, NULL) && g_settings.selected_bone < 0) {
          g_settings.selected_bone =
              (sm->skel->count > 1) ? sm->skel->count - 1 : 0;
        }
      }
      break;
    case 'I':
      if (ctrl_held) {
        g_settings.import_model_req = true;
      }
      break;
    case VK_SPACE: {
      SceneObject *so = NULL;
      const Mesh *sm = NULL;
      if (get_selected_rig(&so, &sm, NULL) && sm->anims.count > 0) {
        if (so->anim.clip_idx < 0 || so->anim.clip_idx >= sm->anims.count)
          so->anim.clip_idx = 0;
        so->anim.playing = !so->anim.playing;
      }
      break;
    }
    case 'F':
      g_settings.frame_sel_req = true;
      break;
    case 'D':
      if (ctrl_held) {
        if (g_scene.selected >= 0 &&
            !g_scene.objs[g_scene.selected].permanent) {
          scene_duplicate(&g_scene, g_scene.selected);
        }
      }
      break;
    case VK_DELETE:
    case 'X':
      if (g_scene.selected >= 0 && !g_scene.objs[g_scene.selected].permanent) {
        scene_delete(&g_scene, g_scene.selected);
      }
      break;
    case '1':
    case VK_NUMPAD1:
      g_cam.yaw = 0.0f;
      g_cam.pitch = 0.0f;
      break;
    case '3':
    case VK_NUMPAD3:
      g_cam.yaw = 90.0f;
      g_cam.pitch = 0.0f;
      break;
    case '7':
    case VK_NUMPAD7:
      g_cam.yaw = 0.0f;
      g_cam.pitch = 89.0f;
      break;
    }
    return 0;

  case WM_DROPFILES: {
    HDROP hdrop = (HDROP)wParam;
    UINT cnt = DragQueryFileA(hdrop, 0xFFFFFFFF, NULL, 0);
    for (UINT i = 0; i < cnt; i++) {
      char path[MAX_PATH];
      if (DragQueryFileA(hdrop, i, path, sizeof(path))) {
        if (str_ends_ci(path, ".ps2scene")) {
          load_project_from_path(hwnd, path);
        } else if (str_ends_ci(path, ".ps2anim")) {
          if (!add_anim_to_selected(hwnd, path)) {
            MessageBoxA(hwnd, "Select a rigged character first to load .ps2anim.",
                        "Animation Load", MB_OK | MB_ICONINFORMATION);
          }
        } else if (is_video_file(path)) {
          submit_video_to_selected(hwnd, path);
        } else if (is_image_file(path)) {
          apply_texture_to_selected(hwnd, path);
        } else {
          import_model_from_path(hwnd, path);
        }
      }
    }
    DragFinish(hdrop);
    return 0;
  }

  case WM_DESTROY:
    PostQuitMessage(0);
    return 0;
  }
  return DefWindowProcA(hwnd, msg, wParam, lParam);
}

int WINAPI WinMain(HINSTANCE hInst, HINSTANCE hPrev, LPSTR lpCmd, int nShow) {
  (void)hPrev;
  (void)lpCmd;

  WNDCLASSA wc = {0};
  wc.style = CS_OWNDC | CS_HREDRAW | CS_VREDRAW;
  wc.lpfnWndProc = WndProc;
  wc.hInstance = hInst;
  wc.hCursor = LoadCursor(NULL, IDC_ARROW);
  wc.lpszClassName = "PS2EngineClass";
  RegisterClassA(&wc);

  HWND hwnd =
      CreateWindowA("PS2EngineClass", "PS2-Engine 3D Viewport (C99 / OpenGL)",
                    WS_OVERLAPPEDWINDOW | WS_VISIBLE, CW_USEDEFAULT,
                    CW_USEDEFAULT, 1360, 820, NULL, NULL, hInst, NULL);
  DragAcceptFiles(hwnd, TRUE);

  HDC hdc = GetDC(hwnd);
  PIXELFORMATDESCRIPTOR pfd = {0};
  pfd.nSize = sizeof(pfd);
  pfd.nVersion = 1;
  pfd.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
  pfd.iPixelType = PFD_TYPE_RGBA;
  pfd.cColorBits = 32;
  pfd.cDepthBits = 24;
  int pf = ChoosePixelFormat(hdc, &pfd);
  SetPixelFormat(hdc, pf, &pfd);

  HGLRC hglrc = wglCreateContext(hdc);
  wglMakeCurrent(hdc, hglrc);

  RECT rc;
  GetClientRect(hwnd, &rc);
  g_ui.win_w = rc.right - rc.left;
  g_ui.win_h = rc.bottom - rc.top;

  meshes_init();
  scene_init_default(&g_scene);
  gizmo_init(&g_gizmo);
  terrain_init(&g_terrain);
  terrain_init_gl(&g_terrain);
  sky_init(&g_sky);
  sky_init_gl(&g_sky);
  ui_init(&g_ui, hdc);
  cam_reset();
  history_init(&g_history, &g_scene, &g_terrain, &g_sky, &g_settings);
  sync_history_flags(hwnd);
  g_gvhmr = gvhmr_create();

  LARGE_INTEGER freq, prev_t;
  QueryPerformanceFrequency(&freq);
  QueryPerformanceCounter(&prev_t);
  float fps = 60.0f;

  MSG msg;
  bool running = true;
  while (running) {
    g_ui.lmb_pressed = false;
    g_ui.lmb_released = false;
    g_ui.wheel_delta = 0;

    while (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE)) {
      if (msg.message == WM_QUIT) {
        running = false;
        break;
      }
      TranslateMessage(&msg);
      DispatchMessageA(&msg);
    }
    if (!running)
      break;

    LARGE_INTEGER now_t;
    QueryPerformanceCounter(&now_t);
    float dt = (float)(now_t.QuadPart - prev_t.QuadPart) / (float)freq.QuadPart;
    prev_t = now_t;
    if (dt > 0.0001f)
      fps = fps * 0.9f + (1.0f / dt) * 0.1f;
    sky_update(&g_sky, dt);

    if (g_settings.reset_cam_req) {
      cam_reset();
      g_settings.reset_cam_req = false;
    }
    if (g_settings.undo_req) {
      g_settings.undo_req = false;
      history_commit_if_changed(&g_history, &g_scene, &g_terrain, &g_sky,
                                &g_settings);
      perform_undo(hwnd);
    }
    if (g_settings.redo_req) {
      g_settings.redo_req = false;
      perform_redo(hwnd);
    }
    if (g_settings.save_req) {
      g_settings.save_req = false;
      save_project_action(hwnd, false);
    }
    if (g_settings.save_as_req) {
      g_settings.save_as_req = false;
      save_project_action(hwnd, true);
    }
    if (g_settings.load_req) {
      g_settings.load_req = false;
      open_project_dialog(hwnd);
    }
    if (g_settings.import_model_req) {
      g_settings.import_model_req = false;
      open_import_dialog(hwnd);
    }
    if (g_settings.load_tex_req) {
      g_settings.load_tex_req = false;
      open_texture_dialog(hwnd);
    }
    if (g_settings.add_anim_req) {
      g_settings.add_anim_req = false;
      open_anim_dialog(hwnd);
    }
    if (g_settings.video_anim_req) {
      g_settings.video_anim_req = false;
      open_video_anim_dialog(hwnd);
    }
    if (g_settings.gvhmr_sync_req) {
      g_settings.gvhmr_sync_req = false;
      if (g_gvhmr) gvhmr_refresh_status_async(g_gvhmr);
    }
    if (g_gvhmr) {
      GvhmrUiSnapshot gs;
      GvhmrResult *gres = NULL;
      char gerr[256] = {0};
      bool done = gvhmr_poll(g_gvhmr, &gs, &gres, gerr, sizeof(gerr));
      g_settings.gvhmr_online = gs.api_online;
      g_settings.gvhmr_busy = gs.job_active || gs.syncing;
      snprintf(g_settings.gvhmr_status, sizeof(g_settings.gvhmr_status), "%.127s", gs.status_line);
      snprintf(g_settings.gvhmr_detail, sizeof(g_settings.gvhmr_detail), "%.159s", gs.detail_line);
      if (done) {
        if (gres) {
          int tidx = (gres->target_obj_idx >= 0 && gres->target_obj_idx < g_scene.count)
                         ? gres->target_obj_idx
                         : g_scene.selected;
          if (tidx >= 0 && tidx < g_scene.count) {
            SceneObject *to = &g_scene.objs[tidx];
            Mesh *tm = mesh_resolve_mut(to->shape, to->custom_mesh_id);
            if (to->pose && tm && tm->skel && tm->skel->count > 0) {
              CreateDirectoryA("anims", NULL);
              char spath[MAX_PATH];
              snprintf(spath, sizeof(spath), "anims\\gvhmr_%s.ps2anim", gres->clip_name);
              int ci = anim_retarget_gvhmr_to_lib(gres, tm->skel, tm->bounds_min.y,
                                                  gres->clip_name, spath, &tm->anims);
              if (ci >= 0) {
                to->anim.clip_idx = ci;
                to->anim.time = 0.0f;
                to->anim.loop = true;
                if (to->anim.speed <= 0.0f) to->anim.speed = 1.0f;
                to->anim.playing = true;
                anim_sample_clip_ex(&tm->anims.clips[ci], tm->skel, tm->norm_scale, 0.0f,
                                    !to->anim.disable_hands, to->pose);
                scene_apply_ground_ik(&g_scene, tidx, &g_terrain, 0.0f);
                g_scene.selected = tidx;
              }
            }
          }
          gvhmr_result_free(gres);
        } else if (gerr[0]) {
          MessageBoxA(hwnd, gerr, "GVHMR Video-to-Anim Error", MB_OK | MB_ICONWARNING);
        }
      }
    }
    if (g_settings.frame_sel_req) {
      if (g_scene.selected >= 0 && g_scene.selected < g_scene.count) {
        Mat4 w = scene_world_matrix(&g_scene, g_scene.selected);
        g_cam.target = v3(w.m[12], w.m[13], w.m[14]);
        g_cam.dist = 5.5f;
      }
      g_settings.frame_sel_req = false;
    }

    int vx, vy, vw, vh;
    ui_get_viewport(&g_ui, &vx, &vy, &vw, &vh);
    Vec3 cam_pos = cam_get_pos(&g_cam);
    Mat4 view = m4_look_at(cam_pos, g_cam.target, v3(0, 1, 0));
    Mat4 proj = m4_perspective(50.0f, (float)vw / (float)vh, 0.1f, 200.0f);

    /* Viewport Terrain Sculpting OR Gizmo + Object Picking */
    g_terrain.has_hover = false;
    if (ui_mouse_in_viewport(&g_ui) && !g_alt_orbit &&
        !ui_mouse_over_vp_nav(&g_ui)) {
      Ray r = screen_to_ray(g_ui.mx, g_ui.my, (float)vx, (float)vy, (float)vw,
                            (float)vh, view, proj);
      if (g_terrain.tool_active) {
        Vec3 hit;
        if (terrain_raycast(&g_terrain, r, 240.0f, &hit)) {
          g_terrain.has_hover = true;
          g_terrain.hover_pos = hit;
          if (g_ui.lmb_pressed) {
            g_terrain.stroke_active = true;
            g_terrain.flatten_target_y = hit.y;
          }
          if (g_terrain.stroke_active && g_ui.lmb_down) {
            bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
            float step_dt = (dt > 0.05f) ? 0.05f : dt;
            terrain_sculpt(&g_terrain, hit, step_dt, shift);
          }
        }
        if (!g_ui.lmb_down) {
          g_terrain.stroke_active = false;
        }
      } else {
        g_terrain.stroke_active = false;
        SceneObject *rig_obj = NULL;
        const Mesh *rig_mesh = NULL;
        Mat4 rig_world = m4_identity();
        bool is_rigged = get_selected_rig(&rig_obj, &rig_mesh, &rig_world);
        bool pose_active = (is_rigged && g_settings.pose_mode);
        bool sel_perm =
            (g_scene.selected >= 0 && g_scene.selected < g_scene.count &&
             g_scene.objs[g_scene.selected].permanent);

        if (g_ui.lmb_pressed) {
          bool handled = false;
          if (pose_active) {
            if (g_settings.selected_bone >= 0 && g_gizmo.mode != GIZMO_NONE &&
                g_gizmo.mode != GIZMO_SCALE) {
              sync_bone_gizmo_proxy(rig_obj, rig_obj->pose, rig_world,
                                    g_settings.selected_bone);
              if (gizmo_begin_drag(&g_gizmo, &g_bone_gizmo_scene, 0, cam_pos,
                                   g_ui.mx, g_ui.my, (float)vx, (float)vy,
                                   (float)vw, (float)vh, view, proj)) {
                g_bone_gizmo_dragging = true;
                g_bone_fk_idx = g_settings.selected_bone;
                g_bone_fk_start_delta =
                    rig_obj->pose->local_rot_delta[g_bone_fk_idx];
                handled = true;
              }
            }
          } else if (g_scene.selected >= 0 &&
                     g_scene.selected < g_scene.count && !sel_perm) {
            handled = gizmo_begin_drag(
                &g_gizmo, &g_scene, g_scene.selected, cam_pos, g_ui.mx, g_ui.my,
                (float)vx, (float)vy, (float)vw, (float)vh, view, proj);
          }
          if (!handled && is_rigged && (pose_active || g_settings.show_bones)) {
            int pb = rig_pick_bone(rig_mesh->skel, rig_obj->pose, rig_world,
                                   g_ui.mx, g_ui.my, (float)vx, (float)vy,
                                   (float)vw, (float)vh, view, proj);
            if (pb >= 0) {
              g_settings.pose_mode = true;
              g_settings.show_bones = true;
              g_settings.selected_bone = pb;
              g_bone_direct_ik = true;
              Mat4 bw = m4_mul(rig_world, rig_obj->pose->bone_model[pb]);
              Vec3 wpos = v3(bw.m[12], bw.m[13], bw.m[14]);
              g_ik_plane_origin = wpos;
              g_ik_plane_normal = v3_norm(v3_sub(cam_pos, wpos));
              float t_hit = 0.0f;
              if (ray_plane_intersect(r, g_ik_plane_origin, g_ik_plane_normal,
                                      &t_hit)) {
                Vec3 hit_pt = v3_add(r.origin, v3_scale(r.dir, t_hit));
                g_ik_drag_offset = v3_sub(wpos, hit_pt);
              } else {
                g_ik_drag_offset = v3(0, 0, 0);
              }
              handled = true;
            }
          }

          if (!handled) {
            int prev_sel = g_scene.selected;
            int picked = scene_pick(&g_scene, r);
            if (picked >= 0) {
              g_scene.selected = picked;
              if (picked != prev_sel) {
                g_settings.selected_bone = -1;
                g_settings.hover_bone = -1;
                SceneObject *no = &g_scene.objs[picked];
                const Mesh *nm = mesh_resolve(no->shape, no->custom_mesh_id);
                if (nm && nm->skel && nm->skel->count > 0) {
                  g_settings.show_bones = true;
                  g_settings.selected_bone =
                      (nm->skel->count > 1) ? nm->skel->count - 1 : 0;
                }
              }
            } else {
              g_scene.selected = -1;
              g_settings.selected_bone = -1;
              g_settings.hover_bone = -1;
            }
          }
        } else if (!g_gizmo.dragging && !g_bone_direct_ik &&
                   !g_bone_gizmo_dragging) {
          if (pose_active) {
            g_settings.hover_bone = rig_pick_bone(
                rig_mesh->skel, rig_obj->pose, rig_world, g_ui.mx, g_ui.my,
                (float)vx, (float)vy, (float)vw, (float)vh, view, proj);
            if (g_settings.selected_bone >= 0 && g_gizmo.mode != GIZMO_NONE &&
                g_gizmo.mode != GIZMO_SCALE) {
              sync_bone_gizmo_proxy(rig_obj, rig_obj->pose, rig_world,
                                    g_settings.selected_bone);
              g_gizmo.hover_axis = gizmo_hit_test(
                  &g_gizmo, &g_bone_gizmo_scene, 0, cam_pos, g_ui.mx, g_ui.my,
                  (float)vx, (float)vy, (float)vw, (float)vh, view, proj);
            } else {
              g_gizmo.hover_axis = GIZMO_AXIS_NONE;
            }
          } else {
            g_settings.hover_bone = -1;
            if (g_scene.selected >= 0 && g_scene.selected < g_scene.count &&
                !sel_perm) {
              g_gizmo.hover_axis =
                  gizmo_hit_test(&g_gizmo, &g_scene, g_scene.selected, cam_pos,
                                 g_ui.mx, g_ui.my, (float)vx, (float)vy,
                                 (float)vw, (float)vh, view, proj);
            }
          }
        }
      }
    } else {
      if (!g_gizmo.dragging)
        g_gizmo.hover_axis = GIZMO_AXIS_NONE;
      g_settings.hover_bone = -1;
      if (!g_ui.lmb_down)
        g_terrain.stroke_active = false;
    }

    if (g_bone_direct_ik) {
      SceneObject *rig_obj = NULL;
      const Mesh *rig_mesh = NULL;
      Mat4 rig_world = m4_identity();
      if (g_ui.lmb_down && !g_terrain.tool_active && g_settings.pose_mode &&
          get_selected_rig(&rig_obj, &rig_mesh, &rig_world) &&
          g_settings.selected_bone >= 0) {
        Ray r = screen_to_ray(g_ui.mx, g_ui.my, (float)vx, (float)vy, (float)vw,
                              (float)vh, view, proj);
        float t_hit = 0.0f;
        if (ray_plane_intersect(r, g_ik_plane_origin, g_ik_plane_normal,
                                &t_hit)) {
          Vec3 hit_pt = v3_add(r.origin, v3_scale(r.dir, t_hit));
          Vec3 target_w = v3_add(hit_pt, g_ik_drag_offset);
          int sb = g_settings.selected_bone;
          int pinned_tgt = rig_obj->pose->ik_target_obj[sb];
          if (pinned_tgt >= 0 && pinned_tgt < g_scene.count && !g_scene.objs[pinned_tgt].permanent) {
            Mat4 pw = scene_parent_world_matrix(&g_scene, pinned_tgt);
            Mat4 inv_p;
            if (m4_inverse(pw, &inv_p)) {
              g_scene.objs[pinned_tgt].pos = m4_mul_point(inv_p, target_w);
            } else {
              g_scene.objs[pinned_tgt].pos = target_w;
            }
          }
          pose_solve_ik(rig_mesh->skel, rig_obj->pose, rig_world,
                        sb, target_w, g_settings.ik_chain_len);
        }
      } else {
        g_bone_direct_ik = false;
      }
    } else if (g_bone_gizmo_dragging) {
      SceneObject *rig_obj = NULL;
      const Mesh *rig_mesh = NULL;
      Mat4 rig_world = m4_identity();
      if (g_ui.lmb_down && !g_terrain.tool_active && g_settings.pose_mode &&
          g_gizmo.dragging &&
          get_selected_rig(&rig_obj, &rig_mesh, &rig_world) &&
          g_bone_fk_idx >= 0 && g_bone_fk_idx < rig_mesh->skel->count) {
        gizmo_update_drag(&g_gizmo, &g_bone_gizmo_scene, 0, g_ui.mx, g_ui.my,
                          (float)vx, (float)vy, (float)vw, (float)vh, view,
                          proj);
        if (g_gizmo.mode == GIZMO_TRANSLATE) {
          Vec3 tgt_w = g_bone_gizmo_scene.objs[0].pos;
          int pinned_tgt = rig_obj->pose->ik_target_obj[g_bone_fk_idx];
          if (pinned_tgt >= 0 && pinned_tgt < g_scene.count && !g_scene.objs[pinned_tgt].permanent) {
            Mat4 pw = scene_parent_world_matrix(&g_scene, pinned_tgt);
            Mat4 inv_p;
            if (m4_inverse(pw, &inv_p)) {
              g_scene.objs[pinned_tgt].pos = m4_mul_point(inv_p, tgt_w);
            } else {
              g_scene.objs[pinned_tgt].pos = tgt_w;
            }
          }
          pose_solve_ik(rig_mesh->skel, rig_obj->pose, rig_world, g_bone_fk_idx,
                        tgt_w, g_settings.ik_chain_len);
        } else if (g_gizmo.mode == GIZMO_ROTATE) {
          float deg = 0.0f;
          if (g_gizmo.active_axis == GIZMO_AXIS_X)
            deg = g_bone_gizmo_scene.objs[0].rot.x - g_gizmo.start_rot.x;
          else if (g_gizmo.active_axis == GIZMO_AXIS_Y)
            deg = g_bone_gizmo_scene.objs[0].rot.y - g_gizmo.start_rot.y;
          else if (g_gizmo.active_axis == GIZMO_AXIS_Z)
            deg = g_bone_gizmo_scene.objs[0].rot.z - g_gizmo.start_rot.z;

          const Bone *bn = &rig_mesh->skel->bones[g_bone_fk_idx];
          Mat4 par_m = (bn->parent >= 0) ? rig_obj->pose->bone_model[bn->parent]
                                         : m4_identity();
          Mat4 base_m = m4_mul(
              rig_world,
              m4_mul(par_m,
                     m4_mul(m4_translate(v3_add(
                                bn->rest_pos,
                                rig_obj->pose->local_pos_delta[g_bone_fk_idx])),
                            q_to_mat4(bn->rest_rot))));
          Mat4 inv_base;
          Vec3 local_axis = g_gizmo.drag_axis_dir;
          if (m4_inverse(base_m, &inv_base)) {
            local_axis = v3_norm(m4_mul_dir(inv_base, g_gizmo.drag_axis_dir));
          }
          Quat q_delta = q_from_axis_angle(local_axis, DEG2RAD(deg));
          rig_obj->pose->local_rot_delta[g_bone_fk_idx] =
              q_norm(q_mul(q_delta, g_bone_fk_start_delta));
          rig_obj->pose->dirty = true;
          pose_compute_matrices(rig_mesh->skel, rig_obj->pose);
        }
      } else {
        g_bone_gizmo_dragging = false;
        gizmo_end_drag(&g_gizmo);
      }
    } else if (g_gizmo.dragging) {
      if (g_ui.lmb_down && !g_terrain.tool_active) {
        gizmo_update_drag(&g_gizmo, &g_scene, g_scene.selected, g_ui.mx,
                          g_ui.my, (float)vx, (float)vy, (float)vw, (float)vh,
                          view, proj);
      } else {
        gizmo_end_drag(&g_gizmo);
      }
    }

    /* Advance character skeletal animations, solve IK pins, update 3D wind foliage */
    scene_update_animations_ex(&g_scene, &g_terrain, dt);
    scene_update_ik_constraints(&g_scene);
    terrain_update_grass(&g_terrain, g_cam.target, dt);
    terrain_update_trees(&g_terrain, g_cam.target, dt);

    /* Render 3D Viewport */
    render_scene_3d(vx, vy, vw, vh, view, proj, cam_pos);

    /* Sync undo/redo UI state before drawing UI */
    sync_history_flags(hwnd);

    /* Render Engine UI */
    ui_draw_and_update(&g_ui, &g_scene, &g_gizmo, &g_terrain, &g_sky,
                       &g_settings, fps, &g_cam);

    /* Commit discrete or finished continuous edits to Undo history */
    {
      bool editing_active = g_gizmo.dragging || g_bone_gizmo_dragging ||
                            g_bone_direct_ik || g_terrain.stroke_active ||
                            (g_ui.scrub_field_id >= 0) || g_ui.editing_text ||
                            scene_any_anim_playing(&g_scene);
      if (!editing_active) {
        history_commit_if_changed(&g_history, &g_scene, &g_terrain, &g_sky,
                                  &g_settings);
        sync_history_flags(hwnd);
      }
    }

    SwapBuffers(hdc);
    Sleep(0);
  }

  if (g_ps2_tex)
    glDeleteTextures(1, &g_ps2_tex);
  gvhmr_destroy(g_gvhmr);
  g_gvhmr = NULL;
  history_free(&g_history);
  sky_free(&g_sky);
  terrain_free(&g_terrain);
  ui_shutdown(&g_ui);
  scene_free(&g_scene);
  meshes_free();
  wglMakeCurrent(NULL, NULL);
  wglDeleteContext(hglrc);
  ReleaseDC(hwnd, hdc);
  return 0;
}
