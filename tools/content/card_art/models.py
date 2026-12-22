"""Our own models, for what the public-domain pack hasn't got. Each @prop builds one thing round the origin, facing -Y and
standing up +Z, at any size: studio.load() finds it by name, joins it into one object and sizes it."""
from studio import *

PI = math.pi


def curve(xs, ys, n):
    import scipy.interpolate as si
    x = np.linspace(xs[0], xs[-1], n)
    return x, si.PchipInterpolator(xs, ys)(x)


def loft(secs, m=None, n=70, ring=40, bend=None, square=2.0):
    """A smooth body along Y through sections (y, middle z, half width, half height up, half height down)."""
    s = np.array(secs, float)
    y, zc = curve(s[:, 0], s[:, 1], n)
    rx, up, dn = (curve(s[:, 0], s[:, k], n)[1] for k in (2, 3, 4))
    vs, fs = [], []
    for i in range(n):
        for k in range(ring):
            a = 2 * PI * k / ring
            c, q = math.cos(a), math.sin(a)
            c, q = (math.copysign(abs(v) ** (2 / square), v) for v in (c, q))
            p = Vector((rx[i] * c, y[i], zc[i] + (up[i] if q > 0 else dn[i]) * q))
            vs.append(bend(p) if bend else p)
    for i in range(n - 1):
        fs += [(i * ring + k, i * ring + (k + 1) % ring, (i + 1) * ring + (k + 1) % ring, (i + 1) * ring + k) for k in range(ring)]
    fs += [tuple(range(ring))[::-1], tuple((n - 1) * ring + k for k in range(ring))]
    me = bpy.data.meshes.new("loft")
    me.from_pydata(vs, [], fs)
    o = new("loft", me)
    for p in me.polygons:
        p.use_smooth = True
    if m:
        me.materials.append(m)
    return o


def fin(outline, thick, m, at=(0, 0, 0), rot=(0, 0, 0), bend=None, wave=0):
    """A thin blade with a sharp edge from its outline (x, y), lying flat, thick in the middle."""
    pts = [Vector((x, y, 0)) for x, y in outline]
    cu = []
    for i in range(len(pts)):  # round the outline off (Catmull-Rom)
        a, b, c, d = pts[i - 1], pts[i], pts[(i + 1) % len(pts)], pts[(i + 2) % len(pts)]
        for t in (0, .2, .4, .6, .8):
            cu.append(.5 * ((2 * b) + (c - a) * t + (2 * a - 5 * b + 4 * c - d) * t * t + (3 * b - a - 3 * c + d) * t ** 3))
    n, mid = len(cu), sum(cu, Vector()) / len(cu)
    vs, fs, rings = [], [], [(1, 0), (.8, .55), (.5, .9), (.2, 1)]
    for side in (1, -1):
        for k, h in rings:
            for i, p in enumerate(cu):
                q = mid.lerp(p, k)
                q.z = side * thick * h + (wave * math.sin(i / n * 2 * PI * 9) * k ** 3 if wave else 0)
                vs.append(bend(q) if bend else q)
        vs.append(mid + Vector((0, 0, side * thick)))
    w = len(rings) * n + 1
    for s in (0, 1):
        for r in range(len(rings) - 1):
            for i in range(n):
                f = (s * w + r * n + i, s * w + r * n + (i + 1) % n, s * w + (r + 1) * n + (i + 1) % n, s * w + (r + 1) * n + i)
                fs.append(f if s == 0 else f[::-1])
        for i in range(n):
            f = (s * w + (len(rings) - 1) * n + i, s * w + (len(rings) - 1) * n + (i + 1) % n, s * w + w - 1)
            fs.append(f if s == 0 else f[::-1])
    me = bpy.data.meshes.new("fin")
    me.from_pydata(vs, [], fs)
    o = new("fin", me)
    for p in me.polygons:
        p.use_smooth = True
    me.materials.append(m)
    o.location = at
    o.rotation_euler = [math.radians(a) for a in rot]
    return o


def lathe(pr, m, n=64, ribs=0, depth=0, flat=False, soft=False):
    """Turned round Z from a profile of (radius, z); `ribs` lobes, `depth` deep."""
    if soft:  # round the profile off
        t = np.r_[0, np.cumsum([math.dist(a, b) for a, b in zip(pr, pr[1:])])]
        pr = list(zip(*(curve(t, [p[k] for p in pr], 60)[1] for k in (0, 1))))
    k = len(pr)
    vs = []
    for i in range(n):
        a = 2 * PI * i / n
        f = 1 - depth * (1 - abs(math.sin(a * ribs / 2)) ** .6) if ribs else 1
        vs += [(r * f * math.cos(a), r * f * math.sin(a), z) for r, z in pr]
    me = bpy.data.meshes.new("lathe")
    me.from_pydata(vs, [], [(i * k + j, ((i + 1) % n) * k + j, ((i + 1) % n) * k + j + 1, i * k + j + 1) for i in range(n) for j in range(k - 1)])
    o = new("lathe", me)
    me.materials.append(m)
    b = bmesh.new()
    b.from_mesh(me)
    bmesh.ops.remove_doubles(b, verts=b.verts, dist=1e-5)
    bmesh.ops.recalc_face_normals(b, faces=b.faces)
    b.to_mesh(me)
    b.free()
    if not flat:
        smooth(o, 0)
    return o


def prism(pts, y0, y1, m, bev=.01):
    """An outline (x, z) pushed from y0 to y1."""
    n = len(pts)
    me = bpy.data.meshes.new("prism")
    me.from_pydata([(x, y, z) for y in (y0, y1) for x, z in pts], [],
                   [tuple(range(n)), tuple(range(n, 2 * n))[::-1]] + [(i, i + n, (i + 1) % n + n, (i + 1) % n) for i in range(n)])
    b = bmesh.new()
    b.from_mesh(me)
    bmesh.ops.recalc_face_normals(b, faces=b.faces)
    b.to_mesh(me)
    b.free()
    o = new("prism", me)
    me.materials.append(m)
    if bev:
        q = o.modifiers.new("b", "BEVEL")
        q.width, q.segments = bev, 2
    return o


def noise(x, y, z, s=1.0):
    return mathutils.noise.fractal(Vector((x * s, y * s, z * s)), 1, 2, 3)


def bead(at, r, m, scale=(1, 1, 1)):
    o = ball(at, r, m, 20)
    o.scale = scale
    return o


# ---- in the water

@prop
def reef_shark():
    bend = lambda p: Vector((p.x + .16 * math.sin((p.y + .6) * 1.25) * max(0, p.y + .3) ** 1.1, p.y, p.z))
    o = loft([(-2.42, .02, .02, .03, .02), (-2.30, .02, .17, .11, .09), (-2.0, .02, .30, .20, .19), (-1.5, .02, .39, .32, .30), (-.8, .02, .45, .43, .39),
              (0, .02, .42, .42, .37), (.8, .03, .29, .29, .25), (1.5, .05, .15, .16, .14), (2.0, .08, .075, .10, .09), (2.25, .11, .045, .08, .07)], bend=bend)
    skin = lambda x, y, z: mixc("#EEF3F6", "#4E6A80", max(0, min(1, (z - (-.07 + .05 * math.sin(y * 3) + .05 * noise(x, y, z, 3))) / .05)))
    tint(o, skin, .32, Coat_Weight=.35)
    dark, pale = mat("fin", "#4A657A", .35, Coat_Weight=.3), mat("mouth", "#1A0C10", .4)
    fin([(-.42, 0), (-.10, .42), (.18, .72), (.36, .78), (.30, .40), (.42, 0)], .055, dark, (0, -.25, .36), (90, 0, 90))  # the fin everybody knows
    fin([(-.14, 0), (.05, .20), (.20, .24), (.16, 0)], .03, dark, bend((Vector((0, 1.35, .17)))), (90, 0, 90))
    tail = bend(Vector((0, 2.16, .10)))
    fin([(-.16, -.05), (.12, .40), (.50, .98), (.72, 1.08), (.52, .55), (.26, .05), (.10, -.12)], .04, dark, tail, (90, 0, 97))
    fin([(-.14, .06), (.10, -.28), (.34, -.62), (.44, -.62), (.32, -.22), (.22, .06)], .035, dark, tail, (90, 0, 97))
    for s in (-1, 1):
        fin([(0, -.24), (.45, -.12), (.95, .22), (1.18, .52), (.80, .42), (.35, .24), (0, .22)] if s > 0 else [(0, -.24), (0, .22), (-.35, .24), (-.80, .42), (-1.18, .52), (-.95, .22), (-.45, -.12)],
            .05, dark, (s * .30, -.95, -.17), (0, s * 24, 0))
        fin([(0, -.12), (s * .28, .02), (s * .40, .22), (s * .12, .16), (0, .12)][::s], .03, dark, bend(Vector((s * .16, .95, -.14))), (0, s * 30, 0))
        bead((s * .288, -1.96, .055), .050, mat("ring", "#D8E4EA", .3), (.45, 1, 1)), bead((s * .304, -1.965, .055), .038, mat("eye", "#020304", .03, Coat_Weight=1), (.5, 1, 1))
        for k in range(5):
            y = -1.32 + .085 * k
            tube([(s * (.408 + .008 * k), y - .02, .16), (s * (.425 + .008 * k), y + .015, .03), (s * (.405 + .008 * k), y - .01, -.09)], .011, pale)
        G = [Vector(q) for q in ((s * .02, -2.33, -.075), (s * .17, -2.17, -.085), (s * .27, -1.95, -.095), (s * .335, -1.72, -.055))]
        tube(G, .034, pale)
        for k in range(12):
            t = k / 12 * 3
            q = G[int(t)].lerp(G[int(t) + 1], t % 1)
            cyl(q + Vector((s * .014, -.008, -.002)), .017, .05, mat("tooth", "#FFFFFF", .2), (180, 0, 0), v=8, r2=.001)


