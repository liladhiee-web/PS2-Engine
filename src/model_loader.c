#include "model_loader.h"
#include "tex_loader.h"
#include "json_min.h"
#include <ctype.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* =========================================================================
 * 1. Self-contained RFC 1950 (Zlib) / RFC 1951 (DEFLATE) Decompressor
 * ========================================================================= */

typedef struct {
    const uint8_t *data;
    size_t len;
    size_t byte_pos;
    uint32_t bit_buf;
    int bit_cnt;
} BitStream;

static void bs_init(BitStream *bs, const uint8_t *data, size_t len) {
    bs->data = data;
    bs->len = len;
    bs->byte_pos = 0;
    bs->bit_buf = 0;
    bs->bit_cnt = 0;
}

static bool bs_ensure(BitStream *bs, int n) {
    while (bs->bit_cnt < n) {
        if (bs->byte_pos >= bs->len) return false;
        bs->bit_buf |= ((uint32_t)bs->data[bs->byte_pos++]) << bs->bit_cnt;
        bs->bit_cnt += 8;
    }
    return true;
}

static uint32_t bs_read(BitStream *bs, int n, bool *ok) {
    if (n == 0) return 0;
    if (!bs_ensure(bs, n)) { *ok = false; return 0; }
    uint32_t v = bs->bit_buf & ((1u << n) - 1u);
    bs->bit_buf >>= n;
    bs->bit_cnt -= n;
    return v;
}

static void bs_align_byte(BitStream *bs) {
    int drop = bs->bit_cnt & 7;
    bs->bit_buf >>= drop;
    bs->bit_cnt -= drop;
}

#define HUFF_MAXBITS 15
#define HUFF_MAXSYMS 288

typedef struct {
    int count[HUFF_MAXBITS + 1];
    int symbol[HUFF_MAXSYMS];
} HuffTable;

static bool huff_build(HuffTable *h, const int *lengths, int num_syms) {
    int offs[HUFF_MAXBITS + 1];
    for (int i = 0; i <= HUFF_MAXBITS; i++) h->count[i] = 0;
    for (int i = 0; i < num_syms; i++) {
        if (lengths[i] > HUFF_MAXBITS) return false;
        h->count[lengths[i]]++;
    }
    if (h->count[0] == num_syms) return true;
    int left = 1;
    for (int len = 1; len <= HUFF_MAXBITS; len++) {
        left <<= 1;
        left -= h->count[len];
        if (left < 0) return false;
    }
    offs[1] = 0;
    for (int len = 1; len < HUFF_MAXBITS; len++) {
        offs[len + 1] = offs[len] + h->count[len];
    }
    for (int sym = 0; sym < num_syms; sym++) {
        if (lengths[sym] != 0) {
            h->symbol[offs[lengths[sym]]++] = sym;
        }
    }
    return true;
}

static int huff_decode(BitStream *bs, const HuffTable *h, bool *ok) {
    int code = 0, first = 0, index = 0;
    for (int len = 1; len <= HUFF_MAXBITS; len++) {
        code |= (int)bs_read(bs, 1, ok);
        if (!*ok) return -1;
        int cnt = h->count[len];
        if (code - cnt < first) {
            return h->symbol[index + (code - first)];
        }
        index += cnt;
        first += cnt;
        first <<= 1;
        code <<= 1;
    }
    *ok = false;
    return -1;
}

static bool inflate_raw(const uint8_t *src, size_t src_len, uint8_t *dst, size_t dst_len, size_t *out_written) {
    static const int len_base[29] = {
        3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,
        35,43,51,59,67,83,99,115,131,163,195,227,258
    };
    static const int len_ext[29] = {
        0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,
        3,3,3,3,4,4,4,4,5,5,5,5,0
    };
    static const int dist_base[30] = {
        1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,
        257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577
    };
    static const int dist_ext[30] = {
        0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,
        7,7,8,8,9,9,10,10,11,11,12,12,13,13
    };
    static const int cl_order[19] = {
        16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15
    };

    BitStream bs;
    bs_init(&bs, src, src_len);
    size_t out_pos = 0;
    bool ok = true;
    uint32_t bfinal = 0;

    do {
        bfinal = bs_read(&bs, 1, &ok);
        uint32_t btype = bs_read(&bs, 2, &ok);
        if (!ok) return false;

        if (btype == 0) {
            bs_align_byte(&bs);
            if (bs.bit_cnt > 0) {
                /* Drain aligned buffered bytes back into byte_pos */
                bs.byte_pos -= (size_t)(bs.bit_cnt / 8);
                bs.bit_buf = 0;
                bs.bit_cnt = 0;
            }
            if (bs.byte_pos + 4 > bs.len) return false;
            uint16_t blen = (uint16_t)(bs.data[bs.byte_pos] | (bs.data[bs.byte_pos + 1] << 8));
            bs.byte_pos += 4;
            if (bs.byte_pos + blen > bs.len || out_pos + blen > dst_len) return false;
            memcpy(dst + out_pos, bs.data + bs.byte_pos, blen);
            bs.byte_pos += blen;
            out_pos += blen;
        } else if (btype == 1 || btype == 2) {
            HuffTable lit_h, dist_h;
            if (btype == 1) {
                int lens[288], dlens[32];
                for (int i = 0; i <= 143; i++) lens[i] = 8;
                for (int i = 144; i <= 255; i++) lens[i] = 9;
                for (int i = 256; i <= 279; i++) lens[i] = 7;
                for (int i = 280; i <= 287; i++) lens[i] = 8;
                for (int i = 0; i < 32; i++) dlens[i] = 5;
                huff_build(&lit_h, lens, 288);
                huff_build(&dist_h, dlens, 32);
            } else {
                int hlit  = (int)bs_read(&bs, 5, &ok) + 257;
                int hdist = (int)bs_read(&bs, 5, &ok) + 1;
                int hclen = (int)bs_read(&bs, 4, &ok) + 4;
                if (!ok || hlit > 286 || hdist > 30) return false;

                int cl_lens[19] = {0};
                for (int i = 0; i < hclen; i++) {
                    cl_lens[cl_order[i]] = (int)bs_read(&bs, 3, &ok);
                }
                if (!ok) return false;
                HuffTable cl_h;
                if (!huff_build(&cl_h, cl_lens, 19)) return false;

                int lengths[288 + 32] = {0};
                int total = hlit + hdist;
                int idx = 0;
                while (idx < total) {
                    int sym = huff_decode(&bs, &cl_h, &ok);
                    if (!ok || sym < 0) return false;
                    if (sym < 16) {
                        lengths[idx++] = sym;
                    } else {
                        int rep = 0, val = 0;
                        if (sym == 16) {
                            if (idx == 0) return false;
                            val = lengths[idx - 1];
                            rep = 3 + (int)bs_read(&bs, 2, &ok);
                        } else if (sym == 17) {
                            rep = 3 + (int)bs_read(&bs, 3, &ok);
                        } else {
                            rep = 11 + (int)bs_read(&bs, 7, &ok);
                        }
                        if (!ok || idx + rep > total) return false;
                        for (int r = 0; r < rep; r++) lengths[idx++] = val;
                    }
                }
                if (!huff_build(&lit_h, lengths, hlit)) return false;
                if (!huff_build(&dist_h, lengths + hlit, hdist)) return false;
            }

            for (;;) {
                int sym = huff_decode(&bs, &lit_h, &ok);
                if (!ok || sym < 0) return false;
                if (sym < 256) {
                    if (out_pos >= dst_len) return false;
                    dst[out_pos++] = (uint8_t)sym;
                } else if (sym == 256) {
                    break;
                } else {
                    int lidx = sym - 257;
                    if (lidx >= 29) return false;
                    int length = len_base[lidx] + (int)bs_read(&bs, len_ext[lidx], &ok);
                    int dsym = huff_decode(&bs, &dist_h, &ok);
                    if (!ok || dsym < 0 || dsym >= 30) return false;
                    int dist = dist_base[dsym] + (int)bs_read(&bs, dist_ext[dsym], &ok);
                    if (!ok || dist <= 0 || (size_t)dist > out_pos || out_pos + (size_t)length > dst_len) {
                        return false;
                    }
                    for (int k = 0; k < length; k++) {
                        dst[out_pos] = dst[out_pos - (size_t)dist];
                        out_pos++;
                    }
                }
            }
        } else {
            return false;
        }
    } while (!bfinal);

    if (out_written) *out_written = out_pos;
    return true;
}

static bool zlib_decompress(const uint8_t *src, size_t src_len, uint8_t *dst, size_t dst_len) {
    if (src_len < 6) return false;
    size_t hdr = 2;
    if (src[1] & 0x20) hdr += 4; /* FDICT */
    if (hdr >= src_len) return false;
    size_t written = 0;
    return inflate_raw(src + hdr, src_len - hdr, dst, dst_len, &written) && written == dst_len;
}

/* =========================================================================
 * 2. GLB (glTF 2.0 Binary) Importer (uses shared json_min.h)
 * ========================================================================= */

static Mat4 mat4_from_quat(float x, float y, float z, float w) {
    Mat4 m = m4_identity();
    float xx = x*x, yy = y*y, zz = z*z;
    float xy = x*y, xz = x*z, yz = y*z;
    float wx = w*x, wy = w*y, wz = w*z;
    m.m[0] = 1.0f - 2.0f*(yy + zz); m.m[4] = 2.0f*(xy - wz);        m.m[8]  = 2.0f*(xz + wy);
    m.m[1] = 2.0f*(xy + wz);        m.m[5] = 1.0f - 2.0f*(xx + zz); m.m[9]  = 2.0f*(yz - wx);
    m.m[2] = 2.0f*(xz - wy);        m.m[6] = 2.0f*(yz + wx);        m.m[10] = 1.0f - 2.0f*(xx + yy);
    return m;
}

static Mat4 glb_node_local_mat(const JsonVal *node) {
    const JsonVal *mat_arr = j_get(node, "matrix");
    if (mat_arr && mat_arr->type == J_ARR && mat_arr->count == 16) {
        Mat4 m;
        for (int i = 0; i < 16; i++) m.m[i] = j_flt(j_at(mat_arr, i), (i % 5 == 0) ? 1.0f : 0.0f);
        return m;
    }
    Vec3 tr = v3(0, 0, 0), sc = v3(1, 1, 1);
    Mat4 rot = m4_identity();
    const JsonVal *t_arr = j_get(node, "translation");
    if (t_arr && t_arr->count >= 3) {
        tr = v3(j_flt(j_at(t_arr, 0), 0), j_flt(j_at(t_arr, 1), 0), j_flt(j_at(t_arr, 2), 0));
    }
    const JsonVal *r_arr = j_get(node, "rotation");
    if (r_arr && r_arr->count >= 4) {
        rot = mat4_from_quat(j_flt(j_at(r_arr, 0), 0), j_flt(j_at(r_arr, 1), 0),
                             j_flt(j_at(r_arr, 2), 0), j_flt(j_at(r_arr, 3), 1));
    }
    const JsonVal *s_arr = j_get(node, "scale");
    if (s_arr && s_arr->count >= 3) {
        sc = v3(j_flt(j_at(s_arr, 0), 1), j_flt(j_at(s_arr, 1), 1), j_flt(j_at(s_arr, 2), 1));
    }
    return m4_mul(m4_translate(tr), m4_mul(rot, m4_scale(sc)));
}

static const uint8_t *glb_accessor_ptr(const JsonVal *root, int acc_idx,
                                       const uint8_t *bin, size_t bin_len,
                                       int *out_count, int *out_comp_type, int *out_stride,
                                       int elem_size) {
    const JsonVal *accs = j_get(root, "accessors");
    const JsonVal *bvs  = j_get(root, "bufferViews");
    const JsonVal *acc  = j_at(accs, acc_idx);
    if (!acc) return NULL;

    int bv_idx = j_int(j_get(acc, "bufferView"), -1);
    const JsonVal *bv = j_at(bvs, bv_idx);
    if (!bv) return NULL;

    int bv_off = j_int(j_get(bv, "byteOffset"), 0);
    int acc_off = j_int(j_get(acc, "byteOffset"), 0);
    int count = j_int(j_get(acc, "count"), 0);
    int comp = j_int(j_get(acc, "componentType"), 0);
    int stride = j_int(j_get(bv, "byteStride"), 0);
    if (stride == 0) stride = elem_size;

    size_t total_off = (size_t)bv_off + (size_t)acc_off;
    if (count <= 0 || total_off >= bin_len) return NULL;
    if (total_off + (size_t)(count - 1) * (size_t)stride + (size_t)elem_size > bin_len) return NULL;

    *out_count = count;
    *out_comp_type = comp;
    *out_stride = stride;
    return bin + total_off;
}

static int b64_val(char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

static uint8_t *decode_base64_str(const char *s, size_t *out_len) {
    size_t slen = strlen(s);
    size_t max_out = (slen * 3) / 4 + 4;
    uint8_t *out = (uint8_t *)malloc(max_out);
    if (!out) return NULL;
    size_t oi = 0;
    uint32_t acc = 0;
    int bits = 0;
    for (size_t i = 0; i < slen; i++) {
        int v = b64_val(s[i]);
        if (v < 0) continue;
        acc = (acc << 6) | (uint32_t)v;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out[oi++] = (uint8_t)((acc >> bits) & 0xFFu);
        }
    }
    *out_len = oi;
    return out;
}

#define GLB_MAX_CACHE_IMGS 128

static unsigned int glb_load_image_cached(const JsonVal *root, int img_idx, const char *filepath,
                                          const uint8_t *bin, size_t bin_len,
                                          unsigned int *img_cache, int *cache_loaded) {
    if (img_idx < 0) return 0;
    if (img_idx < GLB_MAX_CACHE_IMGS && cache_loaded[img_idx]) {
        return img_cache[img_idx];
    }

    unsigned int tid = 0;
    const JsonVal *img = j_at(j_get(root, "images"), img_idx);
    if (img) {
        int bv_idx = j_int(j_get(img, "bufferView"), -1);
        if (bv_idx >= 0) {
            const JsonVal *bv = j_at(j_get(root, "bufferViews"), bv_idx);
            if (bv) {
                int off = j_int(j_get(bv, "byteOffset"), 0);
                int len = j_int(j_get(bv, "byteLength"), 0);
                if (off >= 0 && len > 0 && (size_t)off + (size_t)len <= bin_len) {
                    tid = tex_load_from_memory(bin + off, (size_t)len);
                }
            }
        }
        if (tid == 0) {
            const JsonVal *uri = j_get(img, "uri");
            if (uri && uri->type == J_STR && uri->str) {
                if (strncmp(uri->str, "data:", 5) == 0) {
                    const char *b64 = strstr(uri->str, ";base64,");
                    if (b64) {
                        size_t dlen = 0;
                        uint8_t *raw = decode_base64_str(b64 + 8, &dlen);
                        if (raw && dlen > 0) {
                            tid = tex_load_from_memory(raw, dlen);
                        }
                        free(raw);
                    }
                } else {
                    tid = tex_load_relative(filepath, uri->str);
                }
            }
        }
    }

    if (img_idx < GLB_MAX_CACHE_IMGS) {
        cache_loaded[img_idx] = 1;
        img_cache[img_idx] = tid;
    }
    return tid;
}

