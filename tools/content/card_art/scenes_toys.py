from studio import *
from scenes_food import wood
FONT=REPO+'/launcher/app/ui/assets/fonts/Archivo.ttf'
def wingfeathers(side,s=1,m=None):
    m=m or mat('fe','#FFFFFF',.5,Subsurface_Weight=.4,Subsurface_Scale=.1); L=[]
    for row,(n,l,w) in enumerate([(8,1.0,.10),(7,.68,.10),(5,.42,.10)]):
        for k in range(n):
            t=k/(n-1); a=math.radians(100-88*t); Lk=l*(1-.35*t)*(1 if k else .9); d=Vector((side*math.cos(a)*.95,.0,math.sin(a))); d.normalize()
            q=ball(Vector((side*.30*t,-.03*row-.006*k,0))+d*Lk*.5,1,m,16); q.scale=(Lk*.53,.02,w*(1 if row==0 else .9)); q.rotation_euler=(0,-math.atan2(d.z,d.x),0); L.append(q)
    return group(L,scale=s),L
@scene
def beam_me_up():
    backdrop([(0,'#02060E'),(.42,'#061A2E'),(.5,'#14506A'),(.56,'#1E3A6A'),(.8,'#0A1230'),(1,'#050818')],y=50,h=44,z=4); world('#16305A',.4)
    ground(-1.05,bump(mat('gr','#1E3A1A',.9),6,.9),90,rough=.35,scale=.25)
    st=glow('#DDE8FF',4)
    for i in range(160): ball((random.uniform(-20,20),46,random.uniform(-.5,8)),random.choice([.02,.03,.05]),st,6)
    chrome=mat('uf','#AEB8C8',.14,1.0); H=[]
    S=blob([(0,0,0,1.55,1.55,.17),(0,0,.10,.9,.9,.20)],.025,6); paint(S,bump(chrome,3,.05)); dome=ball((0,0,.18),.55,mat('dm','#7FFFE0',.05,Transmission_Weight=.7,Emission_Color='#4FFFD0',Emission_Strength=.7),48); dome.scale=(1,1,.75); H+=[S,dome]
    for k in range(18): a=6.283*k/18; H.append(ball((1.33*math.cos(a),1.33*math.sin(a),-.045),.065,glow(['#FFB02A','#FF4F2A','#5AFFC8'][k%3],14),16))
    H.append(cyl((0,0,-.15),.62,.06,glow('#C8FFE8',16)))
    e=group(H,(.05,1.5,.62),(14,-7,0),.86)
    bm_=bpy.data.materials.new('beam'); bm_.use_nodes=True; n=bm_.node_tree.nodes; l=bm_.node_tree.links; n.clear(); out=n.new('ShaderNodeOutputMaterial'); ad=n.new('ShaderNodeAddShader'); tr=n.new('ShaderNodeBsdfTransparent'); em=n.new('ShaderNodeEmission'); em.inputs[0].default_value=(*rgb('#7FFFD8'),1); lw=n.new('ShaderNodeLayerWeight'); iv=n.new('ShaderNodeMath'); iv.operation='SUBTRACT'; iv.inputs[0].default_value=1; pw=n.new('ShaderNodeMath'); pw.operation='POWER'; pw.inputs[1].default_value=1.6; mu=n.new('ShaderNodeMath'); mu.operation='MULTIPLY'; mu.inputs[1].default_value=.17; lw.inputs[0].default_value=.5
    l.new(lw.outputs[1],iv.inputs[1]); l.new(iv.outputs[0],pw.inputs[0]); l.new(pw.outputs[0],mu.inputs[0]); l.new(mu.outputs[0],em.inputs[1]); l.new(em.outputs[0],ad.inputs[0]); l.new(tr.outputs[0],ad.inputs[1]); l.new(ad.outputs[0],out.inputs[0])
    cb=cyl((0,1.5,-.35),1.35,1.75,bm_,v=96,r2=.5); smooth(cb,0); cb.visible_shadow=False
    env('studio',.9,60,'#8FB8E8'); cow=load('cow-base',1.45,(.05,1.4,-.32),(24,-18,130),axis=None,sub=2,pose=bones('Run',.4)); tune(cow,Roughness=.5)
    for i in range(50): a=random.random()*6.283; r=random.uniform(.2,1.0); q=box((r*math.cos(a),1.5+r*math.sin(a),random.uniform(-1,.2)),(.05,.05,.03),mat('dirt','#4A3A1E',.9),(random.uniform(0,90),random.uniform(0,90),0),0)
    load('red-barn',2.3,(-3.7,7,-.95),(0,0,-28),anchor='base'); load('water-tower-dd6200' if 'water-tower-dd6200' in PACK else 'water-tower',2.6,(5.6,12,-.9),(0,0,0),anchor='base')
    fm=wood('#3A2A1A','#6A4E32',.8)
    for x in range(-9,10): box((x*.95,-1.2,-.88),(.07,.07,.55),fm,(0,0,random.uniform(-6,6))); 
    for z in(-.92,-.74): box((0,-1.24,z),(20,.03,.07),fm)
    L=bpy.data.lights.new('sp','SPOT'); L.energy=900; L.color=rgb('#7FFFD8'); L.spot_size=1.4; L.spot_blend=.4; o=new('sp',L); o.location=(0,1.5,.5)
    area((-5,-5,4),(0,0,0),3,700,'#A8C0FF'); area((5,6,4),(0,0,0),3,900,'#4F7AFF'); cam(-.35,54,12,1.4,1.0); return dict(hero=[cow])
