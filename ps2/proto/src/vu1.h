/* VU1 batch renderer for static, pre-chunked geometry (map chunks from map.bin) */
#ifndef VU1_H
#define VU1_H

#include "vu1_layout.h"  /* the VU1 memory contract (generated: tools/vu1/layout.py) */

#include <gsKit.h>

/* VIF UNPACK command bytes (0x60 | vn << 2 | vl: vn = components - 1, vl = 32 / 16 / 8 / 5 bits) and their imm flags */
#define UNPACK_V4_32 0x6C
#define UNPACK_V3_32 0x68
#define UNPACK_V2_32 0x64
#define UNPACK_V4_16 0x6D
#define UNPACK_V3_16 0x69
#define UNPACK_V2_16 0x65
#define UNPACK_V4_8 0x6E
#define UNPACK_V3_8 0x6A
#define UNPACK_V2_8 0x66
#define UNPACK_V4_5 0x6F  /* 1555 colour, one u16 per vector; ignores USN */
#define U_FLG 0x8000  /* address relative to TOPS (the free double buffer) */
#define U_USN 0x4000  /* unsigned unpack */

/* Map stream formats: the low nibble of the UNPACK in the VIF code qword in front of each chunk stream (the code
 * word is the qword's last u32, tools/mapchunks.py chunk_streams). pos V3-16 (s16) or V3-8 (s8); st V2-16 or V2-8
 * (MAP_ST8: u8 x2 in VIF offset mode, its code region two qwords {NOP, STMOD 1, STROW, ROW0}{ROW1, e, 0, UNPACK}: the
 * VIF adds ROW, the batch's K is the record's scale >> e, and the colour stream's code qword turns STMOD back to 0);
 * col V4-8 (u8 x4) or V4-5 (1555) or V3-8 (MAP_A24, unpacked with the mask: alpha from ROW.w); idx V4-8 (u8 x3 + pad)
 * or V3-8 (u8 x3). Packed chunks (VU1_FOLD) have no code qwords: pos has no code word at all, the others' code words
 * end right before them (the word in front is still the UNPACK). Decoding as tools/mapstreams.py decode_streams. */
static inline unsigned chunk_fmt(const void *stream)
{
    return (((const u32 *)stream)[-1] >> 24) & 0x0F;
}
/* chunk_fmt, or legacy (the format every stream had before narrow streams) when the caller says the stream has no
 * code qword in front (VU1_WIDE: pano.py's far.bin streams). Not guessed from the word itself: the word in front of
 * a bare stream is the previous stream's data and can look like an UNPACK. */
static inline unsigned stream_fmt(const void *stream, int wide, unsigned legacy)
{
    return wide ? legacy : chunk_fmt(stream);
}
/* the format nibble of the UNPACK in a VIF code pair's upper code (vu1.c VIF(): cmd in bits 24-31) */
static inline unsigned cfmt_of(u64 vif)
{
    return (unsigned)(vif >> 24) & 0x0F;
}
static inline unsigned fmt_code(unsigned f)
{
    return 0x60 | f;
}
/* bytes per vector: V3-16 6, V3-8 3, V2-16 4, V4-8 4, V4-5 2 */
static inline unsigned fmt_bytes(unsigned f)
{
    return (f & 3) == 3 ? 2 : ((f >> 2) + 1) * (32 >> (f & 3)) / 8;
}
/* the USN flag a colour unpack takes: V4-5 has none */
static inline unsigned fmt_usn(unsigned f)
{
    return (f & 3) == 3 ? 0 : U_USN;
}
/* vertex i of a position stream (s16 or s8 x3) */
static inline void chunk_pos3_raw(const void *p, unsigned fmt, unsigned i, int out[3])
{
    if (fmt == (UNPACK_V3_8 & 15)) {
        const signed char *s = (const signed char *)p + 3 * i;
        out[0] = s[0], out[1] = s[1], out[2] = s[2];
    } else {
        const short *s = (const short *)p + 3 * i;
        out[0] = s[0], out[1] = s[1], out[2] = s[2];
    }
}
/* vertex i of a colour stream as u8 x4 (R in the low byte); V4-5 expands as VIF does: 5 bits << 3, A bit -> 0x80 */
static inline u32 chunk_rgba_raw(const void *c, unsigned fmt, unsigned i)
{
    if (fmt == (UNPACK_V4_5 & 15)) {
        u32 v = ((const u16 *)c)[i];
        return (v & 31) << 3 | (v >> 5 & 31) << 11 | (v >> 10 & 31) << 19 | (v >> 15 ? 0x80u << 24 : 0);
    }
    if (fmt == (UNPACK_V3_8 & 15)) {  /* MAP_A24: u8 x3, alpha 0x80 (the VIF's ROW.w) */
        const u8 *s = (const u8 *)c + 3 * i;
        return s[0] | (u32)s[1] << 8 | (u32)s[2] << 16 | 0x80u << 24;
    }
    return ((const u32 *)c)[i];
}
/* the three vertex numbers of triangle t of a triangle stream (u8 x4 or u8 x3 per triangle) */
static inline void chunk_idx3_raw(const void *x, unsigned fmt, unsigned t, unsigned out[3])
{
    const u8 *s = (const u8 *)x + t * fmt_bytes(fmt);
    out[0] = s[0], out[1] = s[1], out[2] = s[2];
}