static void glb_load_material(const JsonVal *root, int mat_idx, const char *filepath,
                              const uint8_t *bin, size_t bin_len,
                              unsigned int *img_cache, int *cache_loaded,
                              unsigned int *out_tex, float out_col[3], bool *out_has_col) {
    *out_tex = 0;
    *out_has_col = false;
    out_col[0] = out_col[1] = out_col[2] = 1.0f;

    const JsonVal *mat = j_at(j_get(root, "materials"), mat_idx);
    if (!mat) return;

    int tex_idx = -1;
    const JsonVal *pbr = j_get(mat, "pbrMetallicRoughness");
    if (pbr) {
        const JsonVal *bct = j_get(pbr, "baseColorTexture");
        tex_idx = j_int(j_get(bct, "index"), -1);
        const JsonVal *bcf = j_get(pbr, "baseColorFactor");
        if (bcf && bcf->type == J_ARR && bcf->count >= 3) {
            out_col[0] = j_flt(j_at(bcf, 0), 1.0f);
            out_col[1] = j_flt(j_at(bcf, 1), 1.0f);
            out_col[2] = j_flt(j_at(bcf, 2), 1.0f);
            *out_has_col = true;
        }
    }

    if (tex_idx < 0) {
        const JsonVal *exts = j_get(mat, "extensions");
        const JsonVal *sg = j_get(exts, "KHR_materials_pbrSpecularGlossiness");
        if (sg) {
            const JsonVal *dt = j_get(sg, "diffuseTexture");
            tex_idx = j_int(j_get(dt, "index"), -1);
            if (!*out_has_col) {
                const JsonVal *df = j_get(sg, "diffuseFactor");
                if (df && df->type == J_ARR && df->count >= 3) {
                    out_col[0] = j_flt(j_at(df, 0), 1.0f);
                    out_col[1] = j_flt(j_at(df, 1), 1.0f);
                    out_col[2] = j_flt(j_at(df, 2), 1.0f);
                    *out_has_col = true;
                }
            }
        }
    }

    if (tex_idx >= 0) {
        const JsonVal *tex = j_at(j_get(root, "textures"), tex_idx);
        int img_idx = j_int(j_get(tex, "source"), -1);
        if (img_idx >= 0) {
            *out_tex = glb_load_image_cached(root, img_idx, filepath, bin, bin_len,
                                             img_cache, cache_loaded);
        }
    }
}

static void glb_decompose_trs(const JsonVal *node, Vec3 *out_t, Quat *out_r, Vec3 *out_s) {
    *out_t = v3(0, 0, 0);
    *out_r = q_ident();
    *out_s = v3(1, 1, 1);

    const JsonVal *mat_arr = j_get(node, "matrix");
    if (mat_arr && mat_arr->type == J_ARR && mat_arr->count == 16) {
        Mat4 m;
        for (int i = 0; i < 16; i++) m.m[i] = j_flt(j_at(mat_arr, i), (i % 5 == 0) ? 1.0f : 0.0f);
        *out_t = v3(m.m[12], m.m[13], m.m[14]);
        float sx = v3_len(v3(m.m[0], m.m[1], m.m[2]));
        float sy = v3_len(v3(m.m[4], m.m[5], m.m[6]));
        float sz = v3_len(v3(m.m[8], m.m[9], m.m[10]));
        *out_s = v3(sx > 1e-6f ? sx : 1.0f, sy > 1e-6f ? sy : 1.0f, sz > 1e-6f ? sz : 1.0f);
        *out_r = q_from_mat4(m);
        return;
    }

    const JsonVal *t_arr = j_get(node, "translation");
    if (t_arr && t_arr->count >= 3) {
        *out_t = v3(j_flt(j_at(t_arr, 0), 0), j_flt(j_at(t_arr, 1), 0), j_flt(j_at(t_arr, 2), 0));
    }
    const JsonVal *r_arr = j_get(node, "rotation");
    if (r_arr && r_arr->count >= 4) {
        out_r->x = j_flt(j_at(r_arr, 0), 0);
        out_r->y = j_flt(j_at(r_arr, 1), 0);
        out_r->z = j_flt(j_at(r_arr, 2), 0);
        out_r->w = j_flt(j_at(r_arr, 3), 1);
        *out_r = q_norm(*out_r);
    }
    const JsonVal *s_arr = j_get(node, "scale");
    if (s_arr && s_arr->count >= 3) {
        *out_s = v3(j_flt(j_at(s_arr, 0), 1), j_flt(j_at(s_arr, 1), 1), j_flt(j_at(s_arr, 2), 1));
    }
}

static void glb_load_skin(const JsonVal *root, const uint8_t *bin, size_t bin_len, Mesh *m,
                          int joint_nodes_out[MAX_BONES]) {
    const JsonVal *skins = j_get(root, "skins");
    const JsonVal *skin = j_at(skins, 0);
    if (!skin) return;
    const JsonVal *joints = j_get(skin, "joints");
    const JsonVal *nodes = j_get(root, "nodes");
    if (!joints || joints->type != J_ARR || joints->count <= 0 || !nodes) return;

    Skeleton *sk = (Skeleton *)calloc(1, sizeof(Skeleton));
    if (!sk) return;
    int bcnt = (joints->count > MAX_BONES) ? MAX_BONES : joints->count;
    sk->count = bcnt;

    for (int i = 0; i < bcnt; i++) {
        joint_nodes_out[i] = j_int(j_at(joints, i), -1);
        const JsonVal *jnode = j_at(nodes, joint_nodes_out[i]);
        Bone *b = &sk->bones[i];
        b->parent = -1;
        const JsonVal *nm = j_get(jnode, "name");
        if (nm && nm->type == J_STR && nm->str && nm->str[0]) {
            snprintf(b->name, sizeof(b->name), "%s", nm->str);
        } else {
            snprintf(b->name, sizeof(b->name), "Bone_%02d", i);
        }
        glb_decompose_trs(jnode, &b->rest_pos, &b->rest_rot, &b->rest_scale);
        b->inv_bind = m4_identity();
    }

    /* Resolve parent bone indices from glTF node children */
    for (int p = 0; p < bcnt; p++) {
        const JsonVal *pnode = j_at(nodes, joint_nodes_out[p]);
        const JsonVal *ch = j_get(pnode, "children");
        if (!ch || ch->type != J_ARR) continue;
        for (int k = 0; k < ch->count; k++) {
            int cnode = j_int(j_at(ch, k), -1);
            for (int c = 0; c < bcnt; c++) {
                if (joint_nodes_out[c] == cnode && c != p) {
                    sk->bones[c].parent = p;
                }
            }
        }
    }

    /* Bake any non-joint ancestor transform (e.g., Blender Armature node) into root bones */
    for (int i = 0; i < bcnt; i++) {
        if (sk->bones[i].parent >= 0) continue;
        int target_node = joint_nodes_out[i];
        /* Find parent node in glTF hierarchy */
        Mat4 anc = m4_identity();
        int cur = target_node;
        for (int hop = 0; hop < 16; hop++) {
            int found_parent = -1;
            for (int ni = 0; ni < nodes->count && found_parent < 0; ni++) {
                const JsonVal *ch = j_get(j_at(nodes, ni), "children");
                if (!ch || ch->type != J_ARR) continue;
                for (int k = 0; k < ch->count; k++) {
                    if (j_int(j_at(ch, k), -1) == cur) {
                        found_parent = ni;
                        break;
                    }
                }
            }
            if (found_parent < 0) break;
            anc = m4_mul(glb_node_local_mat(j_at(nodes, found_parent)), anc);
            cur = found_parent;
        }
        Mat4 rlocal = m4_mul(m4_translate(sk->bones[i].rest_pos),
                             m4_mul(q_to_mat4(sk->bones[i].rest_rot),
                                    m4_scale(sk->bones[i].rest_scale)));
        Mat4 combined = m4_mul(anc, rlocal);
        sk->bones[i].rest_pos = v3(combined.m[12], combined.m[13], combined.m[14]);
        float sx = v3_len(v3(combined.m[0], combined.m[1], combined.m[2]));
        float sy = v3_len(v3(combined.m[4], combined.m[5], combined.m[6]));
        float sz = v3_len(v3(combined.m[8], combined.m[9], combined.m[10]));
        sk->bones[i].rest_scale = v3(sx > 1e-6f ? sx : 1.0f, sy > 1e-6f ? sy : 1.0f, sz > 1e-6f ? sz : 1.0f);
        sk->bones[i].rest_rot = q_from_mat4(combined);
    }

    int ibm_acc = j_int(j_get(skin, "inverseBindMatrices"), -1);
    int ibm_cnt = 0, ibm_comp = 0, ibm_stride = 0;
    const uint8_t *ibm_ptr = NULL;
    if (ibm_acc >= 0) {
        ibm_ptr = glb_accessor_ptr(root, ibm_acc, bin, bin_len,
                                   &ibm_cnt, &ibm_comp, &ibm_stride, 64);
    }

    if (ibm_ptr && ibm_comp == 5126 && ibm_cnt >= bcnt) {
        for (int i = 0; i < bcnt; i++) {
            memcpy(sk->bones[i].inv_bind.m, ibm_ptr + (size_t)i * (size_t)ibm_stride, 64);
        }
    } else {
        Mat4 bw[MAX_BONES];
        bool done[MAX_BONES] = {false};
        for (int pass = 0; pass < bcnt; pass++) {
            for (int i = 0; i < bcnt; i++) {
                if (done[i]) continue;
                int p = sk->bones[i].parent;
                if (p >= 0 && p < bcnt && !done[p]) continue;
                Mat4 loc = m4_mul(m4_translate(sk->bones[i].rest_pos),
                                  m4_mul(q_to_mat4(sk->bones[i].rest_rot),
                                         m4_scale(sk->bones[i].rest_scale)));
                bw[i] = (p >= 0 && p < bcnt) ? m4_mul(bw[p], loc) : loc;
                m4_inverse(bw[i], &sk->bones[i].inv_bind);
                done[i] = true;
            }
        }
    }

    m->skel = sk;
}

static void glb_append_mesh(const JsonVal *root, int mesh_idx, Mat4 world_mat,
                            const char *filepath, const uint8_t *bin, size_t bin_len,
                            unsigned int *img_cache, int *cache_loaded,
                            Mesh *m, int *tri_cap) {
    const JsonVal *meshes = j_get(root, "meshes");
    const JsonVal *gmesh = j_at(meshes, mesh_idx);
    if (!gmesh) return;
    const JsonVal *prims = j_get(gmesh, "primitives");
    if (!prims || prims->type != J_ARR) return;

    Mat4 inv_w, norm_mat = world_mat;
    if (m4_inverse(world_mat, &inv_w)) {
        /* Normal matrix = transpose(inverse(world_mat)) upper 3x3 */
        for (int r = 0; r < 3; r++) {
            for (int c = 0; c < 3; c++) {
                norm_mat.m[c * 4 + r] = inv_w.m[r * 4 + c];
            }
        }
    }

    for (int p = 0; p < prims->count; p++) {
        const JsonVal *prim = j_at(prims, p);
        int mode = j_int(j_get(prim, "mode"), 4);
        if (mode != 4 && mode != 5 && mode != 6) continue;

        unsigned int prim_tex = 0;
        float prim_col[3] = {1.0f, 1.0f, 1.0f};
        bool prim_has_col = false;
        int mat_idx = j_int(j_get(prim, "material"), -1);
        if (mat_idx >= 0) {
            glb_load_material(root, mat_idx, filepath, bin, bin_len, img_cache, cache_loaded,
                              &prim_tex, prim_col, &prim_has_col);
        }
        int tri_start = m->tri_count;

        const JsonVal *attrs = j_get(prim, "attributes");
        int pos_acc = j_int(j_get(attrs, "POSITION"), -1);
        if (pos_acc < 0) continue;

        int v_cnt = 0, p_comp = 0, p_stride = 0;
        const uint8_t *p_ptr = glb_accessor_ptr(root, pos_acc, bin, bin_len,
                                                &v_cnt, &p_comp, &p_stride, 12);
        if (!p_ptr || p_comp != 5126) continue; /* FLOAT */

        int n_acc = j_int(j_get(attrs, "NORMAL"), -1);
        int n_cnt = 0, n_comp = 0, n_stride = 0;
        const uint8_t *n_ptr = NULL;
        if (n_acc >= 0) {
            n_ptr = glb_accessor_ptr(root, n_acc, bin, bin_len,
                                     &n_cnt, &n_comp, &n_stride, 12);
            if (n_comp != 5126 || n_cnt != v_cnt) n_ptr = NULL;
        }

        int uv_acc = j_int(j_get(attrs, "TEXCOORD_0"), -1);
        int uv_cnt = 0, uv_comp = 0, uv_stride = 0;
        const uint8_t *uv_ptr = NULL;
        if (uv_acc >= 0) {
            const JsonVal *uacc = j_at(j_get(root, "accessors"), uv_acc);
            int ucomp = j_int(j_get(uacc, "componentType"), 5126);
            int uesz = (ucomp == 5126) ? 8 : (ucomp == 5123 ? 4 : 2);
            uv_ptr = glb_accessor_ptr(root, uv_acc, bin, bin_len,
                                      &uv_cnt, &uv_comp, &uv_stride, uesz);
            if (uv_cnt != v_cnt) uv_ptr = NULL;
        }

        int j_acc = j_int(j_get(attrs, "JOINTS_0"), -1);
        int j_cnt = 0, j_comp = 0, j_stride = 0;
        const uint8_t *j_ptr = NULL;
        if (j_acc >= 0 && m->skel) {
            const JsonVal *jacc = j_at(j_get(root, "accessors"), j_acc);
            int jcomp = j_int(j_get(jacc, "componentType"), 5121);
            int jesz = (jcomp == 5123) ? 8 : 4;
            j_ptr = glb_accessor_ptr(root, j_acc, bin, bin_len,
                                     &j_cnt, &j_comp, &j_stride, jesz);
            if (j_cnt != v_cnt) j_ptr = NULL;
        }

        int w_acc = j_int(j_get(attrs, "WEIGHTS_0"), -1);
        int w_cnt = 0, w_comp = 0, w_stride = 0;
        const uint8_t *w_ptr = NULL;
        if (w_acc >= 0 && m->skel) {
            const JsonVal *wacc = j_at(j_get(root, "accessors"), w_acc);
            int wcomp = j_int(j_get(wacc, "componentType"), 5126);
            int wesz = (wcomp == 5126) ? 16 : (wcomp == 5123 ? 8 : 4);
            w_ptr = glb_accessor_ptr(root, w_acc, bin, bin_len,
                                     &w_cnt, &w_comp, &w_stride, wesz);
            if (w_cnt != v_cnt) w_ptr = NULL;
        }

        int i_acc = j_int(j_get(prim, "indices"), -1);
        int idx_cnt = v_cnt;
        int i_comp = 0, i_stride = 0;
        const uint8_t *i_ptr = NULL;
        if (i_acc >= 0) {
            const JsonVal *acc_obj = j_at(j_get(root, "accessors"), i_acc);
            int comp = j_int(j_get(acc_obj, "componentType"), 0);
            int esz = (comp == 5125) ? 4 : (comp == 5123 ? 2 : 1);
            i_ptr = glb_accessor_ptr(root, i_acc, bin, bin_len,
                                     &idx_cnt, &i_comp, &i_stride, esz);
            if (!i_ptr) continue;
        }

        int step = (mode == 4) ? 3 : 1;
        int limit = idx_cnt - 2;
        for (int k = 0; k < limit; k += step) {
            int raw[3];
            if (mode == 4) {
                raw[0] = k; raw[1] = k + 1; raw[2] = k + 2;
            } else if (mode == 5) {
                if (k & 1) { raw[0] = k + 1; raw[1] = k; raw[2] = k + 2; }
                else       { raw[0] = k; raw[1] = k + 1; raw[2] = k + 2; }
            } else {
                raw[0] = 0; raw[1] = k + 1; raw[2] = k + 2;
            }

            Vec3 v[3], n[3];
            Vec2 uv[3] = {{0,0}, {0,0}, {0,0}};
            SkinVert sv[3];
            memset(sv, 0, sizeof(sv));
            bool valid = true;
            for (int c = 0; c < 3; c++) {
                uint32_t vi = (uint32_t)raw[c];
                if (i_ptr) {
                    const uint8_t *ip = i_ptr + (size_t)raw[c] * (size_t)i_stride;
                    if (i_comp == 5125) memcpy(&vi, ip, 4);
                    else if (i_comp == 5123) { uint16_t u16; memcpy(&u16, ip, 2); vi = u16; }
                    else vi = *ip;
                }
                if ((int)vi >= v_cnt) { valid = false; break; }
                float pf[3];
                memcpy(pf, p_ptr + (size_t)vi * (size_t)p_stride, 12);
                v[c] = m4_mul_point(world_mat, v3(pf[0], pf[1], pf[2]));
                if (n_ptr) {
                    float nf[3];
                    memcpy(nf, n_ptr + (size_t)vi * (size_t)n_stride, 12);
                    n[c] = v3_norm(m4_mul_dir(norm_mat, v3(nf[0], nf[1], nf[2])));
                }
                if (uv_ptr) {
                    const uint8_t *up = uv_ptr + (size_t)vi * (size_t)uv_stride;
                    if (uv_comp == 5126) {
                        float uf[2]; memcpy(uf, up, 8);
                        uv[c].x = uf[0]; uv[c].y = uf[1];
                    } else if (uv_comp == 5123) {
                        uint16_t u16[2]; memcpy(u16, up, 4);
                        uv[c].x = (float)u16[0] / 65535.0f;
                        uv[c].y = (float)u16[1] / 65535.0f;
                    } else if (uv_comp == 5121) {
                        uv[c].x = (float)up[0] / 255.0f;
                        uv[c].y = (float)up[1] / 255.0f;
                    }
                }
                if (j_ptr && w_ptr) {
                    const uint8_t *jp = j_ptr + (size_t)vi * (size_t)j_stride;
                    const uint8_t *wp = w_ptr + (size_t)vi * (size_t)w_stride;
                    if (j_comp == 5123) memcpy(sv[c].j, jp, 8);
                    else { for (int q = 0; q < 4; q++) sv[c].j[q] = jp[q]; }

                    if (w_comp == 5126) memcpy(sv[c].w, wp, 16);
                    else if (w_comp == 5123) {
                        uint16_t u16[4]; memcpy(u16, wp, 8);
                        for (int q = 0; q < 4; q++) sv[c].w[q] = (float)u16[q] / 65535.0f;
                    } else {
                        for (int q = 0; q < 4; q++) sv[c].w[q] = (float)wp[q] / 255.0f;
                    }
                }
            }
            if (!valid) continue;

            if (!n_ptr) {
                Vec3 fn = v3_norm(v3_cross(v3_sub(v[1], v[0]), v3_sub(v[2], v[0])));
                n[0] = n[1] = n[2] = fn;
            }
            if (m->tri_count >= *tri_cap) {
                *tri_cap = (*tri_cap == 0) ? 256 : (*tri_cap * 2);
                m->tris = (MeshTri *)realloc(m->tris, (size_t)(*tri_cap) * sizeof(MeshTri));
            }
            int ti_idx = m->tri_count++;
            MeshTri *t = &m->tris[ti_idx];
            t->v[0] = v[0]; t->v[1] = v[1]; t->v[2] = v[2];
            t->n[0] = n[0]; t->n[1] = n[1]; t->n[2] = n[2];
            t->uv[0] = uv[0]; t->uv[1] = uv[1]; t->uv[2] = uv[2];

            if (m->skel && j_ptr && w_ptr) {
                int v_need = m->tri_count * 3;
                if (v_need > m->skin_vert_cap) {
                    m->skin_vert_cap = v_need * 2;
                    m->skin_verts = (SkinVert *)realloc(m->skin_verts, (size_t)m->skin_vert_cap * sizeof(SkinVert));
                }
                for (int c = 0; c < 3; c++) m->skin_verts[ti_idx * 3 + c] = sv[c];
            }
        }
        int added = m->tri_count - tri_start;
        if (added > 0) {
            mesh_add_submesh(m, tri_start, added, prim_tex, prim_has_col ? prim_col : NULL);
        }
    }
}

