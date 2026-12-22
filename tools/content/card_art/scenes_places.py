from studio import *
from scenes_food import wood
FONT=REPO+'/launcher/app/ui/assets/fonts/Archivo.ttf'
def lathe(pr,m,sub=2,N=96):
    k=len(pr); me=bpy.data.meshes.new('l'); me.from_pydata([(r*math.cos(6.2832*i/N),r*math.sin(6.2832*i/N),z) for i in range(N) for r,z in pr],[],[(i*k+j,((i+1)%N)*k+j,((i+1)%N)*k+j+1,i*k+j+1) for i in range(N) for j in range(k-1)]); o=new('l',me); me.materials.append(m)
    bm=bmesh.new(); bm.from_mesh(me); bmesh.ops.remove_doubles(bm,verts=bm.verts,dist=1e-5); bm.to_mesh(me); smooth(o,sub); return o
def pt(at,e,c,r=.3): p=bpy.data.lights.new('p','POINT'); p.energy=e; p.color=rgb(c); p.shadow_soft_size=r; o=new('p',p); o.location=at; return o
def spot(at,to,e,c,size=.5,blend=.5):
    L=bpy.data.lights.new('s','SPOT'); L.energy=e; L.color=rgb(c); L.spot_size=size; L.spot_blend=blend; L.shadow_soft_size=.1; o=new('s',L); o.location=at; o.rotation_euler=(Vector(to)-Vector(at)).to_track_quat('-Z','Y').to_euler(); return o
def ice(c='#CFE6F4',r=.08,z=-1.05,scr=.35): bpy.ops.mesh.primitive_plane_add(size=120,location=(0,20,z)); o=bpy.context.object; o.data.materials.append(bump(mat('ice',c,r,Coat_Weight=1.0),3.5,scr*.35,8,stretch=(.35,3,1))); return o
def crowd(y,z0,n=5,dx=.42,cols=('#1A2030','#2A3248','#3A2430','#243A48'),seed=1):
    rr=random.Random(seed); ms=[mat('cw',c,.8) for c in cols]
    for r in range(n):
        for i in range(-26,27): ball((i*dx+rr.uniform(-.1,.1),y+r*.6,z0+r*.36+rr.uniform(-.05,.05)),.13,rr.choice(ms),10); b=ball((i*dx+rr.uniform(-.1,.1),y+r*.6+.05,z0+r*.36-.28),.21,rr.choice(ms),10)
@scene
def kaiju_attack():
    backdrop([(0,'#FFB04A'),(.45,'#FF5A1E'),(.62,'#B01020'),(1,'#1E0412')],y=40,h=34,z=3); world('#FF5A2A',.28); ball((.3,36,3.2),5.2,glow('#FFE090',3.2)); halo((.3,35,3.2),15,'#FF9A3A',.45,1.4)
    sk=bump(mat('sk','#16302C',.5,Coat_Weight=.3),7,1.0,2,'voronoi',.05); k=load('trex',4.3,(.25,2.2,-.30),(0,-30,-124),axis=None,sub=2,mats=lambda o:paint(o,sk),pose=bones('Armature|TRex_Idle',.4,Neck=(-14,0,0),Head=(10,0,0))); H=[k]; bpy.context.view_layer.update()
    vs=[k.matrix_world@v.co for v in k.data.vertices]; gl=glow('#4AE8FF',7); xs=[v.x for v in vs]; 
    import collections; x0,x1=min(xs),max(xs)
    for i in range(15):
        t=.24+.62*i/14; X=x0+(x1-x0)*t; near=[v for v in vs if abs(v.x-X)<.09]
        if not near: continue
        p=max(near,key=lambda v:v.z); h=.60*math.sin(math.pi*min(1,.12+i/15))+.10; s=cyl((p.x,p.y,p.z+h*.32),h*.42,h*1.1,gl,(0,10,0),v=5,r2=.01); s.scale=(1,.22,1); H.append(s)
    rnd=random.Random(4)
    def bld(x,y,w,h,m,lit):
        box((x,y,-1.6+h/2),(w,w,h),m,bev=.0)
        nx=int(w/.12); nz=int(h/.14)
        for a in range(nx):
            for b in range(nz):
                if rnd.random()<lit: q=box((x-w/2+.06+a*w/nx,y-w/2-.004,-1.6+.1+b*h/nz),(.055,.006,.07),win,bev=0)
    win=glow('#FFD070',4.5); d1=mat('b1','#16060E',.7); d2=mat('b2','#3A0E18',.8)
    for i in range(30): x=-13+i*.9; hh=rnd.uniform(1.2,2.0) if abs(x)<4.5 else rnd.uniform(1.8,4.2); box((x,14,-1.8+hh/2),(.8,.8,hh),d2,bev=0)
    for i in range(19):
        x=-5.6+i*.62+rnd.uniform(-.1,.1); hh=rnd.uniform(.5,1.05) if abs(x)<1.6 else rnd.uniform(.9,2.3); bld(x,-.6+rnd.uniform(-.3,.3),rnd.uniform(.42,.6),hh,d1,.42)
    for i in range(70): ball((rnd.uniform(-5,5),rnd.uniform(-3,5),rnd.uniform(-1,1.4)),rnd.uniform(.006,.018),glow('#FFB04A',14),6)
    for x,z in [(-2.7,.75),(2.9,.9)]: h=load('helicopter',.75,(x,.5,z),(0,-8,-70 if x<0 else 110),axis=None,mats=lambda o:paint(o,d1)); 
    for i in range(26): halo((rnd.uniform(-6,6),6,rnd.uniform(-1.4,-.2)),rnd.uniform(.8,1.8),'#FF7A3A',.10,1)
    area((3,10,6),(0,0,0),4,1500,'#FF8A3A'); area((-6,2,2),(0,0,0),3,420,'#FF3A2A'); area((0,-8,2),(0,0,0),4,130,'#5A8AFF'); cam(-.5,54,12,1.6,2.0); return dict(hero=H)
