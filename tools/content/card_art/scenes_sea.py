from studio import *
@scene
def shark_week():
    backdrop([(0,'#01060F'),(.38,'#03243F'),(.5,'#0A5E86'),(.62,'#39B4D0'),(.8,'#C8FFF4')],y=16,h=22,strength=1.1); world('#0A3A5A',.7)
    def look(o):
        tune(o,Roughness=.32,Coat_Weight=.35,Specular_IOR_Level=.6)
    sh=load('reef-shark',6.2,(.75,.3,.28),(6,8,-126),axis=None,mats=look)
    for x,y,z,k in [(-3.2,5,.6,.5),(-2.5,7,.2,.4),(-3.9,8,.9,.45),(3.9,9,-.6,.5),(-1.6,9,-.7,.35)]: tune(load('reef-fish',k,(x,y,z),(0,0,60),axis=None,sub=1),Base_Color='#0B3850')
    g=glass('#E8FFFF',0,1.1)
    for i in range(60): ball((random.uniform(-4,4),random.uniform(-3,3),random.uniform(-1.1,1.2)),random.choice([.012,.02,.03,.05]),g,16)
    area((0,1,7),(0,.5,0),5,2600,'#BFF6FF'); area((-5,-6,1),(0,0,0),3,420,'#7FC8FF'); area((5,4,-1),(1,0,0),3,700,'#0FA0D8')
    cam(-.35,40,9,-.5,1.4,look=(0,0,.05)); return dict(hero=[sh])
@scene
def duck_pond():
    backdrop([(0,'#1A0B1E'),(.45,'#3A1836'),(.52,'#F2703A'),(.58,'#FFC068'),(.7,'#5E3A6E'),(1,'#141432')],y=26,h=26,z=1); world('#5A3A5E',.6)
    ball((3.4,24,1.1),.85,glow('#FFD890',14)); halo((3.4,23,1.1),6,'#FF9A40',1.2,3); water(-.72,scale=1.1,strength=.28,color='#0A1420')
    y=mat('duck','#FFC400',.12,Coat_Weight=1.0,Subsurface_Weight=.25,Subsurface_Scale=.15)
    def d(s,at,r):
        o=load('rubber-duck',s,at,(0,0,r),sub=3,anchor='base'); tune(o,Roughness=.1,Coat_Weight=1.0); return o
    h=d(1.62,(.1,0,-.86),25)
    for s,at,r in [(.8,(-2.1,1.6,-.8),35),(.75,(2.2,2.2,-.8),10),(.7,(-3.7,4,-.8),40),(.7,(4,5,-.8),0),(.65,(-1.2,7,-.8),30),(.65,(1.6,9,-.8),20),(1.6,(-4.1,-3.2,-1.3),50)]: d(s,at,r)
    for i in range(14): load('cattail-reed',random.uniform(1.6,2.6),(random.choice([-1,1])*random.uniform(3.4,7),random.uniform(5,10),-1),(random.uniform(-6,6),random.uniform(-6,6),random.uniform(0,360)),anchor='base')
    area((-4,-7,5),(0,0,0),3,700,'#FFE8C8'); area((4,6,3),(0,0,0),3,2200,'#FF8A3A'); area((-6,3,2),(0,0,0),3,900,'#7A5BFF')
    cam(.35,54,12,-.3,1.0); return dict(hero=[h])
@scene
def octo_toss():
    world('#0C1830',.6)
    ice=bump(mat('ice','#BFE0F2',.12,Coat_Weight=.6,Subsurface_Weight=.2),5,.08,8); ground(-.75,ice,60)
    red=mat('red','#C00818',.25,Coat_Weight=.5); box((0,0,-.748),(.5,60,.006),red,(0,0,28),0)
    bpy.ops.mesh.primitive_torus_add(major_radius=3.4,minor_radius=.05,location=(-1,3.4,-.77)); bpy.context.object.data.materials.append(red)
    skin=bump(mottle(mat('o','#B0301E',.22,Coat_Weight=1.0,Subsurface_Weight=.35,Subsurface_Scale=.12),'#6E0F14','#E8542C',3.5,.35,.65),30,.25,4,dist=.02)
    def look(o):
        for s in o.material_slots:
            pass
        tune(o,Roughness=.18,Coat_Weight=1.0,Subsurface_Weight=.2,Subsurface_Scale=.08)
    h=load('octopus',3.5,(0,0,-.77),(0,0,20),axis=0,sub=2,anchor='base',mats=look)
    puck=mat('p','#0A0A0C',.45); cyl((-2.2,-1.2,-.68),.42,.17,puck,bev=.02); 
    gl=mat('board','#E8F0F8',.2,Coat_Weight=.6); box((0,13,.2),(60,.3,2),gl); box((0,12.8,-.55),(60,.3,.4),mat('kick','#FFC21A',.3))
    for i in range(26): ball((random.uniform(-14,14),20,random.uniform(1.4,4)),random.uniform(.1,.25),glow(random.choice(['#FFD9A0','#A0C8FF','#ffffff']),9),12)
    area((-4,-5,6),(0,0,0),2.5,900,'#FFF0E0'); area((5,5,4),(0,0,0),3,2200,'#3FA0FF'); area((-6,4,2),(0,0,0),3,1200,'#FF3040')
    cam(1.1,50,11,-.6,1.0,look=(0,0,.02)); return dict(hero=[h])