@prop
def koi():
    bend = lambda p: Vector((p.x + .13 * math.sin((p.y + .5) * 2.2), p.y, p.z))
    o = loft([(-1.5, 0, .05, .05, .05), (-1.42, 0, .15, .10, .10), (-1.15, .01, .27, .20, .18), (-.7, .02, .34, .27, .24), (-.1, .02, .33, .28, .24), (.5, .01, .22, .20, .18),
              (.95, 0, .10, .12, .11), (1.15, 0, .07, .11, .10)], bend=bend)

    def col(x, y, z):
        if z < -.10:
            return "#FFF6EC"
        red = noise(x + 3.1, y * .9, 1.7, 1.55) + (.35 if -1.32 < y < -.95 and abs(x) < .16 else 0)
        ink = noise(x * 1.2 + 9, y * 1.1, 4.2, 2.1)
        return "#15131A" if ink > .33 else "#E2210F" if red > .02 else "#FFF4E8"
    tint(o, col, .12, Coat_Weight=1.0, Subsurface_Weight=.12, Subsurface_Scale=.05)
    f = mat("fin", "#FFE9DC", .25, Transmission_Weight=.25, Coat_Weight=.6)
    f2 = mat("fin2", "#F0603A", .25, Transmission_Weight=.2, Coat_Weight=.6)
    b = lambda y: bend(Vector((0, y, 0))).x
    for s in (-1, 1):
        fin([(0, -.10), (s * .30, -.10), (s * .56, .10), (s * .58, .30), (s * .34, .32), (0, .12)][::s], .012, f, (b(-.9) + s * .26, -.88, -.06), (0, s * 12, s * -8), wave=.008)
        fin([(0, -.07), (s * .20, 0), (s * .30, .20), (s * .10, .20), (0, .08)][::s], .01, f, (b(.15) + s * .24, .12, -.10), (0, s * 12, 0), wave=.006)
        fin([(0, 0), (s * .10, .16), (s * .34, .62), (s * .26, .78), (s * .08, .52), (-s * .02, .20)][::s], .012, f2, (b(1.12), 1.10, .02), (0, s * 22, 7), wave=.01)
        bead((b(-1.22) + s * .235, -1.22, .07), .036, mat("eye", "#0A0806", .03, Coat_Weight=1))
        tube([(b(-1.45) + s * .09, -1.45, -.02), (b(-1.5) + s * .19, -1.56, -.02), (b(-1.5) + s * .25, -1.52, 0)], .011, f)
    fin([(-.55, 0), (-.30, .20), (.1, .17), (.45, .10), (.62, 0)], .018, f2, (b(-.05), 0, .24), (90, 0, 97), wave=.006)


@prop
def reef_fish():
    m = mat("fish", "#0B3850", .3)
    loft([(-1, 0, .02, .04, .04), (-.8, 0, .12, .18, .16), (-.3, 0, .18, .36, .32), (.3, 0, .12, .24, .22), (.7, 0, .04, .08, .08), (.8, 0, .02, .08, .08)], m, 40, 24)
    fin([(0, -.05), (.35, .38), (.28, 0), (.35, -.38)], .02, m, (0, .72, 0), (90, 0, 90))
    fin([(-.4, 0), (-.1, .30), (.4, .10), (.4, 0)], .02, m, (0, 0, .26), (90, 0, 90))


@prop
def clownfish():
    o = loft([(-1, 0, .03, .06, .06), (-.85, 0, .15, .20, .18), (-.35, .02, .25, .42, .38), (.2, .01, .19, .36, .32), (.65, 0, .08, .16, .15), (.82, 0, .04, .15, .14)], None, 80, 32)
    col = lambda x, y, z: next((c for lo, hi, c in [(-.60, -.38, "#FFFFFF"), (-.63, -.35, "#141414"), (-.02, .22, "#FFFFFF"), (-.05, .25, "#141414"), (.58, .70, "#FFFFFF"), (.55, .73, "#141414")] if lo < y - .10 * math.cos(z * 4) + .06 < hi), "#FF6A10")
    tint(o, col, .15, Coat_Weight=1.0)
    m = mat("fin", "#FF7A18", .2, Coat_Weight=.8)
    fin([(0, -.12), (.20, -.32), (.46, -.26), (.52, 0), (.46, .26), (.20, .32), (0, .12)], .02, m, (0, .76, 0), (90, 0, 90))
    fin([(-.5, 0), (-.35, .20), (-.05, .14), (.15, .24), (.45, .12), (.5, 0)], .02, m, (0, -.02, .32), (90, 0, 90))
    fin([(-.1, 0), (.05, -.22), (.35, -.20), (.35, 0)], .02, m, (0, .05, -.28), (90, 0, 90))
    for s in (-1, 1):
        fin([(0, -.08), (s * .30, .06), (s * .26, .30), (0, .12)][::s], .015, m, (s * .2, -.30, -.06), (0, s * 35, 0))
        bead((s * .165, -.78, .08), .065, mat("w", "#FFFFFF", .1, Coat_Weight=1), (.6, 1, 1))
        bead((s * .195, -.79, .08), .042, mat("eye", "#060606", .03, Coat_Weight=1), (.6, 1, 1))


@prop
def dolphin():
    m = mat("dolphin", "#8A9AB0", .2)
    arch = lambda p: Vector((p.x, p.y, p.z - .16 * p.y * p.y))
    loft([(-1.95, -.02, .02, .02, .02), (-1.88, -.02, .055, .04, .04), (-1.55, .0, .08, .055, .06), (-1.45, .04, .17, .15, .12), (-1.2, .05, .27, .26, .21), (-.6, .04, .36, .36, .32), (0, .03, .34, .34, .31),
          (.7, .01, .20, .22, .19), (1.3, 0, .08, .11, .10), (1.6, 0, .05, .04, .04)], m, bend=arch)
    fin([(-.30, 0), (-.05, .30), (.24, .50), (.24, .22), (.34, 0)], .045, m, (0, .10, .33), (90, 0, 90))
    e = arch(Vector((0, 1.52, 0)))
    for s in (-1, 1):
        fin([(0, -.10), (s * .22, .02), (s * .56, .34), (s * .52, .42), (s * .20, .30), (0, .22)][::s], .035, m, e, (-28, 0, 0))
        fin([(0, -.13), (s * .24, 0), (s * .46, .34), (s * .20, .26), (0, .13)][::s], .04, m, (s * .26, -.82, -.22), (0, s * 42, 0))
        bead((s * .205, -1.32, -.02), .03, mat("eye", "#101018", .05, Coat_Weight=1))