@scene
def bubble_hockey():
    world('#0A1020',.4); env('studio',.55,20); backdrop([(0,'#05070E'),(.5,'#14284A'),(1,'#05070E')],y=16,h=14)
    for i in range(24): halo((random.uniform(-9,9),15,random.uniform(-1,3)),random.uniform(.2,.6),random.choice(['#FF3A4A','#3A9AFF','#FFD04A']),1.5,.4)
    ic=mat('ice','#EAF4FC',.10,Coat_Weight=1.0); box((0,2,-1.05),(14,7,.1),ic,bev=.0); red=mat('rd','#D8142A',.3); blu=mat('bl','#1A4ACF',.3)
    box((0,2,-.998),(.14,7,.004),red,bev=0)
    for x in(-2.6,2.6): box((x,2,-.998),(.12,7,.004),blu,bev=0)
    bpy.ops.mesh.primitive_torus_add(major_radius=1.25,minor_radius=.03,major_segments=96,location=(0,.6,-1.0)); q=bpy.context.object; q.scale.z=.1; paint(q,blu)
    slot=mat('sl','#101418',.5)
    for y in(.6,-.35,2.2): box((0,y,-.996),(9,.06,.006),slot,bev=0)
    box((0,5.55,-.72),(14,.12,.6),mat('bd','#F6F8FC',.12,Coat_Weight=1.0),bev=.04); box((0,5.48,-.95),(14,.1,.14),mat('kick','#FFC81E',.2,Coat_Weight=1.0),bev=.02)
    def man(x,y,jc,tr,rz,s=1,flip=1):
        J=mat('j',jc,.18,Coat_Weight=1.0); T=mat('t',tr,.18,Coat_Weight=1.0); S=mat('skn','#F0B890',.3,Coat_Weight=.6); B=mat('bk','#14141A',.2,Coat_Weight=.8); L=[]
        t=blob([(0,0,.62,.30,.20,.30),(0,0,.86,.33,.20,.14),(-.30,-.05,.80,.14,.14,.14),(.30,-.05,.80,.14,.14,.14),(-.36,-.18,.62,.11,.13,.16),(.36,-.18,.62,.11,.13,.16),(-.20,-.34,.50,.10,.14,.10),(.28,-.34,.46,.10,.14,.10)],.03,6)
        tint(t,lambda a,b,c: tr if (.50<c<.575 and abs(a)<.32 and b>-.24) or (c>.93 and abs(a)<.2) else jc,.18,Coat_Weight=1.0); L.append(t)
        L.append(blob([(-.15,0,.34,.15,.17,.20),(.17,0,.34,.15,.17,.20)],.03,6)); paint(L[-1],B)
        lg=blob([(-.18,.0,.14,.10,.13,.20),(.22,.02,.14,.10,.13,.20)],.03,4); tint(lg,lambda a,b,c: tr if .10<c<.18 else jc,.2,Coat_Weight=1.0); L.append(lg)
        for a in(-.18,.22): L.append(blob([(a,-.06,-.06,.09,.19,.07)],.025,3)); paint(L[-1],B); L.append(box((a,-.06,-.145),(.03,.42,.05),mat('bl','#E8EEF4',.1,1.0),bev=.01))
        L.append(ball((0,-.03,1.10),.165,S,24)); h=blob([(0,.02,1.17,.19,.20,.15),(0,-.12,1.18,.15,.10,.05)],.025,4); paint(h,J if tr!='#FFFFFF' else J); L.append(h)
        for a in(-.055,.055): L.append(ball((a,-.18,1.10),.020,B,10))
        for a,b,c in [(-.20,-.44,.50),(.27,-.44,.42)]: L.append(ball((a,b,c),.095,B,16))
        wd=mat('wd','#F0C880',.3,Coat_Weight=.5); L.append(tube([(-.30,-.40,.64),(.27,-.46,.42),(.80,-.52,-.08)],.032,wd)); bl=box((.98,-.55,-.10),(.40,.05,.11),wd,(0,6,0),.02); L.append(bl)
        L.append(text('9' if jc=='#E0142A' else '4',(0,.20,.72),.34,T,(90,0,180),.01,0,FONT)); L.append(cyl((0,0,-.16),.05,.12,mat('rod','#D0D8E0',.1,1.0)))
        group(L,(x,y,-.98+.18*s),(0,0,rz),s); return L
    H=man(-.30,-.25,'#E0142A','#FFFFFF',18,1.24); man(-2.5,1.2,'#1A56E0','#FFFFFF',-30,1.15); man(2.45,.9,'#1A56E0','#FFFFFF',-62,1.15); man(4.2,3,'#E0142A','#FFFFFF',30,1.2); man(-4.3,3.0,'#E0142A','#FFFFFF',60,1.2); man(.9,3.6,'#1A56E0','#FFFFFF',0,1.15)
    H.append(cyl((1.33,-1.15,-.94),.16,.08,mat('pk','#08080A',.3,Coat_Weight=.5),bev=.02))
    area((-3,-5,5),(0,0,0),2,620,'#FFF4E4'); area((5,4,3),(0,0,0),2.5,900,'#4F9AFF'); area((-5,4,3),(0,0,0),2.5,700,'#FF5A4A'); cam(.55,54,12,-.4,1.0,look=(0,0,-.05)); return dict(hero=H)