@scene
def dino_skate():
    backdrop([(0,'#050A08'),(.5,'#0E2A22'),(.6,'#1D6A50'),(1,'#02100C')],y=18,h=20); world('#0B2A22',.6)
    ground(-1.02,bump(mat('ice','#A8D8D8',.08,Coat_Weight=.6),6,.06,8),60)
    def look(o):
        for s in o.material_slots:   # orange with dark stripes in place of the greens
            if s.material.name.startswith('Green'): mottle(s.material,'#3A1A0A','#F07A1A',2.6,.40,.50,'wave',stretch=(.25,1,.35))
            if s.material.name.startswith('LightGreen'): tune_=nodes(s.material)[2]; tune_.inputs['Base Color'].default_value=(*rgb('#F7B04A'),1)
        tune(o,Roughness=.4,Coat_Weight=.3)
    h=load('trex',3.9,(.35,.2,-.08),(0,0,-68),axis=None,sub=1,mats=look,pose=bones('Armature|TRex_Run',.12))
    bpy.context.view_layer.update(); vs=[h.matrix_world@v.co for v in h.data.vertices]; z0=min(v.z for v in vs); lowv=[v for v in vs if v.z<z0+.16]; a=min(lowv,key=lambda v:v.x); b=max(lowv,key=lambda v:v.x)
    bl=mat('blade','#E8F0F4',.08,1.0); hd=mat('holder','#101418',.3,Coat_Weight=1.0); sk=[]
    for q in (a,b):
        g=[v for v in lowv if (v-q).length<.42]; c=sum(g,Vector())/len(g); zz=min(v.z for v in g)
        sk+=[box((c.x,c.y,zz-.045),(.62,.05,.05),bl,(0,0,10),.012),box((c.x-.14,c.y,zz+.0),(.14,.07,.07),hd,(0,0,10),.015),box((c.x+.17,c.y,zz+.0),(.14,.07,.07),hd,(0,0,10),.015)]
    halo((-1,14,.2),9,'#35FFB0',.55)
    for x in (-9,-7.9,-5,-3.9,3.9,5,7.9,9): halo((x,17,2.7),.42,'#D8FFF0',2.4,.6)
    sp=mat('sp','#F0FFFF',.3,Emission_Color='#CFFFF4',Emission_Strength=.8)
    for i in range(170):
        a=random.random(); ball((.4+a*3.2+random.gauss(0,.15),random.uniform(-.7,.7),-.92+abs(random.gauss(0,.12+.35*a))),random.uniform(.008,.03),sp,8)
    area((-5,-6,3),(-.5,0,.3),2.5,1000,'#FFE0B8'); area((4,5,4),(0,0,0),3,2600,'#2CFFC0'); area((-6,4,1),(0,0,0),2,1300,'#FF7A2A')
    cam(-.25,54,12,-.6,1.2); return dict(hero=[h]+sk)
@scene
def penguin_slide():
    backdrop([(0,'#0A2038'),(.46,'#123A5E'),(.53,'#F0906A'),(.6,'#F7C58E'),(.75,'#4F7FB0'),(1,'#142A55')],y=40,h=40,z=3); world('#4A7AB0',.7)
    snow=bump(mat('snow','#EAF4FF',.45,Subsurface_Weight=.5,Subsurface_Scale=.3),6,.35,8,dist=.05); ground(-.95,snow,80,rough=.35,scale=.35)
    ic=mat('iceberg','#8FD0F0',.15,Subsurface_Weight=.6,Subsurface_Scale=.5,Coat_Weight=.4)
    for x,y,s in [(-9,24,6),(-3,30,4.5),(8,26,7),(14,30,6)]:
        o=load('rock-outcrop',s,(x,y,-1.4),(0,0,x*40),anchor='base'); paint(o,ic)
    def look(o): tune(o,Roughness=.45,Coat_Weight=.15)
    P=lambda s,at,r:load('penguin',s,at,r,sub=2,mats=look,axis=None)
    h=load('penguin-sliding',2.5,(.1,-.6,-.34),(74,0,52),mats=look,axis=None)
    for i in range(200): a=random.random(); ball((-.2-2.6*a+random.gauss(0,.1),-.7+random.gauss(0,.4),-.8+abs(random.gauss(0,.08+.3*a))),random.uniform(.01,.035),snow,8)
    P(1.75,(-1.5,2.2,-.2),(0,0,50)); P(1.6,(1.9,2.2,-.3),(0,0,-10)); P(1.5,(3.6,5,-.25),(0,0,0)); P(1.5,(-4,5.5,-.25),(0,0,40)); P(2.2,(-3.7,-3,-.8),(70,0,80))
    area((-5,-6,5),(0,0,0),3,650,'#FFE4C8'); area((5,6,3),(0,0,0),3,2200,'#FF9A5A'); area((-6,4,3),(0,0,0),3,1200,'#5AA8FF')
    cam(.1,54,12,-.4,1.0); return dict(hero=[h])
