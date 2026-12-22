from studio import *
def wood(a='#3A2012',b='#7A4A26',rough=.35): return mottle(bump(mat('wood',a,rough,Coat_Weight=.25),3,.25,8,stretch=(.6,9,1)),a,b,2.2,.3,.7,stretch=(.5,7,1))
@scene
def pizza_party():
    world('#3A1A10',.4); w=wood(); bpy.ops.mesh.primitive_plane_add(size=60,location=(0,0,-.62)); bpy.context.object.data.materials.append(w)
    crust=bump(mottle(mat('cr','#D08A3C',.6),'#6A2E0E','#F0B868',2.6,.32,.62),7,.6); cheese=bump(mottle(mat('ch','#FFC84A',.4,Coat_Weight=.25,Subsurface_Weight=.3,Subsurface_Scale=.1),'#FF9A22','#FFE08A',2.4,.35,.65),5,.6,4,dist=.08); sauce=mat('sa','#B81E08',.25,Coat_Weight=.6)
    pep=bump(mottle(mat('pe','#B3200E',.42,Coat_Weight=.25),'#7E1208','#E0482A',7,.35,.7),14,.35); bas=bump(mat('ba','#1F7A1E',.5),4,.4,2)
    R=2.6; H=[]
    bpy.ops.mesh.primitive_torus_add(major_radius=R,minor_radius=.27,major_segments=160,minor_segments=24); t=bpy.context.object; t.scale.z=.8; smooth(t,0)
    for v in t.data.vertices: a=math.atan2(v.co.y,v.co.x); v.co*=1+.03*mathutils.noise.noise(Vector((math.cos(a)*3,math.sin(a)*3,v.co.z*3)))
    paint(t,crust); H.append(t); H.append(cyl((0,0,-.06),R-.02,.2,sauce,v=96)); 
    bpy.ops.mesh.primitive_circle_add(vertices=160,radius=R-.16,fill_type='TRIFAN',location=(0,0,.06)); c=bpy.context.object; md=c.modifiers.new('s','SUBSURF'); md.subdivision_type='SIMPLE'; md.levels=md.render_levels=4
    for v in c.data.vertices:
        a=math.atan2(v.co.y,v.co.x)
        if v.co.length>1: v.co*=1-.06*abs(math.sin(a*7+1))-.03*math.sin(a*17)
    paint(c,cheese); smooth(c,0); so=c.modifiers.new('o','SOLIDIFY'); so.thickness=.07; H.append(c)
    P=[]
    for ring,n in ((.75,4),(1.55,8),(2.12,11)):
        for k in range(n): a=6.283*k/n+ring*2; P.append((ring*math.cos(a)+random.gauss(0,.05),ring*math.sin(a)+random.gauss(0,.05)))
    for i,(x,y) in enumerate(P):
        if i%5==3:
            for dx in (0,.2):
                b=ball((x+dx,y+dx*.6,.18),.3,bas,24); b.scale=(1.15,.62,.12); b.rotation_euler=(.2,.15,x*4+dx*5); H.append(b)
        else:
            q=cyl((x,y,.13),.33,.07,pep,(random.uniform(-7,7),random.uniform(-7,7),0),.02,40); H.append(q)
            bpy.ops.mesh.primitive_torus_add(major_radius=.31,minor_radius=.03,location=(x,y,.165)); q2=bpy.context.object; q2.rotation_euler=q.rotation_euler; paint(q2,mat('pr','#6E0F06',.3,Coat_Weight=.6)); smooth(q2,0); H.append(q2)
    for i in range(12): halo((random.uniform(-1.5,1.5),1.2,random.uniform(.3,1)),.7,'#FFE0C0',.05,1)
    fl=mat('fl','#FFF6E8',.8)
    for i in range(240): x,y=random.uniform(-6,6),random.uniform(-3.5,3.5); ball((x,y,-.61),random.uniform(.006,.025),fl,8)
    tm=load('tomato',.95,(-3.6,-.1,-.2),(0,0,0),axis=None,sub=2); tune(tm,Roughness=.12,Coat_Weight=1.0); tm=load('tomato',.85,(-4.3,1.2,-.25),(0,0,70),axis=None,sub=2); tune(tm,Roughness=.12,Coat_Weight=1.0)
    for x,y,r in [(3.7,-.6,.5),(4.1,.2,2),(3.5,.8,4)]: b=ball((x,y,-.45),.42,bas,24); b.scale=(1.1,.6,.1); b.rotation_euler=(.3,.2,r)
    area((-4,3,4),(0,0,0),2,900,'#FFE6C0'); area((4,3.5,2.5),(0,0,0),2,900,'#FF7A2A'); area((0,-6,3),(0,0,0),4,160,'#FFD0A0')
    camera((0,-6.2,5.4),(0,-.15,0),42,(0,-.9,.1),1.0); return dict(hero=H)