@prop
def octopus():
    sk = lambda: bump(mottle(mat("octo", "#F0562A", .18, Coat_Weight=1.0, Subsurface_Weight=.25, Subsurface_Scale=.1), "#D83A18", "#FF7A3E", 2.6, .35, .65), 16, .12, 4, dist=.02)
    skin, cup = sk(), mat("cup", "#FFD9C0", .25, Coat_Weight=.8)
    b = blob([(0, .22, 1.12, .60, .62, .62), (0, .10, .72, .50, .50, .42), (0, -.02, .36, .50, .46, .30), (-.27, -.28, .56, .17, .17, .18), (.27, -.28, .56, .17, .17, .18)], .03, 10)
    paint(b, skin)
    for s in (-1, 1):
        bead((s * .29, -.385, .60), .105, mat("w", "#FFF3D8", .05, Coat_Weight=1))
        bead((s * .30, -.462, .60), .060, mat("eye", "#08060A", .03, Coat_Weight=1), (1.25, .6, .8))
        bead((s * .30 + .03, -.50, .635), .016, glow("#FFFFFF", 6))
    r = random.Random(3)
    for i in range(8):
        a = PI / 8 + i * PI / 4 + r.uniform(-.08, .08)
        L, side = r.uniform(1.45, 1.75), r.choice([-1, 1])
        P, rad = [], []
        for k in range(12):
            t = k / 11
            d = .28 + L * t ** .85 - (.22 * max(0, t - .72) / .28)
            an = a + side * (.30 * math.sin(t * 3.2) + 1.0 * max(0, t - .70) ** 1.3)
            z = .30 * (1 - t) ** 2.2 + .10 + .05 * math.sin(t * 7 + i) + (.42 * max(0, t - .62) / .38 if i % 2 == 0 else .10 * max(0, t - .7))
            P.append(Vector((d * math.sin(an), -d * math.cos(an), z)))
            rad.append(1 - .86 * t ** .8)
        tube(P, .20, skin, radii=rad)
        for k in range(2, 11):  # the suckers, along the side that shows
            for t in (0, .5):
                p = P[k].lerp(P[min(k + 1, 11)], t)
                f = (P[min(k + 1, 11)] - P[k - 1]).normalized()
                n = f.cross(Vector((0, 0, 1))).normalized() * side
                w = .20 * (1 - .86 * ((k + t) / 11) ** .8)
                q = p + n * w * .80 - Vector((0, 0, w * .52))
                bead(q, w * .30, cup, (1, 1, 1))


@prop
def reef_crab():
    sh = lambda: bump(mottle(mat("crab", "#E8261A", .2, Coat_Weight=1.0, Subsurface_Weight=.08, Subsurface_Scale=.05), "#C81410", "#FF4A28", 3, .35, .65), 22, .10, 3, dist=.02)
    m, tip = sh(), mat("tip", "#FFD8C0", .25, Coat_Weight=1)
    b = blob([(0, 0, .74, .74, .48, .32), (0, -.12, .84, .58, .38, .28), (-.42, 0, .74, .32, .32, .20), (.42, 0, .74, .32, .32, .20), (0, -.30, .62, .40, .20, .16)], .025, 8)
    paint(b, m)
    for s in (-1, 1):
        tube([(s * .18, -.30, .92), (s * .20, -.36, 1.12), (s * .21, -.38, 1.26)], .035, m)
        bead((s * .21, -.39, 1.31), .10, mat("w", "#FFFFFF", .05, Coat_Weight=1))
        bead((s * .20, -.475, 1.315), .056, mat("eye", "#060608", .03, Coat_Weight=1), (1, .5, 1))
        for k in range(4):  # legs: out, up to the knee, down to a point
            y, o = -.16 + .17 * k, .10 * (k - 1.5)
            K = (s * (.98 + .03 * k), y + o * 1.5, .86 - .05 * k)
            tube([(s * .52, y, .66), (s * .80, y + o * .7, .84), K], .082, m, radii=[1, 1, .78])
            tube([K, (s * (1.10 + .04 * k), y + o * 2.2, .52), (s * (1.14 + .05 * k), y + o * 2.7, .10)], .064, m, radii=[1, .8, .12])
            bead(K, .056, m)
        E, W = Vector((s * 1.0, -.36, .98)), Vector((s * .94, -.48, 1.26))  # the claws, up in the air
        tube([(s * .52, -.24, .74), (s * .82, -.32, .82), E], .092, m)
        bead(E, .10, m)
        tube([E, (s * 1.02, -.42, 1.12), W], .10, m, radii=[.9, 1, 1.1])
        c = blob([(0, 0, .16, .20, .125, .24), (-s * .02, 0, .36, .17, .11, .18), (s * .13, 0, .52, .085, .075, .24, 0, s * 12, 0), (s * .07, 0, .74, .05, .05, .13, 0, -s * 22, 0)], .02, 5)
        paint(c, m)
        d = blob([(-s * .15, 0, .44, .07, .07, .17, 0, -s * 24, 0), (-s * .13, 0, .64, .042, .042, .12, 0, s * 22, 0)], .015, 4)
        paint(d, m)
        for q in (c, d):
            q.location = W
            q.scale = (1.55,) * 3
            q.rotation_euler = (.12, s * .10, 0)
        for x, z, t in [(.055, .845, .035), (-.105, .74, .03)]:
            bead(W + 1.55 * Vector((s * x + s * z * .10, -.12 * z, z)), t * 1.4, tip)
    tube([(-.15, -.55, .70), (0, -.575, .65), (.15, -.55, .70)], .014, mat("mouth", "#3A0608", .4))


# ---- birds, beasts and people

@prop
def rubber_duck():
    y = mat("duck", "#FFC400", .10, Coat_Weight=1.0, Subsurface_Weight=.2, Subsurface_Scale=.12)
    b = blob([(0, .10, .42, .56, .72, .42), (0, .62, .62, .30, .32, .20, 38, 0, 0), (0, .86, .84, .13, .16, .13, 40, 0, 0), (0, -.30, .82, .26, .27, .30), (0, -.40, 1.20, .415, .41, .40),
              (-.50, .16, .50, .12, .40, .24, 14, 0, -6), (.50, .16, .50, .12, .40, .24, 14, 0, 6)], .025, 10)
    paint(b, y)
    o = mat("beak", "#FF5A10", .10, Coat_Weight=1.0)
    paint(blob([(0, -.84, 1.13, .19, .20, .055, -10, 0, 0), (0, -.76, 1.07, .155, .16, .05, 10, 0, 0), (0, -.74, 1.14, .12, .10, .09)], .012, 4), o)
    for s in (-1, 1):
        bead((s * .195, -.742, 1.305), .072, mat("w", "#FFFFFF", .06, Coat_Weight=1), (1, .55, 1.15))
        bead((s * .195, -.778, 1.305), .047, mat("eye", "#050505", .02, Coat_Weight=1), (1, .5, 1.15))
        bead((s * .195 + .018, -.802, 1.335), .013, glow("#FFFFFF", 6))