@scene
def snow_globe():
    world('#1A1424',.5); env('studio',.7,40,'#FFE8D0'); backdrop([(0,'#1A0608'),(.5,'#5A1218'),(1,'#140408')],y=12,h=12)
    for i in range(44): halo((random.uniform(-8,8),11,random.uniform(-1.6,2.6)),random.uniform(.14,.42),random.choice(['#FFB84A','#FFD88A','#FF5A3A','#4AFF8A']),1.7,.4)
    box((0,1.5,-1.22),(30,8,.3),wood('#2A1208','#6E3A1C',.25),bev=0); R=1.0; H=[]
    H.append(ball((0,0,.10),R,mat('gls','#FFFFFF',0,Transmission_Weight=1.0,IOR=1.06,Coat_Weight=1.0),96)); H[-1].visible_shadow=False
    H.append(lathe([(0,-1.10),(1.02,-1.10),(1.06,-1.04),(.98,-.90),(.96,-.80),(.84,-.62),(.80,-.58),(0,-.58)],mat('base','#7A0E18',.14,Coat_Weight=1.0),1)); 
    for z,r in((-1.02,1.055),(-.62,.85)): bpy.ops.mesh.primitive_torus_add(major_radius=r,minor_radius=.028,major_segments=96,location=(0,0,z)); q=bpy.context.object; paint(q,mat('gd','#FFC04A',.15,1.0)); smooth(q,0); H.append(q)
    H.append(text('RINKSIDE',(0,-1.03,-.86),.155,mat('gd','#FFC04A',.15,1.0),(80,0,0),.012,.003,FONT))
    sn=bump(mat('sn','#F4F8FF',.6,Subsurface_Weight=.4,Subsurface_Scale=.1),5,.5); s=ball((0,0,-.52),.90,sn,48); s.scale=(1,1,.22); H.append(s)
    c=load('a-frame-cabin',.98,(.12,.12,-.38),(0,0,-24),anchor='base'); H.append(c); pt((.02,-.42,-.12),2.2,'#FFB04A',.1)
    for x,y,z in [(-.48,.10,.85),(-.26,.45,.75),(.62,.25,.8),(.44,.55,.7)]: H.append(load('snow-laden-spruce',z,(x,y,-.42),(0,0,x*90),axis=2,anchor='base'))
    H.append(load('snowman',.40,(-.18,-.52,-.36),(0,0,10),axis=2,anchor='base')); w=mat('fl','#FFFFFF',.4,Emission_Color='#FFFFFF',Emission_Strength=.5)
    for i in range(150):
        a=Vector((random.gauss(0,1),random.gauss(0,1),random.gauss(0,1))).normalized()*random.random()**.4*.9
        if a.z>-.35: H.append(ball(a+Vector((0,0,.1)),random.uniform(.010,.022),w,6))
    for x,y,s,r in [(-2.7,.7,1.0,20),(2.8,.5,1.0,-30)]: load('pine-cone',.62,(x,y,-1.07),(0,70,r),axis=None,anchor='base',sub=1)
    for x,y,c in [(-1.9,-.3,'#E0141E'),(2.0,-.4,'#E8A81E'),(-3.7,.2,'#E8A81E'),(3.8,.9,'#E0141E')]: ball((x,y,-.77),.30,mat('o',c,.06,.6,Coat_Weight=1.0),48); cyl((x,y,-.44),.07,.09,mat('gd','#FFC04A',.15,1.0))
    area((-4,-5,4),(0,0,0),2,520,'#FFE6C8'); area((4,4,3),(0,0,0),2.5,900,'#FF8A4A'); area((-5,3,3),(0,0,0),2.5,700,'#5A8AFF'); cam(.2,46,12,0,.9,look=(0,0,-.14)); return dict(hero=H)