@scene
def donut_shop():
    return dict(hero=exec_donuts())
def exec_donuts():
    world('#2A1040',.5); backdrop([(0,'#1E0630'),(.5,'#5A1470'),(1,'#1E0630')],y=9,h=9)
    dough=bump(mottle(mat('d','#D08C42',.55,Subsurface_Weight=.3,Subsurface_Scale=.1),'#B06A28','#F0C07A',2,.35,.65),18,.2); C=lambda c:mat('i',c,.14,Coat_Weight=1.0,Subsurface_Weight=.15,Subsurface_Scale=.06)
    ic={'pink':C('#FF4F8E'),'choc':C('#3E1608'),'vio':C('#8A4DFF'),'mint':C('#2FD8B4'),'white':C('#FFF4E8')}
    sp=[mat('s',c,.25,Coat_Weight=.5) for c in ['#FFFFFF','#FFD23F','#3BCEFF','#FF3D5E','#6CFF5B']]
    bpy.ops.mesh.primitive_uv_sphere_add(segments=10,ring_count=6,radius=.027); base=bpy.context.object; [setattr(p,'use_smooth',True) for p in base.data.polygons]; base.location=(0,0,-50)
    def donut(x,y,z,s,r,icing,spr=True,drizzle=None):
        L=[]; bpy.ops.mesh.primitive_torus_add(major_radius=1,minor_radius=.52,major_segments=64,minor_segments=24); d=smooth(bpy.context.object,1); d.scale.z=.85; paint(d,dough); L.append(d)
        bpy.ops.mesh.primitive_torus_add(major_radius=1,minor_radius=.555,major_segments=128,minor_segments=48); g=bpy.context.object; g.scale.z=.87; bm=bmesh.new(); bm.from_mesh(g.data); ph=random.random()*9
        dl=[]
        for v in bm.verts:
            a=math.atan2(v.co.y,v.co.x); lim=(.0+.13*math.sin(a*5+ph)+.08*math.sin(a*11+ph*2)) if math.hypot(v.co.x,v.co.y)>1 else -.04+.05*math.sin(a*4+ph)
            if v.co.z<lim-.05: dl.append(v)
        bmesh.ops.delete(bm,geom=dl,context='VERTS'); bm.to_mesh(g.data); paint(g,ic[icing]); smooth(g,0); m=g.modifiers.new('so','SOLIDIFY'); m.thickness=.06; m.offset=1; m=g.modifiers.new('sm','SMOOTH'); m.iterations=4; L.append(g)
        for i in range(120 if spr else 0):
            a=random.random()*6.283; b=random.uniform(.35,2.75); rr=1+.615*math.cos(b); q=new('sp',base.data.copy() if i<5 else base.data); q=new('sp2',random.choice(cop)); q.location=(rr*math.cos(a),rr*math.sin(a),.615*.87*math.sin(b)+.01); q.scale=(3.1,1,1)
            n=Vector((math.cos(b)*math.cos(a),math.cos(b)*math.sin(a),math.sin(b))); q.rotation_euler=(n.to_track_quat('Z','Y')@mathutils.Quaternion((0,0,1),random.random()*6)).to_euler(); L.append(q)
        if drizzle:
            for k in range(-6,7):
                pts=[]
                for j in range(21):
                    px=k*.24+.06*math.sin(j); py=-1.5+j*.15; rr=math.hypot(px,py)
                    if .5<rr<1.5: pts.append((px,py,.87*math.sqrt(max(0,.60**2-(rr-1)**2))+.02))
                    else:
                        if len(pts)>3: L.append(tube(pts,.035,ic[drizzle]))
                        pts=[]
                if len(pts)>3: L.append(tube(pts,.035,ic[drizzle]))
        group(L,(x,y,z),r,s); return L
    global cop; cop=[]
    for m in sp: d=base.data.copy(); d.materials.clear(); d.materials.append(m); cop.append(d)
    first=donut(0,0,0,.66,(62,8,20),'pink'); donut(-2.15,1.6,.35,.66,(38,34,0),'choc',False,'white'); donut(2.2,1.5,-.3,.66,(75,-24,60),'vio'); donut(-4.0,3.0,-.5,.72,(70,16,0),'mint'); donut(4.3,2.8,.55,.72,(48,-20,0),'choc'); donut(-1.2,4.5,-.95,.7,(60,10,0),'white'); donut(1.3,5,1.15,.7,(64,-10,0),'mint',False,'choc'); donut(-3.3,-3.2,-1.0,.62,(60,30,0),'vio'); donut(3.5,-3.4,.95,.55,(60,-30,0),'pink')
    area((-4,-6,6),(0,0,0),3,700,'#FFE6D0'); area((5,3,3),(0,0,0),3,1700,'#FF3FA0'); area((-6,3,-2),(0,0,0),3,1500,'#3F7BFF'); cam(0,54,12,-.5,.8); return first
