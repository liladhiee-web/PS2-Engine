#ifndef MATH3D_H
#define MATH3D_H

#include <stdbool.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define DEG2RAD(d) ((d) * (float)(M_PI / 180.0))
#define RAD2DEG(r) ((r) * (float)(180.0 / M_PI))

typedef struct {
    float x, y;
} Vec2;

typedef struct {
    float x, y, z;
} Vec3;

typedef struct {
    float x, y, z, w;
} Vec4;

/* Column-major 4x4 matrix (compatible with OpenGL glLoadMatrixf) */
typedef struct {
    float m[16];
} Mat4;

typedef struct {
    Vec3 origin;
    Vec3 dir;
} Ray;

static inline Vec3 v3(float x, float y, float z) {
    Vec3 v = {x, y, z};
    return v;
}

Vec3 v3_add(Vec3 a, Vec3 b);
Vec3 v3_sub(Vec3 a, Vec3 b);
Vec3 v3_scale(Vec3 a, float s);
float v3_dot(Vec3 a, Vec3 b);
Vec3 v3_cross(Vec3 a, Vec3 b);
float v3_len(Vec3 a);
Vec3 v3_norm(Vec3 a);
Vec3 v3_lerp(Vec3 a, Vec3 b, float t);

Mat4 m4_identity(void);
Mat4 m4_mul(Mat4 a, Mat4 b);
Mat4 m4_translate(Vec3 t);
Mat4 m4_rotate_x(float rad);
Mat4 m4_rotate_y(float rad);
Mat4 m4_rotate_z(float rad);
Mat4 m4_rotate_euler(Vec3 deg); /* Z * Y * X */
Mat4 m4_scale(Vec3 s);
Mat4 m4_trs(Vec3 pos, Vec3 rot_deg, Vec3 scale);
Mat4 m4_perspective(float fov_deg, float aspect, float znear, float zfar);
Mat4 m4_ortho(float l, float r, float b, float t, float zn, float zf);
Mat4 m4_look_at(Vec3 eye, Vec3 target, Vec3 up);
bool m4_inverse(Mat4 in, Mat4 *out);

Vec3 m4_mul_point(Mat4 m, Vec3 p);
Vec3 m4_mul_dir(Mat4 m, Vec3 d);

/* Viewport / picking helpers */
Ray screen_to_ray(float sx, float sy, float vp_x, float vp_y, float vp_w, float vp_h,
                  Mat4 view, Mat4 proj);
bool world_to_screen(Vec3 world, float vp_x, float vp_y, float vp_w, float vp_h,
                     Mat4 view, Mat4 proj, Vec2 *out_screen);
bool ray_triangle(Ray r, Vec3 v0, Vec3 v1, Vec3 v2, float *out_t);
bool ray_plane_intersect(Ray r, Vec3 plane_pt, Vec3 plane_n, float *out_t);
float closest_param_line_to_ray(Vec3 line_pt, Vec3 line_dir, Ray r);
float dist_point_to_segment_2d(Vec2 p, Vec2 a, Vec2 b);

typedef struct {
    Vec4 planes[6]; /* Left, Right, Bottom, Top, Near, Far */
} Frustum;

Frustum frustum_from_vp(Mat4 vp);
bool frustum_sphere_visible(const Frustum *f, Vec3 center, float radius);

#endif