static void glb_traverse_node(const JsonVal *root, int node_idx, Mat4 parent_mat,
                              const char *filepath, const uint8_t *bin, size_t bin_len,
                              unsigned int *img_cache, int *cache_loaded,
                              Mesh *m, int *tri_cap, int depth) {
    if (depth > 32) return;
    const JsonVal *node = j_at(j_get(root, "nodes"), node_idx);
    if (!node) return;
    Mat4 world = m4_mul(parent_mat, glb_node_local_mat(node));

    int mesh_idx = j_int(j_get(node, "mesh"), -1);
    if (mesh_idx >= 0) {
        int skin_idx = j_int(j_get(node, "skin"), -1);
        Mat4 mw = (skin_idx >= 0) ? m4_identity() : world;
        glb_append_mesh(root, mesh_idx, mw, filepath, bin, bin_len,
                        img_cache, cache_loaded, m, tri_cap);
    }

    const JsonVal *children = j_get(node, "children");
    if (children && children->type == J_ARR) {
        for (int i = 0; i < children->count; i++) {
            int cidx = j_int(j_at(children, i), -1);
            if (cidx >= 0) {
                glb_traverse_node(root, cidx, world, filepath, bin, bin_len,
                                  img_cache, cache_loaded, m, tri_cap, depth + 1);
            }
        }
    }
}

static float glb_read_norm_comp(const uint8_t *p, int comp_type) {
    if (comp_type == 5126) {
        float v = 0.0f; memcpy(&v, p, 4); return v;
    } else if (comp_type == 5120) {
        int8_t v = (int8_t)p[0]; float r = (float)v / 127.0f; return (r < -1.0f) ? -1.0f : r;
    } else if (comp_type == 5121) {
        return (float)p[0] / 255.0f;
    } else if (comp_type == 5122) {
        int16_t v = 0; memcpy(&v, p, 2); float r = (float)v / 32767.0f; return (r < -1.0f) ? -1.0f : r;
    } else if (comp_type == 5123) {
        uint16_t v = 0; memcpy(&v, p, 2); return (float)v / 65535.0f;
    }
    return 0.0f;
}

static size_t glb_comp_size(int comp_type) {
    if (comp_type == 5126 || comp_type == 5124 || comp_type == 5125) return 4;
    if (comp_type == 5122 || comp_type == 5123) return 2;
    return 1;
}

static bool glb_extract_animations(const JsonVal *root, const uint8_t *bin, size_t bin_len,
                                   const char *src_path, AnimLibrary *out_lib) {
    if (!root || !bin || !out_lib) return false;
    const JsonVal *anims = j_get(root, "animations");
    const JsonVal *nodes = j_get(root, "nodes");
    if (!anims || anims->type != J_ARR || anims->count <= 0 || !nodes) return false;

    int added = 0;
    for (int ai = 0; ai < anims->count; ai++) {
        const JsonVal *anim = j_at(anims, ai);
        const JsonVal *samplers = j_get(anim, "samplers");
        const JsonVal *channels = j_get(anim, "channels");
        if (!samplers || samplers->type != J_ARR || !channels || channels->type != J_ARR) continue;

        char cname[48];
        const JsonVal *nm = j_get(anim, "name");
        if (nm && nm->type == J_STR && nm->str && nm->str[0]) {
            snprintf(cname, sizeof(cname), "%.47s", nm->str);
        } else {
            snprintf(cname, sizeof(cname), "Anim_%02d", out_lib->count + 1);
        }

        AnimClip *clip = anim_lib_add_empty(out_lib, cname, src_path);
        if (!clip) continue;
        added++;

        for (int ci = 0; ci < channels->count; ci++) {
            const JsonVal *ch = j_at(channels, ci);
            int sidx = j_int(j_get(ch, "sampler"), -1);
            const JsonVal *tgt = j_get(ch, "target");
            int nidx = j_int(j_get(tgt, "node"), -1);
            const JsonVal *pathv = j_get(tgt, "path");
            if (sidx < 0 || nidx < 0 || !pathv || pathv->type != J_STR || !pathv->str) continue;

            const JsonVal *samp = j_at(samplers, sidx);
            const JsonVal *jnode = j_at(nodes, nidx);
            if (!samp || !jnode) continue;

            int in_acc = j_int(j_get(samp, "input"), -1);
            int out_acc = j_int(j_get(samp, "output"), -1);
            const JsonVal *interp = j_get(samp, "interpolation");
            bool is_cubic = (interp && interp->type == J_STR && interp->str &&
                             strcmp(interp->str, "CUBICSPLINE") == 0);

            int t_cnt = 0, t_comp = 0, t_stride = 0;
            const uint8_t *t_ptr = glb_accessor_ptr(root, in_acc, bin, bin_len, &t_cnt, &t_comp, &t_stride, 4);
            if (!t_ptr || t_comp != 5126 || t_cnt <= 0) continue;

            const JsonVal *jnm = j_get(jnode, "name");
            char bname[48];
            if (jnm && jnm->type == J_STR && jnm->str && jnm->str[0]) {
                snprintf(bname, sizeof(bname), "%.47s", jnm->str);
            } else {
                snprintf(bname, sizeof(bname), "Bone_%02d", nidx);
            }
            AnimTrack *tr = anim_clip_get_or_add_track(clip, bname);
            if (!tr) continue;
            if (!tr->has_src_rest) {
                glb_decompose_trs(jnode, &tr->src_rest_pos, &tr->src_rest_rot, &tr->src_rest_scale);
                tr->has_src_rest = true;
            }

            if (strcmp(pathv->str, "translation") == 0) {
                int v_cnt = 0, v_comp = 0, v_stride = 0;
                const uint8_t *v_ptr = glb_accessor_ptr(root, out_acc, bin, bin_len, &v_cnt, &v_comp, &v_stride, 12);
                if (!v_ptr || v_comp != 5126 || v_cnt <= 0) continue;
                int step = is_cubic ? 3 : 1;
                int off = is_cubic ? 1 : 0;
                int kcnt = (v_cnt >= t_cnt * step) ? t_cnt : (v_cnt / step);
                if (kcnt <= 0) continue;
                free(tr->pos_times); free(tr->pos_vals);
                tr->pos_times = (float *)malloc((size_t)kcnt * sizeof(float));
                tr->pos_vals = (Vec3 *)malloc((size_t)kcnt * sizeof(Vec3));
                tr->pos_count = kcnt;
                for (int k = 0; k < kcnt; k++) {
                    memcpy(&tr->pos_times[k], t_ptr + (size_t)k * (size_t)t_stride, 4);
                    const float *fp = (const float *)(v_ptr + (size_t)(k * step + off) * (size_t)v_stride);
                    tr->pos_vals[k] = v3(fp[0], fp[1], fp[2]);
                }
            } else if (strcmp(pathv->str, "rotation") == 0) {
                int v_cnt = 0, v_comp = 0, v_stride = 0;
                const uint8_t *v_ptr = glb_accessor_ptr(root, out_acc, bin, bin_len, &v_cnt, &v_comp, &v_stride, 4);
                if (!v_ptr || v_cnt <= 0) continue;
                size_t csz = glb_comp_size(v_comp);
                if ((size_t)v_stride < csz * 4u) v_stride = (int)(csz * 4u);
                int step = is_cubic ? 3 : 1;
                int off = is_cubic ? 1 : 0;
                int kcnt = (v_cnt >= t_cnt * step) ? t_cnt : (v_cnt / step);
                if (kcnt <= 0) continue;
                free(tr->rot_times); free(tr->rot_vals);
                tr->rot_times = (float *)malloc((size_t)kcnt * sizeof(float));
                tr->rot_vals = (Quat *)malloc((size_t)kcnt * sizeof(Quat));
                tr->rot_count = kcnt;
                for (int k = 0; k < kcnt; k++) {
                    memcpy(&tr->rot_times[k], t_ptr + (size_t)k * (size_t)t_stride, 4);
                    const uint8_t *qp = v_ptr + (size_t)(k * step + off) * (size_t)v_stride;
                    Quat q = {
                        glb_read_norm_comp(qp + 0 * csz, v_comp),
                        glb_read_norm_comp(qp + 1 * csz, v_comp),
                        glb_read_norm_comp(qp + 2 * csz, v_comp),
                        glb_read_norm_comp(qp + 3 * csz, v_comp)
                    };
                    tr->rot_vals[k] = q_norm(q);
                }
            }
        }
        anim_clip_finalize(clip);
    }
    return added > 0;
}

bool model_load_glb_animations(const char *filepath, AnimLibrary *out_lib) {
    FILE *fp = fopen(filepath, "rb");
    if (!fp) return false;
    fseek(fp, 0, SEEK_END);
    long fsize = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    if (fsize < 20) { fclose(fp); return false; }

    uint8_t *file_buf = (uint8_t *)malloc((size_t)fsize);
    if (!file_buf) { fclose(fp); return false; }
    if (fread(file_buf, 1, (size_t)fsize, fp) != (size_t)fsize) {
        free(file_buf); fclose(fp); return false;
    }
    fclose(fp);

    uint32_t magic = 0, version = 0;
    memcpy(&magic, file_buf, 4);
    memcpy(&version, file_buf + 4, 4);
    if (magic != 0x46546C67u || version != 2) {
        free(file_buf);
        return false;
    }

    const char *json_ptr = NULL; size_t json_len = 0;
    const uint8_t *bin_ptr = NULL; size_t bin_len = 0;
    size_t pos = 12;
    while (pos + 8 <= (size_t)fsize) {
        uint32_t clen = 0, ctype = 0;
        memcpy(&clen, file_buf + pos, 4);
        memcpy(&ctype, file_buf + pos + 4, 4);
        pos += 8;
        if (pos + clen > (size_t)fsize) break;
        if (ctype == 0x4E4F534Au && !json_ptr) { json_ptr = (const char *)(file_buf + pos); json_len = clen; }
        else if (ctype == 0x004E4942u && !bin_ptr) { bin_ptr = file_buf + pos; bin_len = clen; }
        pos += clen;
    }

    if (!json_ptr || !bin_ptr || json_len == 0) {
        free(file_buf);
        return false;
    }
    char *json_str = (char *)malloc(json_len + 1);
    memcpy(json_str, json_ptr, json_len);
    json_str[json_len] = '\0';

    JsonVal root;
    const char *jcur = json_str;
    bool parsed = j_parse_val(&jcur, &root, 0);
    free(json_str);
    bool ok = false;
    if (parsed && root.type == J_OBJ) {
        ok = glb_extract_animations(&root, bin_ptr, bin_len, filepath, out_lib);
    }
    json_free(&root);
    free(file_buf);
    return ok;
}

