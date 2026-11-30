#include "math3d.h"
#include <math.h>
#include <string.h>

Vec3 v3_add(Vec3 a, Vec3 b) { return v3(a.x + b.x, a.y + b.y, a.z + b.z); }
Vec3 v3_sub(Vec3 a, Vec3 b) { return v3(a.x - b.x, a.y - b.y, a.z - b.z); }
Vec3 v3_scale(Vec3 a, float s) { return v3(a.x * s, a.y * s, a.z * s); }
float v3_dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }

Vec3 v3_cross(Vec3 a, Vec3 b) {
    return v3(a.y * b.z - a.z * b.y,
              a.z * b.x - a.x * b.z,
              a.x * b.y - a.y * b.x);
}

float v3_len(Vec3 a) { return sqrtf(v3_dot(a, a)); }

Vec3 v3_norm(Vec3 a) {
    float l = v3_len(a);
    if (l < 1e-6f) return v3(0, 0, 0);
    return v3_scale(a, 1.0f / l);
}

Vec3 v3_lerp(Vec3 a, Vec3 b, float t) {
    return v3(a.x + (b.x - a.x) * t,
              a.y + (b.y - a.y) * t,
              a.z + (b.z - a.z) * t);
}

Mat4 m4_identity(void) {
    Mat4 r;
    memset(&r, 0, sizeof(r));
    r.m[0] = r.m[5] = r.m[10] = r.m[15] = 1.0f;
    return r;
}

Mat4 m4_mul(Mat4 a, Mat4 b) {
    Mat4 r;
    for (int col = 0; col < 4; col++) {
        for (int row = 0; row < 4; row++) {
            float sum = 0.0f;
            for (int k = 0; k < 4; k++) {
                sum += a.m[k * 4 + row] * b.m[col * 4 + k];
            }
            r.m[col * 4 + row] = sum;
        }
    }
    return r;
}

Mat4 m4_translate(Vec3 t) {
    Mat4 r = m4_identity();
    r.m[12] = t.x;
    r.m[13] = t.y;
    r.m[14] = t.z;
    return r;
}

Mat4 m4_rotate_x(float rad) {
    Mat4 r = m4_identity();
    float c = cosf(rad), s = sinf(rad);
    r.m[5] = c;  r.m[9]  = -s;
    r.m[6] = s;  r.m[10] = c;
    return r;
}

Mat4 m4_rotate_y(float rad) {
    Mat4 r = m4_identity();
    float c = cosf(rad), s = sinf(rad);
    r.m[0] = c;  r.m[8]  = s;
    r.m[2] = -s; r.m[10] = c;
    return r;
}

Mat4 m4_rotate_z(float rad) {
    Mat4 r = m4_identity();
    float c = cosf(rad), s = sinf(rad);
    r.m[0] = c;  r.m[4] = -s;
    r.m[1] = s;  r.m[5] = c;
    return r;
}

Mat4 m4_rotate_euler(Vec3 deg) {
    Mat4 rx = m4_rotate_x(DEG2RAD(deg.x));
    Mat4 ry = m4_rotate_y(DEG2RAD(deg.y));
    Mat4 rz = m4_rotate_z(DEG2RAD(deg.z));
    return m4_mul(rz, m4_mul(ry, rx));
}

Mat4 m4_scale(Vec3 s) {
    Mat4 r = m4_identity();
    r.m[0] = s.x;
    r.m[5] = s.y;
    r.m[10] = s.z;
    return r;
}

Mat4 m4_trs(Vec3 pos, Vec3 rot_deg, Vec3 scale) {
    Mat4 t = m4_translate(pos);
    Mat4 r = m4_rotate_euler(rot_deg);
    Mat4 s = m4_scale(scale);
    return m4_mul(t, m4_mul(r, s));
}

Mat4 m4_perspective(float fov_deg, float aspect, float znear, float zfar) {
    Mat4 r;
    memset(&r, 0, sizeof(r));
    float f = 1.0f / tanf(DEG2RAD(fov_deg) * 0.5f);
    r.m[0] = f / aspect;
    r.m[5] = f;
    r.m[10] = (zfar + znear) / (znear - zfar);
    r.m[11] = -1.0f;
    r.m[14] = (2.0f * zfar * znear) / (znear - zfar);
    return r;
}