@scene
def koi_pond():
    world('#0A2A2A',.5)
    w=bump(mat('w','#04403A',.05,Specular_IOR_Level=.8),2.2,.12,3,dist=.1); bpy.ops.mesh.primitive_plane_add(size=60,location=(0,0,-.9)); bpy.context.object.data.materials.append(w)
    def k(s,at,r):
        o=load('koi',s,at,r,axis=None,sub=3); tune(o,Roughness=.12,Coat_Weight=1.0,Subsurface_Weight=.15,Subsurface_Scale=.05); return o
    h=k(3.0,(.05,0,-.3),(0,0,-118)); k(2.4,(-2.9,.1,-.5),(0,0,70)); k(2.4,(3.1,.05,-.5),(0,0,-60))
    for x,y,s in [(-1.3,.95,1.0),(1.7,.9,1.2),(3.9,.8,1.4),(-4,-.8,1.5),(1.6,-1.0,.9)]:
        pass
    leaf=bump(mat('leaf','#1F6B32',.35,Coat_Weight=.3),3,.2)
    for x,y,r in [(-1.6,.95,.42),(1.75,.9,.5),(3.95,.85,.6),(-4,-.8,.7),(1.7,-1.0,.45),(-1.5,-1.05,.42)]:
        me=bpy.data.meshes.new('l'); n=48; vs=[(0,0,-.03)]+[((math.cos(a)*r*(1+.02*math.sin(a*9))),math.sin(a)*r,.02*math.sin(a*6)+.03) for a in [.18+i*(6.283-.36)/n for i in range(n+1)]]; me.from_pydata(vs,[],[(0,i,i+1) for i in range(1,n+1)]); o=new('l',me); o.location=(x,y,0); o.rotation_euler.z=x*3; me.materials.append(leaf); [setattr(q,'use_smooth',True) for q in me.polygons]; m=o.modifiers.new('s','SOLIDIFY'); m.thickness=.02
    load('lotus-flower-cluster',1.5,(-3.7,.9,-1.2),(0,0,0),axis=None)
    area((-3,3,7),(0,0,0),2.5,1500,'#FFE9C0'); area((4,-3,5),(0,0,0),4,500,'#5FE0D0')
    camera((0,-1.2,12),(0,0,0),54,(0,0,-.2),1.4); return dict(hero=[h])