@scene
def ramen_night():
    world('#1A1030',.45); backdrop([(0,'#080410'),(.5,'#2A0E3A'),(1,'#080414')],y=16,h=16)
    for x,c,z in [(-6,'#FF2A5A',1.2),(-3.6,'#FF9A2A',2),(4,'#2AD0FF',1.4),(6.4,'#FF2A9A',2),(1.5,'#FFB040',2.6),(-1.5,'#2AFFD0',2.4),(8,'#FFB040',.6),(-8,'#2A8AFF',.4)]: halo((x,13,z),random.uniform(.6,1.1),c,2.2,.4)
    t=wood('#1E0E08','#4A2614',.12); tune_=t; box((0,2,-1.1),(30,9,.2),t,bev=0)
    bowl=mat('bowl','#0E0E14',.08,Coat_Weight=1.0); red=mat('br','#D0141E',.12,Coat_Weight=1.0); H=[]
    prof=[(.0,-.95),(.62,-.95),(.66,-.80),(1.15,-.52),(1.62,-.05),(1.85,.34),(1.80,.36),(1.55,.0),(1.1,-.4),(0,-.6)]
    me=bpy.data.meshes.new('bowl'); N=96; me.from_pydata([(r*math.cos(6.2832*i/N),r*math.sin(6.2832*i/N),z) for i in range(N) for r,z in prof],[],[(i*10+k,((i+1)%N)*10+k,((i+1)%N)*10+k+1,i*10+k+1) for i in range(N) for k in range(9)]); b=new('bowl',me); me.materials.append(bowl); me.materials.append(red); smooth(b,2)
    for i,p in enumerate(me.polygons): p.material_index=1 if i%9 in(4,5) else 0
    H.append(b); broth=bump(mottle(mat('broth','#C8641A',.04,Coat_Weight=1.0,Subsurface_Weight=.2),'#8A3208','#F09A34',3,.35,.65),9,.12,2); H.append(cyl((0,0,.10),1.66,.02,broth,v=96))
    nd=mat('nd','#FFD878',.22,Coat_Weight=.6,Subsurface_Weight=.3,Subsurface_Scale=.05)
    for i in range(95):
        a=random.random()*6.283; r=random.uniform(.1,.75); cx,cy=-.25+random.gauss(0,.22),-.55+random.gauss(0,.22); p=[]
        for k in range(8): p.append((cx+(r+.1*math.sin(k))*math.cos(a+k*.55),cy+(r*.75)*math.sin(a+k*.55),.16+.22*max(0,1-r)+.10*math.sin(k*1.4+i)))
        H.append(tube(p,.034,nd,res=6))
    white=mat('eg','#FFF8EC',.15,Coat_Weight=.7,Subsurface_Weight=.3); yolk=mat('yo','#FF8A0A',.10,Coat_Weight=1.0,Subsurface_Weight=.3)
    for x,y,r in [(.72,-.92,.3),(1.12,-.5,1.2)]:
        e=ball((x,y,.26),.32,white); e.scale=(1.2,.92,.55); e.rotation_euler=(.5,0,r); y_=ball((x,y-.06,.36),.185,yolk); y_.scale=(1.1,.9,.5); y_.rotation_euler=(.5,0,r); H+=[e,y_]
    meat=bump(mottle(mat('me','#C87850',.3,Coat_Weight=.6,Subsurface_Weight=.25),'#7E3418','#F0C0A0',1.5,.42,.58),9,.3); rim=mat('mr','#5A1E0A',.3,Coat_Weight=.6)
    for x,y,z,r in [(-1.0,.15,.30,(28,10,0)),(-.55,.42,.36,(32,4,20)),(-.05,.55,.40,(35,0,0))]: H+=[cyl((x,y,z),.50,.09,meat,r,.03),cyl((x,y,z-.005),.525,.08,rim,r,.03)]
    nori=bump(mat('no','#0A1A10',.35),30,.5)
    for k in range(2): H.append(box((.75+.28*k,.75,.62),(.62,.03,.85),nori,(-14,12+6*k,14),.008))
    na=mat('na','#FFFFFF',.3,Coat_Weight=.4); pk=mat('pk','#FF4F86',.3,Coat_Weight=.4)
    c=cyl((-1.02,-.72,.30),.27,.08,na,(24,-14,0),.02); H.append(c); H.append(tube([(-1.02+.16*(1-k/14)*math.cos(k*.8),-.74+.15*(1-k/14)*math.sin(k*.8),.36+.02*math.sin(k*.8)) for k in range(14)],.022,pk))
    gr=mat('gn','#4FC02E',.3,Coat_Weight=.4)
    for i in range(46): a=random.random()*6.28; r=random.uniform(0,.5); bpy.ops.mesh.primitive_torus_add(major_radius=.055,minor_radius=.02,major_segments=16,minor_segments=8,location=(.25+r*math.cos(a),-.25+r*.8*math.sin(a),.46+random.uniform(-.06,.06)),rotation=(random.uniform(-.7,.7),random.uniform(-.7,.7),0)); q=bpy.context.object; paint(q,gr); smooth(q,0); H.append(q)
    cs=mat('cs','#C81A20',.15,Coat_Weight=1.0)
    for d in (0,.16): H.append(tube([(1.0+d,-.35,.50),(3.6+d,-.15+d,1.05)],.045,cs,radii=[.6,1.2]))
    for i in range(7): halo((random.uniform(-1.2,1.2),.9,random.uniform(.6,1.1)),random.uniform(.5,.9),'#FFD8C0',.12,1)
    area((-4,-3,5),(0,0,0),2,520,'#FFE2BC'); area((5,3,3),(0,0,0),2.5,1200,'#FF2A7A'); area((-5,4,2),(0,0,0),2.5,1200,'#2A8AFF'); area((0,3,4),(0,0,0),2,350,'#FFC080')
    camera((0,-9,4.6),(0,0,.05),62,(0,-.7,.3),1.0); return dict(hero=H)