Mat4 m4_ortho(float l, float r, float b, float t, float zn, float zf) {
    Mat4 m;
    memset(&m, 0, sizeof(m));
    m.m[0] = 2.0f / (r - l);
    m.m[5] = 2.0f / (t - b);
    m.m[10] = -2.0f / (zf - zn);
    m.m[12] = -(r + l) / (r - l);
    m.m[13] = -(t + b) / (t - b);
    m.m[14] = -(zf + zn) / (zf - zn);
    m.m[15] = 1.0f;
    return m;
}

Mat4 m4_look_at(Vec3 eye, Vec3 target, Vec3 up) {
    Vec3 f = v3_norm(v3_sub(target, eye));
    Vec3 s = v3_norm(v3_cross(f, up));
    Vec3 u = v3_cross(s, f);
    Mat4 r = m4_identity();
    r.m[0] = s.x;  r.m[4] = s.y;  r.m[8]  = s.z;
    r.m[1] = u.x;  r.m[5] = u.y;  r.m[9]  = u.z;
    r.m[2] = -f.x; r.m[6] = -f.y; r.m[10] = -f.z;
    r.m[12] = -v3_dot(s, eye);
    r.m[13] = -v3_dot(u, eye);
    r.m[14] =  v3_dot(f, eye);
    return r;
}

bool m4_inverse(Mat4 in, Mat4 *out) {
    float *m = in.m;
    float inv[16], det;

    inv[0] = m[5]*m[10]*m[15] - m[5]*m[11]*m[14] - m[9]*m[6]*m[15] +
             m[9]*m[7]*m[14] + m[13]*m[6]*m[11] - m[13]*m[7]*m[10];
    inv[4] = -m[4]*m[10]*m[15] + m[4]*m[11]*m[14] + m[8]*m[6]*m[15] -
              m[8]*m[7]*m[14] - m[12]*m[6]*m[11] + m[12]*m[7]*m[10];
    inv[8] = m[4]*m[9]*m[15] - m[4]*m[11]*m[13] - m[8]*m[5]*m[15] +
             m[8]*m[7]*m[13] + m[12]*m[5]*m[11] - m[12]*m[7]*m[9];
    inv[12] = -m[4]*m[9]*m[14] + m[4]*m[10]*m[13] + m[8]*m[5]*m[14] -
               m[8]*m[6]*m[13] - m[12]*m[5]*m[10] + m[12]*m[6]*m[9];

    inv[1] = -m[1]*m[10]*m[15] + m[1]*m[11]*m[14] + m[9]*m[2]*m[15] -
              m[9]*m[3]*m[14] - m[13]*m[2]*m[11] + m[13]*m[3]*m[10];
    inv[5] = m[0]*m[10]*m[15] - m[0]*m[11]*m[14] - m[8]*m[2]*m[15] +
             m[8]*m[3]*m[14] + m[12]*m[2]*m[11] - m[12]*m[3]*m[10];
    inv[9] = -m[0]*m[9]*m[15] + m[0]*m[11]*m[13] + m[8]*m[1]*m[15] -
              m[8]*m[3]*m[13] - m[12]*m[1]*m[11] + m[12]*m[3]*m[9];
    inv[13] = m[0]*m[9]*m[14] - m[0]*m[10]*m[13] - m[8]*m[1]*m[14] +
              m[8]*m[2]*m[13] + m[12]*m[1]*m[10] - m[12]*m[2]*m[9];

    inv[2] = m[1]*m[6]*m[15] - m[1]*m[7]*m[14] - m[5]*m[2]*m[15] +
             m[5]*m[3]*m[14] + m[13]*m[2]*m[7] - m[13]*m[3]*m[6];
    inv[6] = -m[0]*m[6]*m[15] + m[0]*m[7]*m[14] + m[4]*m[2]*m[15] -
              m[4]*m[3]*m[14] - m[12]*m[2]*m[7] + m[12]*m[3]*m[6];
    inv[10] = m[0]*m[5]*m[15] - m[0]*m[7]*m[13] - m[4]*m[1]*m[15] +
              m[4]*m[3]*m[13] + m[12]*m[1]*m[7] - m[12]*m[3]*m[5];
    inv[14] = -m[0]*m[5]*m[14] + m[0]*m[6]*m[13] + m[4]*m[1]*m[14] -
               m[4]*m[2]*m[13] - m[12]*m[1]*m[6] + m[12]*m[2]*m[5];

    inv[3] = -m[1]*m[6]*m[11] + m[1]*m[7]*m[10] + m[5]*m[2]*m[11] -
              m[5]*m[3]*m[10] - m[9]*m[2]*m[7] + m[9]*m[3]*m[6];
    inv[7] = m[0]*m[6]*m[11] - m[0]*m[7]*m[10] - m[4]*m[2]*m[11] +
             m[4]*m[3]*m[10] + m[8]*m[2]*m[7] - m[8]*m[3]*m[6];
    inv[11] = -m[0]*m[5]*m[11] + m[0]*m[7]*m[9] + m[4]*m[1]*m[11] -
               m[4]*m[3]*m[9] - m[8]*m[1]*m[7] + m[8]*m[3]*m[5];
    inv[15] = m[0]*m[5]*m[10] - m[0]*m[6]*m[9] - m[4]*m[1]*m[10] +
              m[4]*m[2]*m[9] + m[8]*m[1]*m[6] - m[8]*m[2]*m[5];

    det = m[0]*inv[0] + m[1]*inv[4] + m[2]*inv[8] + m[3]*inv[12];
    if (fabsf(det) < 1e-8f) return false;
    det = 1.0f / det;
    for (int i = 0; i < 16; i++) out->m[i] = inv[i] * det;
    return true;
}