bool model_load_glb(const char *filepath, Mesh *m) {
    FILE *fp = fopen(filepath, "rb");
    if (!fp) return false;

    fseek(fp, 0, SEEK_END);
    long fsize = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    if (fsize < 20) { fclose(fp); return false; }

    uint8_t *file_buf = (uint8_t *)malloc((size_t)fsize);
    if (!file_buf) { fclose(fp); return false; }
    if (fread(file_buf, 1, (size_t)fsize, fp) != (size_t)fsize) {
        free(file_buf); fclose(fp); return false;
    }
    fclose(fp);

    uint32_t magic = 0, version = 0;
    memcpy(&magic, file_buf, 4);
    memcpy(&version, file_buf + 4, 4);
    if (magic != 0x46546C67u || version != 2) {
        free(file_buf);
        return false;
    }

    const char *json_ptr = NULL;
    size_t json_len = 0;
    const uint8_t *bin_ptr = NULL;
    size_t bin_len = 0;

    size_t pos = 12;
    while (pos + 8 <= (size_t)fsize) {
        uint32_t clen = 0, ctype = 0;
        memcpy(&clen, file_buf + pos, 4);
        memcpy(&ctype, file_buf + pos + 4, 4);
        pos += 8;
        if (pos + clen > (size_t)fsize) break;
        if (ctype == 0x4E4F534Au && !json_ptr) { /* "JSON" */
            json_ptr = (const char *)(file_buf + pos);
            json_len = clen;
        } else if (ctype == 0x004E4942u && !bin_ptr) { /* "BIN\0" */
            bin_ptr = file_buf + pos;
            bin_len = clen;
        }
        pos += clen;
    }

    if (!json_ptr || !bin_ptr || json_len == 0) {
        free(file_buf);
        return false;
    }

    char *json_str = (char *)malloc(json_len + 1);
    memcpy(json_str, json_ptr, json_len);
    json_str[json_len] = '\0';

    JsonVal root;
    const char *jcur = json_str;
    bool parsed = j_parse_val(&jcur, &root, 0);
    free(json_str);
    if (!parsed || root.type != J_OBJ) {
        json_free(&root);
        free(file_buf);
        return false;
    }

    int tri_cap = 0;
    unsigned int img_cache[GLB_MAX_CACHE_IMGS] = {0};
    int cache_loaded[GLB_MAX_CACHE_IMGS] = {0};
    int joint_nodes[MAX_BONES];
    for (int i = 0; i < MAX_BONES; i++) joint_nodes[i] = -1;
    glb_load_skin(&root, bin_ptr, bin_len, m, joint_nodes);

    const JsonVal *scenes = j_get(&root, "scenes");
    const JsonVal *nodes  = j_get(&root, "nodes");
    int def_scene = j_int(j_get(&root, "scene"), 0);
    const JsonVal *sc = j_at(scenes, def_scene);

    if (sc && nodes) {
        const JsonVal *snodes = j_get(sc, "nodes");
        if (snodes && snodes->type == J_ARR) {
            for (int i = 0; i < snodes->count; i++) {
                int nidx = j_int(j_at(snodes, i), -1);
                if (nidx >= 0) {
                    glb_traverse_node(&root, nidx, m4_identity(), filepath, bin_ptr, bin_len,
                                      img_cache, cache_loaded, m, &tri_cap, 0);
                }
            }
        }
    }

    /* Fallback if no scenes/nodes referenced meshes */
    if (m->tri_count == 0) {
        const JsonVal *meshes = j_get(&root, "meshes");
        if (meshes && meshes->type == J_ARR) {
            for (int i = 0; i < meshes->count; i++) {
                glb_append_mesh(&root, i, m4_identity(), filepath, bin_ptr, bin_len,
                                img_cache, cache_loaded, m, &tri_cap);
            }
        }
    }

    /* Fallback if texture wasn't linked via material index */
    if (m->tri_count > 0 && m->tex_id == 0) {
        const JsonVal *imgs = j_get(&root, "images");
        if (imgs && imgs->type == J_ARR && imgs->count > 0) {
            unsigned int tid = glb_load_image_cached(&root, 0, filepath, bin_ptr, bin_len,
                                                     img_cache, cache_loaded);
            if (tid) {
                m->tex_id = tid;
                for (int i = 0; i < m->submesh_count; i++) {
                    if (m->submeshes[i].tex_id == 0) m->submeshes[i].tex_id = tid;
                }
            }
        }
    }

    if (m->tri_count > 0) {
        glb_extract_animations(&root, bin_ptr, bin_len, NULL, &m->anims);
    }

    json_free(&root);
    free(file_buf);
    return m->tri_count > 0;
}

/* =========================================================================
 * 3. FBX Importer (Binary FBX with Zlib + ASCII FBX)
 * ========================================================================= */

static void append_tri_to_mesh(Mesh *m, int *tri_cap, Vec3 a, Vec3 b, Vec3 c,
                               Vec3 na, Vec3 nb, Vec3 nc,
                               Vec2 ua, Vec2 ub, Vec2 uc) {
    if (m->tri_count >= *tri_cap) {
        *tri_cap = (*tri_cap == 0) ? 256 : (*tri_cap * 2);
        m->tris = (MeshTri *)realloc(m->tris, (size_t)(*tri_cap) * sizeof(MeshTri));
    }
    MeshTri *t = &m->tris[m->tri_count++];
    t->v[0] = a; t->v[1] = b; t->v[2] = c;
    t->n[0] = na; t->n[1] = nb; t->n[2] = nc;
    t->uv[0] = ua; t->uv[1] = ub; t->uv[2] = uc;
}

static bool fbx_read_array_f64(const uint8_t **p, const uint8_t *end, char type_code,
                               double **out_vals, uint32_t *out_cnt) {
    if (*p + 12 > end) return false;
    uint32_t arr_len = 0, enc = 0, comp_len = 0;
    memcpy(&arr_len, *p, 4);
    memcpy(&enc, *p + 4, 4);
    memcpy(&comp_len, *p + 8, 4);
    *p += 12;

    size_t elem_sz = (type_code == 'd') ? 8 : 4;
    size_t raw_bytes = (size_t)arr_len * elem_sz;
    if (arr_len == 0 || *p + comp_len > end) return false;

    const uint8_t *src = *p;
    *p += comp_len;

    uint8_t *raw = (uint8_t *)malloc(raw_bytes);
    if (!raw) return false;

    if (enc == 0) {
        if (comp_len < raw_bytes) { free(raw); return false; }
        memcpy(raw, src, raw_bytes);
    } else if (enc == 1) {
        if (!zlib_decompress(src, comp_len, raw, raw_bytes)) {
            free(raw);
            return false;
        }
    } else {
        free(raw);
        return false;
    }

    double *res = (double *)malloc((size_t)arr_len * sizeof(double));
    if (!res) { free(raw); return false; }
    if (type_code == 'd') {
        memcpy(res, raw, raw_bytes);
    } else {
        const float *fsrc = (const float *)raw;
        for (uint32_t i = 0; i < arr_len; i++) res[i] = (double)fsrc[i];
    }
    free(raw);
    *out_vals = res;
    *out_cnt = arr_len;
    return true;
}

static bool fbx_read_array_i32(const uint8_t **p, const uint8_t *end,
                               int32_t **out_vals, uint32_t *out_cnt) {
    if (*p + 12 > end) return false;
    uint32_t arr_len = 0, enc = 0, comp_len = 0;
    memcpy(&arr_len, *p, 4);
    memcpy(&enc, *p + 4, 4);
    memcpy(&comp_len, *p + 8, 4);
    *p += 12;

    size_t raw_bytes = (size_t)arr_len * 4u;
    if (arr_len == 0 || *p + comp_len > end) return false;

    const uint8_t *src = *p;
    *p += comp_len;

    int32_t *raw = (int32_t *)malloc(raw_bytes);
    if (!raw) return false;
    if (enc == 0) {
        if (comp_len < raw_bytes) { free(raw); return false; }
        memcpy(raw, src, raw_bytes);
    } else if (enc == 1) {
        if (!zlib_decompress(src, comp_len, (uint8_t *)raw, raw_bytes)) {
            free(raw);
            return false;
        }
    } else {
        free(raw);
        return false;
    }

    *out_vals = raw;
    *out_cnt = arr_len;
    return true;
}

static bool fbx_read_array_i64(const uint8_t **p, const uint8_t *end,
                               int64_t **out_vals, uint32_t *out_cnt) {
    if (*p + 12 > end) return false;
    uint32_t arr_len = 0, enc = 0, comp_len = 0;
    memcpy(&arr_len, *p, 4);
    memcpy(&enc, *p + 4, 4);
    memcpy(&comp_len, *p + 8, 4);
    *p += 12;

    size_t raw_bytes = (size_t)arr_len * 8u;
    if (arr_len == 0 || *p + comp_len > end) return false;

    const uint8_t *src = *p;
    *p += comp_len;

    int64_t *raw = (int64_t *)malloc(raw_bytes);
    if (!raw) return false;
    if (enc == 0) {
        if (comp_len < raw_bytes) { free(raw); return false; }
        memcpy(raw, src, raw_bytes);
    } else if (enc == 1) {
        if (!zlib_decompress(src, comp_len, (uint8_t *)raw, raw_bytes)) {
            free(raw);
            return false;
        }
    } else {
        free(raw);
        return false;
    }

    *out_vals = raw;
    *out_cnt = arr_len;
    return true;
}

static bool fbx_skip_prop(const uint8_t **p, const uint8_t *end, char t) {
    switch (t) {
        case 'Y': if (*p + 2 > end) return false; *p += 2; return true;
        case 'C': if (*p + 1 > end) return false; *p += 1; return true;
        case 'I': if (*p + 4 > end) return false; *p += 4; return true;
        case 'F': if (*p + 4 > end) return false; *p += 4; return true;
        case 'D': if (*p + 8 > end) return false; *p += 8; return true;
        case 'L': if (*p + 8 > end) return false; *p += 8; return true;
        case 'S':
        case 'R': {
            if (*p + 4 > end) return false;
            uint32_t len = 0; memcpy(&len, *p, 4); *p += 4;
            if (*p + len > end) return false;
            *p += len;
            return true;
        }
        case 'f': case 'd': case 'l': case 'i': case 'b': {
            if (*p + 12 > end) return false;
            uint32_t alen = 0, enc = 0, clen = 0;
            memcpy(&alen, *p, 4); memcpy(&enc, *p + 4, 4); memcpy(&clen, *p + 8, 4);
            *p += 12;
            size_t esz = (t == 'd' || t == 'l') ? 8 : (t == 'b' ? 1 : 4);
            size_t adv = (enc == 0) ? ((size_t)alen * esz) : (size_t)clen;
            if (*p + adv > end) return false;
            *p += adv;
            return true;
        }
        default: return false;
    }
}

typedef struct {
    double *verts;
    uint32_t verts_cnt;
    int32_t *poly_idx;
    uint32_t poly_cnt;
    double *uvs;
    uint32_t uvs_cnt;
    int32_t *uv_idx;
    uint32_t uv_idx_cnt;
    bool uv_by_vert;
} FbxGeomData;

static bool fbx_read_node_header(const uint8_t *buf, size_t fsize, size_t *pos, uint32_t version,
                                 uint64_t *end_off, uint64_t *num_props, uint64_t *prop_len,
                                 char *name_out, int name_cap) {
    size_t hdr_sz = (version >= 7500) ? 25 : 13;
    if (*pos + hdr_sz > fsize) return false;

    if (version >= 7500) {
        memcpy(end_off,  buf + *pos + 0, 8);
        memcpy(num_props, buf + *pos + 8, 8);
        memcpy(prop_len, buf + *pos + 16, 8);
        uint8_t nlen = buf[*pos + 24];
        *pos += 25;
        if (*end_off == 0) return false; /* null sentinel */
        if (*pos + nlen > fsize) return false;
        int cp = (nlen < name_cap - 1) ? nlen : (name_cap - 1);
        memcpy(name_out, buf + *pos, (size_t)cp);
        name_out[cp] = '\0';
        *pos += nlen;
    } else {
        uint32_t e32 = 0, np32 = 0, pl32 = 0;
        memcpy(&e32,  buf + *pos + 0, 4);
        memcpy(&np32, buf + *pos + 4, 4);
        memcpy(&pl32, buf + *pos + 8, 4);
        uint8_t nlen = buf[*pos + 12];
        *pos += 13;
        *end_off = e32; *num_props = np32; *prop_len = pl32;
        if (*end_off == 0) return false;
        if (*pos + nlen > fsize) return false;
        int cp = (nlen < name_cap - 1) ? nlen : (name_cap - 1);
        memcpy(name_out, buf + *pos, (size_t)cp);
        name_out[cp] = '\0';
        *pos += nlen;
    }
    return true;
}

static Vec2 fbx_get_uv(const FbxGeomData *g, int vert_i, int poly_vert_i) {
    Vec2 z = {0.0f, 0.0f};
    if (!g->uvs || g->uvs_cnt < 2) return z;
    int uv_total = (int)(g->uvs_cnt / 2);
    int src_i = g->uv_by_vert ? vert_i : poly_vert_i;
    int ui = src_i;
    if (g->uv_idx && g->uv_idx_cnt > 0) {
        if (src_i < 0 || (uint32_t)src_i >= g->uv_idx_cnt) return z;
        ui = g->uv_idx[src_i];
    }
    if (ui < 0 || ui >= uv_total) return z;
    Vec2 uv = {(float)g->uvs[ui * 2 + 0], 1.0f - (float)g->uvs[ui * 2 + 1]};
    return uv;
}

static void fbx_triangulate_geom(const FbxGeomData *g, Mesh *m, int *tri_cap) {
    if (!g->verts || !g->poly_idx || g->verts_cnt < 9 || g->poly_cnt < 3) return;
    int v_total = (int)(g->verts_cnt / 3);
    int poly[64];
    int pvi[64];
    int pcnt = 0;

    for (uint32_t i = 0; i < g->poly_cnt; i++) {
        int32_t raw = g->poly_idx[i];
        bool is_end = (raw < 0);
        int vi = is_end ? (int)(~raw) : (int)raw;
        if (vi >= 0 && vi < v_total && pcnt < 64) {
            poly[pcnt] = vi;
            pvi[pcnt] = (int)i;
            pcnt++;
        }
        if (is_end) {
            for (int k = 1; k + 1 < pcnt; k++) {
                int i0 = poly[0], i1 = poly[k], i2 = poly[k + 1];
                Vec3 a = v3((float)g->verts[i0*3+0], (float)g->verts[i0*3+1], (float)g->verts[i0*3+2]);
                Vec3 b = v3((float)g->verts[i1*3+0], (float)g->verts[i1*3+1], (float)g->verts[i1*3+2]);
                Vec3 c = v3((float)g->verts[i2*3+0], (float)g->verts[i2*3+1], (float)g->verts[i2*3+2]);
                Vec3 n = v3_norm(v3_cross(v3_sub(b, a), v3_sub(c, a)));
                Vec2 ua = fbx_get_uv(g, i0, pvi[0]);
                Vec2 ub = fbx_get_uv(g, i1, pvi[k]);
                Vec2 uc = fbx_get_uv(g, i2, pvi[k + 1]);
                append_tri_to_mesh(m, tri_cap, a, b, c, n, n, n, ua, ub, uc);
            }
            pcnt = 0;
        }
    }
}

static bool fbx_read_string_prop(const uint8_t **p, const uint8_t *end, char *out, int cap) {
    if (*p + 5 > end) return false;
    char t = (char)(*(*p)++);
    if (t != 'S') return false;
    uint32_t slen = 0; memcpy(&slen, *p, 4); *p += 4;
    if (*p + slen > end) return false;
    int cp = ((int)slen < cap - 1) ? (int)slen : (cap - 1);
    memcpy(out, *p, (size_t)cp);
    out[cp] = '\0';
    *p += slen;
    return true;
}

static bool fbx_read_i64_prop(const uint8_t **p, const uint8_t *end, int64_t *out) {
    if (*p + 9 > end) return false;
    char t = (char)(*(*p)++);
    if (t == 'L') {
        memcpy(out, *p, 8);
        *p += 8;
        return true;
    } else if (t == 'I') {
        int32_t v = 0;
        memcpy(&v, *p, 4);
        *p += 4;
        *out = (int64_t)v;
        return true;
    }
    return false;
}

typedef struct {
    int64_t id;
    int tri_start;
    int tri_count;
} FbxGeomRec;

