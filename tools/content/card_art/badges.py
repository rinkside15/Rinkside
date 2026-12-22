"""badges.py <tier ...>: the level badges' emblems (online/client/ui/nhl_level_badge.cpp), rendered to $CARD_OUT/badge_<tier>.png and,
with every gem lit, badge_<tier>_lit.png. One unit is the game's `r`; the picture is 3 x 3 units round the badge's centre.
The game draws the number, so the middle of the shield stays plain and dark."""
from studio import *

PI = math.pi
SHIELD = [(-.60, 1.00), (.60, 1.00), (.86, .74), (.86, -.22), (0, -1.00), (-.86, -.22), (-.86, .74)]
GEMS = [(-.255 + .17 * i, -.46) for i in range(4)]  # nhl_level_badge.cpp lights them
#        metal: light, mid, dark; roughness   enamel   gems     glowing gems
TIERS = {
    "bronze": dict(metal=("#F0A468", "#B8683A", "#5E3018"), rough=.34, field="#2A150C", gem="#FF9A3A"),
    "silver": dict(metal=("#FFFFFF", "#C4CDD8", "#6A7480"), rough=.20, field="#13202F", gem="#8FD0FF"),
    "gold": dict(metal=("#FFDC78", "#F0AC28", "#9A5F0C"), rough=.18, field="#2B1405", gem="#FF3A2A"),
    "platinum": dict(metal=("#F0FFFC", "#A4DED4", "#3C8A86"), rough=.14, field="#04282A", gem="#2AFFD0"),
    "diamond": dict(metal=("#F4F8FF", "#A9C2FF", "#4A50D0"), rough=.08, field="#0E0C3C", gem="#7AB0FF"),
    "legend": dict(metal=("#FFE08A", "#F5A820", "#8A4606"), rough=.15, field="#0A0604", gem="#FF5A12"),
}


def inset(poly, d):
    """A convex outline moved inwards by d."""
    n, out = len(poly), []
    area2 = sum(poly[i][0] * poly[(i + 1) % n][1] - poly[(i + 1) % n][0] * poly[i][1] for i in range(n))
    sign = 1 if area2 > 0 else -1
    for i in range(n):
        lines = []
        for a, b in ((poly[i - 1], poly[i]), (poly[i], poly[(i + 1) % n])):
            dx, dy = b[0] - a[0], b[1] - a[1]
            L = math.hypot(dx, dy)
            nx, ny = -dy / L * sign, dx / L * sign
            lines.append((nx, ny, nx * a[0] + ny * a[1] + d))
        (a1, b1, c1), (a2, b2, c2) = lines
        det = a1 * b2 - a2 * b1
        out.append(((c1 * b2 - c2 * b1) / det, (a1 * c2 - a2 * c1) / det))
    return out


def mesh(vs, fs, m, bev=0):
    me = bpy.data.meshes.new("b")
    me.from_pydata(vs, [], fs)
    b = bmesh.new()
    b.from_mesh(me)
    bmesh.ops.remove_doubles(b, verts=b.verts, dist=1e-5)
    bmesh.ops.recalc_face_normals(b, faces=b.faces)
    b.to_mesh(me)
    b.free()
    o = new("b", me)
    me.materials.append(m)
    if bev:
        q = o.modifiers.new("b", "BEVEL")
        q.width, q.segments, q.limit_method, q.angle_limit = bev, 3, "ANGLE", .35
        for p in me.polygons:
            p.use_smooth = True
        q.harden_normals = True
    return o


def sweep(poly, profile, m, bev=.006, cap=False):
    """The outline drawn as a moulding: `profile` is (how far in, how far forward)."""
    n, vs, fs = len(poly), [], []
    for d, y in profile:
        vs += [(x, -y, z) for x, z in (inset(poly, d) if d else poly)]
    for r in range(len(profile) - 1):
        fs += [(r * n + i, r * n + (i + 1) % n, (r + 1) * n + (i + 1) % n, (r + 1) * n + i) for i in range(n)]
    if cap:
        fs.append(tuple((len(profile) - 1) * n + i for i in range(n)))
    return mesh(vs, fs, m, bev)