@scene
def potion_lab():
    world('#1A0E2A',.35); backdrop([(0,'#07040E'),(.5,'#24103E'),(1,'#07040E')],y=9,h=10); box((0,2,-1.12),(30,8,.2),wood('#1A0C06','#4A2612',.2),bev=0); H=[]
    gm=lambda c='#F4FCFF':glass(c,0,1.45)
    def flask(x,y,s,liq,em,kind,hero=False):
        P={'round':[(0,-.62),(.35,-.60),(.60,-.38),(.68,-.08),(.60,.22),(.36,.44),(.20,.56),(.17,.95),(.24,1.0)],'cone':[(0,-.62),(.62,-.62),(.70,-.55),(.62,-.35),(.22,.42),(.18,.60),(.18,.92),(.25,.97)],'tall':[(0,-.62),(.30,-.62),(.34,-.55),(.34,.55),(.24,.72),(.16,.78),(.16,.98),(.22,1.02)]}[kind]
        N=64
        def lathe(pr,m):
            me=bpy.data.meshes.new('l'); k=len(pr); me.from_pydata([(r*math.cos(6.2832*i/N),r*math.sin(6.2832*i/N),z) for i in range(N) for r,z in pr],[],[(i*k+j,((i+1)%N)*k+j,((i+1)%N)*k+j+1,i*k+j+1) for i in range(N) for j in range(k-1)]); o=new('l',me); me.materials.append(m); bm=bmesh.new(); bm.from_mesh(me); bmesh.ops.remove_doubles(bm,verts=bm.verts,dist=1e-5); bm.to_mesh(me); smooth(o,2); return o
        g=lathe(P,gm()); m=g.modifiers.new('so','SOLIDIFY'); m.thickness=.035; m.offset=1; g.visible_shadow=False
        top=.12; inn=[(max(0,r*.93),z+.03) for r,z in P if z<top]+[(.62*.95 if kind=='round' else .33 if kind=='cone' else .31,top)]*2+[(.62*.95-.06 if kind=='round' else .29 if kind=='cone' else .27,top)]*2+[(.02,top),(0,top)]; q=lathe(inn,mat('lq',liq,.05,Transmission_Weight=.35,Emission_Color=liq,Emission_Strength=em,IOR=1.33)); L=[g,q]
        for i in range(26): a=random.random()*6.28; r=random.random()*.4; b=ball((r*math.cos(a),r*math.sin(a),random.uniform(-.45,top)),random.uniform(.015,.05),mat('bb',liq,.05,Emission_Color='#FFFFFF',Emission_Strength=1.6),12); L.append(b)
        group(L,(x,y,-1.02+.64*s),(0,0,0),s); p=bpy.data.lights.new('p','POINT'); p.energy=26*s; p.color=rgb(liq); p.shadow_soft_size=.4; o=new('p',p); o.location=(x,y,-.8+.6*s); return L
    H=flask(.05,0,1.18,'#2AFF7A',1.5,'round'); flask(-1.75,.9,1.0,'#C02AFF',1.4,'cone'); flask(1.85,.8,1.05,'#2AB8FF',1.4,'tall'); flask(-3.3,1.6,1.1,'#FF7A1A',1.3,'round'); flask(3.35,1.5,1.0,'#FF2A7A',1.4,'cone'); flask(4.7,2.6,1.1,'#FFD02A',1.2,'round'); flask(-4.8,2.6,1.2,'#2AFFD8',1.2,'tall')
    sk=load('skull-and-bone-scatter',1.4,(2.75,-.55,-1.02),(0,0,-20),axis=None,anchor='base',sub=1); cs=load('candle-spike-cluster',1.5,(-2.55,-.3,-1.02),(0,0,0),anchor='base'); env('studio',.5,0)
    for i in range(26): halo((random.uniform(-7,7),8,random.uniform(-1.4,2.2)),random.uniform(.12,.4),random.choice(['#FF9A2A','#FFC46A','#9A4AFF']),1.5,.4)
    for i in range(8): halo((random.uniform(-.7,.7),.2,random.uniform(.55,1.2)),random.uniform(.4,.8),'#7AFFB0',.22,1)
    area((-4,-5,4),(0,0,0),1.6,420,'#FFE0C0'); area((4,3.5,3),(0,0,0),2.5,520,'#9A4AFF'); area((-5,3,2),(0,0,0),2,420,'#2AFFB0'); cam(.25,54,12,-.3,1.0); return dict(hero=H)