typedef struct {
    int64_t id;
    char name[48];
    bool is_bone;
    Vec3 lcl_pos;
    Vec3 lcl_rot;
    Vec3 pre_rot;
    Vec3 post_rot;
    Vec3 lcl_scale;
    Vec3 geom_pos;
    Vec3 geom_rot;
    Vec3 geom_scale;
    int bone_idx;
} FbxModelRec;

typedef struct {
    int64_t id;
    int32_t *indexes;
    uint32_t idx_cnt;
    double *weights;
    uint32_t w_cnt;
    Mat4 transform;
    bool has_trans;
    Mat4 transform_link;
    bool has_tlink;
    int64_t bone_model_id;
    int64_t skin_id;
} FbxClusterRec;

typedef struct {
    int64_t id;
    int64_t geom_id;
} FbxSkinRec;

typedef struct {
    int64_t id;
    unsigned int tex_id;
    char name[64];
} FbxTexRec;

typedef struct {
    int64_t id;
    unsigned int diffuse_tex_id;
    unsigned int fallback_tex_id;
} FbxMatRec;

typedef struct {
    int64_t src_id;
    int64_t dst_id;
    char prop_name[64];
} FbxConnRec;

typedef struct {
    int64_t id;
    char name[48];
} FbxAnimStackRec;

typedef struct {
    int64_t id;
    int64_t stack_id;
} FbxAnimLayerRec;

typedef struct {
    int64_t id;
    int64_t layer_id;
    int64_t model_id;
    char prop_name[32]; /* "Lcl Translation", "Lcl Rotation", "Lcl Scaling" */
    double def_val[3];
    int curve_idx[3];   /* x=0, y=1, z=2 */
} FbxAnimCurveNodeRec;

typedef struct {
    int64_t id;
    int key_count;
    float *times;
    float *vals;
} FbxAnimCurveRec;

#define FBX_MAX_RECS 256

typedef struct {
    FbxGeomRec    geoms[FBX_MAX_RECS];    int geom_cnt;
    FbxModelRec   models[FBX_MAX_RECS];   int model_cnt;
    FbxClusterRec clusters[FBX_MAX_RECS]; int cluster_cnt;
    FbxSkinRec    skins[64];              int skin_cnt;
    FbxTexRec     videos[FBX_MAX_RECS];   int video_cnt;
    FbxTexRec     texs[FBX_MAX_RECS];     int tex_cnt;
    FbxMatRec     mats[FBX_MAX_RECS];     int mat_cnt;
    FbxConnRec   *conns;                  int conn_cnt; int conn_cap;

    FbxAnimStackRec stacks[32];           int stack_cnt;
    FbxAnimLayerRec layers[64];           int layer_cnt;
    FbxAnimCurveNodeRec *cnodes;          int cnode_cnt; int cnode_cap;
    FbxAnimCurveRec     *curves;          int curve_cnt; int curve_cap;
    int active_cnode;
    int active_curve;

    /* Per-emitted-triangle-vertex original FBX vertex index */
    int *tri_orig_vi;
    int tri_orig_cap;
} FbxSceneCtx;

static void fbx_add_conn(FbxSceneCtx *ctx, int64_t sid, int64_t did, const char *propn) {
    if (ctx->conn_cnt >= ctx->conn_cap) {
        int ncap = (ctx->conn_cap == 0) ? 1024 : ctx->conn_cap * 2;
        FbxConnRec *nc = (FbxConnRec *)realloc(ctx->conns, (size_t)ncap * sizeof(FbxConnRec));
        if (!nc) return;
        ctx->conns = nc;
        ctx->conn_cap = ncap;
    }
    FbxConnRec *cr = &ctx->conns[ctx->conn_cnt++];
    cr->src_id = sid;
    cr->dst_id = did;
    snprintf(cr->prop_name, sizeof(cr->prop_name), "%s", propn ? propn : "");
}

static void fbx_ctx_free_allocs(FbxSceneCtx *ctx) {
    if (!ctx) return;
    for (int cl = 0; cl < ctx->cluster_cnt; cl++) {
        free(ctx->clusters[cl].indexes);
        free(ctx->clusters[cl].weights);
    }
    for (int i = 0; i < ctx->curve_cnt; i++) {
        free(ctx->curves[i].times);
        free(ctx->curves[i].vals);
    }
    free(ctx->curves);
    free(ctx->cnodes);
    free(ctx->conns);
    free(ctx->tri_orig_vi);
    free(ctx);
}

static bool str_contains_ci(const char *hay, const char *needle) {
    size_t nl = strlen(needle);
    if (nl == 0) return true;
    for (const char *p = hay; *p; p++) {
        size_t i = 0;
        while (i < nl && p[i] && tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i])) i++;
        if (i == nl) return true;
    }
    return false;
}

static bool fbx_is_diffuse_prop(const char *prop) {
    if (!prop || !prop[0]) return false;
    if (str_contains_ci(prop, "normal") || str_contains_ci(prop, "bump") ||
        str_contains_ci(prop, "rough") || str_contains_ci(prop, "metal") ||
        str_contains_ci(prop, "emissive") || str_contains_ci(prop, "gloss") ||
        str_contains_ci(prop, "occlusion") || str_contains_ci(prop, "opacity") ||
        str_contains_ci(prop, "alpha") || str_contains_ci(prop, "specular")) {
        return false;
    }
    return str_contains_ci(prop, "diffuse") || str_contains_ci(prop, "basecolor") ||
           str_contains_ci(prop, "base_color") || str_contains_ci(prop, "albedo");
}

static bool fbx_read_f64_prop(const uint8_t **p, const uint8_t *end, double *out) {
    if (*p >= end) return false;
    char t = (char)(*(*p)++);
    if (t == 'D' && *p + 8 <= end) {
        memcpy(out, *p, 8); *p += 8; return true;
    } else if (t == 'F' && *p + 4 <= end) {
        float f = 0; memcpy(&f, *p, 4); *p += 4; *out = (double)f; return true;
    }
    return false;
}

static void fbx_triangulate_geom_ctx(const FbxGeomData *g, Mesh *m, int *tri_cap, FbxSceneCtx *ctx) {
    if (!g->verts || !g->poly_idx || g->verts_cnt < 9 || g->poly_cnt < 3) return;
    int v_total = (int)(g->verts_cnt / 3);
    int poly[64];
    int pvi[64];
    int pcnt = 0;

    for (uint32_t i = 0; i < g->poly_cnt; i++) {
        int32_t raw = g->poly_idx[i];
        bool is_end = (raw < 0);
        int vi = is_end ? (int)(~raw) : (int)raw;
        if (vi >= 0 && vi < v_total && pcnt < 64) {
            poly[pcnt] = vi;
            pvi[pcnt] = (int)i;
            pcnt++;
        }
        if (is_end) {
            for (int k = 1; k + 1 < pcnt; k++) {
                int i0 = poly[0], i1 = poly[k], i2 = poly[k + 1];
                Vec3 a = v3((float)g->verts[i0*3+0], (float)g->verts[i0*3+1], (float)g->verts[i0*3+2]);
                Vec3 b = v3((float)g->verts[i1*3+0], (float)g->verts[i1*3+1], (float)g->verts[i1*3+2]);
                Vec3 c = v3((float)g->verts[i2*3+0], (float)g->verts[i2*3+1], (float)g->verts[i2*3+2]);
                Vec3 n = v3_norm(v3_cross(v3_sub(b, a), v3_sub(c, a)));
                Vec2 ua = fbx_get_uv(g, i0, pvi[0]);
                Vec2 ub = fbx_get_uv(g, i1, pvi[k]);
                Vec2 uc = fbx_get_uv(g, i2, pvi[k + 1]);
                int ti_idx = m->tri_count;
                append_tri_to_mesh(m, tri_cap, a, b, c, n, n, n, ua, ub, uc);
                if (ctx) {
                    int need = m->tri_count * 3;
                    if (need > ctx->tri_orig_cap) {
                        ctx->tri_orig_cap = (ctx->tri_orig_cap == 0) ? 1024 : ctx->tri_orig_cap * 2;
                        if (ctx->tri_orig_cap < need) ctx->tri_orig_cap = need;
                        ctx->tri_orig_vi = (int *)realloc(ctx->tri_orig_vi, (size_t)ctx->tri_orig_cap * sizeof(int));
                    }
                    ctx->tri_orig_vi[ti_idx * 3 + 0] = i0;
                    ctx->tri_orig_vi[ti_idx * 3 + 1] = i1;
                    ctx->tri_orig_vi[ti_idx * 3 + 2] = i2;
                }
            }
            pcnt = 0;
        }
    }
}