@scene
def hot_air_balloons():
    backdrop([(0,'#FFD9A0'),(.40,'#FFB06A'),(.5,'#FF8A7A'),(.62,'#B07AC0'),(1,'#3A5AB0')],y=60,h=54,z=6); world('#B090C0',.55); ball((5.2,56,-.6),1.9,glow('#FFF4D0',7)); halo((5.2,55,-.6),12,'#FFD890',.7,1.5)
    def bal(x,y,z,s,cols,k,rz):
        P=[(.12,-1.02),(.22,-.92),(.55,-.55),(.86,-.05),(.98,.38),(.92,.74),(.70,1.04),(.38,1.22),(0,1.28)]; N=16*6; n=len(P); me=bpy.data.meshes.new('b'); F=lambda t:P[min(n-1,int(t))]
        import scipy.interpolate as si; zz=np.linspace(0,1,n); f=si.PchipInterpolator(zz,np.array(P)); Q=f(np.linspace(0,1,48)); m=len(Q); vs=[]
        for i in range(N):
            a=6.2832*i/N; pf=1+.045*abs(math.sin(a*8))
            for r,q in Q: vs.append((r*pf*math.cos(a),r*pf*math.sin(a),q))
        me.from_pydata(vs,[],[(i*m+j,((i+1)%N)*m+j,((i+1)%N)*m+j+1,i*m+j+1) for i in range(N) for j in range(m-1)]); o=new('b',me); smooth(o,1); L=[o]
        for c in cols: me.materials.append(mat('c',c,.45,Subsurface_Weight=.35,Subsurface_Scale=.3,Sheen_Weight=.3))
        for i,p in enumerate(me.polygons):
            g=i//(m-1)//6; j=i%(m-1); p.material_index=[g%len(cols),(g+j//5)%len(cols),(j//5)%len(cols),((g%2)+(1 if 18<j<30 else 0))%len(cols)][k]
        L.append(box((0,0,-1.42),(.26,.26,.20),wood('#5A3416','#A8703A',.6),bev=.03)); rp=mat('rp','#3A2A1E',.7)
        for a in(-1,1):
            for b in(-1,1): L.append(tube([(a*.12,b*.12,-1.33),(a*.15,b*.15,-.98)],.008,rp))
        fl=ball((0,0,-1.12),.05,glow('#FFB03A',30),12); fl.scale=(1,1,2); L.append(fl); group(L,(x,y,z),(0,0,rz),s); return L
    H=bal(.05,0,.10,.80,['#E8203A','#FFF4E0','#FF9A1E','#FFF4E0'],0,8); bal(-2.6,3,.45,.62,['#1E6AD8','#FFD84A'],1,0); bal(2.55,4,-.10,.60,['#1EA88A','#FFF4E0','#FF6A3A'],2,20); bal(-4.6,9,-.4,.6,['#8A3AD0','#FFB0D8'],0,0); bal(4.4,12,1.3,.7,['#FF5A8A','#FFFFFF'],3,0); bal(1.6,22,1.2,.7,['#FFB01E','#D8203A'],0,0); bal(-1.5,26,2.0,.7,['#2AB8E8','#FFFFFF'],1,0)
    rk=[mat('r'+str(i),c,.95) for i,c in enumerate(['#C06A5A','#9A5A80','#7A5AA0'])]
    for row,(y,z,h) in enumerate([(14,-2.0,1.3),(24,-2.6,2.2),(38,-3.4,3.6)]):
        for i in range(26): x=random.uniform(-.75*y,.75*y); s=cyl((x,y+random.uniform(-2,2),z),random.uniform(.5,1.4)*(1+row*.6),h*random.uniform(.7,1.5),bump(rk[row],1.4,.5) if 0 else rk[row],v=14,r2=.12); smooth(s,1)
    for i in range(30): q=ball((random.uniform(-10,10),random.uniform(9,18),random.uniform(-1.9,-1.5)),1,glow('#FFD8C0',.0) if 0 else mat('cl','#FFE4D4',.95,Emission_Color='#FFC8B0',Emission_Strength=.35),16); q.scale=(random.uniform(1,2.2),1,.22)
    sn=bpy.data.lights.new('sun','SUN'); sn.energy=3.4; sn.color=rgb('#FFC890'); so=new('sun',sn); so.rotation_euler=(1.05,0,1.0); area((-5,-7,3),(0,0,0),4,420,'#FFE4D0'); cam(-.2,54,12,0,1.8); return dict(hero=H)