Vec3 m4_mul_point(Mat4 m, Vec3 p) {
    float x = m.m[0]*p.x + m.m[4]*p.y + m.m[8]*p.z  + m.m[12];
    float y = m.m[1]*p.x + m.m[5]*p.y + m.m[9]*p.z  + m.m[13];
    float z = m.m[2]*p.x + m.m[6]*p.y + m.m[10]*p.z + m.m[14];
    float w = m.m[3]*p.x + m.m[7]*p.y + m.m[11]*p.z + m.m[15];
    if (fabsf(w) > 1e-6f && w != 1.0f) {
        return v3(x / w, y / w, z / w);
    }
    return v3(x, y, z);
}

Vec3 m4_mul_dir(Mat4 m, Vec3 d) {
    return v3(m.m[0]*d.x + m.m[4]*d.y + m.m[8]*d.z,
              m.m[1]*d.x + m.m[5]*d.y + m.m[9]*d.z,
              m.m[2]*d.x + m.m[6]*d.y + m.m[10]*d.z);
}

Ray screen_to_ray(float sx, float sy, float vp_x, float vp_y, float vp_w, float vp_h,
                  Mat4 view, Mat4 proj) {
    float ndc_x = ((sx - vp_x) / vp_w) * 2.0f - 1.0f;
    float ndc_y = 1.0f - ((sy - vp_y) / vp_h) * 2.0f;

    Mat4 vp = m4_mul(proj, view);
    Mat4 inv_vp;
    if (!m4_inverse(vp, &inv_vp)) {
        Ray r = {v3(0,0,0), v3(0,0,-1)};
        return r;
    }

    Vec3 p_near = m4_mul_point(inv_vp, v3(ndc_x, ndc_y, -1.0f));
    Vec3 p_far  = m4_mul_point(inv_vp, v3(ndc_x, ndc_y,  1.0f));

    Ray r;
    r.origin = p_near;
    r.dir = v3_norm(v3_sub(p_far, p_near));
    return r;
}

bool world_to_screen(Vec3 world, float vp_x, float vp_y, float vp_w, float vp_h,
                     Mat4 view, Mat4 proj, Vec2 *out_screen) {
    Mat4 vp = m4_mul(proj, view);
    float x = vp.m[0]*world.x + vp.m[4]*world.y + vp.m[8]*world.z  + vp.m[12];
    float y = vp.m[1]*world.x + vp.m[5]*world.y + vp.m[9]*world.z  + vp.m[13];
    float w = vp.m[3]*world.x + vp.m[7]*world.y + vp.m[11]*world.z + vp.m[15];
    if (w <= 1e-5f) return false;
    float ndc_x = x / w;
    float ndc_y = y / w;
    out_screen->x = vp_x + (ndc_x * 0.5f + 0.5f) * vp_w;
    out_screen->y = vp_y + (0.5f - ndc_y * 0.5f) * vp_h;
    return true;
}