def penguin_(head, wings):
    b = blob([(0, .02, .62, .40, .36, .50), (0, -.02, .98, .30, .28, .30), (0, .30, .16, .16, .24, .08, -18, 0, 0), (0, .0, 1.22, .225, .215, .20)], .022, 8)

    def coat(x, y, z):
        edge = .235 + .10 * math.sin((z - .15) * 2.6)
        t = max(0, min(1, (abs(x) - edge) / .02)) if y < .02 else 1
        return mixc("#FBFAF4" if z < .92 else mixc(mixc("#FBFAF4", "#FFB52E", min(1, (z - .92) * 5)), "#12161F", max(0, min(1, (z - 1.20) * 25))), "#12161F", t)
    tint(b, coat, .42, Coat_Weight=.2)
    h = blob([(0, 0, 0, .245, .26, .235)], .018, 6)
    tint(h, lambda x, y, z: "#FFB52E" if (abs(x) - .175) ** 2 * 3 + (y - .03) ** 2 + (z + .07) ** 2 < .011 and abs(x) > .1 else "#12161F", .4, Coat_Weight=.2)
    bk = blob([(0, -.29, -.02, .055, .13, .045), (0, -.40, -.035, .03, .08, .025, 12, 0, 0)], .01, 4)
    tint(bk, lambda x, y, z: "#FF8A1E" if z < -.035 else "#20222C", .2, Coat_Weight=.8)
    hd = [h, bk]
    for s in (-1, 1):
        hd += [bead((s * .135, -.185, .05), .034, mat("w", "#FFFFFF", .1, Coat_Weight=1)), bead((s * .143, -.207, .052), .024, mat("eye", "#050506", .02, Coat_Weight=1))]
        w = fin([(-.10, 0), (.10, 0), (.13, -.30), (.05, -.66), (-.02, -.70), (-.12, -.34)], .045, mat("wing", "#161B26", .42, Coat_Weight=.2), (s * .33, .02, 1.02), (90, 0, 90))
        w.rotation_euler = (Euler((0, -s * math.radians(wings), 0)).to_matrix() @ w.rotation_euler.to_matrix()).to_euler()
        for k in (-1, 0, 1):
            tube([(s * .17, -.04, .20), (s * .17 + k * .05, -.25, .16), (s * .17 + k * .085, -.40, .12)], .042, mat("foot", "#FF8A1E", .35, Coat_Weight=.5), radii=[1, .9, .5])
    e = group(hd, (0, -.03, 1.36), (head, 0, 0), 1)
    return e


@prop
def penguin():
    penguin_(4, 14)


@prop
def penguin_sliding():
    e = penguin_(-66, 52)
    e.location = (0, -.08, 1.36)


@prop
def howling_wolf():
    """Sitting, nose to the sky; northern_lights gives it its fur."""
    b = blob([(0, .30, .42, .30, .36, .34), (0, .10, .72, .25, .28, .36, 24, 0, 0), (0, -.10, .98, .24, .24, .32, 10, 0, 0), (0, -.14, 1.30, .185, .19, .26, 6, 0, 0),
              (0, -.17, 1.56, .175, .175, .17), (0, -.30, 1.72, .085, .10, .20, 38, 0, 0), (0, -.37, 1.83, .062, .06, .15, 36, 0, 0), (0, -.36, 1.63, .05, .05, .15, 62, 0, 0)]
             + [q for s in (-1, 1) for q in ((s * .24, .34, .28, .15, .30, .26), (s * .22, .06, .08, .085, .22, .075), (s * .125, -.20, .52, .085, .10, .42, -4, 0, 0), (s * .125, -.27, .07, .085, .14, .065))]
             + [(0, .72, .14, .13, .30, .12), (.14, .98, .13, .12, .24, .11, 0, 0, -36), (.30, 1.14, .14, .07, .14, .07, 0, 0, -50)], .022, 7)

    def coat(x, y, z):
        if y < -.28 and .5 < z < 1.3 or z < .22 and y < .1:
            return "#E4E8F0"
        if z > 1.4 and y < -.30 and abs(x) > .05 and z < 1.72:
            return "#F2F4F8"
        return mixc("#8A93A6", "#3E4658", max(0, min(1, (y + .20) * 1.6 + .25 * noise(x, y, z, 3))))
    tint(b, coat, .7)
    m = mat("ear", "#4A5264", .7)
    for s in (-1, 1):
        fin([(-.085, 0), (.085, 0), (.03, .17), (0, .25), (-.03, .17)], .035, m, (s * .11, -.05, 1.66), (64, s * 12, s * 20))
        tube([(s * .075, -.315, 1.60), (s * .098, -.285, 1.645), (s * .098, -.24, 1.665)], .013, mat("lid", "#0A0C12", .3))
    bead((0, -.475, 1.975), .042, mat("nose", "#0A0A0E", .12, Coat_Weight=1), (1.1, 1, .8))


@prop
def cow():
    b = blob([(0, 0, .95, .36, .74, .36), (0, -.62, 1.02, .28, .28, .32), (0, .62, .98, .31, .26, .31), (0, -.92, 1.20, .17, .24, .20, 40, 0, 0)], .03, 8)
    spots = lambda x, y, z: "#17120F" if noise(x + 1.3, y + 2.2, z, 1.55) > .06 else "#F6F1E8"
    tint(b, spots, .55)
    h = blob([(0, -1.22, 1.38, .17, .20, .19), (0, -1.40, 1.26, .135, .17, .13)], .02, 5)
    tint(h, lambda x, y, z: "#F6F1E8" if abs(x) < .06 and y < -1.2 else "#17120F", .55)
    pk, hoof, horn = mat("pink", "#F0A09A", .4, Coat_Weight=.3), mat("hoof", "#2A2320", .4), mat("horn", "#EADBB8", .35, Coat_Weight=.4)
    paint(blob([(0, -1.52, 1.20, .14, .10, .095)], .015, 3), pk)
    paint(blob([(0, .42, .62, .17, .18, .12)] + [(sx * .08, .42 + sy * .08, .50, .025, .025, .06) for sx in (-1, 1) for sy in (-1, 1)], .012, 3), pk)
    for s in (-1, 1):
        bead((s * .06, -1.608, 1.225), .02, hoof)
        bead((s * .152, -1.31, 1.42), .036, mat("w", "#FFFFFF", .1, Coat_Weight=1))
        bead((s * .166, -1.33, 1.42), .024, mat("eye", "#050505", .02, Coat_Weight=1))
        tube([(s * .09, -1.16, 1.54), (s * .20, -1.17, 1.62), (s * .22, -1.20, 1.74)], .032, horn, radii=[1, .8, .15])
        fin([(0, -.05), (s * .14, -.08), (s * .28, 0), (s * .14, .08), (0, .05)][::s], .025, mat("ear", "#17120F", .6), (s * .13, -1.13, 1.45), (0, s * 18, 0))
        for y, k in ((-.55, -.32), (.60, .34)):  # kicking the air
            P = [(s * .19, y, .80), (s * .22, y + k * .45, .48), (s * .22, y + k * (.75 + .25 * s), .16)]
            g = tube(P, .115, mat("leg", "#F6F1E8", .55), radii=[1.15, .78, .60])
            c = Vector(P[2])
            q = cyl(c, .085, .13, hoof, (math.degrees(k) * .9, 0, 0), .015, 24)
            q.location = c - Vector((0, -k * .06, .05))
    tube([(0, .86, 1.12), (0, 1.04, 1.02), (.10, 1.10, .74)], .025, mat("tail", "#F6F1E8", .6))
    bead((.11, 1.10, .68), .06, mat("tuft", "#17120F", .8), (1, 1, 1.7))


@prop
def snowman():
    sn = bump(mat("snow", "#F2F7FF", .55, Subsurface_Weight=.35, Subsurface_Scale=.15), 5, .25)
    paint(blob([(0, 0, .42, .46, .46, .44), (0, 0, 1.02, .33, .33, .32), (0, 0, 1.48, .235, .235, .235)], .025, 3), sn)
    k, w, r = mat("coal", "#121216", .4), mat("stick", "#4A2E1A", .8), mat("scarf", "#D81E2E", .7)
    cyl((0, -.30, 1.47), .045, .26, mat("carrot", "#FF7A1A", .4), (90, 0, 0), v=20, r2=.004)
    for a in (-.085, .085):
        bead((a, -.215, 1.55), .027, k)
    for i in range(5):
        a = (i - 2) * .30
        bead((.13 * math.sin(a), -.222, 1.375 + .03 * (i - 2) ** 2 * .5), .014, k)
    for z, y in ((1.12, -.325), (.96, -.335), (.62, -.43)):
        bead((0, y, z), .032, k)
    q = lathe([(.20, 1.24), (.30, 1.25), (.32, 1.29), (.29, 1.335), (.20, 1.34)], r)
    box((.13, -.31, 1.09), (.11, .04, .34), r, (8, -8, 0), .015)
    cyl((0, 0, 1.70), .30, .035, k, v=40, bev=.01), cyl((0, 0, 1.86), .19, .30, k, v=40, bev=.015), cyl((0, 0, 1.75), .195, .06, r, v=40)
    for s in (-1, 1):
        tube([(s * .28, 0, 1.08), (s * .52, -.03, 1.22), (s * .74, 0, 1.42)], .024, w)
        tube([(s * .60, -.02, 1.29), (s * .66, -.02, 1.44)], .016, w)