@scene
def campfire():
    backdrop([(0,'#0E1A2A'),(.45,'#12283E'),(.6,'#0A1428'),(1,'#03060E')],y=40,h=34,z=4); world('#1E3A5A',.38); st=glow('#DDE8FF',5)
    for i in range(200): ball((random.uniform(-16,16),38,random.uniform(0,6)),random.choice([.02,.03,.045]),st,6)
    ground(-1.02,bump(mat('gd','#2A2218',.95),4,1.0,6),50,rough=.12,scale=.6)
    for i in range(26): x=random.uniform(-15,15); y=random.uniform(9,22); load('pine-tree' if i%2 else 'tall-pine-tree',random.uniform(3.6,5.4),(x,y,-1.1),(0,0,i*50),axis=2,anchor='base')
    H=[]; bark=bump(mottle(mat('bk','#3A2214',.9),'#120A06','#5E3A22',3,.3,.7,stretch=(1,1,.25)),6,1.0,5,stretch=(3,3,.3)); ember=mottle(mat('em','#FF5A0A',.8,Emission_Color='#FF4A0A',Emission_Strength=7),'#1A0602','#FF8A1E',5)
    end=mottle(mat('en','#D8A060',.8),'#A06A34','#E8BC80',5)
    for k in range(7):
        a=6.283*k/7+.2; b=Vector((.98*math.cos(a),.75*math.sin(a),-.94)); t=Vector((.10*math.cos(a+.6),.10*math.sin(a+.6),-.50)); d=t-b; o=cyl((b+t)/2,.115,d.length,bark,v=24); o.rotation_euler=d.to_track_quat('Z','Y').to_euler(); H.append(o); e=cyl(b-d.normalized()*.004,.105,.02,end,v=24); e.rotation_euler=o.rotation_euler; H.append(e)
    for i in range(16): a=random.random()*6.28; r=random.random()*.5; H.append(ball((r*math.cos(a),r*math.sin(a),-.94),random.uniform(.05,.12),ember,8))
    rk=bump(mat('rk','#6A6A70',.85),4,.8)
    for k in range(13): a=6.283*k/13; q=ball((1.32*math.cos(a),1.02*math.sin(a),-.92),random.uniform(.17,.25),rk,14); q.scale=(1.15,1,.8); H.append(q)
    # Flame: nested tongues, hot in the middle, see-through at the edge.
    def flame(col,st,w,h,n,tr,seed):
        r=random.Random(seed); P=[]
        for k in range(n):
            a=r.random()*6.283; q=r.random()*w; x,y=q*math.cos(a),q*math.sin(a)*.6; hh=h*(1-.55*q/w)*r.uniform(.75,1.1); ph=r.random()*6
            for j in range(16): t=j/15; rr=.20*w/.5*(1-t)**.8*(.55+1.4*t*(1-t))+.012; P.append((x*(1-.75*t)+.12*t*math.sin(t*5+ph),y*(1-.7*t),-.85+hh*t,rr,rr,rr*1.7))
        b=blob(P,.028,5); m=bpy.data.materials.new('fl'); m.use_nodes=True; nd=m.node_tree.nodes; l=m.node_tree.links; nd.clear(); o_=nd.new('ShaderNodeOutputMaterial'); mx=nd.new('ShaderNodeMixShader'); t_=nd.new('ShaderNodeBsdfTransparent'); e=nd.new('ShaderNodeEmission'); e.inputs[0].default_value=(*rgb(col),1); e.inputs[1].default_value=st; lw=nd.new('ShaderNodeLayerWeight'); lw.inputs[0].default_value=.35; mr=nd.new('ShaderNodeMapRange'); mr.inputs[1].default_value=.05; mr.inputs[2].default_value=.75; mr.inputs[3].default_value=tr; mr.inputs[4].default_value=0; l.new(lw.outputs[1],mr.inputs[0]); l.new(mr.outputs[0],mx.inputs[0]); l.new(t_.outputs[0],mx.inputs[1]); l.new(e.outputs[0],mx.inputs[2]); l.new(mx.outputs[0],o_.inputs[0]); paint(b,m); b.visible_shadow=False; H.append(b)
    flame('#FF3002',.9,.62,1.95,15,.75,1); flame('#FF7A08',1.3,.46,1.5,12,.85,2); flame('#FFC83A',1.7,.30,1.0,9,.95,3); halo((0,1.6,.1),2.4,'#FF6A1A',.30,1.8)
    for i in range(80): ball((random.gauss(0,.7)*(1+random.random()),random.uniform(-1,1),random.uniform(-.2,1.4)),random.uniform(.006,.016),glow('#FFA03A',18),6)
    pt((0,-.9,.0),70,'#FF7A1E',.4); pt((0,.4,.7),110,'#FF8A2A',.5); load('canvas-ridge-tent',2.3,(-3.3,3.0,-1.05),(0,0,32),anchor='base',axis=None); load('hearth-log-bench',1.7,(2.7,.6,-1.05),(0,0,-26),anchor='base',axis=None); load('camping-lantern',.5,(-1.95,.3,-1.0),(0,0,0),axis=2,anchor='base'); pt((-1.95,-.1,-.7),16,'#FFC060',.1)
    area((-5,5,6),(0,0,0),4,520,'#4F7AC8'); cam(.05,54,12,-.3,1.4); return dict(hero=H)