@scene
def ghost_party():
    backdrop([(0,'#04030A'),(.45,'#160A2E'),(.6,'#4A1E6A'),(.8,'#1A1040'),(1,'#080416')],y=26,h=24,z=1); world('#2A1A4A',.45); mo=ball((-3.6,24,2.0),1.35,mottle(mat('mo','#FFF0D0',.9,Emission_Color='#FFE8C0',Emission_Strength=1.5),'#E8D0A0','#FFF8E8',3)); halo((-3.6,23,2.0),6,'#FFC890',.6,1.6)
    ground(-1.05,bump(mat('gd','#16121E',.7),5,.8),60,rough=.15); hh=load('haunted-victorian-house',4.6,(4.6,12,-1.1),(0,0,-24),anchor='base')
    cloth=mat('cl','#F4F6FF',.75,Subsurface_Weight=.35,Subsurface_Scale=.2,Sheen_Weight=.4); blk=mat('hole','#040308',.9)
    def ghost(x,y,s,r,seed,arms=True):
        rnd=random.Random(seed); ph=rnd.random()*6; N=160; Mz=46; vs=[]
        for j in range(Mz+1):
            t=j/Mz
            for i in range(N):
                a=6.2832*i/N
                if t<.28: th=t/.28*1.5708; rr=.47*math.sin(th); z=.95-.5*(1-math.cos(th))
                else: u=(t-.28)/.72; rr=.47+.30*u**1.4; z=.45-1.5*u
                f=max(0,(t-.22)/.78); rr*=1+f*(.13*math.sin(a*9+ph+1.5*math.sin(a*2))+.06*math.sin(a*17+ph)); 
                if arms: rr+=.42*math.exp(-((t-.46)/.13)**2)*max(0,abs(math.cos(a)))**9
                z-=.09*f*f*math.sin(a*5+ph); vs.append((rr*math.cos(a),rr*math.sin(a)*.85,z))
        me=bpy.data.meshes.new('gh'); me.from_pydata(vs,[],[(j*N+i,(j+1)*N+i,(j+1)*N+(i+1)%N,j*N+(i+1)%N) for j in range(Mz) for i in range(N)]); g=new('gh',me); me.materials.append(cloth); bm=bmesh.new(); bm.from_mesh(me); bmesh.ops.remove_doubles(bm,verts=bm.verts,dist=1e-4); bmesh.ops.recalc_face_normals(bm,faces=bm.faces); bm.to_mesh(me); smooth(g,1); L=[g]
        for sx in(-1,1): e=ball((sx*.16,-.385,.62),.085,blk,24); e.scale=(.8,.35,1.25); e.rotation_euler=(-.25,0,sx*.25); L.append(e)
        m=ball((0,-.42,.38),.075,blk,24); m.scale=(1,.35,1.35); L.append(m)
        hat=cyl((.03,0,1.14),.24,.50,mat('hat',rnd.choice(['#FF3D7A','#FFC01E','#2AC8FF','#5AFF8A']),.3,Coat_Weight=.5),(0,8,0),v=48,r2=.01); L+= [hat,ball((.07,0,1.40),.06,mat('pom','#FFFFFF',.5),16)]
        for k in range(3): bpy.ops.mesh.primitive_torus_add(major_radius=.205-.06*k,minor_radius=.014,location=(.015+.02*k,0,.99+.12*k),rotation=(0,.14,0)); q=bpy.context.object; paint(q,mat('hs','#FFFFFF',.4)); L.append(q)
        group(L,(x,y,-.10*s if s>1 else -.35),(0,0,r),s); return L
    h=ghost(.02,0,.98,6,1); ghost(-1.75,1.4,.92,-14,2); ghost(1.85,1.6,.92,24,3); ghost(-3.3,4,.95,-20,4); ghost(3.5,4.4,.95,14,5)
    for i,(x,y,c) in enumerate([(-.95,1.0,'#FF3D7A'),(1.05,.9,'#2AC8FF'),(2.75,2.4,'#FFC01E'),(-2.6,2.2,'#9A5AFF'),(-4.3,3,'#5AFF8A')]):
        z=.62+.12*(i%3); b=ball((x,y,z),.30,mat('ba',c,.06,Coat_Weight=1.0,Transmission_Weight=.2),32); b.scale=(.9,.9,1.12); tube([(x,y,z-.33),(x+.05,y,z-.7),(x-.03,y,z-1.2)],.006,mat('sg','#FFFFFF',.5))
    pk=[load('jack-o-lantern',.62,(x,y,-1.05),(0,0,r),anchor='base',sub=2) for x,y,r in [(-.85,-.9,8),(1.15,-.7,-10),(3.1,.4,-20),(-3.0,.3,20)]]
    for x,y in [(-.85,-.9),(1.15,-.7),(3.1,.4),(-3.0,.3)]: p=bpy.data.lights.new('p','POINT'); p.energy=14; p.color=rgb('#FF8A1E'); o=new('p',p); o.location=(x,y-.45,-.7)
    cf=[mat('cf',c,.35,Coat_Weight=.4) for c in ['#FF3D7A','#FFC01E','#2AC8FF','#5AFF8A','#9A5AFF']]
    for i in range(130): box((random.uniform(-4.3,4.3),random.uniform(-3,5),random.uniform(-1,1.2)),(.05,.012,.03),random.choice(cf),[random.uniform(0,180) for _ in range(3)],0)
    area((-4,-6,4),(0,0,0),2.5,430,'#FFE0D0'); area((5,5,3),(0,0,0),3,1500,'#A04AFF'); area((-5,4,3),(0,0,0),3,1200,'#4F8AFF'); cam(.05,54,12,-.4,1.0); return dict(hero=h)