/* Upload the microprogram, set up double buffering; call once after gsKit/dmaKit init */
void vu1_init(GSGLOBAL *gs);
/* Start a chain in buffer 0 or 1 (two chains can be built while the other one is drawing): camera constants
 * (view matrix from render.c's camera) */
void vu1_begin(int buffer);
/* a map segment after other programs in the same chain buffer (map.c map_draw_blend: the blended map after the
 * characters, render-19): the map programs' double buffer, clip planes and constants again (vu1_begin's preamble) */
void vu1_map_resume(void);
/* Queue one map batch: tris unindexed triangles from 16-byte aligned, zero-padded quantised streams (map.bin R3):
 * pos s16x3 (world = org[0..2] + n x org[3]), st u16x2 (normalized = n / st_k), colour u8x4. cull: drop back faces.
 * mode bits: VU1_FOG (GS fog from the per-vertex factor), VU1_BLEND (alpha blending on, alpha test off; the ALPHA /
 * ZBUF registers themselves are set with vu1_gs_regs) */
#define VU1_FOG 1
#define VU1_BLEND 2
/* VU1_CLIP: the batch crosses the near plane or the guard band: drawn by the clipping program (vu1clip.vsm, F4),
 * which clips against both on VU1 (batches over VU1_CLIP_TRIS are split) */
#define VU1_CLIP 4
#define VU1_CLIP_TRIS VU1L_CLIP_TRIS
#define VU1_IDX_TRIS VU1L_IDX_TRIS  /* most triangles in one vu1_add_idx batch (map chunks: <= 54) */
/* VU1_EDGE: fog = max(min(fog, b + a2 z), 0) on top of the map fog (b = vu1_map_fog's b, a2 = vu1_map_edge): far
 * batches fade into the fog colour by map.c's cull distance (vu1map2 edge loop, 91 instead of 79 VU1 cycles per
 * triangle; ignored with VU1_CLIP) */
#define VU1_EDGE 8
/* VU1_PKT: pos / st / col are the streams of one prebuilt VIF packet (tools/export_map.py chunk_streams: a code qword
 * in front of each stream) holding exactly tris triangles: one DMA REF sends all three (render rebuild PR 1). Ignored
 * when the batch is split (VU1_CLIP over VU1_CLIP_TRIS). */
#define VU1_PKT 16
/* VU1_FLAT: untextured (tex may be NULL): PRIM with TME off, the vertex colour is the final colour (0x80 = half, not
 * 1.0); the st values VU1 writes are ignored (map.c's horizon level, tools/horizon.py: its packets have no st stream) */
#define VU1_FLAT 32
/* VU1_COLCP: the colour stream is copied into the chain (the caller's buffer may be reused at once: map.c's player
 * light pass computes each batch's colours into one scratch array); clears VU1_PKT */