@scene
def cherry_blossom():
    backdrop([(0,'#FFD8DC'),(.42,'#FFB0C4'),(.55,'#E87AA8'),(.75,'#8A4A9A'),(1,'#3A2468')],y=50,h=44,z=5); world('#E8B0D0',.55); ball((.05,46,2.3),3.5,glow('#FFF0E0',2.2)); halo((.05,45,2.3),10,'#FFE0D8',.5,1.4)
    [setattr(cyl((x,34,-1.2),w,h,mat('fj'+c,c,.95),v=5,r2=.1),'scale',(1,.3,1)) for x,w,h,c in [(-9,6,3.2,'#C084B8'),(9,6,3.0,'#C084B8'),(-15,6,4,'#B078B0'),(15,6,4.2,'#B078B0')]]
    bpy.ops.mesh.primitive_plane_add(size=80,location=(0,30,-1.05)); w=bpy.context.object; w.data.materials.append(bump(mat('wt','#C87AA8',.04,Coat_Weight=1.0,Metallic=.5),2.2,.10,4,stretch=(.35,2.5,1)))
    H=[]; r=mat('tr','#D8281A',.28,Coat_Weight=.7); bk=mat('tb','#16100E',.3,Coat_Weight=.6)
    for x in(-.86,.86): H.append(cyl((x*1.03,0,-.12),.105,1.95,r,(0,-2.4 if x<0 else 2.4,0) if 0 else (0,2.4 if x<0 else -2.4,0),v=48,bev=0)); H.append(cyl((x*1.07,0,-.98),.155,.20,bk,v=48,bev=.02))
    H.append(box((0,0,.38),(2.15,.13,.16),r,bev=.02)); H.append(box((0,0,.53),(.17,.14,.22),r,bev=.01)); H.append(box((0,-.08,.53),(.12,.02,.17),bk,bev=.005))
    for m,z,h,L,cv in((r,.70,.16,2.75,.10),(bk,.83,.11,3.05,.13)):
        P=[(L/2*u,0,z+cv*abs(u)**2.6) for u in np.linspace(-1,1,25)]; me=bpy.data.meshes.new('k'); vs=[]
        for x,y,zz in P: vs+=[(x,-.11,zz-h/2),(x,.11,zz-h/2),(x,.11,zz+h/2),(x,-.11,zz+h/2)]
        fs=[(4*i+a,4*i+(a+1)%4,4*(i+1)+(a+1)%4,4*(i+1)+a) for i in range(24) for a in range(4)]+[(3,2,1,0),(96,97,98,99)]; me.from_pydata(vs,[],fs); o=new('k',me); me.materials.append(m); b=o.modifiers.new('b','BEVEL'); b.width=.015; b.segments=2; H.append(o)
    bark=bump(mat('bk','#3A2020',.9),5,.9,stretch=(2,2,.6)); pk=[mat('p'+str(i),c,.6,Subsurface_Weight=.4,Subsurface_Scale=.05) for i,c in enumerate(['#FF9AC0','#FFC4DA','#FFE4EE','#FF7AAA'])]
    me=bpy.data.meshes.new('fw'); vs=[(0,0,0)];fs=[]
    for k in range(5):
        a=6.2832*k/5; c,s=math.cos(a),math.sin(a); L=[(.25,-.22,.05),(.75,-.34,.12),(1.0,-.12,.2),(.88,0,.17),(1.0,.12,.2),(.75,.34,.12),(.25,.22,.05)]; b=len(vs); vs+=[(x*c-y*s,x*s+y*c,z) for x,y,z in L]; fs.append([0]+list(range(b,b+7)))
    me.from_pydata(vs,[],fs); FL=[]
    for m in pk: d=me.copy(); d.materials.append(m); FL.append(d)
    def bloom(p,n,sp,s):
        for _ in range(n): q=new('f',random.choice(FL)); q.location=Vector(p)+Vector((random.gauss(0,sp),random.gauss(0,sp),random.gauss(0,sp*.7))); q.scale=(s*random.uniform(.7,1.2),)*3; q.rotation_euler=(random.uniform(.6,2.4),random.uniform(-.8,.8),random.random()*6)
    def branch(P,r,y,s,n):
        tube(P,r,bark,radii=[1-.8*i/(len(P)-1) for i in range(len(P))])
        for i in range(1,len(P)):
            a,b=Vector(P[i-1]),Vector(P[i])
            for t in np.linspace(0,1,5): bloom(a.lerp(b,t)+Vector((0,0,.05)),n,.17,s)
    branch([(-5.2,.4,.0),(-4.0,.3,.55),(-3.0,.2,.72),(-2.2,.1,1.02),(-1.7,0,.95)],.11,0,.11,16); branch([(-4.0,.3,.55),(-3.2,.0,.15),(-2.6,-.1,.05)],.06,0,.10,14); branch([(5.2,.8,.3),(4.0,.6,.78),(3.0,.5,.80),(2.2,.4,1.05)],.10,0,.11,16); branch([(4.0,.6,.78),(3.4,.4,.35),(2.9,.3,.32)],.05,0,.10,14)
    for x,y,s in [(-7.5,13,3.6),(-4.4,17,3.2),(7.2,14,3.6),(4.6,19,3.2),(10,17,3.8),(-10.5,17,3.8)]: load('cherry-blossom-tree',s,(x,y,-1.15),(0,0,x*40),axis=2,anchor='base')
    for i in range(110): q=ball((random.uniform(-4.6,4.6),random.uniform(-4,6),random.uniform(-1,1.1)),random.uniform(.025,.05),random.choice(pk),8); q.scale=(1,.7,.18); q.rotation_euler=[random.random()*6 for _ in range(3)]
    area((-4,-6,4),(0,0,0),3,480,'#FFE8E0'); area((4,6,5),(0,0,0),4,900,'#FFB0C0'); area((-6,4,2),(0,0,0),3,500,'#C08AFF'); cam(-.35,48,12,0,1.5,look=(0,0,.10)); return dict(hero=H)