@scene
def sushi_train():
    world('#1A1420',.5); backdrop([(0,'#0A0608'),(.45,'#2A0E10'),(.6,'#6A1A14'),(1,'#120608')],y=12,h=12)
    for x in (-5.2,-1.75,1.75,5.2):
        halo((x,10.5,1.0),1.5,'#FF6A2A',.8,1.4); lt=load('paper-lantern',1.9,(x,10,1.0),(0,0,0)); tune(lt,Emission_Color='#FF3A1A',Emission_Strength=.9) if 0 else None; p=bpy.data.lights.new('p','POINT'); p.energy=260; p.color=rgb('#FF9A4A'); p.shadow_soft_size=.6; o=new('p',p); o.location=(x,8.6,.8)
    belt=bump(mat('belt','#15181C',.3,.6),1.7,.0); box((0,.3,-.92),(30,2.5,.1),belt); st=mat('st','#C8D0D8',.15,1.0)
    for x in range(-16,17): box((x*.62,.3,-.865),(.05,2.45,.012),st,(0,0,16),0)
    box((0,-1.05,-.84),(30,.10,.14),st); box((0,1.65,-.84),(30,.10,.14),st); wd=wood('#4A2410','#8A5028'); box((0,-3.1,-1.1),(30,4,.3),wd)
    rice=bump(mat('rice','#FFFDF6',.35,Subsurface_Weight=.4,Subsurface_Scale=.05),1,.1); grain=ball((0,0,-40),.05,mat('grain','#FFFEFA',.3,Subsurface_Weight=.4,Coat_Weight=.3),10); 
    def g(obs,cx,cy,cz,sx,sy,sz,n=330):
        obs.append(o:=ball((cx,cy,cz),1,rice,24)); o.scale=(sx*.93,sy*.93,sz*.9)
        for i in range(n):
            u=random.random()*6.283; v=math.acos(random.uniform(-1,1)); d=Vector((math.sin(v)*math.cos(u),math.sin(v)*math.sin(u),math.cos(v))); sg=lambda a:math.copysign(abs(a)**.75,a); q=new('gr',grain.data); q.location=(cx+sx*sg(d.x),cy+sy*sg(d.y),cz+sz*sg(d.z)); q.scale=(1.7,.8,.8); q.rotation_euler=(random.random()*6,random.random()*6,random.random()*6); obs.append(q)
    def fish(c1,c2): return bump(mottle(mat('f',c1,.14,Coat_Weight=1.0,Subsurface_Weight=.35,Subsurface_Scale=.08),c1,c2,2.6,.62,.72,'wave',stretch=(1.6,.7,.4)),12,.08)
    F=[fish('#FF5A1E','#FFD0A8'),fish('#C8102A','#FF6A70'),mat('eggy','#FFC21E',.3,Coat_Weight=.4,Subsurface_Weight=.3),fish('#FF8A5A','#FFE8D8')]; nori=bump(mat('no','#08150C',.4),30,.5)
    def plate(x,y,kind,rimc):
        L=[]; L.append(cyl((x,y,-.80),.62,.05,mat('p0',rimc,.12,Coat_Weight=1.0),v=64)); L.append(cyl((x,y,-.745),1.02,.05,mat('p1',rimc,.10,Coat_Weight=1.0),bev=.02,v=96)); L.append(cyl((x,y,-.722),.86,.03,mat('p2','#FFF8EC',.12,Coat_Weight=1.0),v=96))
        for dy,dx in ((-.30,-.12),(.26,.12)):
            cx,cy=x+dx,y+dy
            if kind<4:
                g(L,cx,cy,-.53,.52,.20,.17); 
                bpy.ops.mesh.primitive_grid_add(x_subdivisions=24,y_subdivisions=10,size=1,location=(cx,cy,-.30)); q=bpy.context.object
                for v in q.data.vertices: X,Y=v.co.x*2,v.co.y*2; v.co.x*=1.42; v.co.y*=.56; v.co.z=.06-.16*abs(X)**2.6-.12*Y*Y+.02*math.sin(X*5)
                paint(q,F[kind]); so=q.modifiers.new('s','SOLIDIFY'); so.thickness=.10 if kind!=2 else .15; so.offset=-1; bv=q.modifiers.new('b','BEVEL'); bv.width=.03; bv.segments=3; smooth(q,1); L.append(q)
                if kind==2: L.append(box((cx,cy,-.40),(.16,.60,.36),nori,bev=.05))
            else:
                L.append(cyl((cx-.36,cy,-.52),.27,.42,nori,v=48)); L.append(cyl((cx+.36,cy,-.52),.27,.42,nori,v=48))
                for sx in (-.36,.36):
                    g(L,cx+sx,cy,-.32,.23,.23,.05,90); L.append(cyl((cx+sx,cy,-.27),.10,.05,F[1],bev=.02,v=24))
        return L
    h=plate(0,0,0,'#D01A24'); plate(-2.45,.1,1,'#1E5ACF'); plate(2.45,.1,2,'#0F9A6A'); plate(-4.9,.15,4,'#E0A81E'); plate(4.9,.15,1,'#7A2AC8')
    area((-3,-4,4),(0,0,0),2,560,'#FFE8CC'); area((4,4,3),(0,0,0),2.5,1100,'#FF7A3A'); area((-5,4,2),(0,0,0),2.5,900,'#4F8AFF'); camera((0,-10,3.0),(0,0,-.60),66,(0,-.4,-.4),1.0); return dict(hero=h)
