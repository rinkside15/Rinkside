from scenes_places import *
SCENES.clear()
@scene
def neon():
    world('#0A0418',.25); br=[mat('br'+str(i),c,.75) for i,c in enumerate(['#3A2030','#442436','#2E1A2A','#4C2A3A'])]; mo=bump(mat('mo','#1E1220',.95),9,.5); box((0,1.3,0),(30,.3,8),mo,bev=0)
    b0=box((0,0,-60),(.56,.20,.20),br[0],bev=.025,) ; dg=bpy.context.evaluated_depsgraph_get(); bm_=bpy.data.meshes.new_from_object(b0.evaluated_get(dg)); V=[]
    for m in br: d=bm_.copy(); d.materials.clear(); d.materials.append(bump(m,6,.8)); V.append(d)
    for r in range(-8,9):
        for c in range(-10,11): o=new('b',random.choice(V)); o.location=(c*.60+(r%2)*.30,1.10+random.uniform(-.02,.02),r*.235); o.rotation_euler=(random.gauss(0,.01),random.gauss(0,.006),random.gauss(0,.01))
    H=[]; clip=mat('cl','#C8D0D8',.2,1.0); off=mat('bkpl','#0A0A10',.4)
    def neon_(P,c,st=6,r=.038,y=.55,closed=False):
        if closed: P=P+[P[0]]
        P3=[(x,y,z) for x,z in P]; H.append(tube(P3,r*.62,glow(mixc(c,'#FFFFFF',.22),st*.26),res=8)); g=tube(P3,r,mat('gt',c,.02,Transmission_Weight=1.0,IOR=1.02,Emission_Color=c,Emission_Strength=.45),res=8); g.visible_shadow=False; H.append(g)
        n=max(3,len(P)//2)
        for k in range(0,len(P),max(1,len(P)//5)): p=bpy.data.lights.new('n','POINT'); p.energy=13; p.color=rgb(c); p.shadow_soft_size=.15; o=new('n',p); o.location=(P[k][0],y+.10,P[k][1])
    R=lambda x,z,a:(x*math.cos(a)-z*math.sin(a),x*math.sin(a)+z*math.cos(a))
    for s in(-1,1):   # crossed sticks, outlined
        a=math.radians(52); st=[(-1.25,.055),(.95,.055),(1.10,.10),(1.40,.34),(1.52,.26),(1.24,-.05),(1.05,-.075),(-1.25,-.055)]; P=[R(x,z,-a) for x,z in st]; P=[(s*x*1.0,z*.98+.10) for x,z in P]; D=[]
        for i in range(len(P)): 
            p,q=P[i],P[(i+1)%len(P)]; D+=[(p[0]+(q[0]-p[0])*t,p[1]+(q[1]-p[1])*t) for t in ([.04,.35,.65,.96] if math.dist(p,q)>.5 else [.2,.8])]
        neon_(D,'#FF1E78' if s<0 else '#18C8FF',y=.62 if s<0 else .48,closed=True)
    neon_([(.34*math.cos(t),.115*math.sin(t)-.76) for t in np.linspace(0,6.283,25)],'#FFD23A',9); neon_([(-.34,-.76),(-.34,-.90)]+[(.34*math.cos(t),.115*math.sin(t)-.90) for t in np.linspace(3.1416,6.283,13)]+[(.34,-.76)],'#FFD23A',9)
    for sx in(-1,1):
        for k,c in enumerate(['#8A3AFF','#FF1E78','#18C8FF']): X=1.75+.30*k; neon_([(sx*X,.80-.02*k),(sx*(X+.02),.5),(sx*(X+.35),0),(sx*(X+.02),-.5),(sx*X,-.80)] if 0 else [(sx*X,.82),(sx*(X+.42),.0),(sx*X,-.82)],c,8)
    def star(x,z,r,c): neon_([((r if k%2==0 else r*.42)*math.cos(math.pi/2+k*math.pi/5)+x,(r if k%2==0 else r*.42)*math.sin(math.pi/2+k*math.pi/5)+z) for k in range(10)],c,7,.026,closed=True)
    star(-3.55,.1,.36,'#FFD23A'); star(3.55,.1,.36,'#FFD23A'); area((0,-7,4),(0,0,0),4,60,'#A080FF'); cam(-.1,54,12,.5,1.4); return dict(hero=H)
@scene
def frozen_pond():
    backdrop([(0,'#FFB890'),(.44,'#F08A90'),(.52,'#8A6AB8'),(.65,'#2E3E90'),(1,'#0A1240')],y=60,h=50,z=6); world('#6A80C8',.42); st=glow('#FFFFFF',4)
    for i in range(120): ball((random.uniform(-24,24),58,random.uniform(3,10)),random.choice([.03,.05]),st,6)
    for x,h,c in [(-16,6,'#5A68B0'),(-8,4.6,'#6A74B8'),(0,5.4,'#5A68B0'),(9,7,'#4E5CA8'),(18,5.5,'#6A74B8')]: m=cyl((x,46,-1.5+h*.4),h*1.5,h,mottle(bump(mat('mt',c,.9),1.2,.8,4),c,'#E8F0FF',.6,.45,.6),v=9,r2=.05)
    ice('#8FC0E8',.05,-1.02,.5); sn=bump(mat('sn','#E8F0FF',.65,Subsurface_Weight=.3,Subsurface_Scale=.2),2.2,.35)
    for x,y,w,h in [(-7,8,3.4,.7),(7,8,3.4,.7),(-3,13,4,.6),(3.4,14,4.4,.7),(-5.6,2.0,1.7,.45),(5.8,2.2,1.9,.5),(0,16,6,.6)]: q=ball((x,y,-1.1),1,sn,40); q.scale=(w,1.6,h)
    for x,y,s in [(-6.4,9,3.2),(-4.6,11,2.7),(-8.4,12,3.8),(6.2,9.5,3.1),(8.4,11,3.8),(4.8,13,2.6),(-2.6,14.5,2.4),(10.5,13,4)]: load('snow-laden-spruce',s,(x,y,-.7),(0,0,x*70),axis=2,anchor='base')
    load('log-cabin',2.5,(-3.55,7.4,-.75),(0,0,34),anchor='base'); pt((-3.0,5.6,-.1),60,'#FFA84A',.2); load('snowman',.95,(3.3,3.4,-.98),(0,0,-20),axis=2,anchor='base')
    H=[]; red=mat('rd','#E0142A',.18,Coat_Weight=1.0); W,D,T=1.02,.75,.60   # the net: the hero
    for y,dz in((0,0),): H+= [tube([(-W,0,-1.02),(-W,0,T-.12),(-W+.10,0,T),(W-.10,0,T),(W,0,T-.12),(W,0,-1.02)],.062,red,res=10)]
    wh=mat('wh','#F4F6FA',.3,Coat_Weight=.4); H.append(tube([(-W,0,-1.0),(-W*.98,D*1.3,-1.0),(W*.98,D*1.3,-1.0),(W,0,-1.0)],.04,wh,res=8)); H.append(tube([(-W+.1,.02,T),(-W+.12,D*.7,T-.03),(W-.12,D*.7,T-.03),(W-.1,.02,T)],.03,wh,res=8))
    nt=mat('nt','#F8FAFF',.6)
    def net(f,nu,nv):
        for i in range(nu+1): H.append(tube([f(i/nu,v) for v in np.linspace(0,1,8)],.0085,nt,res=3))
        for j in range(nv+1): H.append(tube([f(u,j/nv) for u in np.linspace(0,1,8)],.0085,nt,res=3))
    net(lambda u,v:((-W+.08)+(2*W-.16)*u,D*.7+(D*.6)*(1-v)+.06*math.sin(u*3.14)*math.sin(v*3.14),-1.0+(T+.97)*v),20,15)
    for s in(-1,1): net(lambda u,v,s=s:(s*(W-.03*u),(D*(.7+.6*(1-v)))*u,-1.0+(T+.97)*v),7,15)
    net(lambda u,v:((-W+.1)+(2*W-.2)*u,D*.7*v,T-.02),20,6)
    wd=mat('wd','#E8B870',.35,Coat_Weight=.5); tp=mat('tp','#16161C',.6)
    for x0,z0,x1,sg in [(1.62,.72,1.12,-1),(-1.62,.72,-1.12,1)]: 
        H.append(tube([(x0,-.35,z0),(x1,-.42,-.90)],.036,wd)); H.append(box((x1+sg*.17,-.42,-.94),(.40,.05,.12),tp,(0,0,0),.02))
    H.append(cyl((.10,-1.1,-.98),.13,.07,mat('pk','#0A0A0E',.35,Coat_Weight=.5),bev=.02))
    lm=load('lantern-post' if 0 else 'camping-lantern',.52,(-1.98,-.3,-1.0),(0,0,0),axis=2,anchor='base'); pt((-1.98,-.6,-.7),18,'#FFB04A',.1)
    P=[(-4.6,2.0,.85),(-2.4,1.6,.42),(0,1.5,.98),(2.4,1.6,.42),(4.6,2.0,.85)]; import scipy.interpolate as si; f=si.CubicSpline([p[0] for p in P],[p[2] for p in P])
    tube([(x,1.6,float(f(x))*.0+1.02-.18*abs(math.sin(x*1.0))) for x in np.linspace(-5,5,60)],.010,mat('wr','#1A1A22',.7))
    for k,x in enumerate(np.linspace(-4.9,4.9,27)): z=1.02-.18*abs(math.sin(x)); ball((x,1.6,z-.05),.042,glow('#FFC860',16),12)
    snowfall(70) if 'snowfall' in globals() else 0
    area((-4,-6,4),(0,0,0),2.5,520,'#FFE0C8'); area((5,6,3),(0,0,0),3,900,'#FF9A8A'); area((-5,5,4),(0,0,0),3,700,'#7A9AFF'); cam(.05,49,12,-.1,1.2,look=(0,0,-.05)); return dict(hero=H)
@scene
def retro_arcade():
    world('#0A0418',.4); env('studio',.6,20,'#D8C0FF'); fl=mat('fl','#120830',.06,Coat_Weight=1.0); box((0,3,-1.12),(30,16,.1),fl,bev=0); backdrop([(0,'#060214'),(.5,'#1E0A44'),(1,'#060214')],y=12,h=10)
    def screen(kind):
        im=np.zeros((96,128,4),np.float32); im[...,3]=1; c=lambda h:[*rgb(h)]; 
        def bl(rows,x,y,h):
            for j,r in enumerate(rows):
                for i,q in enumerate(r):
                    if q!='.': im[95-(y+j),x+i,:3]=c(h)
        inv=['..#.....#..','...#...#...','..#######..','.##.###.##.','###########','#.#######.#','#.#.....#.#','...##.##...']
        if kind==0:
            for r,h in enumerate(['#FF3A8A','#FFC83A','#3AFFB0','#3AC8FF']):
                for k in range(7): bl(inv,8+k*16,10+r*13,h)
            bl(['.....#.....','....###....','.#########.','###########','###########'],58,84,'#FFFFFF'); bl(['#']*8,63,70,'#FFFF60')
            for k in range(4): bl(['..######..','.########.','##########','###....###'],10+k*31,72,'#3AFF5A')
        elif kind==1:
            im[...,:3]=c('#02020A')
            for y in range(6,92,12):
                for x in range(6,124,8): bl(['##','##'],x,y,'#FFD8A0')
            for a,b,w,h in [(20,16,30,8),(70,16,40,8),(20,40,8,30),(44,42,40,8),(100,40,8,30),(44,66,40,8)]: bl(['#'*w]*h,a,b,'#2A4AFF')
            bl(['...######..','.#########.','##########.','########...','#####......','########...','##########.','.#########.','...######..'],54,54,'#FFE01E'); [bl(['..####..','.######.','##.##.##','########','########','########','#.##.##.'],x,y,h) for x,y,h in [(86,54,'#FF3A3A'),(12,28,'#FFA0E0'),(112,28,'#3AF0FF')]]
        else:
            for y in range(48): im[95-y,:,:3]=np.array(c('#2A0A5A'))*(1-y/48)+np.array(c('#FF4A8A'))*(y/48)
            for y in range(48,96):
                w=(y-48)*1.3+3; x0=int(64-w); im[95-y,:,:3]=c('#1A7A3A' if (int(400/(y-44)))%2 else '#24A04A'); im[95-y,max(0,x0):min(128,int(64+w)),:3]=c('#3A3A4A'); 
                if int(400/(y-44))%2: im[95-y,62:66,:3]=c('#FFFFFF')
            bl(['....########....','...##########...','..##......##....','################','################','##.##########.##','################','###..........###'],56,78,'#FF2A3A')
        i=bpy.data.images.new(f'scr{kind}',128,96); i.colorspace_settings.name='Linear Rec.709' if 0 else i.colorspace_settings.name; i.pixels=(np.where(im<=0,0,im**(1/2.2))).ravel(); i.pack()
        m=bpy.data.materials.new('scr'); m.use_nodes=True; n,l,b=nodes(m); t=n.new('ShaderNodeTexImage'); t.image=i; t.interpolation='Closest'; b.inputs['Base Color'].default_value=(0,0,0,1); b.inputs['Roughness'].default_value=.1; b.inputs['Coat Weight'].default_value=1; l.new(t.outputs[0],b.inputs['Emission Color']); b.inputs['Emission Strength'].default_value=3.2; return m
    def cab(x,y,rz,s,c,trim,name,kind):
        L=[]; w=.62; prof=[(-.55,-1.1),(.50,-1.1),(.50,1.12),(-.30,1.12),(-.42,1.06),(-.42,.78),(-.16,.70),(-.02,.0),(-.46,-.16),(-.56,-.30),(-.46,-.38)]; side=mat('sd',c,.14,Coat_Weight=1.0); bk=mat('bk','#0A0A10',.3,Coat_Weight=.6); tr=glow(trim,6)
        for sx in(-1,1):
            me=bpy.data.meshes.new('s'); n=len(prof); vs=[(sx*w-.035,y_,z) for y_,z in prof]+[(sx*w+.035,y_,z) for y_,z in prof]; me.from_pydata(vs,[],[tuple(range(n))[::-1],tuple(range(n,2*n))]+[(k,(k+1)%n,n+(k+1)%n,n+k) for k in range(n)]); o=new('s',me); me.materials.append(side); L.append(o); bm=bmesh.new(); bm.from_mesh(me); bmesh.ops.recalc_face_normals(bm,faces=bm.faces); bm.to_mesh(me); L.append(tube([(sx*w,y_-.0,z) for y_,z in prof[2:]+prof[:1]],.022,tr,res=2))
        L.append(box((0,-.10,.92),(2*w,.60,.36),bk,bev=0)); mq=box((0,-.415,.92),(2*w-.08,.02,.25),mat('mq',trim,.2,Emission_Color=trim,Emission_Strength=1.6),bev=0); L.append(mq); L.append(text(name,(0,-.43,.92),.20,mat('ink','#0A0418',.4),(90,0,0),.006,0,FONT))
        L.append(box((0,.10,.35),(2*w,.10,.80),bk,(-11,0,0),0)); bpy.ops.mesh.primitive_plane_add(size=1,location=(0,-.02,.36),rotation=(math.radians(79),0,0)); p=bpy.context.object; p.scale=(.98,.70,1); p.data.materials.append(screen(kind)); L.append(p)
        L.append(box((0,-.24,-.07),(2*w,.50,.05),bk,(20,0,0),.01)); L.append(cyl((-.30,-.27,.04),.018,.17,mat('jr','#D0D8E0',.1,1.0))); L.append(ball((-.30,-.27,.15),.065,mat('jb','#FF1E3A',.08,Coat_Weight=1.0),24))
        for k,h in enumerate(['#FFD21E','#1EC8FF','#3AFF6A','#FF4AC0']): L.append(cyl((.10+.13*(k%2)+.05*(k//2),-.36+.13*(k//2),-.05+.045*(k//2)),.048,.05,mat('bt',h,.1,Coat_Weight=1.0,Emission_Color=h,Emission_Strength=1.2),(20,0,0),.012,24))
        L.append(box((0,-.46,-.72),(2*w,.05,.70),bk,bev=0)); L.append(box((0,-.50,-.62),(.34,.03,.30),mat('cd','#2A2A34',.3,.6),bev=.02)); [L.append(box((sx*.08,-.52,-.58),(.05,.02,.10),glow('#FF3A2A',7),bev=.01)) for sx in(-1,1)]
        group(L,(x,y,-.02),(0,0,rz),s); q=bpy.data.lights.new('q','AREA'); q.energy=26; q.size=.7; q.color=rgb(trim); o=new('q',q); o.location=(x,y-1.0,.3); o.rotation_euler=(-1.2,0,0); return L
    H=cab(.0,-.2,-8,.98,'#5A1AE0','#FF2AA0','INVADERS',0); cab(-1.75,.8,12,.98,'#E0204A','#FFC01E','MAZE-O',1); cab(1.78,.9,-20,.98,'#0A7AD8','#1EF0FF','TURBO',2); cab(-3.6,2.4,26,1.0,'#10A070','#5AFF9A','INVADERS',0); cab(3.65,2.5,-30,1.0,'#E0701E','#FF5A2A','MAZE-O',1)
    for z,c in((1.75,'#FF2AA0'),(1.35,'#1EF0FF')): tube([(-9,8,z),(-3,8,z),(-2.2,8,z-.5),(2.2,8,z-.5),(3,8,z),(9,8,z)],.05,glow(c,10),res=2)
    for i in range(22): halo((random.uniform(-7,7),10,random.uniform(-.8,2)),random.uniform(.15,.4),random.choice(['#FF2AA0','#1EF0FF','#FFC01E','#8A3AFF']),1.5,.4)
    area((-3,-6,4),(0,0,0),2,300,'#FFE8F0'); area((4,4,3),(0,0,0),2.5,700,'#FF2AA0'); area((-4,4,3),(0,0,0),2.5,700,'#2A9AFF'); cam(.35,50,12,-.5,1.2,look=(0,0,.02)); return dict(hero=H)
@scene
def y2k_chrome():
    world('#8AA0D8',.6); env('dawn',1.5,60,'#E8E8FF'); backdrop([(0,'#1A2A8A'),(.4,'#5A7AF0'),(.5,'#C8D4FF'),(.62,'#FF9AD8'),(1,'#6A3AD0')],y=16,h=12); ch=mat('ch','#F4F6FF',.025,1.0); H=[]
    # A four-point star, puffed like a balloon, with orbit rings.
    vs=[]; N=128; M=20
    for j in range(M+1):
        t=j/M
        for i in range(N):
            a=6.2832*i/N; q=.34+.92*abs(math.cos(2*a))**3.2; vs.append((q*math.cos(a)*t,-(.34*(1-t**2.4)**.5),q*math.sin(a)*t))
    n=len(vs); vs+=[(x,-y,z) for x,y,z in vs]; fs=[(j*N+i,j*N+(i+1)%N,(j+1)*N+(i+1)%N,(j+1)*N+i) for j in range(M) for i in range(N)]; fs+=[tuple(k+n for k in f[::-1]) for f in fs]; me=bpy.data.meshes.new('st'); me.from_pydata(vs,[],fs); s=new('st',me); me.materials.append(ch); bm=bmesh.new(); bm.from_mesh(me); bmesh.ops.remove_doubles(bm,verts=bm.verts,dist=2e-3); bmesh.ops.recalc_face_normals(bm,faces=bm.faces); bm.to_mesh(me); smooth(s,1); s.rotation_euler=(.1,.0,.42); s.scale=(.98,)*3; H.append(s)
    for R,rx,ry,r in((1.30,16,20,.035),(1.62,-14,16,.026)): bpy.ops.mesh.primitive_torus_add(major_radius=R,minor_radius=r,major_segments=160,rotation=(math.radians(rx),math.radians(ry),0)); q=bpy.context.object; paint(q,ch); smooth(q,0); H.append(q)
    def blobs(x,y,z,s,seed): r=random.Random(seed); b=blob([(r.gauss(0,.45),r.gauss(0,.3),r.gauss(0,.35),r.uniform(.2,.5),r.uniform(.2,.5),r.uniform(.2,.5)) for _ in range(8)],.04,14); paint(b,ch); smooth(b,1); b.location=(x,y,z); b.scale=(s,)*3; return b
    blobs(-2.75,.6,.15,.85,3); blobs(2.85,.8,-.1,.85,9); blobs(-4.6,2.5,-.5,.9,5); blobs(4.9,2.6,.6,.9,12)
    gl=[mat('gl'+c,c,.03,Transmission_Weight=.75,IOR=1.3,Coat_Weight=1.0) for c in ['#FF6AD0','#6AC8FF','#B08AFF']]
    for x,y,z,r,k in [(-1.75,-.6,-.62,.22,0),(1.75,-.5,.66,.20,1),(-1.6,.9,.78,.16,2),(2.0,.2,-.78,.15,0),(-3.7,-.4,.75,.20,1),(3.8,-.6,-.7,.24,2),(-3.4,1,-.75,.14,0)]: ball((x,y,z),r,gl[k],48)
    for i in range(12):
        x,z,r=random.uniform(-4,4),random.uniform(-1,1),random.uniform(.05,.13); m=glow('#FFFFFF',5)
        for a in(0,90): q=ball((x,-.8,z),1,m,12); q.scale=(r*.09,.004,r); q.rotation_euler=(0,math.radians(a),0)
    area((-4,-5,4),(0,0,0),2,700,'#FFFFFF'); area((5,3,2),(0,0,0),2.5,900,'#FF5AD0'); area((-5,3,-1),(0,0,0),2.5,900,'#4A8AFF'); cam(.05,54,12,-.2,1.4); return dict(hero=H)
@scene
def frutiger_aero():
    backdrop([(0,'#E8FCFF'),(.42,'#BCEFFF'),(.55,'#5AC4F8'),(1,'#0A6AD0')],y=60,h=50,z=6); world('#A8DCFF',.75); env('sky',.8,30)
    for i in range(26):
        x=random.uniform(-26,26); z=random.uniform(2.5,11); 
        for k in range(6): q=ball((x+random.gauss(0,1.2),56,z+random.gauss(0,.25)),1,mat('cl','#FFFFFF',1,Emission_Color='#FFFFFF',Emission_Strength=.7),16); q.scale=(random.uniform(.6,1.6),.5,random.uniform(.25,.6))
    g=mat('gr','#4AC81E',.6,Subsurface_Weight=.2); hill=ball((0,14,-7.4),1,g,96); hill.scale=(17,12,6.9); h2=ball((-14,26,-7),1,mat('g2','#6AD83A',.7),64); h2.scale=(17,10,8.4); h3=ball((15,28,-7),1,mat('g3','#3AB82A',.7),64); h3.scale=(18,10,8.8); fg=ball((0,.6,-6.0),1,g,128); fg.scale=(13,4.2,5.05)
    bl=[mat('bl'+c,c,.5,Subsurface_Weight=.3) for c in ['#3AB81E','#6AE03A','#2A9A1A']]; me=[]; 
    for m in bl: q=bpy.data.meshes.new('b'); q.from_pydata([(-.02,0,0),(.02,0,0),(.012,.03,.13),(0,.09,.24)],[],[(0,1,2,3)]); q.materials.append(m); me.append(q)
    H=[]; R=.86
    e=ball((.0,-.2,.02),R,mat('sea','#0A7AE8',.05,Coat_Weight=1.0,Emission_Color='#0A8AFF',Emission_Strength=.25),96)
    # A glossy globe with raised green land.
    ld=ball((0,-.2,.02),R*1.004,mat('ld','#5AD82A',.15,Coat_Weight=1.0),160); bm=bmesh.new(); bm.from_mesh(ld.data); dl=[v for v in bm.verts if mathutils.noise.fractal((v.co/R)*1.35+Vector((3.1,1.2,.4)),.8,2.0,4)<.10]; bmesh.ops.delete(bm,geom=dl,context='VERTS'); bm.to_mesh(ld.data); so=ld.modifiers.new('s','SOLIDIFY'); so.thickness=.035; so.offset=1; sm=ld.modifiers.new('m','SMOOTH'); sm.iterations=3
    gg=ball((0,-.2,.02),R*1.09,mat('gg','#FFFFFF',0,Transmission_Weight=1.0,IOR=1.05,Coat_Weight=1.0),96); gg.visible_shadow=False; H+=[e,ld,gg]
    for R2,rx,ry in((1.30,14,16),): bpy.ops.mesh.primitive_torus_add(major_radius=R2,minor_radius=.04,major_segments=160,location=(0,-.2,.02),rotation=(math.radians(rx),math.radians(ry),0)); q=bpy.context.object; paint(q,mat('rg','#FFFFFF',.04,Transmission_Weight=.5,Coat_Weight=1.0,Emission_Color='#A8F0FF',Emission_Strength=.6)); smooth(q,0); H.append(q)
    bb=mat('bb','#FFFFFF',0,Transmission_Weight=1.0,IOR=1.03,Coat_Weight=1.0)
    for x,y,z,r in [(-1.7,-.4,.45,.26),(-2.5,.5,-.1,.36),(-3.5,.2,.55,.30),(1.8,.2,.62,.24),(2.55,-.3,.05,.34),(3.6,.6,.6,.40),(-1.45,-.9,-.35,.14),(1.6,-.9,-.30,.16),(-4.2,1,-.2,.3),(4.3,.4,-.25,.24),(-.95,-1.1,.78,.10),(1.05,-1,.85,.09)]: q=ball((x,y,z),r,bb,48); q.visible_shadow=False
    fi=load('clownfish-base',.62,(-2.5,.5,-.1),(0,0,-20),axis=None,sub=2); 
    dz=[mat('pt','#FFFFFF',.4,Subsurface_Weight=.3),mat('yc','#FFC81E',.5)]
    for x,y in [(-1.6,-1.6),(-1.2,-2.0),(1.5,-1.8),(2.2,-1.5),(-2.9,-1.4),(3.3,-1.6),(-3.9,-1.7),(.9,-2.2)]:
        z=-6.0+5.05*math.sqrt(max(0,1-((x/13)**2+((y-.6)/4.2)**2)))+.20; tl=Vector((0,-.55,.85))
        L=[ball((0,0,0),.045,dz[1],16)]
        for k in range(11): a=6.283*k/11; q=ball((.095*math.cos(a),.095*math.sin(a),0),1,dz[0],10); q.scale=(.062,.024,.008); q.rotation_euler=(0,0,a); L.append(q)
        group(L,(x,y,z),(38,random.uniform(-15,15),0),1); tube([(x,y+.02,z),(x,y+.05,z-.25)],.010,bl[2])
    for i in range(5200):
        x,y=random.uniform(-5.2,5.2),random.uniform(-3.4,1.0); u=1-((x/13)**2+((y-.6)/4.2)**2); 
        if u>0: o=new('g',random.choice(me)); o.location=(x,y,-6.0+5.05*math.sqrt(u)-.01); o.rotation_euler=(random.gauss(0,.3),random.gauss(0,.3),random.random()*6); o.scale=(1,)*2+(random.uniform(.6,1.25),)
    sn=bpy.data.lights.new('sun','SUN'); sn.energy=3.6; sn.color=rgb('#FFF6E0'); so=new('sun',sn); so.rotation_euler=(.75,-.5,0); area((-3,-6,3),(0,0,0),3,260,'#FFFFFF'); cam(.05,52,12,-.6,1.4,look=(0,0,-.02)); return dict(hero=H)
if __name__=='__main__': main(sys.argv[1:] or list(SCENES))