@scene
def zamboni():
    world('#0A1420',.5); env('studio',.7,20); backdrop([(0,'#060A12'),(.45,'#0E1C30'),(1,'#04060C')],y=22,h=20); ice('#D4E8F6',.05); crowd(13,.1,6)
    box((0,10.5,-.45),(40,.2,1.2),mat('bd','#F2F6FA',.12,Coat_Weight=1.0),bev=.03); box((0,10.37,-.92),(40,.1,.26),mat('kk','#FFC41E',.2,Coat_Weight=1.0),bev=0); box((0,10.36,.10),(40,.12,.10),mat('rl','#C81428',.2,Coat_Weight=1.0),bev=0); gl=box((0,10.5,.9),(40,.05,1.5),mat('gl','#BFE0F0',.02,Transmission_Weight=1.0,IOR=1.02),bev=0)
    for x in range(-10,11): box((x*1.9,10.4,.9),(.04,.06,1.5),mat('st','#C0CCD8',.3,.8),bev=0)
    for x in(-8,-4.8,-1.6,1.6,4.8,8): halo((x,18,4.2),1.3,'#E8F4FF',5,.8); spot((x,14,8),(x*.5,2,-1),2200,'#E4F0FF',.7,.7)
    blu=mat('bl','#1450C8',.12,.1,Coat_Weight=1.0); wh=mat('wh','#F6F8FC',.12,Coat_Weight=1.0); red=mat('rd','#D8142A',.14,Coat_Weight=1.0); bk=mat('bk','#101216',.4); chr_=mat('ch','#E0E8F0',.08,1.0); H=[]; A=H.append
    # Body, seen three-quarter on: the snow tank in front, the driver high at the back.
    A(box((-.55,0,-.12),(2.0,1.35,1.02),wh,bev=.08)); A(box((-.55,0,-.30),(2.03,1.38,.30),blu,bev=.03)); A(box((-.55,0,-.105),(2.035,1.385,.05),red,bev=.0)); A(box((-.55,0,.42),(2.08,1.42,.09),chr_,bev=.03)); A(box((-1.56,0,.10),(.05,1.1,.50),blu,bev=.02))
    A(box((1.05,0,-.36),(1.35,1.30,.52),wh,bev=.07)); A(box((1.05,0,-.42),(1.38,1.33,.20),blu,bev=.02)); A(box((.62,0,.05),(.16,1.2,.45),wh,(0,-12,0),.05)); A(box((1.45,0,.02),(.52,.62,.14),bk,bev=.05)); A(box((1.68,0,.30),(.14,.62,.55),bk,(0,8,0),.06))
    A(tube([(.72,-.12,.22),(.98,-.12,.40)],.025,bk)); bpy.ops.mesh.primitive_torus_add(major_radius=.17,minor_radius=.022,location=(1.0,-.12,.41),rotation=(0,.9,0)); q=bpy.context.object; paint(q,bk); smooth(q,0); A(q)
    for x in(-1.05,1.0):
        for y in(-.70,.70):
            A(cyl((x,y,-.74),.31,.24,bk,(90,0,0),.05,64)); A(cyl((x,y+(-.115 if y<0 else .115),-.74),.17,.03,chr_,(90,0,0),.01,48))
            for k in range(5): A(cyl((x+.09*math.cos(k*1.257),y+(-.14 if y<0 else .14),-.74+.09*math.sin(k*1.257)),.018,.02,bk,(90,0,0),v=12))
    A(box((1.95,0,-.80),(.48,1.62,.34),bk,bev=.05)); A(box((1.95,0,-.62),(.50,1.64,.05),chr_,bev=.01)); A(text('ICE CREW',(-.55,-.695,.17),.30,blu,(90,0,0),.004,0,FONT)); A(text('8',(1.12,-.665,-.40),.24,wh,(90,0,0),.004,0,FONT))
    for y in(-.42,.42): A(cyl((-1.60,y,-.32),.10,.05,glow('#FFF6DC',22),(0,90,0),.01,32)); A(cyl((-1.575,y,-.32),.125,.04,chr_,(0,90,0),.01,32))
    A(cyl((.50,.45,.55),.022,.5,chr_)); A(cyl((.50,.45,.86),.085,.13,mat('bc','#FF8A0A',.1,Emission_Color='#FF7A0A',Emission_Strength=9),bev=.03))
    # The driver
    jk=mat('jk','#16243A',.7); sk=mat('skn','#E8A880',.45,Subsurface_Weight=.2); d=blob([(1.40,0,.30,.20,.24,.30),(1.30,-.24,.42,.11,.10,.12),(1.30,.24,.42,.11,.10,.12),(1.12,-.24,.36,.15,.08,.08),(1.12,.24,.36,.15,.08,.08)],.03,5); paint(d,jk); A(d); A(ball((1.36,0,.74),.155,sk,32)); c=blob([(1.38,0,.81,.17,.17,.11),(1.22,0,.79,.13,.13,.025)],.02,3); paint(c,red); A(c); A(ball((1.0,-.18,.38),.06,sk,12))
    e=group(H,(.0,0,.02),(0,0,24),.98); 
    wet=mat('wet','#A8D0EC',.0,Coat_Weight=1.0); q=box((4.6,1.9,-1.047),(7.5,1.7,.004),wet,(0,0,24),0)
    for i in range(20): halo((random.uniform(1.8,3.6),1.6,random.uniform(-.95,-.5)),random.uniform(.4,.9),'#E0F0FF',.16,1)
    area((-5,-6,4),(0,0,0),2.5,760,'#FFF6E8'); area((5,4,4),(0,0,0),3,900,'#5AA8FF'); cam(.1,54,12,-.2,1.2); return dict(hero=H)