#define VU1_COLCP 64
/* VU1_WIDE: the streams are read as the wide formats (V3-16 / V4-8) without looking at the word in front of them, not
 * through chunk_fmt. The streams of tools/pano.py's far.bin have no code qword there; map.bin / hzn.bin chunk streams
 * do carry one (tools/mapchunks.py chunk_streams) and are only not asked for their format */
#define VU1_WIDE 128
/* VU1_FMT: the stream formats are in the mode bits (VU1_P8 positions V3-8, VU1_C5 colour V4-5, VU1_I3 triangles V3-8;
 * none set: the wide formats), not read from the code qwords: those words sit in chunk data the EE never otherwise
 * touches (the packet goes by DMA REF), so reading them costs a cache miss per stream and batch (map.c caches the
 * formats per chunk, map_i.h chunk_vu1_fmt; +0.3-0.5 ms of map pass on the golden routes when read every draw) */
#define VU1_FMT 256
#define VU1_P8 512
#define VU1_C5 1024
#define VU1_I3 2048
/* VU1_S8: st V2-8 in offset mode (MAP_ST8); its step exponent e in mode bits 13-15 (map_i.h chunk_vu1_fmt caches
 * bits 9-15 per chunk). The caller's st_k already includes e (map_i.h chunk_st_k) */
#define VU1_S8 4096
#define VU1_SE_SHIFT 13
/* Lossless packing (tools/mapchunks.py MAP_FOLD / MAP_A24 / MAP_IPAD; the chunk record's layout byte, map_i.h
 * chunk_lay_mode). VU1_FOLD: no code qwords. pos has no code word (its format: VU1_P8 or V3-16; vu1.c puts STCYCL 3,1
 * and its UNPACK in the DMA tag); st / colour / triangle streams still start 16-byte aligned with their UNPACK the word
 * before them, but the rest of a stream's last qword holds the next stream's code words, so a stream sent on its own
 * goes as whole qwords by REF and its last few vertices copied (vu1.c sref). VU1_A24: colour V3-8 (u8 x3) unpacked
 * with the mask bit, alpha from ROW.w = 0x80 (vu1.c pk_mask). nv - (mode >> VU1_IPAD_SHIFT & 3) vertices are stored
 * (MAP_IPAD); nv stays the header's count. */
#define VU1_FOLD 0x10000
#define VU1_A24 0x20000
#define VU1_IPAD_SHIFT 18
/* vu1_add_idx: a prefix of the chunk's triangles drawn from its whole packet (VU1_PKT; map.c's foliage density): the
 * header's vertex passes (vertices / 3, 1-85) when not all nv are needed; 0 = nv / 3 */
#define VU1_NVP_SHIFT 20
/* the mode bits that describe a chunk's streams (passed through by callers that add their own pass bits) */
#define VU1_FMT_BITS (VU1_FMT | VU1_WIDE | VU1_P8 | VU1_C5 | VU1_I3 | VU1_S8 | 7 << VU1_SE_SHIFT | VU1_FOLD | VU1_A24 | \
                      3 << VU1_IPAD_SHIFT | 127 << VU1_NVP_SHIFT)
/* VU1_S8 and the step exponent of an st stream, read from its code region (vu1.h chunk_fmt; 0 for V2-16) */
static inline int st_mode(const void *st)
{
    return chunk_fmt(st) == (UNPACK_V2_8 & 15) ? VU1_S8 | (int)(((const u32 *)st)[-3] & 7) << VU1_SE_SHIFT : 0;
}
/* the formats a stream's caller gives in its mode bits (VU1_FMT) -> VU1_P8 / VU1_C5 / VU1_I3, and back; sm = st_mode */
static inline int fmt_mode(unsigned pf, unsigned cf, unsigned xf, int sm)
{
    return VU1_FMT | (pf == (UNPACK_V3_8 & 15) ? VU1_P8 : 0) | (cf == (UNPACK_V4_5 & 15) ? VU1_C5 : 0) |
           (xf == (UNPACK_V3_8 & 15) ? VU1_I3 : 0) | sm;
}
/* the format of one stream: from the mode bits (VU1_FMT / VU1_WIDE) or else its code qword; bit = that stream's
 * narrow bit, narrow / wide = its two formats */