# ---- plants and food

def spruce_(snow, green="#1F4A36", layers=7, wide=.42):
    leaf, cap = bump(mat("needle", green, .8), 26, .8, 4, dist=.02), bump(mat("cap", "#EDF4FF", .55, Subsurface_Weight=.3, Subsurface_Scale=.1), 8, .3)
    cyl((0, 0, .10), .05, .24, mat("bark", "#3E2818", .9), v=14)
    r = random.Random(layers)
    for i in range(layers):
        t = i / (layers - 1)
        z, R, h = .16 + .72 * t, wide * (1 - t) ** .85 + .05, .30 - .10 * t
        for white in ((0, 1) if snow else (0,)):
            n, vs, fs = 44, [], []
            turn = r.random() * 6
            for ring, (f, dz) in enumerate([(0, h), (.35, h * .60), (.70, h * .24), (1.0, 0), (.80, h * .06), (.2, h * .22)]):
                for k in range(n):
                    a = 2 * PI * k / n + turn
                    arm = .84 + .16 * math.cos(a * 11 + i) + .04 * math.sin(a * 5 + i * 2)
                    f2 = f * (arm if ring in (2, 3, 4) else 1) * (.93 if white else 1)
                    droop = -.05 * f * (arm - .8) * 4 * (1 if ring == 3 else .4) * (1 - t * .5)
                    if white and ring == 3:
                        f2, droop = f2 * (.90 + .08 * math.sin(a * 7 + i * 3)), droop + .02
                    vs.append((R * f2 * math.cos(a), R * f2 * math.sin(a), z + dz + droop + (.016 if white else 0)))
            for q in range(5 if not white else 3):
                fs += [(q * n + k, (q + 1) * n + k, (q + 1) * n + (k + 1) % n, q * n + (k + 1) % n) for k in range(n)]
            me = bpy.data.meshes.new("tier")
            me.from_pydata(vs, [], fs)
            o = new("tier", me)
            me.materials.append(cap if white else leaf)
            for p in me.polygons:
                p.use_smooth = True
            if white:
                m = o.modifiers.new("t", "SOLIDIFY")
                m.thickness = .018


@prop
def snow_laden_spruce():
    spruce_(True)


@prop
def pine_tree():
    spruce_(False, "#1E4028", 8, .34)


@prop
def tall_pine_tree():
    spruce_(False, "#26503A", 10, .26)


@prop
def cherry_blossom_tree():
    bark = bump(mat("bark", "#5A3038", .9), 8, .6)
    pk = [mat("p" + c, c, .7, Subsurface_Weight=.3, Subsurface_Scale=.1) for c in ("#FF9CC2", "#FF7FB0", "#FFC2DA", "#F0609A")]
    r = random.Random(8)
    tube([(0, 0, 0), (.04, 0, .5), (-.05, 0, .95), (.02, 0, 1.35)], .13, bark, radii=[1.2, .85, .7, .4])
    tips = []
    for i in range(7):
        a, L = i * .9 + r.random() * .3, r.uniform(.6, .95)
        P = [(0, 0, .75 + .08 * i), (.5 * L * math.cos(a), .5 * L * math.sin(a), 1.15 + .06 * i), (L * math.cos(a), L * math.sin(a), 1.40 + .09 * i)]
        tube(P, .055, bark, radii=[1, .7, .3])
        tips += [P[2], ((P[1][0] + P[2][0]) / 2, (P[1][1] + P[2][1]) / 2, 1.5 + .08 * i)]
    tips += [(0, 0, 1.9), (.2, .1, 1.75), (-.25, 0, 1.8)]
    q = ball((0, 0, -50), 1, pk[0], 8)
    base = [q.data] + [q.data.copy() for _ in pk[1:]]
    for me, m in zip(base, pk):
        me.materials.clear()
        me.materials.append(m)
    bpy.data.objects.remove(q)
    for t in tips:
        for _ in range(85):
            v = Vector((r.gauss(0, 1), r.gauss(0, 1), r.gauss(0, 1))).normalized() * r.uniform(.72, 1.0)
            o = new("b", r.choice(base))
            o.location = Vector(t) + Vector((v.x * .40, v.y * .40, v.z * .27))
            o.scale = (.075, .075, .05)
            o.rotation_euler = (r.random() * 6, r.random() * 6, 0)


@prop
def palm_tree():
    m = mat("palm", "#1E6A3A", .6)
    P = [(0, 0, 0), (.10, 0, .7), (.12, 0, 1.4), (-.02, 0, 2.05)]
    tube(P, .085, m, radii=[1.4, 1, .9, .8])
    for i in range(12):
        z = .15 + i * .15
        lathe([(.085, z), (.112 - .002 * i, z + .05), (.08, z + .06)], m, 20).location = (.10 * math.sin(min(1, z / 1.3) * 1.57) + (-.10 * max(0, z - 1.4)), 0, 0)
    for i in range(11):
        a, up = i * 2 * PI / 11 + .2, .34 if i % 2 else .16
        vs, fs, n = [], [], 26
        for k in range(n):
            t = k / (n - 1)
            c = Vector((1.05 * t, 0, up * math.sin(t * 2.2) * 1.6 - .95 * t ** 2.4))
            w = .20 * math.sin(PI * min(1, t * .93 + .07)) ** .6 * (1 if k % 2 else .45)
            vs += [c, c + Vector((.05, w, -.09)), c + Vector((.05, -w, -.09))]
            if k:
                b = 3 * (k - 1)
                fs += [(b, b + 3, b + 4, b + 1), (b, b + 2, b + 5, b + 3)]
        me = bpy.data.meshes.new("frond")
        me.from_pydata(vs, [], fs)
        o = new("frond", me)
        me.materials.append(m)
        o.location, o.rotation_euler = P[-1], (0, 0, a)
    for a in (0, 2.1, 4.2):
        bead((.09 * math.cos(a) - .02, .09 * math.sin(a), 2.0), .07, m)


@prop
def cattail_reed():
    g, br = mat("reed", "#4E7A34", .6), bump(mat("tail", "#5A3014", .9), 30, .6)
    for k, (x, y, h) in enumerate([(0, 0, 2.3), (.13, .06, 1.95)]):
        tube([(x, y, 0), (x + .02, y, h * .5), (x + .05, y, h)], .018, g)
        lathe([(0, h - .52), (.055, h - .50), (.066, h - .42), (.066, h - .16), (.05, h - .10), (0, h - .09)], br, 20).location = (x + .04, y, 0)
    for k in range(5):
        a, h = k * 1.3, 1.3 + .22 * k
        fin([(-.035, 0), (.035, 0), (.03, h * .6), (0, h), (-.03, h * .6)], .006, g, (.05 * math.cos(a), .05 * math.sin(a), 0), (90 - 4 * k, 0, math.degrees(a)), bend=lambda p, h=h: Vector((p.x + .16 * (p.y / h) ** 2, p.y, p.z)))


@prop
def lotus_flower_cluster():
    for (x, y, s) in ((0, 0, 1), (.95, -.35, .62)):
        obs = []
        for ring, (n, L, tilt, c) in enumerate([(9, .62, 24, "#FF9CC4"), (8, .55, 46, "#FFB6D4"), (6, .44, 66, "#FFD4E6")]):
            m = mat("petal", c, .35, Subsurface_Weight=.4, Subsurface_Scale=.1, Coat_Weight=.3)
            for k in range(n):
                f = fin([(.05, -.05), (L * .5, -.17), (L * .85, -.09), (L, 0), (L * .85, .09), (L * .5, .17), (.05, .05)], .016, m, rot=(0, -tilt, 360 * (k + ring * .5) / n))
                obs.append(f)
        obs.append(cyl((0, 0, .09), .09, .14, mat("mid", "#FFC83A", .5), v=24, r2=.12))
        group(obs, (x, y, 0), (0, 0, 0), s)