static void fbx_parse_children(const uint8_t *buf, size_t fsize, size_t start, size_t end,
                               uint32_t version, FbxGeomData *cur_geom, const char *filepath,
                               bool in_uv_layer, int tex_kind, int cur_rec_idx,
                               int cur_model_idx, int cur_cluster_idx,
                               FbxSceneCtx *ctx, Mesh *m, int *tri_cap, int depth) {
    if (depth > 16) return;
    size_t pos = start;
    while (pos < end) {
        uint64_t end_off = 0, num_props = 0, prop_len = 0;
        char name[128];
        if (!fbx_read_node_header(buf, fsize, &pos, version, &end_off, &num_props, &prop_len, name, sizeof(name))) {
            break;
        }
        if (end_off > end || pos + prop_len > end_off) break;

        const uint8_t *p = buf + pos;
        const uint8_t *pend = p + prop_len;
        size_t children_start = pos + (size_t)prop_len;

        if (strcmp(name, "Geometry") == 0 && m && tri_cap) {
            int64_t gid = 0;
            if (num_props >= 1) fbx_read_i64_prop(&p, pend, &gid);
            FbxGeomData g;
            memset(&g, 0, sizeof(g));
            int tstart = m->tri_count;
            fbx_parse_children(buf, fsize, children_start, (size_t)end_off, version,
                               &g, filepath, false, 0, -1, -1, -1, ctx, m, tri_cap, depth + 1);
            fbx_triangulate_geom_ctx(&g, m, tri_cap, ctx);
            int tcnt = m->tri_count - tstart;
            if (tcnt > 0 && ctx->geom_cnt < FBX_MAX_RECS) {
                ctx->geoms[ctx->geom_cnt].id = gid;
                ctx->geoms[ctx->geom_cnt].tri_start = tstart;
                ctx->geoms[ctx->geom_cnt].tri_count = tcnt;
                ctx->geom_cnt++;
            }
            free(g.verts);
            free(g.poly_idx);
            free(g.uvs);
            free(g.uv_idx);
        } else if (cur_geom && strcmp(name, "LayerElementUV") == 0) {
            fbx_parse_children(buf, fsize, children_start, (size_t)end_off, version,
                               cur_geom, filepath, true, 0, -1, -1, -1, ctx, m, tri_cap, depth + 1);
        } else if (cur_geom && in_uv_layer && strcmp(name, "MappingInformationType") == 0) {
            char map_str[64] = {0};
            if (fbx_read_string_prop(&p, pend, map_str, sizeof(map_str))) {
                if (strstr(map_str, "ByVertice") || strstr(map_str, "ByVertex")) {
                    cur_geom->uv_by_vert = true;
                }
            }
        } else if (cur_geom && in_uv_layer && strcmp(name, "UV") == 0 && num_props >= 1 && p < pend && !cur_geom->uvs) {
            char t = (char)(*p++);
            if (t == 'd' || t == 'f') {
                fbx_read_array_f64(&p, pend, t, &cur_geom->uvs, &cur_geom->uvs_cnt);
            }
        } else if (cur_geom && in_uv_layer && strcmp(name, "UVIndex") == 0 && num_props >= 1 && p < pend && !cur_geom->uv_idx) {
            char t = (char)(*p++);
            if (t == 'i') {
                fbx_read_array_i32(&p, pend, &cur_geom->uv_idx, &cur_geom->uv_idx_cnt);
            }
        } else if (cur_geom && strcmp(name, "Vertices") == 0 && num_props >= 1 && p < pend) {
            char t = (char)(*p++);
            if (t == 'd' || t == 'f') {
                free(cur_geom->verts); cur_geom->verts = NULL;
                fbx_read_array_f64(&p, pend, t, &cur_geom->verts, &cur_geom->verts_cnt);
            }
        } else if (cur_geom && strcmp(name, "PolygonVertexIndex") == 0 && num_props >= 1 && p < pend) {
            char t = (char)(*p++);
            if (t == 'i') {
                free(cur_geom->poly_idx); cur_geom->poly_idx = NULL;
                fbx_read_array_i32(&p, pend, &cur_geom->poly_idx, &cur_geom->poly_cnt);
            }
        } else if (strcmp(name, "Model") == 0) {
            int64_t mid = 0;
            char mname[96] = {0}, mtype[32] = {0};
            if (num_props >= 1) fbx_read_i64_prop(&p, pend, &mid);
            if (num_props >= 2) fbx_read_string_prop(&p, pend, mname, sizeof(mname));
            if (num_props >= 3) fbx_read_string_prop(&p, pend, mtype, sizeof(mtype));
            if (ctx->model_cnt < FBX_MAX_RECS) {
                int ridx = ctx->model_cnt++;
                FbxModelRec *mr = &ctx->models[ridx];
                memset(mr, 0, sizeof(*mr));
                mr->id = mid;
                mr->lcl_scale = v3(1, 1, 1);
                mr->geom_scale = v3(1, 1, 1);
                mr->bone_idx = -1;
                mr->is_bone = (strcmp(mtype, "LimbNode") == 0 || strcmp(mtype, "Null") == 0 || strcmp(mtype, "Root") == 0);
                const char *short_n = mname;
                if (strncmp(short_n, "Model::", 7) == 0) short_n += 7;
                char *sep = strchr(mname, '\0'); (void)sep;
                snprintf(mr->name, sizeof(mr->name), "%.47s", short_n[0] ? short_n : "Bone");
                fbx_parse_children(buf, fsize, children_start, (size_t)end_off, version,
                                   NULL, filepath, false, 0, -1, ridx, -1, ctx, m, tri_cap, depth + 1);
            }
        } else if ((cur_model_idx >= 0 || ctx->active_cnode >= 0) && strcmp(name, "Properties70") == 0) {
            fbx_parse_children(buf, fsize, children_start, (size_t)end_off, version,
                               NULL, filepath, false, 0, -1, cur_model_idx, -1, ctx, m, tri_cap, depth + 1);
        } else if ((cur_model_idx >= 0 || ctx->active_cnode >= 0) && strcmp(name, "P") == 0 && num_props >= 5) {
            char pname[64] = {0}, pt1[32] = {0}, pt2[32] = {0}, pflag[32] = {0};
            if (fbx_read_string_prop(&p, pend, pname, sizeof(pname)) &&
                fbx_read_string_prop(&p, pend, pt1, sizeof(pt1)) &&
                fbx_read_string_prop(&p, pend, pt2, sizeof(pt2)) &&
                fbx_read_string_prop(&p, pend, pflag, sizeof(pflag))) {
                double dx = 0, dy = 0, dz = 0;
                if (cur_model_idx >= 0 && num_props >= 7 &&
                    fbx_read_f64_prop(&p, pend, &dx) &&
                    fbx_read_f64_prop(&p, pend, &dy) &&
                    fbx_read_f64_prop(&p, pend, &dz)) {
                    FbxModelRec *mr = &ctx->models[cur_model_idx];
                    if (strcmp(pname, "Lcl Translation") == 0) mr->lcl_pos = v3((float)dx, (float)dy, (float)dz);
                    else if (strcmp(pname, "Lcl Rotation") == 0) mr->lcl_rot = v3((float)dx, (float)dy, (float)dz);
                    else if (strcmp(pname, "PreRotation") == 0) mr->pre_rot = v3((float)dx, (float)dy, (float)dz);
                    else if (strcmp(pname, "PostRotation") == 0) mr->post_rot = v3((float)dx, (float)dy, (float)dz);
                    else if (strcmp(pname, "Lcl Scaling") == 0) mr->lcl_scale = v3((float)dx, (float)dy, (float)dz);
                    else if (strcmp(pname, "GeometricTranslation") == 0) mr->geom_pos = v3((float)dx, (float)dy, (float)dz);
                    else if (strcmp(pname, "GeometricRotation") == 0) mr->geom_rot = v3((float)dx, (float)dy, (float)dz);
                    else if (strcmp(pname, "GeometricScaling") == 0) mr->geom_scale = v3((float)dx, (float)dy, (float)dz);
                } else if (ctx->active_cnode >= 0 && fbx_read_f64_prop(&p, pend, &dx)) {
                    FbxAnimCurveNodeRec *cn = &ctx->cnodes[ctx->active_cnode];
                    if (strcmp(pname, "d|X") == 0) cn->def_val[0] = dx;
                    else if (strcmp(pname, "d|Y") == 0) cn->def_val[1] = dx;
                    else if (strcmp(pname, "d|Z") == 0) cn->def_val[2] = dx;
                }
            }
        } else if (strcmp(name, "AnimationStack") == 0) {
            int64_t aid = 0; char aname[96] = {0};
            if (num_props >= 1) fbx_read_i64_prop(&p, pend, &aid);
            if (num_props >= 2) fbx_read_string_prop(&p, pend, aname, sizeof(aname));
            if (ctx->stack_cnt < 32) {
                FbxAnimStackRec *st = &ctx->stacks[ctx->stack_cnt++];
                st->id = aid;
                const char *sn = aname;
                if (strncmp(sn, "AnimStack::", 11) == 0) sn += 11;
                snprintf(st->name, sizeof(st->name), "%.47s", sn[0] ? sn : "Anim");
            }
        } else if (strcmp(name, "AnimationLayer") == 0) {
            int64_t lid = 0;
            if (num_props >= 1) fbx_read_i64_prop(&p, pend, &lid);
            if (ctx->layer_cnt < 64) {
                ctx->layers[ctx->layer_cnt].id = lid;
                ctx->layers[ctx->layer_cnt].stack_id = 0;
                ctx->layer_cnt++;
            }
        } else if (strcmp(name, "AnimationCurveNode") == 0) {
            int64_t nid = 0; char cname[96] = {0};
            if (num_props >= 1) fbx_read_i64_prop(&p, pend, &nid);
            if (num_props >= 2) fbx_read_string_prop(&p, pend, cname, sizeof(cname));
            if (ctx->cnode_cnt >= ctx->cnode_cap) {
                int ncap = (ctx->cnode_cap == 0) ? 128 : ctx->cnode_cap * 2;
                FbxAnimCurveNodeRec *na = (FbxAnimCurveNodeRec *)realloc(ctx->cnodes, (size_t)ncap * sizeof(FbxAnimCurveNodeRec));
                if (na) { ctx->cnodes = na; ctx->cnode_cap = ncap; }
            }
            if (ctx->cnode_cnt < ctx->cnode_cap) {
                int idx = ctx->cnode_cnt++;
                memset(&ctx->cnodes[idx], 0, sizeof(FbxAnimCurveNodeRec));
                ctx->cnodes[idx].id = nid;
                ctx->cnodes[idx].curve_idx[0] = ctx->cnodes[idx].curve_idx[1] = ctx->cnodes[idx].curve_idx[2] = -1;
                int prev = ctx->active_cnode;
                ctx->active_cnode = idx;
                fbx_parse_children(buf, fsize, children_start, (size_t)end_off, version,
                                   NULL, filepath, false, 0, -1, -1, -1, ctx, m, tri_cap, depth + 1);
                ctx->active_cnode = prev;
            }
        } else if (strcmp(name, "AnimationCurve") == 0) {
            int64_t cid = 0;
            if (num_props >= 1) fbx_read_i64_prop(&p, pend, &cid);
            if (ctx->curve_cnt >= ctx->curve_cap) {
                int ncap = (ctx->curve_cap == 0) ? 256 : ctx->curve_cap * 2;
                FbxAnimCurveRec *na = (FbxAnimCurveRec *)realloc(ctx->curves, (size_t)ncap * sizeof(FbxAnimCurveRec));
                if (na) { ctx->curves = na; ctx->curve_cap = ncap; }
            }
            if (ctx->curve_cnt < ctx->curve_cap) {
                int idx = ctx->curve_cnt++;
                memset(&ctx->curves[idx], 0, sizeof(FbxAnimCurveRec));
                ctx->curves[idx].id = cid;
                int prev = ctx->active_curve;
                ctx->active_curve = idx;
                fbx_parse_children(buf, fsize, children_start, (size_t)end_off, version,
                                   NULL, filepath, false, 0, -1, -1, -1, ctx, m, tri_cap, depth + 1);
                ctx->active_curve = prev;
            }
        } else if (ctx->active_curve >= 0 && strcmp(name, "KeyTime") == 0 && num_props >= 1 && p < pend) {
            char t = (char)(*p++);
            int64_t *kt = NULL; uint32_t kcnt = 0;
            if (t == 'l' && fbx_read_array_i64(&p, pend, &kt, &kcnt) && kcnt > 0) {
                FbxAnimCurveRec *cv = &ctx->curves[ctx->active_curve];
                free(cv->times);
                cv->times = (float *)malloc((size_t)kcnt * sizeof(float));
                for (uint32_t k = 0; k < kcnt; k++) {
                    cv->times[k] = (float)((double)kt[k] / 46186158000.0);
                }
                if (cv->vals && cv->key_count > 0 && (int)kcnt < cv->key_count) cv->key_count = (int)kcnt;
                else if (!cv->vals) cv->key_count = (int)kcnt;
                free(kt);
            }
        } else if (ctx->active_curve >= 0 && (strcmp(name, "KeyValueFloat") == 0 || strcmp(name, "KeyValue") == 0) &&
                   num_props >= 1 && p < pend) {
            char t = (char)(*p++);
            double *kv = NULL; uint32_t vcnt = 0;
            if ((t == 'f' || t == 'd') && fbx_read_array_f64(&p, pend, t, &kv, &vcnt) && vcnt > 0) {
                FbxAnimCurveRec *cv = &ctx->curves[ctx->active_curve];
                free(cv->vals);
                cv->vals = (float *)malloc((size_t)vcnt * sizeof(float));
                for (uint32_t k = 0; k < vcnt; k++) cv->vals[k] = (float)kv[k];
                if (cv->times && cv->key_count > 0 && (int)vcnt < cv->key_count) cv->key_count = (int)vcnt;
                else if (!cv->times) cv->key_count = (int)vcnt;
                free(kv);
            }
        } else if (strcmp(name, "Deformer") == 0) {
            int64_t did = 0;
            char dname[64] = {0}, dtype[32] = {0};
            if (num_props >= 1) fbx_read_i64_prop(&p, pend, &did);
            if (num_props >= 2) fbx_read_string_prop(&p, pend, dname, sizeof(dname));
            if (num_props >= 3) fbx_read_string_prop(&p, pend, dtype, sizeof(dtype));
            if (strcmp(dtype, "Skin") == 0 && ctx->skin_cnt < 64) {
                ctx->skins[ctx->skin_cnt++].id = did;
            } else if (strcmp(dtype, "Cluster") == 0 && ctx->cluster_cnt < FBX_MAX_RECS) {
                int cidx = ctx->cluster_cnt++;
                memset(&ctx->clusters[cidx], 0, sizeof(FbxClusterRec));
                ctx->clusters[cidx].id = did;
                ctx->clusters[cidx].transform = m4_identity();
                ctx->clusters[cidx].transform_link = m4_identity();
                fbx_parse_children(buf, fsize, children_start, (size_t)end_off, version,
                                   NULL, filepath, false, 0, -1, -1, cidx, ctx, m, tri_cap, depth + 1);
            }
        } else if (cur_cluster_idx >= 0 && strcmp(name, "Indexes") == 0 && num_props >= 1 && p < pend) {
            char t = (char)(*p++);
            if (t == 'i') {
                fbx_read_array_i32(&p, pend, &ctx->clusters[cur_cluster_idx].indexes,
                                   &ctx->clusters[cur_cluster_idx].idx_cnt);
            }
        } else if (cur_cluster_idx >= 0 && strcmp(name, "Weights") == 0 && num_props >= 1 && p < pend) {
            char t = (char)(*p++);
            if (t == 'd' || t == 'f') {
                fbx_read_array_f64(&p, pend, t, &ctx->clusters[cur_cluster_idx].weights,
                                   &ctx->clusters[cur_cluster_idx].w_cnt);
            }
        } else if (cur_cluster_idx >= 0 &&
                   (strcmp(name, "Transform") == 0 || strcmp(name, "TransformLink") == 0) &&
                   num_props >= 1 && p < pend) {
            char t = (char)(*p++);
            double *mvals = NULL; uint32_t mcnt = 0;
            if ((t == 'd' || t == 'f') && fbx_read_array_f64(&p, pend, t, &mvals, &mcnt) && mcnt >= 16) {
                bool is_link = (name[9] == 'L');
                Mat4 *dst_m = is_link ? &ctx->clusters[cur_cluster_idx].transform_link
                                      : &ctx->clusters[cur_cluster_idx].transform;
                for (int k = 0; k < 16; k++) dst_m->m[k] = (float)mvals[k];
                if (is_link) ctx->clusters[cur_cluster_idx].has_tlink = true;
                else         ctx->clusters[cur_cluster_idx].has_trans = true;
            }
            free(mvals);
        } else if (strcmp(name, "Video") == 0 && m) {
            int64_t vid = 0;
            if (num_props >= 1) fbx_read_i64_prop(&p, pend, &vid);
            if (ctx->video_cnt < FBX_MAX_RECS) {
                int ridx = ctx->video_cnt++;
                memset(&ctx->videos[ridx], 0, sizeof(FbxTexRec));
                ctx->videos[ridx].id = vid;
                fbx_parse_children(buf, fsize, children_start, (size_t)end_off, version,
                                   NULL, filepath, false, 1, ridx, -1, -1, ctx, m, tri_cap, depth + 1);
            }
        } else if (strcmp(name, "Texture") == 0 && m) {
            int64_t tid_id = 0;
            char tname[64] = {0};
            if (num_props >= 1) fbx_read_i64_prop(&p, pend, &tid_id);
            if (num_props >= 2) fbx_read_string_prop(&p, pend, tname, sizeof(tname));
            if (ctx->tex_cnt < FBX_MAX_RECS) {
                int ridx = ctx->tex_cnt++;
                memset(&ctx->texs[ridx], 0, sizeof(FbxTexRec));
                ctx->texs[ridx].id = tid_id;
                snprintf(ctx->texs[ridx].name, sizeof(ctx->texs[ridx].name), "%s", tname);
                fbx_parse_children(buf, fsize, children_start, (size_t)end_off, version,
                                   NULL, filepath, false, 2, ridx, -1, -1, ctx, m, tri_cap, depth + 1);
            }
        } else if (strcmp(name, "Material") == 0 && m) {
            int64_t mid = 0;
            if (num_props >= 1) fbx_read_i64_prop(&p, pend, &mid);
            if (ctx->mat_cnt < FBX_MAX_RECS) {
                int ridx = ctx->mat_cnt++;
                memset(&ctx->mats[ridx], 0, sizeof(FbxMatRec));
                ctx->mats[ridx].id = mid;
            }
        } else if (tex_kind == 1 && cur_rec_idx >= 0 && ctx->videos[cur_rec_idx].tex_id == 0 &&
                   strcmp(name, "Content") == 0 && num_props >= 1 && p + 5 <= pend) {
            char t = (char)(*p++);
            if (t == 'R') {
                uint32_t rlen = 0; memcpy(&rlen, p, 4); p += 4;
                if (rlen > 0 && p + rlen <= pend) {
                    ctx->videos[cur_rec_idx].tex_id = tex_load_from_memory(p, rlen);
                }
            }
        } else if (tex_kind > 0 && cur_rec_idx >= 0 &&
                   (strcmp(name, "RelativeFilename") == 0 || strcmp(name, "RelativeFileName") == 0 ||
                    strcmp(name, "Filename") == 0 || strcmp(name, "FileName") == 0)) {
            FbxTexRec *rec = (tex_kind == 1) ? &ctx->videos[cur_rec_idx] : &ctx->texs[cur_rec_idx];
            if (rec->tex_id == 0) {
                char tref[512] = {0};
                if (fbx_read_string_prop(&p, pend, tref, sizeof(tref))) {
                    rec->tex_id = tex_load_relative(filepath, tref);
                }
            }
        } else if (strcmp(name, "Objects") == 0 || strcmp(name, "Connections") == 0) {
            fbx_parse_children(buf, fsize, children_start, (size_t)end_off, version,
                               NULL, filepath, false, 0, -1, -1, -1, ctx, m, tri_cap, depth + 1);
        } else if (strcmp(name, "C") == 0 && num_props >= 3) {
            char ctype[16] = {0}, propn[64] = {0};
            int64_t sid = 0, did = 0;
            if (fbx_read_string_prop(&p, pend, ctype, sizeof(ctype)) &&
                fbx_read_i64_prop(&p, pend, &sid) &&
                fbx_read_i64_prop(&p, pend, &did)) {
                if (num_props >= 4) fbx_read_string_prop(&p, pend, propn, sizeof(propn));
                fbx_add_conn(ctx, sid, did, propn);
            }
        } else {
            (void)fbx_skip_prop;
        }

        pos = (size_t)end_off;
    }
}

static Quat fbx_model_rot_quat(const FbxModelRec *mr) {
    Quat qpre  = q_from_euler_deg(mr->pre_rot);
    Quat qlcl  = q_from_euler_deg(mr->lcl_rot);
    Quat qpost = q_from_euler_deg(mr->post_rot);
    return q_norm(q_mul(qpre, q_mul(qlcl, q_conj(qpost))));
}

static Mat4 fbx_model_world_mat(const FbxSceneCtx *ctx, int64_t model_id, bool include_geom) {
    Mat4 chain[16];
    int depth = 0;
    int64_t cur = model_id;
    while (cur != 0 && depth < 16) {
        int m_idx = -1;
        for (int i = 0; i < ctx->model_cnt; i++) {
            if (ctx->models[i].id == cur) { m_idx = i; break; }
        }
        if (m_idx < 0) break;
        const FbxModelRec *mr = &ctx->models[m_idx];
        Mat4 loc = m4_mul(m4_translate(mr->lcl_pos),
                          m4_mul(q_to_mat4(fbx_model_rot_quat(mr)), m4_scale(mr->lcl_scale)));
        if (depth == 0 && include_geom) {
            Mat4 g = m4_mul(m4_translate(mr->geom_pos),
                            m4_mul(q_to_mat4(q_from_euler_deg(mr->geom_rot)), m4_scale(mr->geom_scale)));
            loc = m4_mul(loc, g);
        }
        chain[depth++] = loc;
        int64_t par = 0;
        for (int c = 0; c < ctx->conn_cnt; c++) {
            if (ctx->conns[c].src_id == cur) {
                for (int j = 0; j < ctx->model_cnt; j++) {
                    if (ctx->models[j].id == ctx->conns[c].dst_id) {
                        par = ctx->conns[c].dst_id;
                        break;
                    }
                }
                if (par != 0) break;
            }
        }
        cur = par;
    }
    Mat4 w = m4_identity();
    for (int d = depth - 1; d >= 0; d--) {
        w = m4_mul(w, chain[d]);
    }
    return w;
}