def blade(root, tip, width, y, m, bow=.0, ridge=.05, blunt=.35, notch=True):
    """A feather, leaf or shard: from root to tip, a ridge down the middle, bowed sideways."""
    a, b = Vector(root), Vector(tip)
    along = b - a
    side = Vector((-along.y, along.x)).normalized()
    n, vs, fs = 14, [], []
    for i in range(n):
        t = i / (n - 1)
        c = a + along * t + side * bow * math.sin(PI * t)
        w = width * (blunt + (1 - blunt) * math.sin(PI * min(1, t * 1.25) * .5)) * (1 - max(0, (t - .55) / .45) ** 2.2)
        cut = .82 if notch and i in (6, 9) else 1
        for k, f in ((side * w * cut, 0), (Vector((0, 0)), ridge * (1 - .6 * t)), (side * -w, 0)):
            vs.append((c.x + k.x, -(y + f), c.y + k.y))
        if i:
            q = 3 * (i - 1)
            fs += [(q, q + 1, q + 4, q + 3), (q + 1, q + 2, q + 5, q + 4)]
    o = mesh(vs, fs, m)
    s = o.modifiers.new("t", "SOLIDIFY")
    s.thickness = .018
    return o


def gem(x, z, r, y, m, sides=4, tall=1.0, turn=0):
    """A cut stone: a table, a crown, a girdle."""
    ring = lambda k, f: [(x + k * r * math.sin(2 * PI * i / sides + turn), -(y + f), z + k * r * tall * math.cos(2 * PI * i / sides + turn)) for i in range(sides)]
    vs = ring(1, 0) + ring(.92, r * .22) + ring(.52, r * .55)
    fs = [(a * sides + i, a * sides + (i + 1) % sides, (a + 1) * sides + (i + 1) % sides, (a + 1) * sides + i) for a in (0, 1) for i in range(sides)]
    return mesh(vs, fs + [tuple(2 * sides + i for i in range(sides))], m)


def both(f):
    for s in (-1, 1):
        f(s)