@prop
def tomato():
    m = mat("tomato", "#D8180E", .10, Coat_Weight=1.0, Subsurface_Weight=.2, Subsurface_Scale=.1)
    lathe([(0, .10), (.20, .04), (.62, .02), (.92, .28), (1.0, .66), (.88, 1.06), (.58, 1.28), (.26, 1.28), (.08, 1.18), (0, 1.16)], m, 140, 7, .06, soft=True)
    smooth(bpy.data.objects[-1], 0)
    g = mat("stem", "#2E7A24", .5)
    for k in range(6):
        a = k * PI / 3
        fin([(0, -.05), (.30, -.10), (.56, 0), (.30, .10), (0, .05)], .02, g, (0, 0, 1.22), (0, 6, math.degrees(a)), bend=lambda p: Vector((p.x, p.y, p.z + .20 * p.x - .42 * p.x * p.x)))
    tube([(0, 0, 1.18), (.02, 0, 1.36), (.09, 0, 1.50)], .05, g)


@prop
def pizza_slice():
    a = .42
    arc = lambda r, n=14: [(r * math.sin(-a + 2 * a * i / n), r * math.cos(-a + 2 * a * i / n)) for i in range(n + 1)]
    f = lambda pts, h, m, z: (lambda o: (setattr(o, "rotation_euler", (-PI / 2, 0, 0)), setattr(o, "location", (0, 0, z)), o)[2])(prism([(x, y) for x, y in pts], 0, h, m, .025))
    f([(0, 0)] + arc(1.62), .09, bump(mat("dough", "#D8954A", .7), 6, .4), .09)
    f([(0, .10)] + arc(1.50), .05, bump(mottle(mat("cheese", "#FFC23A", .3, Coat_Weight=.5), "#FFB020", "#FFDE80", 3), 5, .4), .135)
    c = [(x, y, .12) for x, y in arc(1.62, 8)]
    tube(c, .11, bump(mottle(mat("crust", "#C87A34", .6), "#A85A20", "#E8A858", 4), 7, .5))
    p = bump(mottle(mat("pep", "#C82818", .3, Coat_Weight=.6), "#A01810", "#E04028", 5), 12, .3)
    for x, y in ((0, .62), (-.26, 1.10), (.27, 1.20)):
        cyl((x, y, .155), .155, .04, p, bev=.012, v=32)


@prop
def pine_cone():
    m = bump(mottle(mat("cone", "#6A3E20", .7), "#4E2A14", "#9A6438", 5), 14, .4)
    lathe([(0, .02), (.20, .08), (.26, .35), (.18, .70), (0, .95)], m, 24)
    for i in range(110):
        t = i / 110
        a, z = i * 2.39996, .06 + .86 * t
        r = .24 * math.sin(PI * (t * .80 + .16)) + .02
        L = .20 * (1 - .55 * t)
        fin([(0, -.05), (L * .7, -.085), (L, 0), (L * .7, .085), (0, .05)], .022, m, (r * math.cos(a), r * math.sin(a), z), (0, -28 - 40 * t, math.degrees(a)))


@prop
def jack_o_lantern():
    m = bump(mat("pumpkin", "#FF7A12", .3, Coat_Weight=.6, Subsurface_Weight=.2, Subsurface_Scale=.1), 5, .12)
    lathe([(0, .10), (.22, .04), (.62, .05), (.88, .24), (1.0, .60), (.92, .98), (.66, 1.22), (.28, 1.24), (.10, 1.14), (0, 1.12)], m, 180, 10, .10, soft=True)
    tube([(0, 0, 1.12), (.02, 0, 1.34), (.12, 0, 1.48)], .085, bump(mat("stem", "#4A6A2A", .7), 12, .4), radii=[1.3, .9, .8])
    lit = glow("#FFC83A", 5)

    def cut(pts, z0):  # a hole shape laid on the front, glowing
        vs = [(x, -math.sqrt(max(.05, 1.0 - x * x)) * .985 * (1 - .16 * ((z0 + z - .62) / .6) ** 2), z0 + z) for x, z in pts]
        me = bpy.data.meshes.new("cut")
        me.from_pydata(vs, [], [tuple(range(len(vs)))])
        o = new("cut", me)
        me.materials.append(lit)
        s = o.modifiers.new("s", "SOLIDIFY")
        s.thickness, s.offset = .05, 0
    for s in (-1, 1):
        cut([(s * .16, 0), (s * .50, .02), (s * .34, .27)], .70)
    cut([(-.08, 0), (.08, 0), (0, .13)], .58)
    top = [(-.55, .22), (-.36, .12), (-.27, .20), (-.18, .08), (.0, .06), (.18, .08), (.27, .20), (.36, .12), (.55, .22)]
    for i in range(len(top) - 1):
        (x0, z0), (x1, z1) = top[i], top[i + 1]
        lo = lambda x: -.17 + .42 * abs(x) ** 1.6 + (.06 if abs(abs(x) - .09) < .1 else 0)
        cut([(x0, z0), (x1, z1), (x1, min(z1, lo(x1))), (x0, min(z0, lo(x0)))], .30)


@prop
def banana():
    tube([(-.95, 0, .42), (-.70, 0, .10), (-.25, 0, -.12), (.25, 0, -.12), (.70, 0, .12), (.92, 0, .42), (.95, 0, .56)], .19, mat("banana", "#FFCF1E", .35, Coat_Weight=.4), radii=[.35, .80, 1, 1, .85, .40, .22])
    bead((-.95, 0, .45), .07, mat("end", "#3A2A14", .7)), bead((.95, 0, .57), .05, mat("end", "#3A2A14", .7))


# ---- lights and small things

@prop
def camping_lantern():
    m, g = mat("metal", "#B8221C", .3, .3, Coat_Weight=1), mat("glass", "#FFE0A0", .05, Transmission_Weight=.7, Emission_Color="#FFB040", Emission_Strength=1.2)
    lathe([(0, 0), (.30, 0), (.32, .05), (.30, .14), (.22, .20), (0, .20)], m), lathe([(.17, .20), (.22, .30), (.23, .44), (.17, .60)], g)
    lathe([(.20, .60), (.21, .64), (.12, .74), (.13, .80), (.06, .86), (0, .86)], m), bead((0, 0, .38), .07, glow("#FFD070", 18), (1, 1, 1.8))
    for a in (0, PI / 2, PI, 3 * PI / 2):
        tube([(.25 * math.cos(a), .25 * math.sin(a), .16), (.27 * math.cos(a), .27 * math.sin(a), .40), (.19 * math.cos(a), .19 * math.sin(a), .64)], .012, m)
    tube([(-.27, 0, .42), (-.34, 0, .80), (0, 0, 1.10), (.34, 0, .80), (.27, 0, .42)], .013, mat("wire", "#C0C4CC", .2, 1.0))


@prop
def paper_lantern():
    m = mat("paper", "#E8281A", .6, Emission_Color="#FF3A14", Emission_Strength=.9)
    pr = [(.55 * math.sin(PI * (i / 40 * .84 + .08)) ** .7 * (1 - .035 * (i % 4 == 0)), .1 + i * .025) for i in range(41)]
    lathe(pr, m, 48)
    k = mat("wood", "#1A0E0A", .4)
    cyl((0, 0, .09), .22, .08, k, v=32), cyl((0, 0, 1.12), .22, .08, k, v=32), tube([(0, 0, 1.14), (0, 0, 1.4)], .012, k)
    for i in range(12):
        a = i * PI / 6
        tube([(.10 * math.cos(a), .10 * math.sin(a), .06), (.10 * math.cos(a), .10 * math.sin(a), -.22)], .012, mat("tassel", "#FFC23A", .5))


@prop
def candle_spike_cluster():
    k, wax = mat("iron", "#2A2230", .35, .8), mat("wax", "#F6E2B8", .4, Subsurface_Weight=.6, Subsurface_Scale=.1)
    lathe([(0, 0), (.34, 0), (.30, .06), (.06, .12), (.04, .7), (.05, 1.30), (0, 1.32)], k)
    for i in range(6):
        a = i * PI / 3
        R = .42 if i else 0
        x, y, z = R * math.cos(a), R * math.sin(a), 1.30 + (.14 if not i else .07 * (i % 2))
        if i:
            tube([(0, 0, 1.0), (x * .6, y * .6, 1.05), (x, y, z)], .025, k)
        lathe([(0, z), (.12, z + .02), (.10, z + .04), (0, z + .04)], k, 24).location = (x, y, 0)
        h = .30 + .05 * (i * 7 % 3)
        lathe([(.07, z + .04), (.072, z + h), (.05, z + h + .02), (0, z + h - .01)], wax, 24).location = (x, y, 0)
        lathe([(0, z + h + .03), (.034, z + h + .08), (.022, z + h + .16), (0, z + h + .24)], glow("#FFB040", 9), 16).location = (x, y, 0)