static void fbx_build_skeleton(FbxSceneCtx *ctx, Mesh *m) {
    if (ctx->cluster_cnt == 0 || m->tri_count == 0) return;

    /* Link Cluster -> BoneModel & Cluster -> Skin -> Geometry */
    for (int c = 0; c < ctx->conn_cnt; c++) {
        int64_t src = ctx->conns[c].src_id, dst = ctx->conns[c].dst_id;
        for (int cl = 0; cl < ctx->cluster_cnt; cl++) {
            if (ctx->clusters[cl].id == dst) {
                /* BoneModel -> Cluster */
                for (int md = 0; md < ctx->model_cnt; md++) {
                    if (ctx->models[md].id == src) {
                        ctx->clusters[cl].bone_model_id = src;
                        ctx->models[md].is_bone = true;
                        break;
                    }
                }
            }
            if (ctx->clusters[cl].id == src) {
                /* Cluster -> Skin */
                for (int sk = 0; sk < ctx->skin_cnt; sk++) {
                    if (ctx->skins[sk].id == dst) {
                        ctx->clusters[cl].skin_id = dst;
                        break;
                    }
                }
            }
        }
        for (int sk = 0; sk < ctx->skin_cnt; sk++) {
            if (ctx->skins[sk].id == src) {
                for (int gm = 0; gm < ctx->geom_cnt; gm++) {
                    if (ctx->geoms[gm].id == dst) {
                        ctx->skins[sk].geom_id = dst;
                        break;
                    }
                }
            }
        }
    }

    Skeleton *skel = (Skeleton *)calloc(1, sizeof(Skeleton));
    if (!skel) return;

    for (int md = 0; md < ctx->model_cnt && skel->count < MAX_BONES; md++) {
        if (!ctx->models[md].is_bone) continue;
        int bi = skel->count++;
        ctx->models[md].bone_idx = bi;
        Bone *b = &skel->bones[bi];
        snprintf(b->name, sizeof(b->name), "%s", ctx->models[md].name);
        b->parent = -1;
        b->rest_pos = ctx->models[md].lcl_pos;
        b->rest_rot = fbx_model_rot_quat(&ctx->models[md]);
        b->rest_scale = ctx->models[md].lcl_scale;
        b->inv_bind = m4_identity();
    }

    if (skel->count == 0) { free(skel); return; }

    /* Resolve parent bone hierarchy */
    for (int c = 0; c < ctx->conn_cnt; c++) {
        int child_bi = -1, par_bi = -1;
        for (int md = 0; md < ctx->model_cnt; md++) {
            if (ctx->models[md].id == ctx->conns[c].src_id) child_bi = ctx->models[md].bone_idx;
            if (ctx->models[md].id == ctx->conns[c].dst_id) par_bi = ctx->models[md].bone_idx;
        }
        if (child_bi >= 0 && par_bi >= 0 && child_bi != par_bi) {
            skel->bones[child_bi].parent = par_bi;
        }
    }

    /* Set inv_bind from TransformLink where available, or compute from hierarchy */
    Mat4 bw[MAX_BONES];
    bool done[MAX_BONES] = {false};
    for (int pass = 0; pass < skel->count; pass++) {
        for (int i = 0; i < skel->count; i++) {
            if (done[i]) continue;
            int p = skel->bones[i].parent;
            if (p >= 0 && p < skel->count && !done[p]) continue;
            Mat4 loc = m4_mul(m4_translate(skel->bones[i].rest_pos),
                              m4_mul(q_to_mat4(skel->bones[i].rest_rot),
                                     m4_scale(skel->bones[i].rest_scale)));
            bw[i] = (p >= 0 && p < skel->count) ? m4_mul(bw[p], loc) : loc;
            m4_inverse(bw[i], &skel->bones[i].inv_bind);
            done[i] = true;
        }
    }
    /* Detect whether Cluster.Transform stores Mesh_World (Autodesk SDK) or inv_bind (Tripo/Assimp) */
    bool transform_is_inv_bind = false;
    {
        int first_cl = -1;
        float t_var = 0.0f, tlt_var = 0.0f;
        Mat4 ref_t = m4_identity(), ref_tlt = m4_identity();
        int cmp_cnt = 0;
        for (int cl = 0; cl < ctx->cluster_cnt; cl++) {
            if (!ctx->clusters[cl].has_trans || !ctx->clusters[cl].has_tlink) continue;
            Mat4 tlt = m4_mul(ctx->clusters[cl].transform_link, ctx->clusters[cl].transform);
            if (first_cl < 0) {
                first_cl = cl;
                ref_t = ctx->clusters[cl].transform;
                ref_tlt = tlt;
            } else if (ctx->clusters[cl].skin_id == ctx->clusters[first_cl].skin_id) {
                for (int k = 0; k < 16; k++) {
                    float dt = fabsf(ctx->clusters[cl].transform.m[k] - ref_t.m[k]);
                    float dp = fabsf(tlt.m[k] - ref_tlt.m[k]);
                    if (dt > t_var) t_var = dt;
                    if (dp > tlt_var) tlt_var = dp;
                }
                cmp_cnt++;
            }
        }
        if (cmp_cnt > 0 && t_var > 1e-2f && tlt_var < t_var * 0.1f) {
            transform_is_inv_bind = true;
        }
    }

    for (int cl = 0; cl < ctx->cluster_cnt; cl++) {
        if (!ctx->clusters[cl].has_tlink && !ctx->clusters[cl].has_trans) continue;
        int bi = -1;
        for (int md = 0; md < ctx->model_cnt; md++) {
            if (ctx->models[md].id == ctx->clusters[cl].bone_model_id && ctx->models[md].bone_idx >= 0) {
                bi = ctx->models[md].bone_idx;
                break;
            }
        }
        if (bi < 0) continue;

        if (transform_is_inv_bind && ctx->clusters[cl].has_trans) {
            skel->bones[bi].inv_bind = ctx->clusters[cl].transform;
            continue;
        }

        Mat4 inv_tlink = skel->bones[bi].inv_bind;
        if (ctx->clusters[cl].has_tlink) {
            m4_inverse(ctx->clusters[cl].transform_link, &inv_tlink);
        }
        Mat4 trans = ctx->clusters[cl].transform;
        if (!ctx->clusters[cl].has_trans) {
            int64_t gid = 0, mid = 0;
            for (int sk = 0; sk < ctx->skin_cnt; sk++) {
                if (ctx->skins[sk].id == ctx->clusters[cl].skin_id) { gid = ctx->skins[sk].geom_id; break; }
            }
            for (int c = 0; c < ctx->conn_cnt && gid != 0; c++) {
                if (ctx->conns[c].src_id == gid) { mid = ctx->conns[c].dst_id; break; }
            }
            if (mid != 0) trans = fbx_model_world_mat(ctx, mid, true);
        }
        skel->bones[bi].inv_bind = m4_mul(inv_tlink, trans);
    }

    int total_v = m->tri_count * 3;
    SkinVert *svs = (SkinVert *)calloc((size_t)total_v, sizeof(SkinVert));
    if (!svs) { free(skel); return; }

    /* Assign cluster vertex weights to matching geometry triangles */
    for (int cl = 0; cl < ctx->cluster_cnt; cl++) {
        const FbxClusterRec *clr = &ctx->clusters[cl];
        if (!clr->indexes || !clr->weights) continue;
        int bi = -1;
        for (int md = 0; md < ctx->model_cnt; md++) {
            if (ctx->models[md].id == clr->bone_model_id) { bi = ctx->models[md].bone_idx; break; }
        }
        if (bi < 0) continue;

        int64_t target_gid = 0;
        for (int sk = 0; sk < ctx->skin_cnt; sk++) {
            if (ctx->skins[sk].id == clr->skin_id) { target_gid = ctx->skins[sk].geom_id; break; }
        }

        for (int gm = 0; gm < ctx->geom_cnt; gm++) {
            if (target_gid != 0 && ctx->geoms[gm].id != target_gid) continue;
            int ts = ctx->geoms[gm].tri_start;
            int te = ts + ctx->geoms[gm].tri_count;
            uint32_t pair_cnt = (clr->idx_cnt < clr->w_cnt) ? clr->idx_cnt : clr->w_cnt;

            /* Build quick lookup for this geometry's max original vertex index */
            int max_vi = 0;
            for (int v = ts * 3; v < te * 3; v++) {
                if (ctx->tri_orig_vi[v] > max_vi) max_vi = ctx->tri_orig_vi[v];
            }
            float *v_weight = (float *)calloc((size_t)(max_vi + 1), sizeof(float));
            if (!v_weight) continue;
            for (uint32_t k = 0; k < pair_cnt; k++) {
                int32_t vi = clr->indexes[k];
                if (vi >= 0 && vi <= max_vi) v_weight[vi] = (float)clr->weights[k];
            }
            for (int v = ts * 3; v < te * 3; v++) {
                int ovi = ctx->tri_orig_vi[v];
                float w = (ovi >= 0 && ovi <= max_vi) ? v_weight[ovi] : 0.0f;
                if (w > 1e-4f) {
                    SkinVert *sv = &svs[v];
                    int slot = -1;
                    float min_w = w;
                    for (int s = 0; s < 4; s++) {
                        if (sv->w[s] == 0.0f) { slot = s; break; }
                        if (sv->w[s] < min_w) { min_w = sv->w[s]; slot = s; }
                    }
                    if (slot >= 0) {
                        sv->j[slot] = (uint16_t)bi;
                        sv->w[slot] = w;
                    }
                }
            }
            free(v_weight);
        }
    }

    for (int v = 0; v < total_v; v++) {
        float sum = svs[v].w[0] + svs[v].w[1] + svs[v].w[2] + svs[v].w[3];
        if (sum > 1e-5f) {
            for (int s = 0; s < 4; s++) svs[v].w[s] /= sum;
        }
    }

    m->skel = skel;
    m->skin_verts = svs;
    m->skin_vert_cap = total_v;
}

static float fbx_eval_curve(const FbxAnimCurveRec *cv, float t, float def_v) {
    if (!cv || cv->key_count <= 0 || !cv->times || !cv->vals) return def_v;
    if (cv->key_count == 1 || t <= cv->times[0]) return cv->vals[0];
    if (t >= cv->times[cv->key_count - 1]) return cv->vals[cv->key_count - 1];
    int lo = 0, hi = cv->key_count - 1;
    while (lo + 1 < hi) {
        int mid = (lo + hi) / 2;
        if (cv->times[mid] <= t) lo = mid;
        else hi = mid;
    }
    float span = cv->times[lo + 1] - cv->times[lo];
    float a = (span > 1e-6f) ? ((t - cv->times[lo]) / span) : 0.0f;
    return cv->vals[lo] + (cv->vals[lo + 1] - cv->vals[lo]) * a;
}

static int fbx_cmp_f32(const void *a, const void *b) {
    float fa = *(const float *)a, fb = *(const float *)b;
    return (fa < fb) ? -1 : ((fa > fb) ? 1 : 0);
}

static int fbx_merge_curve_times(const FbxAnimCurveRec *c0, const FbxAnimCurveRec *c1,
                                 const FbxAnimCurveRec *c2, float **out_t) {
    int total = (c0 ? c0->key_count : 0) + (c1 ? c1->key_count : 0) + (c2 ? c2->key_count : 0);
    if (total <= 0) return 0;
    float *tmp = (float *)malloc((size_t)total * sizeof(float));
    if (!tmp) return 0;
    int n = 0;
    const FbxAnimCurveRec *arr[3] = {c0, c1, c2};
    for (int i = 0; i < 3; i++) {
        if (!arr[i] || !arr[i]->times) continue;
        for (int k = 0; k < arr[i]->key_count; k++) tmp[n++] = arr[i]->times[k];
    }
    if (n == 0) { free(tmp); return 0; }
    qsort(tmp, (size_t)n, sizeof(float), fbx_cmp_f32);
    int uniq = 1;
    for (int i = 1; i < n; i++) {
        if (tmp[i] - tmp[uniq - 1] > 1e-4f) tmp[uniq++] = tmp[i];
    }
    *out_t = tmp;
    return uniq;
}