@scene
def maple_stack():
    world('#2A1408',.5); backdrop([(0,'#160804'),(.45,'#4A1E0C'),(.6,'#A04A18'),(1,'#1E0A06')],y=14,h=14)
    for i in range(16): halo((random.uniform(-8,8),12,random.uniform(-.8,2.4)),random.uniform(.3,.7),random.choice(['#FFB04A','#FF7A2A','#FFE0A0']),1.3,.4)
    box((0,2,-1.18),(30,9,.2),wood('#2A1208','#6A3416',.3),bev=0); H=[]
    H.append(cyl((0,0,-1.02),2.15,.08,mat('pl','#F4F6FA',.10,Coat_Weight=1.0),bev=.03,v=128))
    top=bump(mottle(mat('t','#B06020',.45,Subsurface_Weight=.2),'#8A3E10','#D88A3A',1.6,.35,.65),6,.15); side=bump(mat('sd','#FFD892',.65,Subsurface_Weight=.4,Subsurface_Scale=.1),16,.5)
    zs=[]
    for i in range(6):
        z=-.88+.235*i; r=1.36-.02*i; ox,oy=random.gauss(0,.05),random.gauss(0,.05); zs.append(z)
        bpy.ops.mesh.primitive_uv_sphere_add(segments=96,ring_count=32,radius=1,location=(ox,oy,z)); q=bpy.context.object
        for v in q.data.vertices: rr=math.hypot(v.co.x,v.co.y); a=math.atan2(v.co.y,v.co.x); k=r*(rr**.42 if rr>0 else 0)*(1+.018*math.sin(a*3+i*2)); v.co.x,v.co.y=math.cos(a)*k,math.sin(a)*k; v.co.z=math.copysign(abs(v.co.z)**.7,v.co.z)*.128
        q.data.materials.append(top); q.data.materials.append(side); smooth(q,0)
        for p in q.data.polygons: p.material_index=1 if abs(p.normal.z)<.72 and math.hypot(p.center.x,p.center.y)>r*.88 else 0
        H.append(q)
    syr=mat('sy','#7A2204',.03,Transmission_Weight=.45,IOR=1.45,Coat_Weight=1.0); zt=zs[-1]+.13
    parts=[(0,0,zt+.02,.98,.98,.055)]
    for k in range(15):
        a=6.283*k/15+random.gauss(0,.08); L=random.uniform(.25,1.05); R=1.30
        for j in range(5): f=j/4; parts.append((math.cos(a)*(.85+.5*f),math.sin(a)*(.85+.5*f),zt+.03-.05*f*f,.18,.18,.06))
        n=int(L/.07)
        for j in range(n): parts.append((math.cos(a)*(R+.07),math.sin(a)*(R+.07),zt-.05-j*.07,.085,.085,.07))
        parts.append((math.cos(a)*(R+.08),math.sin(a)*(R+.08),zt-.05-n*.07,.12,.12,.13))
    s=blob(parts,.03,5); paint(s,syr); H.append(s)
    bu=mat('bu','#FFE070',.2,Coat_Weight=.6,Subsurface_Weight=.5,Subsurface_Scale=.15); H.append(box((0,-.05,zt+.17),(.56,.5,.24),bu,(4,-3,24),.05)); m=blob([(0,-.05,zt+.07,.52,.48,.04),(.3,-.3,zt+.06,.2,.2,.03)],.02,4); paint(m,bu); H.append(m)
    bl=bump(mat('bb','#2A3A8E',.35,Coat_Weight=.3),6,.2)
    for x,y,z in [(-.75,-.35,zt+.13),(-.55,-.62,zt+.13),(.72,-.45,zt+.13),(1.7,-.9,-.85),(1.95,-.6,-.85),(-1.75,-.8,-.85),(-1.6,-1.1,-.85),(-1.95,-.5,-.85),(1.5,-1.15,-.85)]: H.append(ball((x,y,z),.14,bl,24))
    area((-4,-4,4),(0,0,0),2,620,'#FFE6C0'); area((4,4,2.5),(0,0,0),2.5,1500,'#FF9A3A'); area((-5,3,2),(0,0,0),2.5,700,'#FF5A3A'); camera((0,-11.5,2.0),(0,0,-.2),52,(0,-1.2,0),1.0); return dict(hero=H)