@scene
def disco_fever():
    world('#1A0630',.5); backdrop([(0,'#08020E'),(.5,'#4A0A5A'),(1,'#0A0218')],y=14,h=14); cols=['#FF2A9A','#2AD8FF','#FFC02A','#8A3AFF','#FF5A2A','#3AFFB0']
    for i in range(46): halo((random.uniform(-9,9),13,random.uniform(-3,3)),random.uniform(.12,.42),random.choice(cols),2.2,.35)
    H=[]; R=1.42; env('city',1.5,40,'#D8C0FF'); mir=mat('mi','#F0F4FF',.03,1.0); core=ball((0,0,0),R*.985,mat('gr','#101018',.5),64); H.append(core); rows=30; vs=[];fs=[]
    for j in range(rows):
        la=-math.pi/2+math.pi*(j+.5)/rows; n=max(4,int(2*rows*math.cos(la))); h_=math.pi/rows*R*.46; w=math.pi*R*math.cos(la)/n*.93
        for i in range(n):
            lo=6.2832*i/n; d=Vector((math.cos(la)*math.cos(lo),math.cos(la)*math.sin(lo),math.sin(la))); r=Vector((-math.sin(lo),math.cos(lo),0)); u=d.cross(r); jit=Euler((random.gauss(0,.025),random.gauss(0,.025),0)).to_matrix(); r2,u2=jit@r,jit@u; b=len(vs); vs+=[d*R-r2*w-u2*h_,d*R+r2*w-u2*h_,d*R+r2*w+u2*h_,d*R-r2*w+u2*h_]; fs.append((b,b+1,b+2,b+3))
    me=bpy.data.meshes.new('mb'); me.from_pydata(vs,[],fs); o=new('mb',me); me.materials.append(mir); H.append(o); group(H,(.05,0,-.05),(18,10,20),1)
    for i in range(34): a=random.random()*6.283; el=random.uniform(-.8,1.0); D=random.uniform(6,9); area((D*math.cos(a)*math.cos(el),D*math.sin(a)*math.cos(el),D*math.sin(el)),(0,0,0),random.uniform(.5,1.6),random.uniform(160,420),random.choice(cols))
    area((-3,-6,4),(0,0,0),1.2,520,'#FFFFFF')
    for x,y,s,ry in [(-3.7,3,.75,1),(3.9,4.2,.8,2)]:
        q=new('mb2',me); q.location=(x,y,.55 if x>0 else -.3); q.scale=(s*.62,)*3; q.rotation_euler=(.4,.2,ry)
    cam(0,54,12,-1.2,.9); return dict(hero=H)