static bool fbx_extract_animations(FbxSceneCtx *ctx, const char *src_path, AnimLibrary *out_lib) {
    if (!ctx || !out_lib || ctx->cnode_cnt == 0 || ctx->curve_cnt == 0) return false;

    /* 1. Link Layer -> Stack, CurveNode -> Layer & Model, Curve -> CurveNode */
    for (int c = 0; c < ctx->conn_cnt; c++) {
        const FbxConnRec *cr = &ctx->conns[c];
        /* Layer -> Stack */
        for (int l = 0; l < ctx->layer_cnt; l++) {
            if (ctx->layers[l].id == cr->src_id) {
                for (int s = 0; s < ctx->stack_cnt; s++) {
                    if (ctx->stacks[s].id == cr->dst_id) {
                        ctx->layers[l].stack_id = cr->dst_id;
                        break;
                    }
                }
            }
        }
        /* CurveNode -> Layer or Model */
        for (int cn = 0; cn < ctx->cnode_cnt; cn++) {
            if (ctx->cnodes[cn].id == cr->src_id) {
                for (int l = 0; l < ctx->layer_cnt; l++) {
                    if (ctx->layers[l].id == cr->dst_id) {
                        ctx->cnodes[cn].layer_id = cr->dst_id;
                        break;
                    }
                }
                for (int md = 0; md < ctx->model_cnt; md++) {
                    if (ctx->models[md].id == cr->dst_id) {
                        ctx->cnodes[cn].model_id = cr->dst_id;
                        snprintf(ctx->cnodes[cn].prop_name, sizeof(ctx->cnodes[cn].prop_name),
                                 "%.31s", cr->prop_name);
                        break;
                    }
                }
            }
            if (ctx->cnodes[cn].id == cr->dst_id) {
                /* Curve -> CurveNode */
                for (int cv = 0; cv < ctx->curve_cnt; cv++) {
                    if (ctx->curves[cv].id == cr->src_id) {
                        if (strcmp(cr->prop_name, "d|X") == 0) ctx->cnodes[cn].curve_idx[0] = cv;
                        else if (strcmp(cr->prop_name, "d|Y") == 0) ctx->cnodes[cn].curve_idx[1] = cv;
                        else if (strcmp(cr->prop_name, "d|Z") == 0) ctx->cnodes[cn].curve_idx[2] = cv;
                        break;
                    }
                }
            }
        }
    }

    int stack_loops = (ctx->stack_cnt > 0) ? ctx->stack_cnt : 1;
    int added = 0;

    for (int si = 0; si < stack_loops; si++) {
        int64_t stack_id = (ctx->stack_cnt > 0) ? ctx->stacks[si].id : 0;
        const char *sname = (ctx->stack_cnt > 0) ? ctx->stacks[si].name : "Anim";
        char cname[48];
        if (src_path && src_path[0] && (_stricmp(sname, "mixamo.com") == 0 || strcmp(sname, "Take 001") == 0)) {
            const char *s1 = strrchr(src_path, '\\');
            const char *s2 = strrchr(src_path, '/');
            const char *base = src_path;
            if (s1 && s1 + 1 > base) base = s1 + 1;
            if (s2 && s2 + 1 > base) base = s2 + 1;
            snprintf(cname, sizeof(cname), "%.47s", base);
            char *dot = strrchr(cname, '.');
            if (dot) *dot = '\0';
        } else {
            snprintf(cname, sizeof(cname), "%.47s", sname);
        }

        AnimClip *clip = anim_lib_add_empty(out_lib, cname, src_path);
        if (!clip) continue;
        int tracks_before = 0;

        for (int cn = 0; cn < ctx->cnode_cnt; cn++) {
            const FbxAnimCurveNodeRec *node = &ctx->cnodes[cn];
            if (node->model_id == 0) continue;

            if (stack_id != 0 && node->layer_id != 0) {
                bool in_stack = false;
                for (int l = 0; l < ctx->layer_cnt; l++) {
                    if (ctx->layers[l].id == node->layer_id && ctx->layers[l].stack_id == stack_id) {
                        in_stack = true;
                        break;
                    }
                }
                if (!in_stack) continue;
            }

            const FbxModelRec *mr = NULL;
            for (int md = 0; md < ctx->model_cnt; md++) {
                if (ctx->models[md].id == node->model_id) { mr = &ctx->models[md]; break; }
            }
            if (!mr) continue;

            const FbxAnimCurveRec *c0 = (node->curve_idx[0] >= 0) ? &ctx->curves[node->curve_idx[0]] : NULL;
            const FbxAnimCurveRec *c1 = (node->curve_idx[1] >= 0) ? &ctx->curves[node->curve_idx[1]] : NULL;
            const FbxAnimCurveRec *c2 = (node->curve_idx[2] >= 0) ? &ctx->curves[node->curve_idx[2]] : NULL;
            float *ts = NULL;
            int kcnt = fbx_merge_curve_times(c0, c1, c2, &ts);
            if (kcnt <= 0 || !ts) continue;

            AnimTrack *tr = anim_clip_get_or_add_track(clip, mr->name);
            if (!tr) { free(ts); continue; }
            if (!tr->has_src_rest) {
                tr->src_rest_pos = mr->lcl_pos;
                Quat qpre = q_from_euler_deg(mr->pre_rot);
                Quat qlcl = q_from_euler_deg(mr->lcl_rot);
                tr->src_rest_rot = q_norm(q_mul(qpre, qlcl));
                tr->src_rest_scale = mr->lcl_scale;
                tr->has_src_rest = true;
            }

            if (strcmp(node->prop_name, "Lcl Translation") == 0) {
                free(tr->pos_times); free(tr->pos_vals);
                tr->pos_times = ts;
                tr->pos_vals = (Vec3 *)malloc((size_t)kcnt * sizeof(Vec3));
                tr->pos_count = kcnt;
                for (int k = 0; k < kcnt; k++) {
                    float t = ts[k];
                    tr->pos_vals[k] = v3(
                        fbx_eval_curve(c0, t, (float)node->def_val[0]),
                        fbx_eval_curve(c1, t, (float)node->def_val[1]),
                        fbx_eval_curve(c2, t, (float)node->def_val[2])
                    );
                }
                tracks_before++;
            } else if (strcmp(node->prop_name, "Lcl Rotation") == 0) {
                free(tr->rot_times); free(tr->rot_vals);
                tr->rot_times = ts;
                tr->rot_vals = (Quat *)malloc((size_t)kcnt * sizeof(Quat));
                tr->rot_count = kcnt;
                Quat qpre = q_from_euler_deg(mr->pre_rot);
                for (int k = 0; k < kcnt; k++) {
                    float t = ts[k];
                    Vec3 er = v3(
                        fbx_eval_curve(c0, t, (float)node->def_val[0]),
                        fbx_eval_curve(c1, t, (float)node->def_val[1]),
                        fbx_eval_curve(c2, t, (float)node->def_val[2])
                    );
                    tr->rot_vals[k] = q_norm(q_mul(qpre, q_from_euler_deg(er)));
                }
                tracks_before++;
            } else {
                free(ts);
            }
        }

        if (tracks_before > 0) {
            anim_clip_finalize(clip);
            added++;
        } else {
            anim_clip_free(clip);
            out_lib->count--;
        }
    }
    return added > 0;
}

static bool load_fbx_binary(const uint8_t *buf, size_t fsize, const char *filepath, Mesh *m) {
    if (fsize < 27) return false;
    uint32_t version = 0;
    memcpy(&version, buf + 23, 4);

    FbxSceneCtx *ctx = (FbxSceneCtx *)calloc(1, sizeof(FbxSceneCtx));
    if (!ctx) return false;
    ctx->active_cnode = -1;
    ctx->active_curve = -1;
    int tri_cap = 0;
    fbx_parse_children(buf, fsize, 27, fsize, version, NULL, filepath, false, 0, -1, -1, -1, ctx, m, &tri_cap, 0);

    fbx_build_skeleton(ctx, m);
    if (m->tri_count > 0) {
        fbx_extract_animations(ctx, NULL, &m->anims);
    }

    /* 1. Propagate Video -> Texture */
    for (int c = 0; c < ctx->conn_cnt; c++) {
        for (int v = 0; v < ctx->video_cnt; v++) {
            if (ctx->videos[v].id == ctx->conns[c].src_id && ctx->videos[v].tex_id) {
                for (int t = 0; t < ctx->tex_cnt; t++) {
                    if (ctx->texs[t].id == ctx->conns[c].dst_id && ctx->texs[t].tex_id == 0) {
                        ctx->texs[t].tex_id = ctx->videos[v].tex_id;
                    }
                }
            }
        }
    }

    /* 2. Propagate Texture -> Material (prioritizing Diffuse / BaseColor) */
    for (int c = 0; c < ctx->conn_cnt; c++) {
        for (int t = 0; t < ctx->tex_cnt; t++) {
            if (ctx->texs[t].id == ctx->conns[c].src_id && ctx->texs[t].tex_id) {
                for (int mt = 0; mt < ctx->mat_cnt; mt++) {
                    if (ctx->mats[mt].id == ctx->conns[c].dst_id) {
                        if (fbx_is_diffuse_prop(ctx->conns[c].prop_name)) {
                            if (ctx->mats[mt].diffuse_tex_id == 0) {
                                ctx->mats[mt].diffuse_tex_id = ctx->texs[t].tex_id;
                            }
                        } else if (ctx->mats[mt].fallback_tex_id == 0) {
                            ctx->mats[mt].fallback_tex_id = ctx->texs[t].tex_id;
                        }
                    }
                }
            }
        }
    }

    /* Find global fallback texture */
    unsigned int any_tex = 0;
    for (int mt = 0; mt < ctx->mat_cnt && !any_tex; mt++) {
        any_tex = ctx->mats[mt].diffuse_tex_id ? ctx->mats[mt].diffuse_tex_id : ctx->mats[mt].fallback_tex_id;
    }
    for (int t = 0; t < ctx->tex_cnt && !any_tex; t++) {
        if (ctx->texs[t].tex_id) any_tex = ctx->texs[t].tex_id;
    }
    for (int v = 0; v < ctx->video_cnt && !any_tex; v++) {
        if (ctx->videos[v].tex_id) any_tex = ctx->videos[v].tex_id;
    }

    /* 3. Resolve Geometry -> Model -> Material -> Submesh */
    for (int g = 0; g < ctx->geom_cnt; g++) {
        unsigned int gtex = 0;
        int64_t model_id = 0;
        for (int c = 0; c < ctx->conn_cnt; c++) {
            if (ctx->conns[c].src_id == ctx->geoms[g].id) {
                model_id = ctx->conns[c].dst_id;
                break;
            }
        }
        if (model_id != 0) {
            for (int c = 0; c < ctx->conn_cnt && !gtex; c++) {
                if (ctx->conns[c].dst_id == model_id) {
                    for (int mt = 0; mt < ctx->mat_cnt; mt++) {
                        if (ctx->mats[mt].id == ctx->conns[c].src_id) {
                            gtex = ctx->mats[mt].diffuse_tex_id ? ctx->mats[mt].diffuse_tex_id : ctx->mats[mt].fallback_tex_id;
                            break;
                        }
                    }
                }
            }
        }
        if (!gtex) gtex = any_tex;
        mesh_add_submesh(m, ctx->geoms[g].tri_start, ctx->geoms[g].tri_count, gtex, NULL);
    }

    if (m->tex_id == 0 && any_tex != 0) m->tex_id = any_tex;
    /* Apply node transforms to static (unskinned) FBX geometries */
    if (!m->skel && ctx->geom_cnt > 0) {
        Mat4 id = m4_identity();
        for (int g = 0; g < ctx->geom_cnt; g++) {
            int64_t mid = 0;
            for (int c = 0; c < ctx->conn_cnt; c++) {
                if (ctx->conns[c].src_id == ctx->geoms[g].id) { mid = ctx->conns[c].dst_id; break; }
            }
            if (mid == 0) continue;
            Mat4 wm = fbx_model_world_mat(ctx, mid, true);
            bool is_id = true;
            for (int k = 0; k < 16; k++) {
                if (fabsf(wm.m[k] - id.m[k]) > 1e-4f) { is_id = false; break; }
            }
            if (is_id) continue;
            Mat4 nm = wm, inv_wm;
            if (m4_inverse(wm, &inv_wm)) {
                for (int r = 0; r < 3; r++)
                    for (int c = 0; c < 3; c++)
                        nm.m[c * 4 + r] = inv_wm.m[r * 4 + c];
            }
            int ts = ctx->geoms[g].tri_start;
            int te = ts + ctx->geoms[g].tri_count;
            for (int t = ts; t < te && t < m->tri_count; t++) {
                for (int k = 0; k < 3; k++) {
                    m->tris[t].v[k] = m4_mul_point(wm, m->tris[t].v[k]);
                    m->tris[t].n[k] = v3_norm(m4_mul_dir(nm, m->tris[t].n[k]));
                }
            }
        }
    }

    fbx_ctx_free_allocs(ctx);
    return m->tri_count > 0;
}

bool model_load_fbx_animations(const char *filepath, AnimLibrary *out_lib) {
    FILE *fp = fopen(filepath, "rb");
    if (!fp) return false;
    fseek(fp, 0, SEEK_END);
    long fsize = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    if (fsize < 27) { fclose(fp); return false; }

    uint8_t *buf = (uint8_t *)malloc((size_t)fsize);
    if (!buf) { fclose(fp); return false; }
    if (fread(buf, 1, (size_t)fsize, fp) != (size_t)fsize) {
        free(buf); fclose(fp); return false;
    }
    fclose(fp);

    bool ok = false;
    if (memcmp(buf, "Kaydara FBX Binary  \0", 21) == 0) {
        uint32_t version = 0;
        memcpy(&version, buf + 23, 4);
        FbxSceneCtx *ctx = (FbxSceneCtx *)calloc(1, sizeof(FbxSceneCtx));
        if (ctx) {
            ctx->active_cnode = -1;
            ctx->active_curve = -1;
            fbx_parse_children(buf, (size_t)fsize, 27, (size_t)fsize, version,
                               NULL, filepath, false, 0, -1, -1, -1, ctx, NULL, NULL, 0);
            ok = fbx_extract_animations(ctx, filepath, out_lib);
            fbx_ctx_free_allocs(ctx);
        }
    }
    free(buf);
    return ok;
}

static void ascii_parse_doubles(const char *p, double **out_vals, uint32_t *out_cnt) {
    const char *a = strstr(p, "a:");
    if (!a) return;
    a += 2;
    double *vals = NULL; uint32_t cnt = 0, cap = 0;
    while (*a && *a != '}') {
        while (*a && (*a == ' ' || *a == '\t' || *a == '\r' || *a == '\n' || *a == ',')) a++;
        if (*a == '}' || !*a) break;
        char *end = NULL;
        double d = strtod(a, &end);
        if (end == a) break;
        a = end;
        if (cnt >= cap) {
            cap = (cap == 0) ? 256 : cap * 2;
            vals = (double *)realloc(vals, (size_t)cap * sizeof(double));
        }
        vals[cnt++] = d;
    }
    *out_vals = vals;
    *out_cnt = cnt;
}

static void ascii_parse_ints(const char *p, int32_t **out_vals, uint32_t *out_cnt) {
    const char *a = strstr(p, "a:");
    if (!a) return;
    a += 2;
    int32_t *vals = NULL; uint32_t cnt = 0, cap = 0;
    while (*a && *a != '}') {
        while (*a && (*a == ' ' || *a == '\t' || *a == '\r' || *a == '\n' || *a == ',')) a++;
        if (*a == '}' || !*a) break;
        char *end = NULL;
        long v = strtol(a, &end, 10);
        if (end == a) break;
        a = end;
        if (cnt >= cap) {
            cap = (cap == 0) ? 256 : cap * 2;
            vals = (int32_t *)realloc(vals, (size_t)cap * sizeof(int32_t));
        }
        vals[cnt++] = (int32_t)v;
    }
    *out_vals = vals;
    *out_cnt = cnt;
}

static bool load_fbx_ascii(const char *txt, size_t len, const char *filepath, Mesh *m) {
    (void)len;
    const char *p = txt;
    int tri_cap = 0;

    while ((p = strstr(p, "Geometry:")) != NULL) {
        p += 9;
        const char *vp = strstr(p, "Vertices:");
        const char *ip = strstr(p, "PolygonVertexIndex:");
        const char *next_g = strstr(p, "Geometry:");
        if (!vp || !ip || (next_g && (vp > next_g || ip > next_g))) continue;

        FbxGeomData g;
        memset(&g, 0, sizeof(g));
        ascii_parse_doubles(vp, &g.verts, &g.verts_cnt);
        ascii_parse_ints(ip, &g.poly_idx, &g.poly_cnt);

        const char *uvp = strstr(p, "UV:");
        if (uvp && (!next_g || uvp < next_g)) {
            ascii_parse_doubles(uvp, &g.uvs, &g.uvs_cnt);
            const char *uvip = strstr(uvp, "UVIndex:");
            if (uvip && (!next_g || uvip < next_g)) {
                ascii_parse_ints(uvip, &g.uv_idx, &g.uv_idx_cnt);
            }
        }

        fbx_triangulate_geom(&g, m, &tri_cap);
        free(g.verts);
        free(g.poly_idx);
        free(g.uvs);
        free(g.uv_idx);
    }

    if (m->tri_count > 0 && m->tex_id == 0) {
        const char *tp = strstr(txt, "RelativeFilename:");
        if (!tp) tp = strstr(txt, "FileName:");
        if (tp) {
            const char *q1 = strchr(tp, '"');
            const char *q2 = q1 ? strchr(q1 + 1, '"') : NULL;
            if (q1 && q2 && q2 > q1 + 1 && (q2 - (q1 + 1)) < 512) {
                char tref[512];
                size_t tl = (size_t)(q2 - (q1 + 1));
                memcpy(tref, q1 + 1, tl);
                tref[tl] = '\0';
                m->tex_id = tex_load_relative(filepath, tref);
            }
        }
    }

    return m->tri_count > 0;
}

bool model_load_fbx(const char *filepath, Mesh *m) {
    FILE *fp = fopen(filepath, "rb");
    if (!fp) return false;

    fseek(fp, 0, SEEK_END);
    long fsize = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    if (fsize < 27) { fclose(fp); return false; }

    uint8_t *buf = (uint8_t *)malloc((size_t)fsize + 1);
    if (!buf) { fclose(fp); return false; }
    if (fread(buf, 1, (size_t)fsize, fp) != (size_t)fsize) {
        free(buf); fclose(fp); return false;
    }
    fclose(fp);
    buf[fsize] = '\0';

    bool ok = false;
    if (memcmp(buf, "Kaydara FBX Binary  \0", 21) == 0) {
        ok = load_fbx_binary(buf, (size_t)fsize, filepath, m);
    } else {
        ok = load_fbx_ascii((const char *)buf, (size_t)fsize, filepath, m);
    }

    free(buf);
    return ok;
}