@scene
def movie_night():
    world('#0A0A14',.3); sc=glow('#FFF2DC',2.4); box((-1.2,13,1.2),(10.5,.1,4.2),sc,bev=0); red=bump(mat('cu','#9A0A14',.6),1.2,.0)
    for sx in(-1,1):
        for k in range(12): cyl((-1.2+sx*(5.6+.42*k),12.8,1),.26,9,red,v=24)
    st=mat('seat','#7A0E16',.6)
    for row,(y,z) in enumerate([(9,-1.5),(6.5,-1.6),(4,-1.75)]):
        for k in range(-6,7): box((k*1.25+(row%2)*.6,y,z),(1.05,.3,1.0),st,bev=.18)
    # The hero: a tub of popcorn, some of it in the air.
    H=[]; N=28; me=bpy.data.meshes.new('tub'); vs=[];fs=[]
    for i in range(N*4): a=6.2832*i/(N*4); vs+= [(.62*math.cos(a),.62*math.sin(a),-1.25),(.92*math.cos(a),.92*math.sin(a),.12)]
    n=N*4; fs=[(2*i,2*((i+1)%n),2*((i+1)%n)+1,2*i+1) for i in range(n)]; me.from_pydata(vs,[],fs); t=new('tub',me); me.materials.append(mat('w','#FFF6EC',.3,Coat_Weight=.5)); me.materials.append(mat('r','#E0101E',.25,Coat_Weight=.6)); smooth(t,0); H.append(t)
    for i,p in enumerate(me.polygons): p.material_index=(i//4)%2
    bpy.ops.mesh.primitive_torus_add(major_radius=.92,minor_radius=.035,major_segments=96,location=(0,0,.12)); q=bpy.context.object; paint(q,me.materials[0]); smooth(q,0); H.append(q)
    pm=bump(mottle(mat('pc','#FFF0C0',.45,Subsurface_Weight=.5,Subsurface_Scale=.05),'#FFC83A','#FFFAE8',2.2,.3,.5),8,.4); K=[]
    for k in range(6):
        b=blob([(random.gauss(0,.45),random.gauss(0,.45),random.gauss(0,.35),random.uniform(.35,.6),random.uniform(.35,.6),random.uniform(.3,.55)) for _ in range(6)],.09,3); paint(b,pm); b.location=(0,0,-60); K.append(b.data)
    def pop(x,y,z,s=.15): q=new('pop',random.choice(K)); q.location=(x,y,z); q.scale=(s,)*3; q.rotation_euler=(random.random()*6,random.random()*6,random.random()*6); H.append(q)
    for i in range(170): a=random.random()*6.283; r=.86*math.sqrt(random.random()); pop(r*math.cos(a),r*math.sin(a),.10+.42*(1-(r/.9)**2)+random.uniform(-.05,.05))
    for x,y,z in [(-.9,-.4,.75),(-1.4,.3,.35),(.95,-.3,.8),(1.5,.2,.5),(.3,-.5,.95),(-.35,.2,1.0),(1.9,.6,.9),(-2.0,.5,.8),(1.25,-.6,-.1),(-1.3,-.8,-.25)]: pop(x,y,z,.17)
    tk=mat('tk','#FFB81E',.35,Coat_Weight=.4)
    for x,y,z,r in [(2.55,.5,-.45,(70,12,-24)),(2.9,.9,-.25,(74,18,-10))]:
        L=[box((0,0,0),(1.3,.62,.03),tk,bev=.01),text('ADMIT ONE',(0,0,.02),.2,mat('ink','#7A0A12',.4),(0,0,0),.004,0,REPO+'/launcher/app/ui/assets/fonts/Archivo.ttf')]; group(L,(x,y,z),r,1.05)
    for x,z,s in [(-3.4,-.75,1.0)]: H+=[]; cyl((x,.6,-.85),.42,1.3,mat('cup','#E0101E',.2,Coat_Weight=.8),r2=.55); cyl((x,.6,-.17),.6,.07,mat('lidw','#F4F6FA',.2,Coat_Weight=.6),bev=.02); tube([(x+.1,.6,-.2),(x+.2,.6,.6),(x+.45,.5,.75)],.05,mat('straw','#FFE0E0',.3))
    halo((-1.2,11,1.2),7,'#FFE6C0',.35,1.2); area((-1.2,9,3),(0,0,0),4,1700,'#FFE6C8'); area((-4,-5,4),(0,0,0),2,420,'#FFD8B0'); area((5,3,1),(0,0,0),3,900,'#FF2A3A'); area((-5,3,0),(0,0,0),3,700,'#3A6AFF')
    cam(.35,54,12,-.6,.8); return dict(hero=H)
if __name__=='__main__': main(sys.argv[1:] or list(SCENES))
