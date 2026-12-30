"""Export every weapon of the game for the player's weapon residency (src/weapres.c) into one pack, weapons.pak:
each entry is loaded on demand when a weapon is equipped (stored raw: read in place, src/pack.c pack_req_read).

Entries (each a chunk file, tools/chunkfile.py):
  m<model>  'WPNM' per weapon model (EquipParamWeapon equipModelId, the part parts/WP_A_<model>.partsbnd.dcx; four
            digits): MODL v1 its mesh as a model.bin (export_model.py layout): root bone "w" the weapon's space, drawn
            at the hand's attach point (src/player_draw.c); root bone "s" its scabbard (the part's _1.flver, which
            uses the weapon's own texture), drawn where the weapon goes when it is put away; then, for a part with an
            .anibnd (the whips, bows, crossbows and model 509), its own skeleton under "w" and its clips by the
            player anim's key they play with, 10000 the rest pose (src/weapres.c weapres_bones); DUMY v1 {s16 id,
            s16 bone, f32 p[3]} its dummy polys by id (the hit capsules' ends, src/combat.c), each in its bone's space
  s<set>    'WSET' per TAE set a weapon move held in the right hand lands in (a02-a16 locomotion, a20-a48 the weapon
            categories, a50 and up the special attacks; tools/weapon_moves.py exports): ANIM v1 those anims'
            AnimData (an AnimSet gamedata blob of player.gd's layout), CLIP v1 their clips as VR anim entries
            (tools/anim_vr.py), ended by 12 zero bytes; loaded while an equipped weapon needs the set (src/weapres.c)
  l<set>    'WSET' the same for the moves of a weapon held in the left hand (the parry, the left attacks, the guards:
            a few anims of sets whose right-hand parts are whole movesets)
  v<var>    'WVAR' per behaviorVariationId: VROW v1 a VariationRows gamedata blob of combat.gd's layout, the
            variation's BehaviorParam_PC rows and the AtkParam_Pc rows they name (stamina, hits: src/combat.c), the
            Bullet rows its refType-1 rows name (a weapon special's shockwave / wave / burst and the bullets each
            spawns: src/bullet.c) with their AtkParam_Pc rows
  g<id>     'WSET' a gesture's one a00 anim (weapon_moves.GESTURES)
  index     'WIDX': HAND v1 {u32 weapon base row; u8 nr, nl; u8 right[11], left[11]} per weapon: the sets its moves
            land in held right (s<set>) and held left (l<set>); src/weapres.c loads a weapon's own hand's
Textures: the largest mip with sides <= 256, widened to 128 for PSMT8 and squashed to at most 16 KB of pixels (a
blade's 64 x 512 would otherwise widen to 128 x 1024); the player's VRAM row holds the two drawn weapons.
Usage: export_weapons.py <game dir> <out.pak>"""
import os, re, struct, sys, tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import anim_vr, chunkfile, export_combat, export_model, export_player, gamedata, pack, souls, weapon_moves
import resample

VR_MM = 2.5  # the sets' VR error budget (mm at a bone's reach: median 4.2 / max 7.4 mm in model space at the toes, the
# per-bone errors adding up along the chain)
SET_MAX = 11  # sets a weapon needs at most per hand (the index row: u32 weapon, u8 nr, nl, u8 sets[SET_MAX] x 2)

TEX_PIXELS = 16384  # a weapon texture's most pixels (128 x 128 T8: 16 KB): two drawn weapons cost what the baked
# Longsword's 128 x 256 did, so the player's VRAM row (gs_budget.h GSB_CHR_PLAYER_KB 520, every row at its measured
# peak) holds both hands
# The quivers (the ammo's equipModelId): two more textures in the player's VRAM row, paid for by the eyes' (export_model.py
# HEAD_TEX_H)
QUIVER_PIXELS = {1399: 4096, 1700: 4096}
SFX_PIXELS = 2048  # an arrow / bolt in flight: a pixel or two thick on screen
LOD2 = export_model.LOD2