def badge(tier, lit):
    T = TIERS[tier]
    rank = list(TIERS).index(tier)
    light, mid, dark = T["metal"]
    metal = lambda name, c, r: bump(mat(name, c, r, 1.0), 42, .10, 3, stretch=(1, 1, 5), dist=.01)
    hi, md, dk = metal("hi", light, T["rough"]), metal("md", mid, T["rough"] + .04), metal("dk", dark, T["rough"] + .12)
    if tier == "bronze":  # beaten by hand
        md = bump(mat("md", mid, .36, 1.0), 9, .35, 2, "voronoi", dist=.02)
    stone = mat("stone", T["gem"], .03, 0, Transmission_Weight=.35, IOR=2.0, Coat_Weight=1.0, Emission_Color=T["gem"], Emission_Strength=.55)
    black = mat("black", "#050507", .5, 0, Specular_IOR_Level=.3)

    # --- The shield: a moulded rim round a dark enamel field
    sweep(SHIELD, [(-.012, -.10), (-.012, .03), (.0, .06), (.022, .085)], dk)
    sweep(SHIELD, [(.018, .07), (.035, .125), (.062, .14), (.092, .115), (.104, .075)], md if tier in ("bronze", "legend") else hi)
    sweep(SHIELD, [(.100, .07), (.112, .07), (.118, .06)], black)
    sweep(SHIELD, [(.116, .06), (.128, .10), (.150, .10), (.172, .03)], hi)
    field = mat("field", T["field"], .6, 0, Specular_IOR_Level=.25)
    sweep(SHIELD, [(.165, .035), (.17, .035)], field, 0, cap=True)
    # Rays from behind the number, cut shallow into the enamel, and the faceoff circle with its hash marks.
    ray = mat("ray", dark, .35, .8)
    inner = inset(SHIELD, .19)
    for i in range(28):
        a = 2 * PI * (i + .5) / 28
        d = Vector((math.sin(a), math.cos(a)))
        far = 9
        for j in range(len(inner)):  # to the field's edge
            p, q = Vector(inner[j]), Vector(inner[(j + 1) % len(inner)])
            e = q - p
            det = d.x * -e.y + d.y * e.x
            if abs(det) > 1e-6:
                o = p - Vector((0, .10))
                t, u = (o.x * -e.y + o.y * e.x) / det, (d.x * o.y - d.y * o.x) / det
                if t > 0 and -.001 <= u <= 1.001:
                    far = min(far, t)
        if far > .60:
            s = Vector((d.y, -d.x)) * .008
            A, B = Vector((0, .10)) + d * .56, Vector((0, .10)) + d * (far - .01)
            mesh([(A.x, -.037, A.y), (B.x + s.x * 1.8, -.037, B.y + s.y * 1.8), (B.x - s.x * 1.8, -.037, B.y - s.y * 1.8)], [(0, 1, 2)], ray)
    tube([(.50 * math.sin(2 * PI * i / 40), -.042, .10 + .50 * math.cos(2 * PI * i / 40)) for i in range(40)], .017, md, cyc=True)
    both(lambda s: [box((s * .575, -.045, .10 + dz), (.12, .03, .03), md, bev=.008) for dz in (-.11, .11)])

    # LVL on its own little plate, breaking the circle.
    plate = [(-.27, .735), (.27, .735), (.21, .505), (-.21, .505)]
    sweep(plate, [(-.0, .03), (.0, .075), (.012, .085), (.026, .085), (.032, .07)], hi)
    sweep(plate, [(.028, .07), (.03, .07)], black, 0, cap=True)
    word = text("LVL", (0, -.078, .618), .215, mat("word", light, .4, .3, Emission_Color=light, Emission_Strength=.55), ext=.008, bev=.003, font=f"{REPO}/shared/assets/branding/fonts/Archivo-ExtraBold.ttf")

    # The four gems for the way through the tier, in their settings.
    for x, z in GEMS:
        dia = [(x, z + .098), (x + .078, z), (x, z - .098), (x - .078, z)]
        sweep(dia, [(0, .03), (.004, .075), (.014, .082), (.022, .06)], hi, .003)
        m = mat("lit", T["gem"], .1, 0, Emission_Color=T["gem"], Emission_Strength=.85) if lit else mat("unlit", "#0C0E14", .12, .3, Coat_Weight=1.0)
        gem(x, z, .058, .045, m, 4, 1.28)
    # The foot of the field: a chevron under the gems.
    both(lambda s: box((s * .075, -.045, -.665), (.17, .03, .028), md, (0, s * -42, 0), .006))
    # Studs on the rim's corners.
    for x, z in inset(SHIELD, .062):
        cyl((x, -.142, z), .034, .03, hi if rank else dk, (90, 0, 0), .010, 24)
        if rank >= 2:
            gem(x, z, .020, .155, stone, 6)

    # --- Behind it
    if rank >= 1:  # wings: long feathers, then short ones over them
        long_ = [((.62, .52), (1.25, .985), .115), ((.66, .42), (1.265, .70), .110), ((.68, .28), (1.235, .44), .102), ((.68, .14), (1.15, .20), .094), ((.68, .0), (1.03, -.02), .084)]
        short = [((.66, .60), (1.02, .86), .080), ((.70, .47), (1.05, .63), .078), ((.70, .33), (1.03, .42), .074), ((.70, .19), (.98, .22), .068)]
        ice = mat("ice", "#8FB4FF", .05, .55, Coat_Weight=1.0, Emission_Color="#3A50FF", Emission_Strength=.18)
        a, b = {"diamond": (ice, hi), "legend": (dk, md), "gold": (md, hi), "silver": (md, hi), "platinum": (dk, hi)}[tier]
        both(lambda s: [blade((s * p[0], p[1]), (s * q[0], q[1]), w, -.10 + .012 * i, a, s * .035, .05) for i, (p, q, w) in enumerate(long_[::-1])])
        both(lambda s: [blade((s * p[0], p[1]), (s * q[0], q[1]), w, -.075 + .010 * i, b, s * .025, .045) for i, (p, q, w) in enumerate(short[::-1])])
    if tier in ("gold", "legend"):  # laurel up both sides from the foot
        def laurel(s):
            P = [Vector((s * x, z)) for x, z in ((.10, -1.06), (.36, -.92), (.62, -.70), (.84, -.46), (.97, -.20))]
            tube([(p.x, .02, p.y) for p in P], .018, dk)
            for i in range(9):
                t = i / 8 * 3.99
                c = P[int(t)].lerp(P[int(t) + 1], t % 1)
                d = (P[int(t) + 1] - P[int(t)]).normalized()
                n = Vector((d.y, -d.x)) * s
                blade(c, c + d * .17 + n * .10, .042, .0 + .003 * i, hi, 0, .03, .2, False)
                blade(c, c + d * .18 - n * .05, .040, -.02 + .003 * i, md, 0, .03, .2, False)
        both(laurel)
    if rank >= 3:  # crossed sticks
        shaft = {"platinum": mat("shaft", "#E8F4F2", .25, .6, Coat_Weight=1), "diamond": mat("shaft", "#C6D2F2", .25, .5, Coat_Weight=1), "legend": mat("shaft", "#A8703A", .3, 0, Coat_Weight=.5)}[tier]
        tape = bump(mat("tape", "#F2F2EE" if tier != "platinum" else "#20242A", .85), 60, .5, 2, "wave", dist=.01)
        def stick(s):
            top, y = Vector((-1.03 * s, 1.12)), .17 if s > 0 else .24
            d = Vector((.657 * s, -.754))
            L = 2.60  # to where the shaft becomes the blade
            ang = math.degrees(math.atan2(d.x, -d.y))
            at = lambda k: (top.x + d.x * k, y, top.y + d.y * k)
            box(at(L / 2), (.088, .07, L), shaft, (0, -ang, 0), .018)
            box(at(.0), (.125, .10, .055), tape, (0, -ang, 0), .02)  # the knob, then the grip's wraps
            for k in range(8):
                box(at(.055 + .042 * k), (.104, .084, .036), tape, (0, -ang - 7 * s, 0), .010)
            for k, w, m in ((.43, .05, md), (.48, .018, hi), (L - .52, .10, md), (L - .44, .02, hi), (L - .60, .02, hi)):
                box(at(k), (.094, .076, w), m, (0, -ang, 0), .010)
            # The blade: out of the shaft in one curve, along the ice, up round the toe.
            P = [(.560, -.775), (.628, -.712), (.700, -.800), (.775, -.872), (.880, -.905), (1.02, -.912), (1.16, -.900), (1.245, -.905), (1.285, -.950),
                 (1.282, -1.010), (1.225, -1.052), (1.08, -1.072), (.930, -1.074), (.815, -1.052), (.735, -.985), (.650, -.880)]
            out = []
            for i in range(len(P)):
                a, b, c, e = (Vector(P[(i + k) % len(P)]) for k in (-1, 0, 1, 2))
                for t in ((0,) if i == 0 else (0, .25, .5, .75)):
                    q = .5 * (2 * b + (c - a) * t + (2 * a - 5 * b + 4 * c - e) * t * t + (3 * b - a - 3 * c + e) * t ** 3)
                    out.append((s * q.x, q.y))
            sweep(out, [(0, -y - .035), (0, -y + .025), (.010, -y + .038)], shaft, 0, cap=True)
            for k in range(8):  # tape from the heel towards the toe, each wrap over the last
                x = .845 + .047 * k
                box((s * x, y + .001 * k, -.988 + .003 * (k - 4)), (.043, .092 + .002 * k, .176), tape, (0, s * 9, 0), .010)
        both(stick)
    if tier == "diamond":  # ice growing out from behind
        ice2 = mat("ice2", "#C4D8FF", .03, 0, Transmission_Weight=.55, IOR=1.7, Coat_Weight=1, Emission_Color="#5A7AFF", Emission_Strength=.35)
        for x, z, X, Z, w in [(.42, .90, .56, 1.24, .075), (.60, .84, .84, 1.12, .065), (.30, .92, .33, 1.16, .055), (.62, -.40, .98, -.56, .07), (.50, -.52, .82, -.76, .06), (.34, -.68, .50, -1.02, .055)]:
            both(lambda s: blade((s * x, z), (s * X, Z), w, -.03, ice2, 0, .06, .8, False))

    # --- On top: a peak with a stone, or the crown
    if tier in ("gold", "platinum", "diamond"):
        peak = [(-.34, .955), (-.20, 1.10), (0, 1.325), (.20, 1.10), (.34, .955), (0, .90)]
        peak = [(-.34, .955), (0, 1.325), (.34, .955), (0, .88)]
        sweep(peak, [(0, -.02), (0, .10), (.014, .135), (.036, .145), (.052, .10)], hi)
        sweep(peak, [(.045, .10), (.05, .10)], field, 0, cap=True)
        sweep([(.085 * math.sin(PI * i / 8), 1.085 + .105 * math.cos(PI * i / 8)) for i in range(16)], [(0, .10), (.003, .16), (.018, .165), (.024, .13)], md, .003)
        gem(0, 1.085, .066, .125, stone, 8, 1.25)
        both(lambda s: ball((s * .335, -.12, .955), .040, md, 24))
    if tier == "legend":
        pts = [(-.62, 1.24), (-.33, 1.325), (0, 1.405), (.33, 1.325), (.62, 1.24)]
        low = [(-.55, .93), (.55, .93)]
        vs = [low[0], (-.62, 1.24), (-.45, 1.09), (-.33, 1.325), (-.17, 1.10), (0, 1.405), (.17, 1.10), (.33, 1.325), (.45, 1.09), (.62, 1.24), low[1]]
        n = len(vs)
        mesh([(x, y, z) for y in (-.05, -.13) for x, z in vs], [tuple(range(n)), tuple(range(n, 2 * n))] + [(i, (i + 1) % n, (i + 1) % n + n, i + n) for i in range(n)], md, .014)
        for i, (x, z) in enumerate(pts):  # each point cut to a ridge
            L, R = vs[2 * i], vs[2 * i + 2] if 2 * i + 2 < n else vs[-1]
            mesh([(L[0], -.132, max(L[1], .96)), (x, -.135, z - .02), (R[0], -.132, max(R[1], .96)), ((L[0] + x + R[0]) / 3, -.185, z - .20)], [(0, 1, 3), (1, 2, 3), (2, 0, 3)], md)
        for x, z in pts:
            ball((x, -.09, z + .012), .046, hi, 24)
            gem(x * .93, z - .15, .036, .178, stone, 4, 1.7)
        for z, m, r in ((1.045, hi, .02), (.945, hi, .028)):
            tube([(x * .57, -.135 - .02 * (1 - x * x), z) for x in np.linspace(-1, 1, 9)], r, m)
        for i in range(7):
            gem(-.45 + .15 * i, .995, .030, .15, stone if i % 2 == 0 else mat("pearl", "#FFFFFF", .15, 0, Coat_Weight=1), 8 if i % 2 else 4, 1)