@scene
def tournament_champion():
    world('#140A06',.5); env('hall',1.7,30,'#FFE8C8'); backdrop([(0,'#0A0406'),(.5,'#3A1606'),(1,'#0A0406')],y=16,h=14); halo((0,13,.5),7,'#FF9A2A',.5,1.5)
    for i in range(24):
        a=math.radians(-80+160*i/23); 
    gold=mat('gd','#FFB42A',.10,1.0,Coat_Weight=.5); H=[]; C=lathe([(0,-.52),(.10,-.52),(.13,-.46),(.10,-.38),(.16,-.32),(.42,-.18),(.62,.10),(.70,.45),(.73,.86),(.78,.92),(.75,.95),(.69,.90),(.62,.5),(.3,0),(0,-.1)],gold,2); H.append(C)
    H.append(lathe([(0,-.85),(.46,-.85),(.48,-.80),(.40,-.74),(.20,-.68),(.10,-.60),(.10,-.52),(0,-.52)],gold,2)); H.append(cyl((0,0,-1.0),.60,.28,mat('bs','#0E0A0C',.12,Coat_Weight=1.0),bev=.03,v=96)); H.append(box((0,-.60,-1.0),(.52,.03,.15),gold,bev=.01))
    for s in(-1,1): H.append(tube([(s*.68,0,.72),(s*.98,0,.82),(s*1.13,0,.55),(s*.98,0,.20),(s*.66,0,.02),(s*.42,0,-.10)],.052,gold,radii=[1,1.1,1.2,1.1,1,.8],res=12))
    for k in range(3): bpy.ops.mesh.primitive_torus_add(major_radius=[.735,.64,.135][k],minor_radius=[.022,.018,.03][k],major_segments=96,location=(0,0,[.80,.14,-.45][k])); q=bpy.context.object; paint(q,gold); smooth(q,0); H.append(q)
    st=[]; 
    for k in range(10): a=math.pi/2+k*math.pi/5; r=.27 if k%2==0 else .115; st.append((r*math.cos(a),0,r*math.sin(a)))
    me=bpy.data.meshes.new('st'); me.from_pydata([(x,-.03,z) for x,_,z in st]+[(0,-.10,0)],[],[(k,(k+1)%10,10) for k in range(10)]); s_=new('st',me); me.materials.append(gold); s_.location=(0,-.70,.44); s_.rotation_euler=(-.13,0,0); H.append(s_)
    lf=mat('lf','#FFC23A',.18,1.0)
    for s in(-1,1):
        for k in range(17):
            a=math.radians(-78+146*k/16); R=1.62
            for o in(-1,1): x,z=s*(R+.13*o)*math.cos(a),-.02+(R+.13*o)*.62*math.sin(a); q=ball((x,.5,z),1,lf,16); q.scale=(.20,.03,.068); ang=math.atan2(.62*math.cos(a),-math.sin(a)*s); q.rotation_euler=(.2*o,-ang+(.55*o*s),0)
        tube([(s*1.62*math.cos(math.radians(t)),.5,-.02+1.62*.62*math.sin(math.radians(t))) for t in range(-84,72,8)],.018,lf)
    cf=[mat('cf',c,.12,.9) for c in ['#FFC83A','#FFE8A0','#FF7A1E','#FFFFFF','#D8203A']]
    for i in range(240): box((random.uniform(-5,5),random.uniform(-4,8),random.uniform(-1.3,1.4)),(.085,.006,.04),random.choice(cf),[random.uniform(0,360) for _ in range(3)],0)
    for i in range(30): halo((random.uniform(-7,7),12,random.uniform(-1.6,2.4)),random.uniform(.15,.5),random.choice(['#FFB03A','#FF7A1E','#FFE0A0']),1.5,.4)
    area((-3,-5,4),(0,0,0),1.6,520,'#FFF0D8'); area((4,4,3),(0,0,0),2.5,1100,'#FF8A2A'); area((-4,4,2),(0,0,0),2.5,900,'#FF3A5A'); cam(.05,47,12,-.5,1.1,look=(0,0,-.08)); return dict(hero=H)
@scene
def goal_light():
    world('#0A0204',.4); env('studio',.7,10,'#FFB0B0'); backdrop([(0,'#080102'),(.5,'#5A040A'),(1,'#0A0103')],y=16,h=14); halo((0,13,.2),6,'#FF1A1A',.32,1.7)
    # The sweep of the lamp through the haze.
    for a,w in((8,.9),(188,.9)):
        for k in range(3): m=glow('#FF1E14',.30); b=halo((0,3+k*.3,.18),1,'#FF2014',.0,1) if 0 else None
    H=[]; bk=mat('bk','#15161A',.3,.4,Coat_Weight=.6); chr_=mat('ch','#E8EEF4',.06,1.0)
    H.append(lathe([(0,-1.10),(1.02,-1.10),(1.06,-1.02),(1.0,-.82),(.90,-.72),(0,-.72)],bk,1)); H.append(lathe([(.86,-.74),(.96,-.72),(.97,-.64),(.88,-.60),(.80,-.62)],chr_,1))
    P=[(.80,-.64)]+[(.80+(.03 if k%2 else 0),-.60+k*.045) for k in range(26)]+[(.77,.62),(.62,.84),(.36,.97),(0,1.0)]
    dm=lathe(P,mat('dm','#FF1008',.02,Transmission_Weight=.96,IOR=1.12,Coat_Weight=1.0,Emission_Color='#FF0A08',Emission_Strength=.10),1); m=dm.modifiers.new('s','SOLIDIFY'); m.thickness=.05; dm.visible_shadow=False; H.append(dm)
    H.append(ball((0,0,.12),.17,glow('#FFE0B0',14),32)); r=ball((.0,.17,.12),.44,mat('rf','#FFFFFF',.05,1.0),48); bm=bmesh.new(); bm.from_mesh(r.data); bmesh.ops.delete(bm,geom=[v for v in bm.verts if v.co.y<0],context='VERTS'); bm.to_mesh(r.data); r.rotation_euler=(0,0,.35); H.append(r); H.append(cyl((0,.0,-.38),.09,.62,chr_))
    pt((0,-.3,.12),36,'#FF2A1A',.2); pt((0,3.0,.2),60,'#FF1A10',.6)
    net=mat('nt','#F0E4E4',.6); 
    for i in range(-22,23):
        for s in(1,-1): tube([(i*.42,4.2,-2.2),(i*.42+s*2.2,4.2,2.2)],.014,net)
    tube([(-6,3.8,1.62),(6,3.8,1.62)],.09,mat('ps','#E0101E',.15,Coat_Weight=1.0)); 
    for i in range(60): ball((random.uniform(-4.5,4.5),random.uniform(-3,3),random.uniform(-1.1,1.2)),random.uniform(.006,.02),glow('#FF7A5A',10),6)
    area((-3,-5,4),(0,0,0),1.4,300,'#FFE8E0'); area((4,3.5,3),(0,0,0),2,900,'#FF2A1A'); area((-4.5,3.5,2),(0,0,0),2,900,'#FF2A1A'); cam(.15,49,12,-.6,1.0,look=(0,0,-.04)); return dict(hero=H)
if __name__=='__main__': main(sys.argv[1:] or list(SCENES))