@prop
def skull_and_bone_scatter():
    m = bump(mat("bone", "#E8DCC0", .45, Coat_Weight=.3), 8, .15)
    s = blob([(0, .05, .50, .36, .42, .34), (0, -.22, .30, .24, .20, .20), (-.20, -.20, .34, .12, .14, .12), (.20, -.20, .34, .12, .14, .12)], .02, 5)
    paint(s, m)
    k = mat("hole", "#07050A", .9)
    for q in (-1, 1):
        bead((q * .145, -.35, .44), .098, k, (1, .6, 1))
    bead((0, -.42, .30), .045, k, (.8, .5, 1.3))
    for i in range(6):
        box((-.125 + .05 * i, -.385 + .012 * abs(i - 2.5), .125), (.044, .05, .10), m, bev=.012)
    for x, y, r in ((.72, -.05, 20), (.80, .10, -35), (-.62, -.10, 60)):
        c, d = Vector((x, y, .07)), Vector((math.cos(math.radians(r)), math.sin(math.radians(r)), 0))
        tube([c - d * .32, c, c + d * .32], .045, m)
        for e in (-1, 1):
            for t in (-1, 1):
                bead(c + d * .34 * e + Vector((-d.y, d.x, 0)) * .05 * t, .062, m)


# ---- buildings and machines

def window(x, y, z, w, h, lit, frame, side=0):
    """A lit window with a cross of glazing bars, on a wall facing -Y (side 0) or +X (side 1)."""
    rot = (0, 0, 90 * side)
    box((x, y, z), (w, .02, h), lit, rot, 0)
    for dx, dz, a, b in ((0, h / 2, w + .06, .04), (0, -h / 2, w + .06, .04), (-w / 2, 0, .04, h), (w / 2, 0, .04, h), (0, 0, .02, h), (0, 0, w, .02)):
        box((x + (0 if side else dx), y + (dx if side else 0), z + dz), (a, .05, b), frame, rot, .004)


@prop
def log_cabin():
    lg, dk = bump(mottle(mat("log", "#A8622E", .7), "#7A4018", "#C8844A", 3, stretch=(.4, 4, 4)), 5, .4, stretch=(.4, 4, 4)), mat("end", "#E0A868", .7)
    lit, fr, sn = glow("#FFB44A", 5), mat("frame", "#4A2814", .7), bump(mat("snow", "#F0F6FF", .55, Subsurface_Weight=.3, Subsurface_Scale=.1), 4, .3)
    for i in range(8):
        z = .08 + .135 * i
        for y in (-.65, .65):
            cyl((0, y, z), .072, 2.15, lg, (0, 90, 0), v=18)
            for s in (-1, 1):
                cyl((s * 1.08, y, z), .060, .012, dk, (0, 90, 0), v=18)
        for x in (-.92, .92):
            cyl((x, 0, z + .067), .072, 1.60, lg, (90, 0, 0), v=18)
            cyl((x, -.80, z + .067), .060, .012, dk, (90, 0, 0), v=18)
    prism([(-.70, 1.12), (.70, 1.12), (0, 1.72)], -.90, .90, lg, 0).rotation_euler = (0, 0, PI / 2)
    for s in (-1, 1):
        r = box((0, s * .46, 1.45), (2.35, 1.10, .07), fr, (-s * 40, 0, 0), .01)
        box((0, s * .47, 1.53), (2.42, 1.12, .12), sn, (-s * 40, 0, 0), .05)
    box((.55, .30, 1.85), (.26, .26, .70), bump(mat("stone", "#6A6670", .9), 7, .7), bev=.02), box((.55, .30, 2.23), (.32, .32, .08), sn, bev=.03)
    box((-.35, -.735, .46), (.42, .05, .86), fr, bev=.01), bead((-.21, -.775, .45), .022, mat("knob", "#FFC23A", .2, 1.0))
    window(.38, -.745, .62, .46, .40, lit, fr), window(1.0, 0, .62, .46, .40, lit, fr, 1)


@prop
def a_frame_cabin():
    w, d, sn = bump(mottle(mat("plank", "#B4703A", .7), "#8A4C20", "#D08A50", 3, stretch=(6, 1, 1)), 5, .3), mat("dark", "#4A2814", .7), bump(mat("snow", "#F4F8FF", .55), 4, .3)
    prism([(-.80, 0), (.80, 0), (0, 1.55)], -.60, .60, w, 0)
    for s in (-1, 1):
        box((s * .44, 0, .83), (.07, 1.50, 1.86), d, (0, -s * 27.3, 0), .01), box((s * .49, 0, .87), (.08, 1.54, 1.80), sn, (0, -s * 27.3, 0), .03)
    window(0, -.615, .95, .34, .36, glow("#FFC050", 6), d), box((0, -.62, .30), (.28, .04, .58), d, bev=.01)
    for s in (-1, 1):
        window(s * .33, -.615, .36, .20, .28, glow("#FFC050", 6), d)


@prop
def haunted_victorian_house():
    w, r, lit = bump(mat("wall", "#4A3A62", .9), 12, .5, stretch=(.2, .2, 6)), bump(mat("roof", "#1E1830", .8), 14, .7), glow("#FFB02A", 6)
    f = mat("trim", "#7A6A98", .8)
    def block(x, y, z, a, b, h, top, pyr=True):
        box((x, y, z + h / 2), (a, b, h), w, bev=.01), box((x, y, z + h), (a + .14, b + .14, .07), f, bev=.01)
        c = cyl((x, y, z + h + top / 2), max(a, b) * .82, top, r, (0, 0, 45), v=4, r2=.02 if pyr else .4)
        c.data.shade_flat() if hasattr(c.data, "shade_flat") else None
    block(0, 0, 0, 1.5, 1.1, 1.35, .75), block(-.80, -.25, 0, .62, .62, 2.15, 1.05), block(.72, -.35, 0, .70, .60, 1.05, .70), block(.25, 0, 1.45, .42, .42, .62, .60)
    tube([(-.80, -.25, 3.1), (-.80, -.25, 3.55)], .015, r)
    for x, y, z, a, h in [(-.80, -.565, 1.70, .20, .36), (-.80, -.565, .95, .20, .36), (-.12, -.56, .95, .22, .34), (.20, -.56, .95, .22, .34), (.72, -.66, .60, .28, .36), (.25, -.215, 1.76, .14, .24)]:
        window(x, y, z, a, h, lit, f)
    box((.05, -.56, .28), (.26, .05, .56), mat("door", "#1A1024", .8), bev=.01)


@prop
def red_barn():
    red, wh, rf = bump(mat("barn", "#B01E16", .8), 9, .6, stretch=(9, 9, .4)), mat("white", "#F2EFE8", .6), bump(mat("roof", "#4A4E5A", .6, .3), 9, .4)
    P = [(-1.0, 0), (1.0, 0), (1.0, 1.15), (.66, 1.72), (0, 2.02), (-.66, 1.72), (-1.0, 1.15)]
    prism(P, -1.3, 1.3, red, 0)
    for (x0, z0), (x1, z1) in zip(P[2:], P[3:]):
        L, a = math.dist((x0, z0), (x1, z1)), math.degrees(math.atan2(z1 - z0, x1 - x0))
        n = Vector((-(z1 - z0), x1 - x0)) / L * -.03
        box(((x0 + x1) / 2 + n.x, 0, (z0 + z1) / 2 + n.y), (L + .08, 2.8, .06), rf, (0, -a, 0), .008)
        box(((x0 + x1) / 2, -1.31, (z0 + z1) / 2 - .04), (L, .04, .07), wh, (0, -a, 0), .005)
    box((0, -1.31, .50), (.96, .04, 1.0), bump(mat("door", "#8A140E", .8), 9, .5, stretch=(9, 1, .4)), bev=.005)
    for x in (-.48, 0, .48):
        box((x, -1.335, .50), (.055, .04, 1.0), wh, bev=.004)
    for z in (.03, 1.0):
        box((0, -1.335, z), (1.02, .04, .06), wh, bev=.004)
    for s in (-1, 1):
        for t in (-1, 1):
            box((s * .24, -1.34, .50), (.05, .03, 1.06), wh, (0, t * 24, 0), .004)
        box((s * .985, -1.31, .58), (.06, .05, 1.16), wh, bev=.004)
        window(s * .74, -1.31, .66, .22, .26, glow("#FFC860", 2.5), wh)
    window(0, -1.31, 1.42, .34, .34, glow("#FFC860", 3), wh)
    for y in (-.7, .1, .9):
        window(1.0, y, .62, .28, .32, glow("#FFC860", 2), wh, 1)


