/* Skinned characters from model.bin (tools/export_model.py: the Warrior; tools/export_chr.py: enemies), any number of
 * models, each drawn any number of times per frame with its own pose (VU1 skinning, vu1skin2.vsm). */
#ifndef MODEL_H
#define MODEL_H

#include "render.h"
#include "vu1_layout.h"

#define MAX_BONES 64       /* pose arrays of the single-model users (player, NPC stand-ins, objects: <= 64 bones) */
#ifndef MDL_MAX_BONES     /* the largest model (Makefile: from CHR_BONES; <= 255, u8 vertex bone ids) */
#define MDL_MAX_BONES 255
#endif
#define MDL_WIN_BONES VU1L_BONE_MAX  /* bones one VU1 palette window holds (vu1_layout.h bone window) */

typedef struct { float q[4], t[3]; } BoneLocal;
typedef struct Model Model;

/* blob: model.bin (128-byte aligned, kept while the model is used: textures and anims are read in place).
 * Builds the VU1 skin streams (heap). NULL on a bad blob or more than MDL_MAX_BONES bones. A model with more than
 * MDL_WIN_BONES bones is drawn through per-batch bone windows (TECH_DEBT char-7). */
Model *mdl_load(const void *blob);
/* mdl_load for a model without textures of its own whose groups index tex's (animated objects: the pack's shared
 * texture model, export_objects.py): its skin batches get st for tex's texture sizes, so mdl_share_textures(m, tex)
 * draws them textured. tex is read during the call only. */
Model *mdl_load_tex(const void *blob, const Model *tex);
/* The same in steps (enemy.c streams types in during play): begin parses and allocates, step builds the VU1 skin
 * batches until `budget` EE ticks have passed and returns 1 once all are built (only then use the model) */
Model *mdl_load_begin(const void *blob);
int mdl_load_step(Model *m, unsigned budget);
/* Upload the textures; returns free VRAM bytes afterwards, or -1 if they did not fit */
int mdl_upload(Model *m, GSGLOBAL *gs, GsOwner o);  /* VRAM charged to owner o (gs.h) */
int mdl_bones(const Model *m);
/* Parent bone of each bone (-1 = a root), in skeleton order: parents come first */
const short *mdl_parents(const Model *m);
/* After mdl_load + mdl_upload: keep only header / parents / ref / groups / anims in an own block so the blob (of
 * blob_size bytes, anims last as export_chr.py writes them) can be freed; 0 if out of memory */
int mdl_compact(Model *m, unsigned blob_size);
/* mdl_upload for a compacted model (mdl_compact): its textures from blob, the model.bin it was loaded from */
int mdl_upload_from(Model *m, const void *blob, GSGLOBAL *gs, GsOwner o);
/* Give the model's VRAM textures back (render.c r_vram_free_*, between frames) once nothing draws them: ntex = 0
 * (a kept set, mdl_tex_keep: the model lets go of it) */
void mdl_free_textures(Model *m);
/* Free a model (streams, mdl_compact block); its VRAM textures stay allocated (a kept set: let go of, freed with its
 * last model) */
void mdl_free(Model *m);
/* Free everything but the struct (which keeps the VRAM texture handles for mdl_share_textures); not drawable after */
void mdl_strip(Model *m);
/* Copy the texture table (sizes the skin batches' st are planned for) out of the blob, so a stripped texture model can
 * still be the tex of mdl_load_tex after its blob is gone (objects.c OBJ_STREAM). 0 if out of memory */
int mdl_keep_te(Model *m);
/* dst draws with src's VRAM textures (a reloaded copy of the same model) instead of uploading its own */
void mdl_share_textures(Model *dst, const Model *src);
/* Textures put in VRAM only while drawn (enemies and NPCs, enemy.c): instead of mdl_upload, call before mdl_compact
 * (the pixels and CT16 CLUTs are copied out of the blob into one block of EE RAM). A frame's first draw of the model
 * places the set in GSO_CHR's row and queues its uploads in the character chain (vu1_upload_tex); the RAM copy goes
 * once they have landed (the next frame), when pack names where the blob came from: a set not drawn for
 * GS_RECLAIM_FRAMES gives its VRAM back when a drawn one needs the room, least recently drawn first, and is read back
 * from pack's model.bin (only the LZ4 blocks holding its textures, pack_job_range) when drawn again. A set the row has
 * no room for, or being read back, draws untextured that frame. name: for the log (8 chars); pack NULL: the copy is
 * kept for good. 0 if out of RAM */
int mdl_tex_keep(Model *m, GSGLOBAL *gs, const char *name, const char *pack);
/* dst draws with src's kept set (a twin of the same character from another block); the set lives while either does */
void mdl_tex_keep_share(Model *dst, const Model *src);
/* Once per frame before the draws of kept-set models (the LRU clock; RAM copies whose uploads landed go) */
void mdl_tex_frame(void);
/* Once per frame outside the draws (enemy_update): the read-back of a reclaimed set, a step */
void mdl_tex_poll(void);
/* The model's kept set in VRAM for this frame (its draws call it too; call near-first so the nearest get the room
 * when the row runs short). 1 resident or no kept set, 0 drawn untextured this frame */