bool ray_triangle(Ray r, Vec3 v0, Vec3 v1, Vec3 v2, float *out_t) {
    const float EPS = 1e-6f;
    Vec3 e1 = v3_sub(v1, v0);
    Vec3 e2 = v3_sub(v2, v0);
    Vec3 h = v3_cross(r.dir, e2);
    float a = v3_dot(e1, h);
    if (a > -EPS && a < EPS) return false;
    float f = 1.0f / a;
    Vec3 s = v3_sub(r.origin, v0);
    float u = f * v3_dot(s, h);
    if (u < 0.0f || u > 1.0f) return false;
    Vec3 q = v3_cross(s, e1);
    float v = f * v3_dot(r.dir, q);
    if (v < 0.0f || u + v > 1.0f) return false;
    float t = f * v3_dot(e2, q);
    if (t > EPS) {
        if (out_t) *out_t = t;
        return true;
    }
    return false;
}

bool ray_plane_intersect(Ray r, Vec3 plane_pt, Vec3 plane_n, float *out_t) {
    float denom = v3_dot(plane_n, r.dir);
    if (fabsf(denom) < 1e-6f) return false;
    float t = v3_dot(v3_sub(plane_pt, r.origin), plane_n) / denom;
    if (t < 0.0f) return false;
    if (out_t) *out_t = t;
    return true;
}

float closest_param_line_to_ray(Vec3 line_pt, Vec3 line_dir, Ray r) {
    Vec3 w0 = v3_sub(line_pt, r.origin);
    float a = v3_dot(line_dir, line_dir);
    float b = v3_dot(line_dir, r.dir);
    float c = v3_dot(r.dir, r.dir);
    float d = v3_dot(line_dir, w0);
    float e = v3_dot(r.dir, w0);
    float denom = a * c - b * b;
    if (fabsf(denom) < 1e-6f) return 0.0f;
    return (b * e - c * d) / denom;
}

float dist_point_to_segment_2d(Vec2 p, Vec2 a, Vec2 b) {
    float dx = b.x - a.x;
    float dy = b.y - a.y;
    float len2 = dx * dx + dy * dy;
    if (len2 < 1e-6f) {
        float ex = p.x - a.x, ey = p.y - a.y;
        return sqrtf(ex * ex + ey * ey);
    }
    float t = ((p.x - a.x) * dx + (p.y - a.y) * dy) / len2;
    if (t < 0.0f) t = 0.0f;
    if (t > 1.0f) t = 1.0f;
    float px = a.x + t * dx;
    float py = a.y + t * dy;
    float ex = p.x - px, ey = p.y - py;
    return sqrtf(ex * ex + ey * ey);
}

static Vec4 norm_plane(float x, float y, float z, float w) {
    float l = sqrtf(x * x + y * y + z * z);
    if (l < 1e-6f) l = 1.0f;
    Vec4 p = {x / l, y / l, z / l, w / l};
    return p;
}

Frustum frustum_from_vp(Mat4 vp) {
    Frustum f;
    const float *m = vp.m;
    f.planes[0] = norm_plane(m[3] + m[0], m[7] + m[4], m[11] + m[8],  m[15] + m[12]);
    f.planes[1] = norm_plane(m[3] - m[0], m[7] - m[4], m[11] - m[8],  m[15] - m[12]);
    f.planes[2] = norm_plane(m[3] + m[1], m[7] + m[5], m[11] + m[9],  m[15] + m[13]);
    f.planes[3] = norm_plane(m[3] - m[1], m[7] - m[5], m[11] - m[9],  m[15] - m[13]);
    f.planes[4] = norm_plane(m[3] + m[2], m[7] + m[6], m[11] + m[10], m[15] + m[14]);
    f.planes[5] = norm_plane(m[3] - m[2], m[7] - m[6], m[11] - m[10], m[15] - m[14]);
    return f;
}

bool frustum_sphere_visible(const Frustum *f, Vec3 center, float radius) {
    for (int i = 0; i < 6; i++) {
        float dist = f->planes[i].x * center.x +
                     f->planes[i].y * center.y +
                     f->planes[i].z * center.z +
                     f->planes[i].w;
        if (dist < -radius) return false;
    }
    return true;
}