@scene
def pinball():
    world('#14082A',.5); fl=mat('pf','#2A0E6A',.10,Coat_Weight=1.0); box((0,2,-1.0),(30,14,.1),mottle(fl,'#1A0850','#5A1AA0',.7,.35,.65,'wave'),bev=0); H=[]; chrome=mat('ch','#F0F4FA',.04,1.0); env('studio',.9,30,'#E8D0FF')
    def bumper(x,y,c,n,s=1):
        L=[cyl((0,0,-.62),.62,.5,mat('bw','#FFF8F0',.2,Coat_Weight=.8),v=64)]
        for z,r,m in [(-.80,.80,mat('sk',c,.15,Coat_Weight=1.0)),(-.36,.86,mat('cp',c,.10,Coat_Weight=1.0,Emission_Color=c,Emission_Strength=.9))]: L.append(cyl((0,0,z),r,.13,m,bev=.05,v=96))
        L.append(cyl((0,0,-.285),.62,.03,glow('#FFF4DC',2.2),v=64)); bpy.ops.mesh.primitive_torus_add(major_radius=.68,minor_radius=.035,major_segments=96,location=(0,0,-.29)); q=bpy.context.object; paint(q,chrome); smooth(q,0); L.append(q)
        L.append(text(n,(0,-.02,-.262),.46,mat('nm',c,.2,Coat_Weight=1.0),(0,0,0),.012,.004,FONT)); group(L,(x,y,.02),(0,0,0),s); p=bpy.data.lights.new('p','POINT'); p.energy=55; p.color=rgb(c); p.shadow_soft_size=.6; o=new('p',p); o.location=(x,y-.9*s,-.3); return L
    bumper(-1.55,1.35,'#FF2A6A','100'); bumper(1.75,1.5,'#2AC0FF','500'); bumper(.05,3.4,'#FFB01E','1000'); bumper(-3.9,3.0,'#3AFF9A','50'); bumper(4.1,3.4,'#C03AFF','250')
    b=ball((.08,-.35,-.40),.55,mat('ball','#FFFFFF',.02,1.0),96); H.append(b)
    red=mat('fr','#FF1E3A',.18,Coat_Weight=1.0); wh=mat('fw','#FFF6EE',.2,Coat_Weight=.8)
    for sx in(-1,1):
        f=blob([(sx*2.35-sx*t*.16,-1.35-.06*t,-.72,.24-.011*t,.24-.011*t,.14) for t in range(10)],.03,3); paint(f,wh); q=blob([(sx*2.35-sx*t*.16,-1.35-.06*t,-.72,.28-.011*t,.28-.011*t,.07) for t in range(10)],.03,3); paint(q,red)
    for i in range(16): x=random.uniform(-4.5,4.5); y=random.uniform(-.8,5); cyl((x,y,-.945),.13,.012,glow(random.choice(['#FFC01E','#FF3A6A','#3AFFC8','#FFFFFF']),3.0),v=32)
    for pts,c in [([(-5,.2,-.55),(-3,.0,-.55),(-2.3,.9,-.5),(-2.9,2.2,-.35),(-5,2.8,-.2)],chrome),([(5,.0,-.55),(3.1,-.1,-.55),(2.6,.9,-.5),(3.1,2.2,-.35),(5,2.8,-.2)],chrome)]:
        for dz in (0,.22): tube([(x,y,z+dz) for x,y,z in pts],.045,c)
    for i in range(24): halo((random.uniform(-7,7),11,random.uniform(-1,3)),random.uniform(.2,.5),random.choice(['#FF2A9A','#2AC0FF','#FFC01E']),2,.4)
    area((-4,-3,5),(0,0,0),1.5,420,'#FFF0E0'); area((4,3,4),(0,0,0),2,520,'#FF3AA0'); camera((0,-9.4,3.1),(0,0,-.38),58,(0,-.7,-.4),1.0); return dict(hero=H)