int mdl_tex_want(Model *m);
typedef struct {
    int sets, resident;        /* kept sets / of them in VRAM now */
    unsigned ram_kb, vram_kb;  /* their EE RAM (copies not yet uploaded, or read back), their VRAM now */
    unsigned uploads, upload_kb, evictions, misses;  /* so far: sets placed (and KB queued), sets reclaimed, frames a
                                                      * drawn set found no room or was being read back (untextured) */
    unsigned dropped, rereads, reread_kb;  /* so far: RAM copies let go after their upload, sets read back from their
                                            * pack after a reclaim (and the packed KB read) */
    unsigned max_frame_kb;     /* most KB queued in one frame */
    unsigned frame_kb;         /* this frame */
} MdlTexStats;
extern MdlTexStats mdl_tex_stats;
/* Room for n textures (more than a model's own MAX_TEX: a breakable texture set, objects.c); before mdl_upload. A model
 * sharing such a set (mdl_share_textures) draws from its array. 0 if out of memory */
int mdl_tex_capacity(Model *m, int n);
/* Light the next mdl_draw calls as if they stood at p (x y z) instead of their placement position; NULL: back to the
 * placement */
void mdl_light_at(const float *p);
/* Index of the baked animation with this Havok/TAE id, or -1 */
int mdl_anim(const Model *m, int id);
/* The Havok/TAE id of baked animation `anim` (sound cues, src/sound.c) */
int mdl_anim_id(const Model *m, int anim);
/* Clips kept outside the model's blob (the weapon sets weapres.c loads): a list of anim entries (model.bin's anim
 * entry layouts: full, compact or VR) added to the model's anim table for mdl_anim / mdl_sample (the list stays where it
 * is while added); *first = the first one's index (-1 none); returns how many. Removed ones leave dead entries (id -1)
 * a later list of the same length reuses */
int mdl_clips_add(Model *m, const void *clips, unsigned bytes, int *first);
void mdl_clips_remove(Model *m, int first, int n);
/* the clip list moved by delta bytes (weapres.c compacting its region): the entries follow it */
void mdl_clips_rebase(Model *m, int first, int n, long delta);
float mdl_anim_length(const Model *m, int anim);
/* Local pose of an animation at time t (seconds, 30 fps samples, nlerp between frames); anim -1 = reference pose */
void mdl_sample(const Model *m, int anim, float t, int loop, BoneLocal *out);
/* out = a*(1-k) + b*k */
void mdl_blend(const Model *m, const BoneLocal *a, const BoneLocal *b, float k, BoneLocal *out);
/* World 3x4 matrix per bone (rotation rows m[0..8], translation m[9..11]) for the pose placed at pos / yaw */
void mdl_world(const Model *m, const BoneLocal *pose, V3 pos, float yaw, float (*world)[12]);
/* A bone-local point through a world matrix from mdl_world */
V3 mdl_point(const float *world, const float *local);
/* Skin and draw (into the current VU1 chain) at pos with facing yaw (model forward is -Z, game forward at yaw 0
 * is +Z); tint: i-frame gold */
void mdl_draw(const Model *m, const BoneLocal *pose, V3 pos, float yaw, int tint);
/* The same from world matrices already built by mdl_world for this pose (pos: where the area light is taken) */
void mdl_draw_world(const Model *m, const float (*world)[12], V3 pos, int tint);
/* Groups whose model.bin flags share a bit with `bits` are not drawn (default 0: all). Player bits from
 * export_model.py's DSR hide rule (EquipParamProtector invisibleFlag vs #NN# materials): */
#define MDL_HIDE_HELMET 2      /* the helmet's own meshes */
#define MDL_HIDE_UNDER_HELM 4  /* head meshes the worn helmet hides */
/* enemy FLVER LOD k's groups (export_chr.py LOD_SHIFT; groups shared by every exported level carry none): enemy.c hides
 * the levels it does not draw at the camera's distance */
#define MDL_LOD(k) (1u << (24 + (k)))
#define MDL_LOD_ALL (MDL_LOD(0) | MDL_LOD(1) | MDL_LOD(2))
void mdl_hide(Model *m, unsigned bits);

/* The player's model (player_draw.c): the same calls on the Warrior loaded by model_init */
int model_init(const void *blob);
int model_upload(GSGLOBAL *gs);
/* R2: after model_upload, keep only what drawing / sampling needs (mdl_compact) and free the pack blob */
int model_compact(void *blob, unsigned size);
int model_anim(int id);
float model_anim_length(int anim);
void model_sample(int anim, float t, int loop, BoneLocal *out);
void model_blend(const BoneLocal *a, const BoneLocal *b, float k, BoneLocal *out);
void model_draw(const BoneLocal *pose, V3 pos, float yaw, int tint);
/* The player model's bones' world matrices for the pose placed at pos / yaw (mdl_world) */
void model_world(const BoneLocal *pose, V3 pos, float yaw, float (*world)[12]);
/* Helm on (DSR hide rule for the head under it) or off (head, face and hair shown) */
void model_helmet(int on);
int model_clips_add(const void *clips, unsigned bytes, int *first);  /* mdl_clips_add on the player model */
void model_clips_remove(int first, int n);
void model_clips_rebase(int first, int n, long delta);

#endif