def fit_texture(dds, most=TEX_PIXELS):
    """(w, h, CLUT, indices) of a weapon diffuse, as export_model's MeshBuilder.texture but capped at `most` pixels"""
    from PIL import Image
    dec = souls.dds_decode(dds, 256)
    if not dec:  # BC7 and other formats dds_decode does not take: through bcdec, alpha dropped
        rgba = souls.dds_decode_rgba(dds, 256)
        if not rgba:
            return None
        w, h, px = rgba
        dec = (w, h, bytes(px[i] for i in range(len(px)) if i % 4 != 3))
    w, h, rgb = dec
    if w < 128:  # (quantize widens it: PSMT8 wants a buffer width of 128)
        img = resample.resize(Image.frombytes("RGB", (w, h), rgb), (128, h * 128 // w), Image.BILINEAR)
        w, h, rgb = 128, h * 128 // w, img.tobytes()
    if w * h > most:  # halved on both sides while wider than 128, then squashed along its length
        nw, nh = w, h
        while nw * nh > most and nw > 128:
            nw, nh = nw // 2, max(1, nh // 2)
        nh = min(nh, max(1, most // nw))
        img = resample.resize(Image.frombytes("RGB", (w, h), rgb), (nw, nh), Image.BILINEAR)
        w, h, rgb = nw, nh, img.tobytes()
    return export_model.quantize(w, h, rgb)


class WeaponMesh(export_model.MeshBuilder):
    tex_pixels = TEX_PIXELS

    def texture(self, name, dds):
        if dds and name not in self.tex_index:
            q = fit_texture(dds, self.tex_pixels)
            if q:
                self.tex_index[name] = len(self.textures)
                self.textures.append(q)
        return self.tex_index.get(name, -1)


def weapon_entry(game, model, common, keys=()):
    """the m<model> chunk file's bytes, None when the game has no such part; keys: the player anims' (weapon_moves.key)
    whose clips a moving weapon needs"""
    path = f"{game}/parts/WP_A_{model:04d}.partsbnd.dcx"
    if not os.path.exists(path):
        return None
    files = {souls.basename(n): d for _, n, d in souls.bnd3(souls.read(path))}
    part = f"WP_A_{model:04d}"
    if f"{part}.flver" not in files:
        return None
    tex = souls.tpf(files[f"{part}.tpf"]) if f"{part}.tpf" in files else {}
    return mesh_entry(files[f"{part}.flver"], tex, common, files.get(f"{part}_1.flver"),
                      QUIVER_PIXELS.get(model, TEX_PIXELS), files.get(f"{part}.anibnd"), keys)


SFX_MODEL = 10000  # the m<key> entry of an effect model sNNNNN (an arrow / bolt in flight): key = SFX_MODEL + NNNNN


def sfx_model_entry(lib, mid, common):
    """the m<SFX_MODEL + mid> chunk file of effect model s<mid> (the CommonEffects bundle's flver and its tpf), None
    when there is none"""
    fb = lib._flver.get(f"s{mid:05d}")
    if fb is None:
        return None
    tex = {}
    for m in souls.flver(fb)["meshes"]:
        d = lib._tpf.get(m["diffuse"])
        if d is not None:
            tex.update(souls.tpf(d))
    return mesh_entry(fb, tex, common, tex_pixels=SFX_PIXELS)


def bullet_models(lib, P, bullets):
    """{Bullet row id: (model key, (sx, sy, sz), tracer)} for the rows whose sfxId_Bullet effect draws a model (FFX
    action 61 ModelID: the arrow s01600, the bolt s01700) at its constant scale; tracer: its action 40 as (TrailMaxTime,
    (Scale1Y, Scale2Y), [r, g, b, a] 0..0x80), or None. Alpha: ColorA x ColorModA x ColorModMult as it is (the arrow's
    0.1: live DSR's streak is that faint; the weapon trail's TRAIL_GAIN is for its own tracer)"""
    import ffx
    def val(d, k, dflt=1.0):
        import export_effects
        f = export_effects._f(d, k)
        if f is not None:
            v = ffx.field_eval(f, 0.0)
            return v[0] if isinstance(v, list) else v
        v = d.get(k)
        return v if isinstance(v, (int, float)) else dflt
    out = {}
    for b in bullets:
        e = lib.effect(P["Bullet"][b][1]["sfxId_Bullet"])
        model, tracer = None, None
        for d in (e.datas.values() if e else ()):
            if d.get("sub") == 61 and d.get("ModelID", -1) > 0 and not model:
                model = (SFX_MODEL + d["ModelID"], tuple(round(val(d, k), 3) for k in ("ScaleX", "ScaleY", "ScaleZ")))
            elif d.get("sub") == 40 and not tracer:
                a = val(d, "ColorA") * val(d, "ColorModA") * val(d, "ColorModMult")
                rgb = [min(0x80, round(0x80 * val(d, f"Color{c}") * val(d, f"ColorMod{c}"))) for c in "RGB"]
                tracer = (round(float(val(d, "TrailMaxTime", 0.3)), 3),
                          (round(val(d, "Scale1Y"), 3), round(val(d, "Scale2Y"), 3)), rgb + [min(0x80, round(0x80 * a))])
        if model:
            out[b] = model + (tracer,)
    return out


REST = 10000  # the clip DSR plays on a weapon while its player anim has none (FUN_140208a50)


def own_anims(anibnd, keys):
    """a moving weapon's (bone names, parents, reference pose, {clip key: (frames, half frames)}) from its .anibnd: the
    clips of the player anims `keys` and REST's first frame (live DSR, 2026-12-27: a weapon at rest holds it at 0)"""
    files = souls.bnd3(anibnd)
    skel = next(d for _, n, d in files if "skeleton" in n.lower())
    names, parents, ref = export_model.ha.skeleton(skel)
    clips = {}
    for i, n, d in files:
        if d is skel or not n.lower().endswith(".hkx") or (i not in keys and i != REST):
            continue
        nf, frames = bake(d, ref)
        half = bake(d, ref, [f + 0.5 for f in range(nf - 1)])[1] if nf > 1 and i != REST else None
        clips[i] = (frames[:1] if i == REST else frames, half)
    return names, parents, ref, clips


def in_part_space(part, m):
    """the mesh with its vertices in the part's space: a non-skinned one's (dynamic 0) are relative to its default bone
    (souls.flver_bind_world), which a dozen weapons turn or move (the bolt case, WP_A_0220 / 0267 / 0274 / 0300 ...)"""
    b = m["default_bone"]
    if m["dynamic"] or b < 0:
        return m
    o = export_model.bone_to_model(part["bones"], b, (0.0, 0.0, 0.0))
    V = dict(m["verts"])
    V["pos"] = [export_model.bone_to_model(part["bones"], b, p) for p in V["pos"]]
    if V["normal"]:
        V["normal"] = [tuple(c - k for c, k in zip(export_model.bone_to_model(part["bones"], b, n[:3]), o))
                       for n in V["normal"]]
    return dict(m, verts=V)


def mesh_entry(fb, tex, common, scabbard=None, tex_pixels=TEX_PIXELS, anibnd=None, keys=()):
    """a WPNM chunk file from a flver and its textures: MODL its mesh (bones "w", with a scabbard's flver "s", and a
    moving weapon's own), DUMY its dummy polys"""
    F = souls.flver(fb)
    names, parents, ref = ["w"], [-1], [((0.0, 0.0, 0.0), (0.0, 0.0, 0.0, 1.0))]
    if scabbard:
        names, parents, ref = names + ["s"], parents + [-1], ref * 2
    clips, first = {}, len(names)
    if anibnd:
        sn, sp, sr, own = own_anims(anibnd, keys)
        roots = [(r[1], r[0]) for r in ref]
        clips = {k: tuple(v and [roots + pose for pose in v] for v in c) for k, c in own.items()}
        names, parents = names + sn, parents + [p + first if p >= 0 else 0 for p in sp]
        ref = [r[:2] for r in ref] + [r[:2] for r in sr]
    bw = export_model.bind_world(F["bones"])
    mb = WeaponMesh({n: i for i, n in enumerate(names) if i >= first})
    mb.tex_pixels = tex_pixels
    parts = [F] + ([souls.flver(scabbard)] if scabbard else [])
    for bone, part, m in ((i, p, m) for i, p in enumerate(parts) for m in p["meshes"]):
        fs = [f for f in m["facesets"] if f[0] == LOD2] or [f for f in m["facesets"] if not f[0] & 0x80000000]
        if not fs:
            continue
        d = tex.get(m["diffuse"]) or common.get(m["diffuse"])
        col = (souls.dds_average(d) if d else None) or (160, 160, 160)
        col = tuple(min(255, int(c * 2.2)) for c in col)  # (as the baked Longsword: an averaged blade reads dark)
        ti = mb.texture(m["diffuse"], d)
        spec = tex.get(m["diffuse"] + "_s") or common.get(m["diffuse"] + "_s")
        moving = anibnd and bone == 0 and m["dynamic"]
        mb.add(part, bw, in_part_space(part, m), fs[0], ti, col, None if moving else bone, spec=spec)
    mdl = None  # (Fists' part has dummies and no mesh)
    if mb.tris:
        fd, tmp = tempfile.mkstemp(suffix=".bin")
        os.close(fd)
        try:
            export_model.write_model(tmp, names, parents, ref, mb, [(k, clips[k][0]) for k in sorted(clips)],
                                     vr={k: c[1] for k, c in clips.items()})
            mdl = open(tmp, "rb").read()
        finally:
            os.remove(tmp)
    dummies = {}
    for i in range(struct.unpack_from("<i", fb, 0x14)[0]):
        o = 0x80 + 0x40 * i
        ref_id, parent = struct.unpack_from("<hh", fb, o + 0x1C)
        p = export_model.bone_to_model(F["bones"], parent, struct.unpack_from("<3f", fb, o))
        bone, at = mb.skeleton_bone(F, struct.unpack_from("<h", fb, o + 0x2C)[0])  # (it follows its attach bone)
        dummies.setdefault(ref_id, (bone, export_model.to_local(bw[at], p) if at >= 0 else p))
    if not mdl and not dummies:
        return None
    dumy = b"".join(struct.pack("<hh3f", d, dummies[d][0], *(round(c, 4) for c in dummies[d][1])) for d in sorted(dummies))
    chunks = ([("MODL", 1, mdl, 128)] if mdl else []) + [("DUMY", 1, dumy)]
    return chunkfile.pack("WPNM", chunks), len(mb.tris), [(t[0], t[1]) for t in mb.textures]


def bake(hkx, ref, at=None):
    """a Havok clip -> [frames][bones] (q xyzw, t xyz) on the skeleton's reference pose (export_model.bake), at its
    integer frames or at the float frames `at`"""
    nf, fps, t2b, frames = export_model.ha.animation(hkx, at)
    out = []
    for row in frames:
        pose = [(r[1], r[0]) for r in ref]
        for track, bone in enumerate(t2b):
            if 0 <= bone < len(pose):
                t, q, _ = row[track]
                pose[bone] = (q, t)
        out.append(pose)
    return nf, out


def set_entry(inv, s, entries, sk, ref):
    """the s<set> chunk file: ANIM v1 the set's AnimData (an AnimSet gamedata blob of player.gd's layout, so the ELF
    checks it as it does player.gd), CLIP v1 their clips as VR anim entries (tools/anim_vr.py, 2.5 mm), each clip
    once, then 12 zero bytes -> (bytes, clips, tracks over budget)"""
    recs = [export_player.anim_record(inv, e) for e in entries]
    anim = gamedata.blob("player", export_player.ANIMSET, {"anims": recs, "nanims": len(recs)})
    clips, unmet = bytearray(), []
    for (cs, cx), _ in weapon_moves.clips(entries):
        hkx = inv.hkx(cs, cx)
        nf, frames = bake(hkx, ref)
        half = bake(hkx, ref, [f + 0.5 for f in range(nf - 1)])[1] if nf > 1 else None
        rep = []
        clips += anim_vr.encode(weapon_moves.key(cs, cx), frames, sk, VR_MM, half, rep)
        unmet += [(weapon_moves.key(cs, cx), b, k) for b, k in rep]
    clips += bytes(12)
    return chunkfile.pack("WSET", [("ANIM", 1, anim), ("CLIP", 1, bytes(clips))]), len(weapon_moves.clips(entries)), unmet


def variation_entry(P, v, models=None):
    """the v<variation> chunk file: VROW v1 an VariationRows gamedata blob of combat.gd's layout (export_combat.py):
    the variation's BehaviorParam_PC rows and the AtkParam_Pc rows they name"""
    beh, atk = P["BehaviorParam_PC"], P["AtkParam_Pc"]
    rows = sorted(k for k in beh if 100000000 + v * 1000 <= k < 100000000 + v * 1000 + 1000)
    if not rows:
        return None
    bl = P["Bullet"]
    bullets = sorted({b for k in rows if beh[k][1]["refType"] == 1
                      for b in export_combat.bullet_chain(bl, beh[k][1]["refId"])})
    refs = sorted(({beh[k][1]["refId"] for k in rows if beh[k][1]["refType"] == 0} |
                   {bl[b][1]["atkId_Bullet"] for b in bullets}) & set(atk))
    value = {"rows": [export_combat.behavior_value(beh, k) for k in rows], "nrows": len(rows),
             "atk": [export_combat.atk_value(atk, r) for r in refs] or [export_combat.atk_value(atk, None)],
             "natk": len(refs),
             "bullets": [export_combat.bullet_value(bl, b, (models or {}).get(b)) for b in bullets] or
                        [export_combat.bullet_empty()],
             "nbullets": len(bullets)}
    sp = P["SpEffectParam"]
    sps = sorted({bl[b][1][f] for b in bullets for f in ("spEffectId0", "spEffectIDForShooter")} & set(sp))
    value["sp"] = [export_combat.sp_value(sp, k) for k in sps] or [export_combat.sp_value(sp, None)]
    value["nsp"] = len(sps)
    return chunkfile.pack("WVAR", [("VROW", 1, gamedata.blob("combat", export_combat.VARROWS, value))])


def models(P):
    """every weapon model the game's weapons use (EquipParamWeapon equipModelId), sorted"""
    return sorted({f["equipModelId"] for _, f in P["EquipParamWeapon"].values() if f["equipModelId"] > 0})


def main():
    game, out = sys.argv[1], sys.argv[2]
    P = souls.game_params(game)
    common = souls.tpf(souls.read(f"{game}/parts/{export_model.COMMON_TPF}"))
    tmpdir = tempfile.mkdtemp()
    items, total, ent = [], {"m": 0, "s": 0, "v": 0}, {}

    def add(name, blob):
        path = os.path.join(tmpdir, f"{name}.bin")
        open(path, "wb").write(blob)
        items.append(f"{name}=raw:{path}")
        total[name[0]] = total.get(name[0], 0) + len(blob)
        ent[name] = len(blob)

    inv = weapon_moves.Inventory(game)
    hands, parts = {}, {}
    base, sets, _ = weapon_moves.exports(inv, P, hands, parts)
    # (what an action plays: DSR gives a weapon no anim while its player stands or walks)
    keys = {e["key"] for es in (base, *sets.values()) for e in es if not e["loop"] or "HOLD" in e["name"]}
    for m in models(P):
        got = weapon_entry(game, m, common, keys)
        if not got:
            print(f"WP_A_{m:04d}: none")
            continue
        blob, ntri, texs = got
        add(f"m{m:04d}", blob)
        print(f"WP_A_{m:04d}: {ntri} tris, textures {texs}, {len(blob)} B")
    anibnd = {souls.basename(n): d for _, n, d in souls.bnd3(souls.read(f"{game}/chr/c0000.anibnd.dcx"))}
    sk = anim_vr.Skeleton(*export_model.ha.skeleton(anibnd["Skeleton.hkx"]))
    _, _, ref = export_model.ha.skeleton(anibnd["Skeleton.hkx"])
    sizes = {}
    for (s, side), lst in sorted(parts.items()):
        entries = [lst[k] for k in sorted(lst)]
        blob, nclips, unmet = set_entry(inv, s, entries, sk, ref)
        name = f"{'s' if side == 'R' else 'l'}{s:03d}"
        add(name, blob)
        sizes[name] = len(blob)
        print(f"{name}: {len(entries)} anims, {nclips} clips, {len(blob)} B" +
              (f" ({len(unmet)} tracks over budget: {unmet[:4]})" if unmet else ""))
    for x in weapon_moves.GESTURES:
        blob, _, unmet = set_entry(inv, 0, [weapon_moves.gesture(inv, x)], sk, ref)
        add(f"g{x:04d}", blob)
        print(f"g{x:04d}: {len(blob)} B" + (f" ({len(unmet)} tracks over budget)" if unmet else ""))
    # (the ammo's too: a bow / crossbow shoots by its ammo's rows, FUN_140341670; weapres loads them with the bow)
    variations = sorted({f["behaviorVariationId"] for _, f in weapon_moves.all_weapons(P)} |
                        {f["behaviorVariationId"] for i, (_, f) in P["EquipParamWeapon"].items()
                         if i % 1000 == 0 and f["weaponCategory"] in (13, 14)})
    # the bullets' models (an arrow / bolt in flight: its sfxId_Bullet effect's model, src/bullet.c draws it)
    import export_effects
    lib = export_effects.Library(game, "m10_02_00_00")
    beh, bl = P["BehaviorParam_PC"], P["Bullet"]
    all_bullets = sorted({b for v in variations for k in beh if 100000000 + v * 1000 <= k < 100000000 + v * 1000 + 1000
                          and beh[k][1]["refType"] == 1 for b in export_combat.bullet_chain(bl, beh[k][1]["refId"])})
    bmodels = bullet_models(lib, P, all_bullets)
    for key in sorted({m[0] for m in bmodels.values()}):
        got = sfx_model_entry(lib, key - SFX_MODEL, common)
        if got:
            add(f"m{key:04d}", got[0])
            print(f"s{key - SFX_MODEL:05d} (bullet model): {got[1]} tris, {len(got[0])} B")
    for v in variations:
        blob = variation_entry(P, v, bmodels)
        if blob:
            add(f"v{v:05d}", blob)
    hand = b""
    for wid, _ in weapon_moves.all_weapons(P):
        r, l = hands.get(wid, ([], []))
        assert len(r) <= SET_MAX and len(l) <= SET_MAX and all(0 < s < 256 for s in r + l), (wid, r, l)
        hand += (struct.pack("<IBB", wid, len(r), len(l)) + bytes(r) + bytes(SET_MAX - len(r)) + bytes(l) +
                 bytes(SET_MAX - len(l)))
    add("index", chunkfile.pack("WIDX", [("HAND", 1, hand)]))
    # (the budget before the pack: a failed check leaves no weapons.pak that a later make would take as up to date)
    # a held bow / crossbow loads its two ammo slots' variations and their bullets' models too (src/weapres.c wanted)
    ammo = {}
    for i, (_, f) in P["EquipParamWeapon"].items():
        if i % 1000 == 0 and f["weaponCategory"] in (13, 14):  # arrows (a bow's, 10), bolts (a crossbow's, 11)
            v = f["behaviorVariationId"]
            bs = {b for k in beh if 100000000 + v * 1000 <= k < 100000000 + v * 1000 + 1000
                  and beh[k][1]["refType"] == 1 for b in export_combat.bullet_chain(bl, beh[k][1]["refId"])}
            keys = {f"v{v:05d}"} | {f"m{bmodels[b][0]:04d}" for b in bs if b in bmodels}
            ammo.setdefault(10 if f["weaponCategory"] == 13 else 11, []).append(keys)
    over = budget(P, hands, ent, ammo)
    if not over:
        pack.main([out] + items, log=lambda s: None)
    elif os.path.exists(out):
        os.unlink(out)
    for f in os.listdir(tmpdir):
        os.remove(os.path.join(tmpdir, f))
    os.rmdir(tmpdir)
    if over:
        return 1
    # what a weapon costs held right (two-handing included) / held left, for the reserved region's size
    ws = [w for w, _ in weapon_moves.all_weapons(P) if w in hands]
    per = sorted(sum(sizes[f"s{s:03d}"] for s in hands[w][0]) for w in ws)
    pel = sorted(sum(sizes[f"l{s:03d}"] for s in hands[w][1]) for w in ws)
    print(f"{out}: {len(items)} entries: models {total['m']} B, sets {total['s'] + total.get('l', 0)} B ({len(parts)} "
          f"parts of {len(sets)} sets), variations {total['v']} B; a weapon's sets held right: median "
          f"{per[len(per) // 2]} B, max {per[-1]} B; held left: median {pel[len(pel) // 2]} B, max {pel[-1]} B")
    return 0


def region_kb():
    """src/weapres.h WR_REGION_KB: the region weapres reserves at boot"""
    src = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "ps2", "proto", "src", "weapres.h")
    m = re.search(r"#define WR_REGION_KB (\d+)", open(src).read())
    return int(m.group(1))


def budget(P, hands, ent, ammo=None):
    """The region must hold any loadout's held weapons (src/weapres.c never reads them into the heap: a held weapon
    waits for room): over every right x left pairing, the right weapon's held-right sets and the left one's held-left
    sets (shared sets once) plus both models and variations, each entry in whole 4 KB pages; a held bow / crossbow also
    its two ammo slots' variations and bullet models (ammo: {weapon category: [entry keys of one ammo]}), the heaviest
    pair; and both quivers (arrows and bolts can be equipped with any weapon). Over the region: the build fails (1). The rest of the region is the d-pad swap's prefetch and an old weapon's
    anims still playing."""
    pg = lambda n: (n + 4095) // 4096 * 4  # noqa: E731  (KB)
    kb = lambda keys: sum(pg(ent[k]) for k in keys)  # noqa: E731
    worst_ammo = {}
    for cat, kinds in (ammo or {}).items():
        ks = [k & set(ent) for k in kinds]
        worst_ammo[cat] = max((ks[a] | ks[b] for a in range(len(ks)) for b in range(a, len(ks))), key=kb, default=set())
    def need(w, f, side):
        pre = "s" if side == "R" else "l"
        e = {f"{pre}{s:03d}" for s in hands.get(w, ([], []))[0 if side == "R" else 1]}
        e |= {f"m{f['equipModelId']:04d}", f"v{f['behaviorVariationId']:05d}"}
        e |= worst_ammo.get(f["weaponCategory"], set())
        return {k for k in e if k in ent}
    ws = weapon_moves.all_weapons(P)
    R = [(w, need(w, f, "R")) for w, f in ws if f["rightHandEquipable"]]
    L = [(w, need(w, f, "L")) for w, f in ws if f["leftHandEquipable"]]
    quivers = {k for k in (f"m{m:04d}" for m in QUIVER_PIXELS) if k in ent}
    worst, at = 0, None
    for rw, re_ in R:
        for lw, le in L:
            n = kb(re_ | le | quivers)
            if n > worst:
                worst, at = n, (rw, lw)
    room = region_kb()
    print(f"weapons budget: the heaviest loadout {at[0]} + {at[1]} needs {worst} KB of the {room} KB region "
          f"({room - worst} KB for the prefetch and the anims still playing)")
    if worst > room:
        print(f"weapons budget: FAIL: over the region by {worst - room} KB (raise WR_REGION_KB or shrink the sets)")
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