def surroundings():
    """What the metal reflects: a dim room straight ahead (every flat face mirrors that), lights above, warmth below."""
    n, l = bpy.context.scene.world.node_tree.nodes, bpy.context.scene.world.node_tree.links
    out = next(k for k in n if k.type == "OUTPUT_WORLD")
    tc, sx, r, b, lp, mix = (n.new("ShaderNode" + k) for k in ("TexCoord", "SeparateXYZ", "ValToRGB", "Background", "LightPath", "MixShader"))
    m = n.new("ShaderNodeMapRange")
    m.inputs["From Min"].default_value, m.inputs["From Max"].default_value = -1, 1
    stops = [(.0, "#B07A50"), (.22, "#C89868"), (.36, "#2A2422"), (.47, "#3A3C44"), (.53, "#6A707C"), (.60, "#A8B2C2"), (.70, "#FFFFFF"), (.80, "#5A6472"), (.90, "#E8F0FF"), (1, "#8090A8")]
    while len(r.color_ramp.elements) < len(stops):
        r.color_ramp.elements.new(.5)
    for e, (p, c) in zip(r.color_ramp.elements, stops):
        e.position = p
    for e, (p, c) in zip(r.color_ramp.elements, stops):
        e.color = (*rgb(c), 1)
    b.inputs[1].default_value = 1.25
    l.new(tc.outputs["Generated"], sx.inputs[0]), l.new(sx.outputs[2], m.inputs[0]), l.new(m.outputs[0], r.inputs[0]), l.new(r.outputs[0], b.inputs[0])
    l.new(lp.outputs["Is Glossy Ray"], mix.inputs[0]), l.new(n["Background"].outputs[0], mix.inputs[1]), l.new(b.outputs[0], mix.inputs[2]), l.new(mix.outputs[0], out.inputs[0])