@scene
def claw_machine():
    world('#1A0A34',.6); backdrop([(0,'#1A0630'),(.5,'#8A1E9A'),(1,'#1E0840')],y=9,h=9); cols=['#FF3A6E','#FFC21E','#2AC8FF','#4AE07A','#A05AFF','#FF7A2A']
    for x in (-5,-2.5,0,2.5,5): halo((x,8.5,1.7),.45,'#FFD0F4',1.2,.8)
    W=mat('wh','#FFF6FA',.12,Coat_Weight=1.0); cap=[mat('c'+c,c,.08,Coat_Weight=1.0) for c in cols]; clear=glass('#FFFFFF',0,1.12)
    halfs=[]
    def capsule(x,y,z,r,i,rot):
        bpy.ops.mesh.primitive_uv_sphere_add(segments=48,ring_count=24,radius=r,location=(x,y,z),rotation=rot); o=bpy.context.object; o.data.materials.append(cap[i%6]); o.data.materials.append(W)
        for p in o.data.polygons: p.material_index=0 if p.center.z>0 else 1; p.use_smooth=True
        bpy.ops.mesh.primitive_torus_add(major_radius=r*1.005,minor_radius=r*.05,major_segments=48,location=(x,y,z),rotation=rot); q=bpy.context.object; paint(q,W); smooth(q,0); return [o,q]
    placed=[]; tries=0
    while len(placed)<62 and tries<9000:
        tries+=1; x,y=random.uniform(-5,5),random.uniform(-1.6,3.4); r=random.uniform(.36,.44); z=-1.05+.13*(y+1.6)+random.choice([0,.34])
        if all((x-a)**2+(y-b)**2+(z-c)**2>(r+d)**2*.80 for a,b,c,d in placed): placed.append((x,y,z,r)); capsule(x,y,z,r,len(placed),[random.uniform(-1,1),random.uniform(-1,1),random.random()*6])
    env('studio',.9,30); ch=mat('ch','#E8EEF6',.06,1.0); H=capsule(.05,0,.02,.46,0,(.35,.3,0)); H.append(cyl((.05,0,1.0),.09,1.0,ch)); H.append(cyl((.05,0,.72),.30,.26,mat('hb','#FF2A5A',.12,Coat_Weight=1.0),bev=.05)); H.append(cyl((.05,0,.56),.22,.10,ch,bev=.02))
    for k in range(3):
        a=-1.5708+.9+6.2832*k/3; d=lambda r,z:(.05+r*math.cos(a),r*math.sin(a),z); H.append(tube([d(.14,.55),d(.55,.52),d(.72,.10),d(.56,-.30),d(.24,-.46)],.055,ch,radii=[1.2,1.1,1,.9,.5])); H.append(ball(d(.56,.46),.085,ch,16))
    area((-3,-6,4),(0,0,0),2,520,'#FFF0E6'); area((4,4,3),(0,0,0),2.5,900,'#FF4AD0'); area((-5,3,2),(0,0,0),2.5,900,'#3A9AFF'); cam(.35,54,12,-.5,1.0); return dict(hero=H)
@scene
def lava_lamp():
    world('#1E0A24',.35); env('studio',.8,20,'#F0D8FF'); backdrop([(0,'#12041A'),(.5,'#5A124A'),(1,'#1A0628')],y=8,h=9)
    def lamp(x,y,s,liq,wax,seed):
        rnd=random.Random(seed); L=[]; N=96
        def lathe(pr,m,sub=2):
            k=len(pr); me=bpy.data.meshes.new('l'); me.from_pydata([(r*math.cos(6.2832*i/N),r*math.sin(6.2832*i/N),z) for i in range(N) for r,z in pr],[],[(i*k+j,((i+1)%N)*k+j,((i+1)%N)*k+j+1,i*k+j+1) for i in range(N) for j in range(k-1)]); o=new('l',me); me.materials.append(m); smooth(o,sub); L.append(o); return o
        ch=mat('ch','#E8E0F0',.06,1.0); lathe([(0,-1.75),(.80,-1.75),(.82,-1.70),(.52,-1.25),(.50,-1.18),(.72,-.72),(.74,-.66),(.0,-.64)],ch,1); lathe([(0,1.52),(.28,1.52),(.32,1.46),(.42,1.08),(.42,1.02),(0,1.02)],ch,1)
        g=lathe([(.68,-.68),(.80,-.35),(.74,.10),(.58,.62),(.40,1.05)],mat('liq',liq,.02,Transmission_Weight=1.0,IOR=1.005,Coat_Weight=1.0)); g.visible_shadow=False
        P=[(0,0,-.56,.56,.56,.16)]; z=-.40
        for k in range(9): r=rnd.uniform(.10,.27); zz=rnd.uniform(-.35,.95); mx=max(.03,.60-.33*max(0,zz)-r); a=rnd.random()*6.28; q=mx*rnd.random(); P.append((q*math.cos(a),q*math.sin(a),zz,r,r,r*rnd.uniform(1,1.5)))
        w=blob(P,.025,10); paint(w,mat('wax',wax,.2,Emission_Color=wax,Emission_Strength=.75,Subsurface_Weight=.3)); L.append(w); group(L,(x,y,-.02),(0,0,0),s); p=bpy.data.lights.new('p','POINT'); p.energy=34*s; p.color=rgb(wax); p.shadow_soft_size=.6; o=new('p',p); o.location=(x,y-1.2,-.2); p=bpy.data.lights.new('p2','POINT'); p.energy=60*s; p.color=rgb(wax); p.shadow_soft_size=.5; o=new('p2',p); o.location=(x,y+1.4,0); return L
    h=lamp(.05,0,.98,'#7A3AFF','#FF5A1E',3); lamp(-2.3,1.2,.9,'#2A3AE0','#3AE0FF',5); lamp(2.4,1.3,.9,'#0F8A5A','#C8FF2A',8); lamp(-4.4,2.6,.9,'#FF9A2A','#FF2A5A',11); lamp(4.6,2.8,.9,'#2A8AFF','#FF4AE0',14)
    area((-3,-6,4),(0,0,0),1.5,220,'#FFE8E0'); area((4,3,3),(0,0,0),2,320,'#FF4AD0'); area((-4,3,3),(0,0,0),2,320,'#5A6AFF'); cam(.1,54,12,-.5,1.0); return dict(hero=h)