@scene
def jellyfish_drift():
    backdrop([(0,'#02010C'),(.4,'#0A0838'),(.55,'#2A1070'),(.75,'#0A3A7A'),(1,'#04122E')],y=16,h=20); world('#1A1060',.4)
    def jelly(at,s,c,c2,seed):
        random.seed(seed); obs=[]
        prof=[(0,1),(.35,.95),(.68,.75),(.92,.42),(1.0,.08),(.93,-.1),(.8,-.02),(.55,.35),(0,.6)]
        me=bpy.data.meshes.new('j'); vs=[];fs=[];N=64
        for i in range(N):
            a=6.2832*i/N; rr=1+.035*math.cos(a*16)
            for (r,z) in prof: vs.append((math.cos(a)*r*rr,math.sin(a)*r*rr,z*.85+(.05*math.cos(a*16) if r>.9 else 0)))
        P=len(prof)
        for i in range(N):
            for k in range(P-1): fs.append((i*P+k,((i+1)%N)*P+k,((i+1)%N)*P+k+1,i*P+k+1))
        me.from_pydata(vs,[],fs); o=new('j',me); me.validate(); smooth(o,1)
        m=mat('jm',c,.08,Transmission_Weight=.75,IOR=1.15,Emission_Color=c,Emission_Strength=.35,Coat_Weight=1.0); n,l,b=nodes(m)
        lw=n.new('ShaderNodeLayerWeight'); lw.inputs[0].default_value=.35; mu=n.new('ShaderNodeMath'); mu.operation='MULTIPLY'; mu.inputs[1].default_value=2.6; l.new(lw.outputs[1],mu.inputs[0]); l.new(mu.outputs[0],b.inputs['Emission Strength'])
        me.materials.append(m); obs.append(o)
        core=ball((0,0,.45),.33,glow(c2,2.4)); core.scale=(1.2,1.2,.6); obs.append(core)
        tm=mat('tm',c2,.2,Transmission_Weight=.5,Emission_Color=c2,Emission_Strength=1.1)
        for i in range(26):
            a=6.2832*i/26; L=random.uniform(2,4.4); ph=random.random()*6
            pts=[(math.cos(a)*.93+.16*math.sin(k*1.1+ph)*k*.3,math.sin(a)*.93+.12*math.cos(k*1.2+ph)*k*.3,-L*k/8) for k in range(9)]; obs.append(tube(pts,.012,tm,radii=[1-.08*k for k in range(9)]))
        for i in range(5):
            a=6.2832*i/5; ph=random.random()*6; v=[];f=[]
            for k in range(70):
                z=.3-3.0*k/69; w=.15*(1-k/80)*(1+.35*math.sin(k*.9)); cx=math.cos(a)*.25*(1+k/60)+.15*math.sin(k*.13+ph); cy=math.sin(a)*.25*(1+k/60)+.1*math.cos(k*.12+ph)
                v+=[(cx-w*math.cos(k*.35),cy-w*math.sin(k*.35),z),(cx,cy,z),(cx+w*math.cos(k*.35+.7),cy+w*math.sin(k*.35+.7),z)]
                if k: b0=3*(k-1); f+=[(b0,b0+1,b0+4,b0+3),(b0+1,b0+2,b0+5,b0+4)]
            me=bpy.data.meshes.new('arm'); me.from_pydata(v,[],f); q=new('arm',me); me.materials.append(tm); smooth(q,1); obs.append(q)
        e=new('e'); 
        for q in obs: q.parent=e
        e.location=at; e.scale=(s,)*3; e.rotation_euler=(.12,.28*random.choice([-1,1]),0); return obs
    h=jelly((.05,0,.12),.86,'#FF6FD0','#FFB05A',2); jelly((2.4,2.5,-.1),.62,'#6F8CFF','#8FF0FF',4); jelly((-2.6,3,.45),.6,'#B06FFF','#FF8FE0',5); jelly((3.6,7,.9),.7,'#6F8CFF','#8FF0FF',6); jelly((-3.4,-2.5,-.7),.7,'#5F7CFF','#8FF0FF',9)
    pm=glow('#9FD8FF',5)
    for i in range(110): ball((random.uniform(-4.5,4.5),random.uniform(-4,8),random.uniform(-1.3,1.3)),random.uniform(.004,.013),pm,8)
    area((0,4,6),(0,0,0),4,500,'#9F7CFF'); area((-5,-5,2),(0,0,0),3,200,'#FF8FD0'); cam(0,54,12,0,.8); return dict(hero=h)
@scene
def crab_rave():
    backdrop([(0,'#10021E'),(.45,'#3A0868'),(.52,'#FF2A8A'),(.6,'#7A1AC0'),(1,'#08041E')],y=24,h=22); world('#4A1080',.5)
    ground(-.78,bump(mat('sand','#B58A78',.5,Coat_Weight=.5,Coat_Roughness=.1),14,.4,8,dist=.05),60)
    def look(o): tune(o,Roughness=.2,Coat_Weight=1.0,Subsurface_Weight=.1,Subsurface_Scale=.05)
    h=load('reef-crab',2.15,(0,0,-.93),(0,0,0),axis=0,sub=2,anchor='base',mats=look)
    for s,at,r in [(1.7,(-2.6,2.2,-.8),20),(1.7,(2.6,2.2,-.8),-20),(1.3,(-4.6,5,-.8),20),(1.3,(4.4,5.5,-.8),-15),(1.2,(0,6,-.8),0)]: load('reef-crab',s,at,(0,0,r),axis=0,sub=2,anchor='base',mats=look)
    for i,(x,c) in enumerate([(-7,'#00F0FF'),(-3.4,'#FF2AD0'),(3.4,'#00F0FF'),(7,'#FFE02A'),(-1,'#FFE02A'),(1.4,'#FF2AD0')]):
        o=cyl((x*.8,14,2),.035,14,glow(c,14),(0,(-1)**i*(18+6*i),0),v=8); o.visible_diffuse=False
    for x in (-8,8): halo((x,16,2.5),4,'#FF5AD8',1.4)
    area((-4,-6,5),(0,0,0),2.5,800,'#FFE0D0'); area((5,4,3),(0,0,0),3,2400,'#00C8FF'); area((-5,4,3),(0,0,0),3,2400,'#FF1FA0')
    cam(.35,50,11,-.8,1.1); return dict(hero=[h])
if __name__=='__main__': main(sys.argv[1:] or list(SCENES))