def shoot_badge(tier, lit):
    random.seed(3)
    reset(1024, 1024, 24 if os.environ.get("Q") != "final" else 90, transparent=True)
    world("#8A96A8", .30)
    surroundings()
    badge(tier, lit)
    area((-3.5, -5, 5), (0, 0, 0), 2.2, 420, "#FFF6E8")
    area((4, -4, 1), (0, 0, 0), 2.5, 150, "#C8DAFF")
    area((0, -3, -5), (0, 0, 0), 3, 90, "#FFC890")
    area((0, 3, 4), (0, 0, .3), 2, 260)
    o = camera((0, -12, 0), (0, 0, 0))
    o.data.type, o.data.ortho_scale = "ORTHO", 3.0
    s = bpy.context.scene
    s.cycles.max_bounces = 6
    if os.environ.get("Q") != "final":
        s.render.resolution_x = s.render.resolution_y = 512
    if lit:  # only the gems' row
        s.render.use_border = True
        s.render.border_min_x, s.render.border_max_x, s.render.border_min_y, s.render.border_max_y = .3, .7, (1.5 - .84) / 3, (1.5 - .08) / 3
    render(f"{os.environ.get('CARD_OUT', 'out')}/badge_{tier}{'_lit' if lit else ''}.png")


if __name__ == "__main__":
    for t in sys.argv[1:]:
        shoot_badge(t, False)
        shoot_badge(t, True)