@scene
def mixtape():
    world('#120A24',.5); backdrop([(0,'#0A0416'),(.5,'#3A0E5A'),(1,'#080414')],y=9,h=9)
    def tape(at,rot,s,body,label,ink,title):
        L=[]; bm_=mat('bd',body,.12,Coat_Weight=.9,Transmission_Weight=.0); L.append(box((0,0,0),(3.2,.30,2.04),bm_,bev=.05)); L.append(box((0,-.155,.14),(2.86,.02,1.42),mat('lb',label,.35,Coat_Weight=.3),bev=.02))
        for k,c in enumerate(ink): L.append(box((0,-.170,-.20-.115*k),(2.86,.008,.10),mat('s',c,.3,Coat_Weight=.4),bev=0))
        L.append(box((0,-.172,.10),(1.62,.02,.52),mat('wn','#0A0A10',.05,Coat_Weight=1.0),bev=.05)); wht=mat('hub','#FFFFFF',.2,Coat_Weight=.6)
        for sx,rr in ((-.52,.36),(.52,.24)):
            L.append(cyl((sx,-.180,.10),min(rr,.25),.012,mat('rl','#3A1E12',.25,Coat_Weight=.5),(90,0,0),v=64)); bpy.ops.mesh.primitive_torus_add(major_radius=.155,minor_radius=.035,major_segments=48,location=(sx,-.19,.10),rotation=(1.5708,0,0)); q=bpy.context.object; paint(q,wht); smooth(q,0); L.append(q); L.append(cyl((sx,-.186,.10),.13,.012,mat('dk','#050507',.6),(90,0,0)))
            for k in range(6): a=6.283*k/6; L.append(box((sx+.11*math.cos(a),-.195,.10+.11*math.sin(a)),(.05,.03,.028),wht,(0,-math.degrees(a),0),0))
        tr=blob([(x*.1,0,-.88,.09,.17,.15) for x in range(-10,11)],.03,2); paint(tr,bm_); tr.scale=(1,.95,1); L.append(tr)
        ch=mat('sc','#D8DEE8',.15,1.0)
        for x,z in [(-1.46,.88),(1.46,.88),(-1.46,-.88),(1.46,-.88),(0,-.72)]: L.append(cyl((x,-.155,z),.055,.03,ch,(90,0,0),v=24)); L.append(box((x,-.172,z),(.075,.006,.014),mat('dk','#111',.5) if False else mat('dk','#111111',.5),(0,30,0),0))
        L.append(text(title,(0,-.168,.60),.30,mat('ink','#16101E',.4),(90,0,0),.004,0,FONT)); L.append(text('A',(-1.24,-.168,.60),.30,mat('ink','#E0204A',.4),(90,0,0),.004,0,FONT)); group(L,at,rot,s); return L
    h=tape((.05,0,0),(4,6,-14),.86,'#F2F0F6','#FFF4E0',['#FF3A5A','#FF8A2A','#FFC83A','#2AC0B8'],'RINK MIX'); tape((-2.7,1.8,.15),(8,-16,22),.8,'#18141E','#FFD84A',['#111111','#FF2A6A','#2AC0FF'],'ROAD TRIP'); tape((2.9,2.0,-.1),(-6,14,-30),.8,'#2A5AFF','#F4F8FF',['#2AFFD0','#8A4AFF','#FF4AC0'],'WARM-UP'); tape((4.9,5,.6),(10,-20,10),.8,'#FF3A7A','#FFFFFF',['#111111','#FFC83A'],'OVERTIME'); tape((-4.9,4.8,-.4),(0,24,-16),.8,'#1EB89A','#FFF4E0',['#FF6A3A','#1E2A3A'],'GAME DAY')
    rb=mat('rb','#4A2412',.12,Coat_Weight=1.0,Metallic=.2)
    for k in range(3): tube([(-5+i*.7,2.9+.5*k,-.2+.55*math.sin(i*.8+k*2)) for i in range(16)],.02,rb)
    for i in range(20): halo((random.uniform(-7,7),8.5,random.uniform(-2,2)),random.uniform(.2,.6),random.choice(['#FF2A9A','#2AC0FF','#8A3AFF']),1.6,.4)
    area((-4,-6,4),(0,0,0),2,620,'#FFF0E0'); area((5,3.5,2),(0,0,0),2.5,1300,'#FF2A9A'); area((-5,3,-1),(0,0,0),2.5,1200,'#2A9AFF'); cam(0,54,12,-.3,1.0); return dict(hero=h)