static inline unsigned mode_fmt(int mode, const void *stream, int bit, unsigned narrow, unsigned wide)
{
    return mode & VU1_FMT ? (mode & bit ? narrow : wide) : stream_fmt(stream, mode & VU1_WIDE, wide);
}
void vu1_add_ex(GSTEXTURE *tex, int cull, int mode, int tris, const void *pos, const void *st, const void *col,
                const float *org, float st_k);
/* the map's specular pass (Polaris 2.3, vu1mapspec.vsm): its constants (FogRow colours, 0x80 units), then one batch per
 * chunk: the chunk's positions (list corners, or nv vertices + the triangle stream idx), its normal / F0 stream
 * (tools/mapspec.py), origin / step, rows = the dot rows 0-2 and (BIG, -V.Up, a, b), g = the Schlick grazing weight */
void vu1_map_spec(const float env_up[3], const float env_down[3], const float si[3]);
void vu1_add_spec(int cull, int tris, int nv, const void *pos, const void *nrm, const void *idx, const float *org,
                  const float rows[16], float g, int lm);  /* lm: map_i.h chunk_lay_mode of the chunk */
#ifdef VU1_PACK_CHECK
/* debug: a chunk's streams as a batch sends them, then VU1 data memory from TOPS (vu1.c; mapchunk.c pack_check) */
int vu1_pack_probe(int mode, int tris, int nv, const void *pos, const void *st, const void *col, const void *idx,
                   u32 *out, int qw);
#endif
/* Indexed map batch (vu1mapi.vsm; tools/export_map.py index_chunk): nv shared vertices (a multiple of 3; pos / st / col
 * streams as vu1_add_ex, one entry per vertex) and tris triangles in idx, u8 x4 each: the vertex numbers of its
 * corners, 0. 8 + 3 nv + tris <= 493 (the VU1 input buffer). VU1_PKT: the four streams of one prebuilt VIF packet (a
 * code qword before each, idx last). VU1_CLIP batches go to vu1clip.vsm as lists the EE writes into the chain. */
void vu1_add_idx(GSTEXTURE *tex, int cull, int mode, int tris, int nv, const void *pos, const void *st, const void *col,
                 const void *idx, const float *org, float st_k);
/* GS mip chain for the next vu1_add_ex only (opaque batches; texcache.c tc_mip): TEX1 MXL mxl, LINEAR_MIPMAP_NEAREST,
 * K k (7.4 fixed), MIPTBP1 miptbp1. The batch then sends MIPTBP1 in TEST's A+D slot: the opaque TEST must be set
 * already (vu1_gs_regs; map.c sets it at the start of its opaque pass) */
void vu1_mip(int mxl, int k, u64 miptbp1);
/* Map program fog for the following batches: F = clamp(a * view z + b, fmin, fmax), 255 = no fog. Call after
 * vu1_begin before the first map batch (the map program writes XYZF2 and needs these constants). */
void vu1_map_fog(float a, float b, float fmin, float fmax);
/* the map programs' Z scale x k at once when map fog terms were sent (else from the next vu1_map_fog on) (Z = Zs / z: k > 1 draws as if nearer by z (1 - 1 / k),
 * screen position and fog unchanged); 1 restores it */
void vu1_map_zbias(float k);
/* The map programs' near plane from here on (metres; vu1_begin resets it to R_NEAR): Z scale ZMAX n, vu1clip's near
 * plane at n, the programs' near CLIP test; constants 4-7 and the planes are sent again (map.c ZSPLIT: the far pass) */
void vu1_map_near(float n);
float vu1_map_near_get(void);
/* While the map chain is built (after vu1_begin(0), before vu1_begin(1)): the idle character chain buffer as scratch
 * (*bytes 0 and NULL otherwise) */