@prop
def water_tower():
    w, k = bump(mat("tank", "#8A4A2E", .8), 12, .5, stretch=(6, 6, .3)), mat("steel", "#2E3440", .5, .6)
    cyl((0, 0, 1.75), .52, .85, w, v=36), cyl((0, 0, 2.36), .60, .38, k, v=36, r2=.03)
    for z in (1.42, 1.75, 2.08):
        cyl((0, 0, z), .53, .04, k, v=36)
    cyl((0, 0, 1.30), .60, .06, k, v=36)
    F = [(sx, sy) for sx in (-1, 1) for sy in (-1, 1)]
    for sx, sy in F:
        tube([(sx * .56, sy * .56, 0), (sx * .38, sy * .38, 1.3)], .035, k)
    for z0, z1 in ((.1, .65), (.65, 1.2)):
        a, b = .56 - .18 * z0 / 1.3, .56 - .18 * z1 / 1.3
        for s in (-1, 1):
            tube([(-a, s * a, z0), (b, s * b, z1)], .014, k), tube([(a, s * a, z0), (-b, s * b, z1)], .014, k)
            tube([(s * a, -a, z0), (s * b, b, z1)], .014, k), tube([(s * a, a, z0), (s * b, -b, z1)], .014, k)


@prop
def old_lighthouse():
    wh, rd, k = bump(mat("white", "#F2EEE6", .6), 5, .25), bump(mat("red", "#C81E1E", .5, Coat_Weight=.3), 5, .25), mat("iron", "#1A1C26", .4, .5)
    R = lambda z: .40 - .16 * (z / 1.9) ** .8
    for i in range(5):
        a, b = 1.9 * i / 5, 1.9 * (i + 1) / 5
        lathe([(R(a + (b - a) * j / 6), a + (b - a) * j / 6) for j in range(7)], rd if i % 2 else wh, 64)
    lathe([(.24, 1.86), (.36, 1.93), (.36, 1.98), (.17, 1.98)], k), lathe([(.17, 1.98), (.17, 2.10), (.18, 2.10)], rd)
    lathe([(.155, 2.10), (.155, 2.40)], mat("glass", "#FFF0C0", .05, Transmission_Weight=.8, Emission_Color="#FFD080", Emission_Strength=1.5)), bead((0, 0, 2.24), .08, glow("#FFE8A0", 25))
    lathe([(.22, 2.39), (.215, 2.42), (.12, 2.54), (.03, 2.60), (.035, 2.64), (0, 2.68)], rd), tube([(0, 0, 2.66), (0, 0, 2.85)], .009, k)
    for i in range(16):
        a = i * PI / 8
        c, s = math.cos(a), math.sin(a)
        tube([(.345 * c, .345 * s, 1.98), (.345 * c, .345 * s, 2.14)], .007, k)
        if i % 2 == 0:
            tube([(.16 * c, .16 * s, 2.10), (.16 * c, .16 * s, 2.40)], .008, k)
    for z in (2.06, 2.14):
        t = lathe([(.352, z), (.345, z + .010), (.338, z), (.345, z - .010), (.352, z)], k)
    for z, a in ((.50, -.5), (.95, .1), (1.40, -.4)):
        box((R(z) * math.sin(a), -R(z) * math.cos(a), z), (.085, .03, .14), glow("#FFC860", 3), (0, 0, math.degrees(a)), .004)
    box((.0, -.40, .15), (.16, .05, .30), k, bev=.01)


@prop
def helicopter():
    m = mat("heli", "#20242E", .4, .4)
    paint(blob([(0, -.25, 0, .30, .52, .30), (0, .20, .06, .22, .40, .22), (0, .8, .12, .06, .7, .06), (0, 1.40, .24, .04, .10, .20)], .02, 4), m)
    tube([(0, 0, .25), (0, 0, .44)], .04, m)
    for a in (20, 110):
        box((0, 0, .45), (2.5, .09, .02), m, (0, 0, a), .004)
    box((.05, 1.42, .30), (.02, .06, .50), m, (30, 0, 0), .004)
    for s in (-1, 1):
        tube([(s * .30, -.62, -.36), (s * .30, -.5, -.42), (s * .30, .42, -.42)], .025, m), tube([(s * .30, -.35, -.42), (s * .18, -.35, -.2)], .02, m), tube([(s * .30, .2, -.42), (s * .18, .2, -.2)], .02, m)


@prop
def canvas_ridge_tent():
    c, d = bump(mat("canvas", "#E8702A", .8, Subsurface_Weight=.2, Subsurface_Scale=.1), 4, .5), mat("dark", "#2A1208", .9)
    for s in (-1, 1):
        g = [(s * 1.0 * (1 - t) ** .9 + s * .02, 0, 1.25 * t) for t in np.linspace(0, 1, 9)]
        vs = [(x, y, z - .07 * math.sin(PI * (y + 1.2) / 2.4) * (z / 1.25)) for y in np.linspace(-1.2, 1.2, 13) for x, _, z in g]
        me = bpy.data.meshes.new("side")
        me.from_pydata(vs, [], [(i * 9 + j, (i + 1) * 9 + j, (i + 1) * 9 + j + 1, i * 9 + j + 1) for i in range(12) for j in range(8)])
        o = new("side", me)
        me.materials.append(c)
        smooth(o, 1)
        o.modifiers.new("t", "SOLIDIFY").thickness = .02
        f = prism([(s * .98, 0), (s * .30, 0), (s * .03, 1.18)], -1.16, -1.14, c, 0)
        tube([(s * 1.0, -1.2, 0), (0, -1.2, 1.28)], .02, mat("pole", "#C89A5A", .6)), tube([(0, -1.2, 1.24), (s * .7, -2.0, 0)], .008, mat("rope", "#E8D8B0", .8))
    prism([(-.98, 0), (.98, 0), (0, 1.2)], 1.10, 1.14, c, 0), prism([(-.9, .01), (.9, .01), (0, 1.12)], -.6, -.58, glow("#FF9A3A", .7), 0)
    tube([(0, -1.25, 1.26), (0, 1.25, 1.26)], .02, d)


@prop
def hearth_log_bench():
    b, e = bump(mottle(mat("bark", "#6A4226", .9), "#4A2A14", "#8A5C38", 4, stretch=(.3, 3, 3)), 6, .7, stretch=(.3, 3, 3)), mat("cut", "#D8A468", .7)
    prism([(-.24, .52)] + [(.24 * math.cos(a), .52 + .24 * math.sin(a)) for a in np.linspace(PI, 2 * PI, 14)][1:], -1.1, 1.1, b, .01).rotation_euler = (0, 0, PI / 2)
    box((0, 0, .53), (2.18, .46, .03), e, bev=.01)
    for x in (-.7, .7):
        cyl((x, 0, .16), .17, .62, b, (90, 0, 0), v=24), cyl((x, -.31, .16), .155, .012, e, (90, 0, 0), v=24)


@prop
def rock_outcrop():
    m = mat("rock", "#6A6A74", .9)
    r = random.Random(5)
    for x, y, s, h in ((0, 0, .8, 1.7), (.75, .1, .55, 1.0), (-.7, -.05, .6, 1.25), (.3, -.4, .45, .7)):
        c = cyl((x, y, h / 2), s, h, m, (0, 0, r.random() * 90), v=7, r2=s * .28)
        for v in c.data.vertices:
            v.co += Vector((r.uniform(-.1, .1), r.uniform(-.1, .1), r.uniform(-.12, .12))) * s * 1.6
        for p in c.data.polygons:
            p.use_smooth = False
        for q in list(c.modifiers):
            c.modifiers.remove(q)