def TS(x,y,z,s,k):
    return [(x+u*s,y,z+w*s,(.10)*s,.06,(.10)*s) for u in [(-.30+k+i*(.60-2*k)/6) for i in range(7)] for w in [(-.32+k+i*(.50-2*k)/5) for i in range(6)]]+[(x+a*s,y,z+(.26-k*.5)*s,(.21-k*.6)*s,.06,(.15-k*.6)*s) for a in(-.19,.19)]+[(x,y,z+(.24-k*.5)*s,.2*s,.06,.12*s)]
@scene
def flying_toast():
    backdrop([(0,'#04061A'),(.5,'#101A5A'),(.75,'#3A2A8A'),(1,'#080A2A')],y=30,h=26); world('#2A3A8A',.5); st=glow('#FFFFFF',5); env('studio',1.0,30,'#D8E4FF')
    for i in range(170): ball((random.uniform(-11,11),28,random.uniform(-3.4,3.4)),random.choice([.012,.02,.035]),st,6)
    ch=mat('ch','#F0F4FC',.05,1.0); bk=mat('bk','#101018',.25,Coat_Weight=.8); tm=bump(mottle(mat('to','#D8903A',.7),'#A85A1E','#F0C070',2.5,.35,.65),14,.5); cr=bump(mat('cu','#7A3E14',.7),9,.4)
    def toast(L,x,y,z,s=1,r=(0,0,0)):
        b=blob([*TS(x,y,z,s,0)],.02,3); paint(b,cr); L.append(b)
        c=blob([*TS(x,y-.03,z,s,.05)],.02,3); paint(c,tm); L.append(c)
    def toaster(at,rot,s):
        L=[]; b=box((0,0,0),(1.5,.92,1.0),ch,bev=.26); L.append(b); L.append(box((0,0,-.50),(1.42,.86,.12),bk,bev=.05)); 
        for dy in(-.18,.18): L.append(box((0,dy,.495),(1.05,.16,.02),bk,bev=.0)); toast(L,0,dy,.62,1.0)
        L.append(box((-.77,0,.10),(.12,.24,.10),bk,bev=.03)); L.append(cyl((-.77,-.0,-.22),.10,.08,bk,(0,90,0),.02))
        for sd in(-1,1):
            e,W=wingfeathers(1 if sd>0 else -1,1.25); e.location=(sd*.25,-.52 if sd<0 else .50,.05); e.rotation_euler=(.25*sd,0,.0 if sd<0 else 0); 
            for w in W: L.append(w)
            L.append(e)
        g=group([o for o in L if o.parent is None],at,rot,s); return [o for o in L if o.type=='MESH']
    h=toaster((.1,0,-.22),(6,-10,-24),.98); toaster((-2.75,2.4,.35),(6,-12,-24),.82); toaster((2.95,2.8,-.35),(6,-8,-24),.82); toaster((-4.6,7,-.9),(6,-10,-24),.85); toaster((4.9,8,1.1),(6,-10,-24),.85)
    for x,y,z,r in [(-1.45,.6,-.62,(20,40,10)),(1.65,1.5,.62,(10,-30,0)),(3.95,-1.6,.55,(10,30,0)),(-3.9,-.6,-.75,(0,-24,20))]:
        L=[]; toast(L,0,0,0,.9); group(L,(x,y,z),r,.75)
    area((-4,-6,5),(0,0,0),2.5,620,'#FFE8CC'); area((5,4,3),(0,0,0),3,1400,'#FF6AC0'); area((-6,4,1),(0,0,0),3,1500,'#4F8AFF'); cam(0,54,12,-.4,1.2); return dict(hero=h)
if __name__=='__main__': main(sys.argv[1:] or list(SCENES))