void *vu1_scratch(int *bytes);
/* Edge fog slope a2 (fog units per metre of view z, <= 0) for the following VU1_EDGE batches */
void vu1_map_edge(float a2);
/* Set n GS registers (pairs {value, register address}) between batches, in draw order (FLUSH + DIRECT) */
void vu1_gs_regs(int n, const u64 *regs);
/* The chain waits here for PATH3: a 2D chain sent just before it (frame.c, the portrait over the menus) */
void vu1_path3_wait(void);
/* Upload a texture (w x h pixels of psm, bytes from 16-byte aligned RAM, written back from the data cache) to GS block
 * tbp in draw order (FLUSH + DIRECT image transfer + TEXFLUSH; buffer width = w rounded up to 64, at least 128 for
 * PSMT8 / PSMT4). Returns 0 if the chain had no room. */
int vu1_upload_tex(u32 tbp, int psm, int w, int h, const void *pix, int bytes);
/* Skinned character (vu1skin2.vsm, or vu1skinclip.vsm near the camera), after vu1_begin in a chain of its own (call once per character, any number per
 * chain): switch to the skin memory layout and upload
 * the bone palette (4 qwords per bone: columns of view * world, col0-2 .w = bone-space light vector). win = NULL:
 * all bones (<= 61) go to palette slots 0..bones-1; else nwin (slot, bone) byte pairs say which bone goes to which slot
 * (the first bone window of a model over 61 bones, char-7). The near-plane test and the specular view direction use
 * every bone either way. */
void vu1_skin_begin(const void *palette, int bones, const unsigned char *win, int nwin);
/* The next bone window of the same character: waits for the batches before it (they read the slots it replaces), then
 * uploads its n (slot, bone) pairs; the other slots keep their bones */
void vu1_skin_window(const void *palette, const unsigned char *win, int n);
/* Fog cap (255 = none, 0 = all fog colour) for the next vu1_skin_begin only: a character fading out at its draw
 * distance (enemy.c); the map's edge fog at the character's depth is applied on top */
void vu1_skin_fade(float fmax);
/* No fog on the characters from here on (1), the map's again (0) */
void vu1_skin_fog_off(int off);
/* Light for the following textured skin batches: colour = amb + sun x max(n . L, 0) per channel, 0x80 = 1.0 */
void vu1_skin_light(const float amb[3], const float sun[3]);
/* Polaris 2.2 PR 3: the next vu1_skin_begin's directional lights, world directions towards each light: the sun (its
 * colour from vu1_skin_light) and np (0..2) point lights with their colours (0x80 = 1.0); the point lights are for
 * that draw only */
void vu1_skin_lights(const float sun_dir[3], int np, const float (*dir)[3], const float (*col)[3]);
/* Tint added to the next vu1_skin_begin's vu1skin2 batches (i-frames): textured / flat (0x80 = 1.0), NULL = none.
 * For the next vu1_skin_begin only (the clip program still takes vu1_skin_add_pkt's tint) */
void vu1_skin_tint(const float tex[3], const float flat[3]);
/* Polaris 2.2 prebuilt model packets: a model's vu1skin2 batches as DMA segments built once (model.c skin_pk_build) and
 * called per draw after vu1_skin_begin, which uploads the palette and the per-draw terms (light, tint, fog).
 * vu1_skin_hdr writes a batch header block (VU1_SKIN_HDR_QW qwords: its VIF codes + vu1skin2's static header; the
 * arguments as vu1_skin_add_pkt's) and returns its program entry. A segment is, per batch, vu1_skin_seg_batch (two
 * REF tags: the header block, then the batch's stream packet; prev_entry: the MSCAL of the batch before, 0 for the
 * first), closed by vu1_skin_seg_end (RET + the last batch's MSCAL). vu1_skin_can_call: 1 when this draw may call
 * segments (not near the camera: the clip program takes another header; and the chain's first textured batch, which
 * must load its CLUT with CLD 2, already sent). vu1_skin_call puts a CALL to a segment in the chain (last_cbp: the
 * CLUT its last textured batch uses, 0 none: stats only). */
#define VU1_SKIN_HDR_QW 10
u32 vu1_skin_hdr(void *buf, GSTEXTURE *t, int st, int cull, int tris, int spec_k, int ms);
void *vu1_skin_seg_batch(void *at, const void *hdr, const void *pkt, int pkt_bytes, u32 prev_entry);
void *vu1_skin_seg_end(void *at, u32 entry);
int vu1_skin_can_call(int textured);
void vu1_skin_call(const void *seg, unsigned last_cbp);
#define VU1_SKIN_TRIS VU1L_SKIN_TRIS    /* triangles of one indexed skin batch (vu1skin2.vsm's input buffer) */
#define VU1_SKIN_VERTS VU1L_SKIN_VERTS  /* its vertices, each once (a triangle qword's u8 holds 4 x vertex number) */
/* Prebuilt skin batches (renderer plan PR 8; indexed since 2026-12-22): vu1_skin_packet writes the VIF packet of one
 * batch of `tris` triangles over `verts` vertices into buf (16-byte aligned, zeroed, NULL = size only), each stream
 * behind its own code qword, and returns its size in bytes and the streams' places for the caller to fill:
 * per vertex pa, pb (s16x4: bone-local position * 4096, palette offset 4 * bone), nrm (s16x4: normal in bone A space
 * * 4096, weight of A * 4096), ms (u8x4 (0, 0, m, f) x 255, or NULL without ms), st (f32x2 normalized, textured) or
 * colour (u8x4); then per triangle u8 x3 {4 a, 4 b, 4 c}, 4 x its corners' vertex numbers (streams[5]). */
int vu1_skin_packet(void *buf, int tris, int verts, int textured, int ms, void *streams[6]);
/* One skinned batch: the per-batch header and the batch's packet (vu1_skin_packet) as one DMA reference. st: what the
 * packet's last vertex stream holds (1 st, 0 colour; vu1_skin_packet's `textured`), apart from t: the VIF unpacks
 * follow the data, never the texture. A texture without st draws flat (t ignored); st without a texture (texture
 * missing: VRAM full / not uploaded) draws unlit grey from the st packet. ms: the packet has an ms stream and the
 * batch metal / specular (the TexSpec entry). tint: added to the light (0x80 = 1.0 when textured). */
void vu1_skin_add_pkt(GSTEXTURE *t, int st, int cull, int tris, const float *tint, int spec_k, int ms,
                      const void *pkt, int pkt_bytes);
/* Specular (textured batches; visuals-fog-light's spec, TECH_DEBT vu1-6): spec_k = Blinn exponent 2^k (1..5), ms =
 * u8x4 per vertex (0, 0, metal m, f = s m + 0.04 s^2 (1 - m)) x 255, or NULL for a batch without metal / specular
 * (it then runs the plain textured program, which costs 131 instead of ~200 VU1 cycles per triangle). Per draw, before
 * vu1_skin_begin: hemisphere env colours (EnvUp / EnvDown) and specular light colour / direction (world), 0x80 = 1.0 */
void vu1_skin_spec(const float env_up[3], const float env_down[3], const float spec_i[3], const float ls[3]);
/* Particles (vu1fx.vsm, fx.c): a third chain, vu1_begin(2) + vu1_map_fog + vu1_fx_begin, then batches of n (even,
 * <= VU1_FX_N) particles of one texture and mode. vu1_fx_add puts the batch in the chain and returns its header (7
 * qwords) and *parts (VU1_FX_PQW n qwords) for the caller to fill: header 0 {n, oriented, 0, 0}; 1 (cw, ch, 0.5,
 * 1 / fpr); 2 (0.5 / W - cw / 2, 0.5 / H, 0, fpr); 3 (du, dv, 0, edge fog a2); 4 (du, 0, 0, 0); 5 (0, dv, 0, 0);
 * 6 (fog min, fog max, 0, 2048); particle i {spawn x, y, z, 8 s + 7 age / life}, {half size x, y, roll (-pi..pi),
 * frame + 0.5}, {spawn velocity x, y, z, age} (VU1 moves it: drag and gravity of its table, fx.c ppos; velocity and
 * age 0 = drawn where it is). Oriented batches (header 0.y = 1): axes = the quad's world x, y axes (x, y, z, -) x 2,
 * else NULL. tabs[s] (s < nsys <= VU1_FX_SYS): curve tables of VU1_FX_TABF floats (112 bytes): 8 keys (kx, ky) f32,
 * then 8 keys (r, g, b, a) u8, then (0, 0, drag, gravity) f32 at VU1_FX_ROWF, sent by reference: 16-byte aligned,
 * written back from the data cache, unchanged until the chain is done. Flipbook: cw / ch = cell size, du / dv = cell -
 * 1 texel, all normalized. NULL: no room. GS registers: as render.c's tri_list; restore ALPHA / ZBUF / FOGCOL with
 * vu1_gs_regs before gsKit draws again. */
#define VU1_FX_N VU1L_FX_N
#define VU1_FX_SYS VU1L_FX_SYS
#define VU1_FX_TABF 28
#define VU1_FX_ROWF 24
#define VU1_FX_TAB VU1L_FX_TAB
#define VU1_FX_PART VU1L_FX_PART
#define VU1_FX_PQW VU1L_FX_PQW
#define VU1_FX_XMAX VU1L_FX_XMAX
#define VU1_FX_ADD 1  /* additive (else alpha blended) */
#define VU1_FX_FOG 2
void vu1_fx_begin(void);
float *vu1_fx_add(GSTEXTURE *t, int mode, u64 fogcol, int n, int nsys, const float *const *tabs, const float *axes,
                  float **parts);
/* Send the current chain to VIF1 (returns at once; the EE can keep working). Waits for the previous chain first.
 * Streams written by the EE this frame must be written back with SyncDCache before this. */
void vu1_kick(void);
/* Wait until the chain, VU1 and PATH1 are done */
void vu1_wait(void);
/* Force the next textured batch to reload its CLUT (TEX0 CLD 2): call after rewriting a CLUT in VRAM at an address
 * the chain may already have loaded (batches use CLD 4 = load only when CBP changes) */
void vu1_clut_reload(void);
/* Chain sizes in qwords (R1): last / peak per buffer (0 map, 1 characters) incl. segments; segments = times a full
 * buffer was sent early (each costs an EE wait) */
/* texstream-4: map texture uploads on PATH3 behind one FLUSHA gate per segment (vu1.c); -DVU1_TEX_PATH2 builds keep
 * the old FLUSH + PATH2 uploads in the chain */
#ifndef VU1_TEX_PATH2
#define VU1_TEX_PATH3
#endif
typedef struct {
    int last[3], peak[3], segments;  /* [2]: the particle chain */
    int mpg_loads;  /* R8: program uploads put in chains so far (only when a program is not resident) */
    int skin_calls;    /* Polaris 2.2: prebuilt model segments called, so far */
    int skin_windows;  /* char-7: bone windows uploaded after a character's first (models over 61 bones), so far */
    int clut_loads[3];  /* CLUT loads the GS does per chain with CLD 4 (V7); before: one per textured batch */
    int tex_path3, tex_path2, tex_gates;  /* VU1_TEX_PATH3 builds: uploads queued on PATH3 / sent on PATH2 because
                                           * the queue was full, FLUSHA gates (one per segment with uploads) */
    int idx_batches, idx_clip, idx_vuclip;  /* indexed map batches so far / triangles split on the EE for vu1clip /
                                             * VU1_CLIP batches clipped by vu1clip's indexed entry */
    unsigned long long idx_clip_ticks, wait_ticks;
    unsigned long long add_idx_ticks, add_ex_ticks;  /* EE ticks so far in vu1_add_idx / vu1_add_ex (map + relief) */
    int add_idx_n, add_ex_n;                         /* their calls so far */  /* EE ticks so far: vu1_add_idx's near-plane split, room()'s mid-chain waits */
} Vu1Stats;
extern Vu1Stats vu1_stats;

#ifdef OT_HASH  /* Polaris 1.4 gate (debug): vu1.c */
void ot_hash_gsq(const void *start, unsigned bytes);
void ot_hash_frame(int log);
#endif
#endif
