from scenes_places import *
from scipy.ndimage import gaussian_filter,zoom
SCENES.clear()
def plate(a,y,h=14,w=None,strength=1.0,alpha=False,z=0):
    """A painted picture standing behind the scene. a: H x W x 3 (display colours 0..1, top row first)."""
    H,W=a.shape[:2]; w=w or h*W/H; im=np.ones((H,W,4),np.float32); im[...,:a.shape[2]]=a; i=bpy.data.images.new('plate',W,H); i.pixels=im[::-1].ravel(); i.pack()
    me=bpy.data.meshes.new('pl'); me.from_pydata([(-w/2,y,z-h/2),(w/2,y,z-h/2),(w/2,y,z+h/2),(-w/2,y,z+h/2)],[],[(0,1,2,3)]); uv=me.uv_layers.new()
    for l,c in zip(me.loops,[(0,0),(1,0),(1,1),(0,1)]): uv.data[l.index].uv=c
    o=new('pl',me); m=bpy.data.materials.new('pl'); m.use_nodes=True; n=m.node_tree.nodes; l=m.node_tree.links; n.clear(); out=n.new('ShaderNodeOutputMaterial'); e=n.new('ShaderNodeEmission'); e.inputs[1].default_value=strength; t=n.new('ShaderNodeTexImage'); t.image=i; l.new(t.outputs[0],e.inputs[0]); l.new(e.outputs[0],out.inputs[0]); me.materials.append(m); o.visible_shadow=False; return o
def fbm(h,w,oct=7,base=3,seed=0,sx=1.0,gain=.52):
    r=np.random.default_rng(seed); a=np.zeros((h,w),np.float32); g=1; t=0
    for o in range(oct):
        n=base*2**o; gh,gw=max(2,int(n*h/w*sx))+3,n+3; q=zoom(r.random((gh,gw)).astype(np.float32),(h/(gh-3)+.0,w/(gw-3)),order=3)[:h,:w]; a+=g*np.pad(q,((0,h-q.shape[0]),(0,w-q.shape[1])),'edge'); t+=g; g*=gain
    return a/t
C=lambda h:np.array([int(h[i:i+2],16)/255 for i in(1,3,5)],np.float32)
def grad(stops,h,w):
    p=[s for s,_ in stops]; c=np.stack([C(x) for _,x in stops]); t=np.linspace(0,1,h); return np.repeat(np.stack([np.interp(t,p,c[:,k]) for k in range(3)],1)[:,None],w,1).astype(np.float32)
@scene
def northern_lights():
    h,w=512,1536; a=grad([(0,'#02061A'),(.6,'#0A2040'),(.85,'#1A4A60'),(1,'#2A6A70')],h,w); X=np.linspace(0,1,w); Y=np.arange(h)[:,None]/h; rg=np.random.default_rng(3)
    st=np.zeros((h,w),np.float32); ys,xs=rg.integers(0,h,900),rg.integers(0,w,900); st[ys,xs]=rg.random(900)**4; a+=gaussian_filter(st,.8)[...,None]*3.5+gaussian_filter(st,2.5)[...,None]*4
    n1=lambda f,s:np.interp(X*f,np.arange(int(f)+3),np.random.default_rng(s).random(int(f)+3))
    import scipy.interpolate as si; sm=lambda f,s:si.CubicSpline(np.arange(int(f)+3),np.random.default_rng(s).random(int(f)+3))(X*f)
    for k,(by,am,hh,c0,c1,sd,g) in enumerate([(.80,.30,.62,'#1EFF8A','#8A3AFF',11,1.0),(.66,.26,.55,'#2AFFC0','#E03AD0',23,.85),(.90,.20,.40,'#5AFF6A','#1EB8FF',37,.6)]):
        b=by-am*sm(5,sd); ray=.45+.55*(gaussian_filter(np.random.default_rng(sd+1).random(w),3)-.5)*4+.25*sm(40,sd+2); ray=np.clip(ray,.05,1.6)*(.35+.9*sm(7,sd+3)); d=b[None]-Y; t=np.clip(d/(hh*(.6+.7*sm(16,sd+4)))[None],0,1); I=np.where(d<0,np.exp(-(d/.012)**2),(1-t)**2.1*np.exp(-t*1.2))*ray[None]*g
        I=gaussian_filter(I,(3,1.2)); col=C(c0)[None,None]*(1-t[...,None])**1.4+C(c1)[None,None]*(1-(1-t[...,None])**1.4); a+=I[...,None]*col*1.15+gaussian_filter(I,30)[...,None]*C(c0)*.30
    plate(np.clip(a,0,1),40,h=17,z=4.2,strength=1.15); world('#1A5A60',.35)
    H=[]; sn=bump(mat('sn','#C8DCF0',.6,Subsurface_Weight=.3,Subsurface_Scale=.2),2.0,.5)
    for x,hh,ww in [(-15,4.2,7),(-7,3.2,6),(1,2.6,5.5),(8.5,3.9,7),(17,4.6,7)]: m=cyl((x,32,-1.3+hh/2),ww*.75,hh,mottle(bump(mat('mt','#24405A',.9),1.0,1.0,5),'#1A3048','#DCE8F8',.7,.42,.60),v=11,r2=.05); 
    bpy.ops.mesh.primitive_plane_add(size=90,location=(0,30,-1.0)); q=bpy.context.object; q.data.materials.append(bump(mat('wt','#06121E',.03,Coat_Weight=1.0),2.5,.06,4,stretch=(.3,2.5,1)))
    for x,y,s in [(-6.2,9,3.2),(-4.9,11,2.6),(-7.6,12,3.8),(-3.7,13,2.1),(6.4,9.5,3.4),(5.0,12,2.5),(8.2,11,4),(3.9,14,2)]: load('snow-laden-spruce',s,(x,y,-1.0),(0,0,x*70),axis=2,anchor='base')
    for x,y,ww in [(-6,10,4),(6.6,10.5,4)]: q=ball((x,y,-1.15),1,sn,40); q.scale=(ww,2.4,.42)
    k=ball((.15,.4,-1.32),1,bump(sn,3,.5),64); k.scale=(1.75,1.0,.52); H.append(k); g=ball((1.35,.5,-1.25),1,sn,40); g.scale=(1.0,.8,.35); H.append(g)
    H.append(load('wolf-base',1.72,(.05,.25,-.86),(0,0,-62),axis=None,anchor='base',sub=2,pose=bones('Idle',.3,**{'Neck':(-28,0,0),'Head':(-34,0,0),'Jaw':(16,0,0)}))); w_=H[-1]; tune(w_,Roughness=.7)
    area((4,5,3),(0,0,0),3,900,'#3AFFB0'); area((-4,4,4),(0,0,0),3,700,'#A05AFF'); area((-3,-7,3),(0,0,0),3,220,'#A8C8FF'); cam(-.25,52,12,.2,1.6); return dict(hero=H)
def bolt(a,x,y0,y1,seed,wd=2.4,br=.9):
    r=random.Random(seed); H,W=a.shape
    from PIL import Image,ImageDraw
    im=Image.new('F',(W,H),0); d=ImageDraw.Draw(im)
    def go(x,y,x2,y2,dp,w,v):
        P=[(x,y),(x2,y2)]; s=math.dist(P[0],P[1])*.16
        for _ in range(7):
            Q=[P[0]]
            for p,q in zip(P,P[1:]): dx,dy=q[0]-p[0],q[1]-p[1]; l=math.hypot(dx,dy) or 1; o=r.gauss(0,s*.5); Q+=[((p[0]+q[0])/2-dy/l*o,(p[1]+q[1])/2+dx/l*o),q]
            P=Q; s*=.55
        for i in range(len(P)-1): d.line([P[i],P[i+1]],fill=v,width=max(1,round(w*(1-.5*i/len(P)))))
        if dp:
            for _ in range(5 if dp==2 else 2): i=r.randrange(len(P)//8,len(P)*3//4); a_=r.uniform(.4,1.0)*r.choice([-1,1]); L=(y2-y)*r.uniform(.2,.45)*(1-.4*i/len(P)); go(P[i][0],P[i][1],P[i][0]+math.sin(a_)*L,P[i][1]+math.cos(a_)*L,dp-1,w*.5,v*.75)
    go(x,y0,x+r.uniform(-40,40),y1,2,wd*2,1); q=np.asarray(im); return np.maximum(a,q)
@scene
def thunderstorm(lit=True):
    h,w=512,1536; n=fbm(h,w,8,4,5,2.2); n2=fbm(h,w,8,4,5,2.2)[:, ::1]; n=(n-n.min())/(n.max()-n.min()); Y=np.arange(h)[:,None]/h; X=np.arange(w)[None]/w
    dens=np.clip((n-.38-.20*(Y-.45))*2.6,0,1); gy,gx=np.gradient(gaussian_filter(n,3)); sh=np.clip(.45+gy*38-gx*14,0,1.4); B=np.zeros((h,w),np.float32)
    for x,s,wd in [(980,4,2.6),(470,9,1.8),(1290,21,1.4)]: B=bolt(B,x,60,415,s,wd)
    gl=gaussian_filter(B,14)*7+gaussian_filter(B,45)*13+gaussian_filter(B,120)*14
    base=grad([(0,'#0A0C1E'),(.5,'#1E2448'),(.8,'#4A4A80'),(1,'#6A6090')],h,w); cl=base*(1-dens[...,None])+dens[...,None]*(C('#0E1228')*(1-sh[...,None])+C('#6A74A8')*sh[...,None]); 
    if lit: cl=cl*(1+gl[...,None]*1.2)+gl[...,None]*C('#7A6AFF')*.22+np.clip(gaussian_filter(B,1.0)*1.5+gaussian_filter(B,3)*1.2,0,1)[...,None]*C('#F0EAFF')
    plate(np.clip(cl,0,1),40,h=17,z=4.4,strength=1.2); world('#3A4278',.35)
    bpy.ops.mesh.primitive_grid_add(x_subdivisions=260,y_subdivisions=260,size=44,location=(0,18,-1.12)); s=bpy.context.object
    for v in s.data.vertices: p=v.co; q=.17*math.sin(p.y*1.7+1.2*mathutils.noise.noise(Vector((p.x*.35,p.y*.3,0)))*3); v.co.z+=q*(.6+.6*mathutils.noise.noise(Vector((p.x*.5,p.y*.5,4))))+.12*mathutils.noise.fractal(Vector((p.x*1.2,p.y*1.6,1)),1,2,3)
    smooth(s,0); s.data.materials.append(bump(mat('sea','#0A1A30',.10,Coat_Weight=1.0),5,.35,4)); H=[]; rk=bump(mat('rk','#2A2A38',.7,Coat_Weight=.2),3,1.0,5)
    b=blob([(0,.5,-1.25,1.35,1.0,.62),(-.8,.3,-1.3,.8,.7,.42),(.95,.4,-1.3,.8,.6,.45),(.2,.1,-1.0,.7,.6,.34),(1.7,.6,-1.4,.6,.5,.4)],.06,3)
    for v in b.data.vertices: v.co+=v.co.normalized()*0+Vector((1,1,1))*.10*mathutils.noise.fractal(v.co*2.2,1,2,4)
    paint(b,rk); H.append(b); H.append(load('old-lighthouse',1.75,(.05,.5,-.78),(0,0,18),axis=2,anchor='base')); H.append(ball((.05,.1,.74),.075,glow('#FFE8A0',30),16)); halo((.05,.0,.74),1.1,'#FFD070',.7,2.2)
    for i in range(420): x,z=random.uniform(-5,5),random.uniform(-1.6,1.6); q=box((x,random.uniform(-6,6),z),(.0045,.0045,random.uniform(.10,.26)),mat('rn','#8A98D0',.5,Emission_Color='#A8B4F0',Emission_Strength=.35),(0,10,0),0)
    if lit: area((2.5,8,5),(0,0,0),3,2400,'#A8A0FF'); area((-5,6,4),(0,0,0),3,900,'#8A9AFF')
    else: area((2.5,8,5),(0,0,0),3,420,'#7A80D0')
    area((-3,-7,3),(0,0,0),3,190,'#9AB0E8'); cam(-.25,52,12,.4,1.8); return dict(hero=H)
@scene
def vaporwave():
    world('#7A2AB0',.4); env('sunrise',.7,40,'#FFA0E8'); h,w=512,1536; a=grad([(0,'#12063A'),(.35,'#4A0E8A'),(.62,'#D81E9A'),(.72,'#FF7A6A'),(1,'#FFC07A')],h,w); Y,X=np.mgrid[0:h,0:w]; cx,cy,R=w/2,h*.50,150; d=np.hypot(X-cx,Y-cy); t=(Y-(cy-R))/(2*R); sun=grad([(0,'#FFF07A'),(.5,'#FF9A5A'),(1,'#FF2A9A')],2*R,1)[np.clip((t*2*R).astype(int),0,2*R-1),0]
    cut=np.ones((h,w)); 
    for k in range(7): y0=cy-R*.05+k*R*.155; cut[int(y0):int(y0+2+k*2.4)]=0
    m=np.clip(R-d+.5,0,1)*cut; a=a+np.clip(1-d/(R*2.6),0,1)[...,None]**2*C('#FF4AB0')*.55; a=a*(1-m[...,None])+sun*m[...,None]; rg=np.random.default_rng(5); st=np.zeros((h,w),np.float32); st[rg.integers(0,h//2,320),rg.integers(0,w,320)]=rg.random(320)**3; a+=gaussian_filter(st,.8)[...,None]*4
    plate(np.clip(a,0,1),40,h=17,z=1.7,strength=1.15)
    fl=box((0,18,-1.06),(80,46,.02),mat('fl','#12042E',.08,Coat_Weight=1.0,Metallic=.3),bev=0); ln=glow('#FF3AD8',3.2); cy_=glow('#3AE8FF',3.0)
    for i in range(-40,41): box((i*.62,18,-1.045),(.018,46,.006),ln,bev=0)
    for j in range(56): box((0,-4.5+j*.62,-1.045),(60,.018,.006),ln,bev=0)
    for s in(-1,1):   # wireframe hills
        bpy.ops.mesh.primitive_grid_add(x_subdivisions=26,y_subdivisions=12,size=1,location=(s*13.5,20,-1.05)); g=bpy.context.object; g.scale=(17,9,1)
        for v in g.data.vertices: u=v.co.x+.5; e=min(1,(.5-abs(v.co.y))*4)*min(1,(1-abs(v.co.x*2))*3); v.co.z=max(0,e)*(1.6+2.6*mathutils.noise.noise(Vector((v.co.x*7+s*9,v.co.y*5,1.7))))
        g.data.materials.append(mat('hl','#1E0A4A',.4)); q=new('wire',g.data.copy()); q.data.materials.clear(); q.data.materials.append(cy_); q.location=g.location; q.scale=g.scale; q.location.z+=.02; k=q.modifiers.new('w','WIREFRAME'); k.thickness=.0045; k.use_even_offset=False
    H=[]; mb=mat('mb','#F0E8FF',.22,Coat_Weight=.5,Subsurface_Weight=.25,Subsurface_Scale=.05)
    # A classical column, broken, and a chrome dolphin over it: the look's two staples.
    pr=[(0,-1.05),(.62,-1.05),(.62,-.95),(.54,-.90),(.56,-.84),(.44,-.80),(.42,-.78)]; H.append(lathe(pr+[(0,-.78)],mb,1)); N=20*8; vs=[]
    for z in np.linspace(-.80,-.02,14):
        for i in range(N): aa=6.2832*i/N; rr=.40-.045*abs(math.cos(aa*10))**.6-.02*(z+.8); zz=z if z<-.05 else z+.10*math.sin(aa*2+1)+.05*math.sin(aa*5); vs.append((rr*math.cos(aa),rr*math.sin(aa),zz))
    me=bpy.data.meshes.new('col'); me.from_pydata(vs,[],[(j*N+i,j*N+(i+1)%N,(j+1)*N+(i+1)%N,(j+1)*N+i) for j in range(13) for i in range(N)]+[tuple(range(13*N,14*N))]); c=new('col',me); me.materials.append(mb); H.append(c)
    ch=mat('ch','#F4F0FF',.05,1.0); H.append(load('dolphin-base',1.95,(.05,-.05,.42),(0,-26,-100),axis=None,sub=2,mats=lambda o:paint(o,ch),pose=bones('Swim',.3)))
    lf=mat('pl','#14062E',.4,Coat_Weight=.4)
    for x,y,s,r in [(-2.7,1.6,2.35,20),(2.75,1.9,2.3,200),(-4.0,.4,2.7,100),(4.1,.6,2.75,300)]: load('palm-tree',s,(x,y,-1.06),(0,0,r),axis=2,anchor='base',mats=lambda o:paint(o,lf))
    area((-4,-5,4),(0,0,0),2,520,'#8AE8FF'); area((4,4,3),(0,0,0),3,1200,'#FF4AC0'); area((0,8,2),(0,0,0),4,700,'#FFA060'); cam(-.05,54,12,-.1,1.6); return dict(hero=H)
@scene
def pixel_quest():
    backdrop([(0,'#2A1A5A'),(.42,'#7A3A8A'),(.52,'#FF7A6A'),(.6,'#8A3A8A'),(.8,'#2A1E5A'),(1,'#120E34')],y=40,h=34,z=3); world('#6A5AB0',.6); ball((-2.6,36,3.6),2.2,glow('#FFE8B0',2.5))
    for y,c,b,s in [(26,'#5A2E7A',-1.2,1.0),(17,'#3A2260',-1.4,.8)]:
        for i in range(24): x=-1.0*y+i*y*.09+random.uniform(-.5,.5); hh=random.uniform(1.0,3.0)*s; cyl((x,y,b+hh/2),hh*.8,hh,mat('m'+c,c,1,Emission_Color=c,Emission_Strength=.25),v=4,r2=.05)
    load('castle-gatehouse',3.6,(4.9,14,-1.4),(0,0,-20),axis=2,anchor='base')
    gr=mat('gr','#3AA83A',.9); dt=mat('dt','#7A4A2A',.9); 
    for i in range(-16,17): z=-.94+.0*i; box((i*.40,.3,z-.03),(.39,1.6,.10),gr,bev=0); box((i*.40,.25,z-.24),(.39,1.5,.32),dt if i%2 else mat('d2','#5E3820',.9),bev=0)
    H=[]; k=load('dragonborn-knight-base' if 0 else 'armoured-knight-hero',1.62,(-1.05,0,-.88),(0,0,56),axis=2,anchor='base'); H.append(k); d=load('red-fire-dragon-base',2.7,(1.15,.4,-.05),(0,0,-62),axis=None,pose=bones('Idle',.3)); H.append(d); bpy.context.view_layer.update(); zmin=min((d.matrix_world@v.co).z for v in d.data.vertices); d.location.z+=-.88-zmin
    for x,z in [(-3.6,.25),(-3.1,.25),(-2.6,.25),(3.2,.55),(3.7,.55)]: q=cyl((x,0,z),.17,.05,mat('coin','#FFC81E',.2,.5,Emission_Color='#FFB01E',Emission_Strength=.6),(90,0,18),v=16); H.append(q)
    for x,n in [(-3.1,4),(3.45,3)]:
        for i in range(n): box((x+(i-(n-1)/2)*.42,.2,-.28 if x<0 else .05),(.40,.40,.40),mat('bk','#C8702A',.8),bev=.03)
    load('treasure-chest',.75,(-2.35,-.1,-.88),(0,0,-20),axis=None,anchor='base'); load('young-pine',1.9,(-4.3,1.0,-.9),(0,0,0),axis=2,anchor='base')
    sn=bpy.data.lights.new('sun','SUN'); sn.energy=3.0; sn.color=rgb('#FFE0C0'); so=new('sun',sn); so.rotation_euler=(.9,-.5,0); area((5,4,3),(0,0,0),3,800,'#FF7AA0'); cam(.0,54,12,0,16); return dict(hero=H)
@scene
def screensaver():
    world('#0A0A12',.5); env('studio',.9,20); random.seed(12); H=[]; cols=['#E8202E','#1E6AF0','#1EC85A','#FFC01E','#C02AE0','#1ED0E0','#F0F2F6']; ms=[mat('p'+c,c,.10,Coat_Weight=1.0) for c in cols]; occ=set(); U=.40; CY=[]; BL=[]
    for m in ms:
        c=cyl((0,0,-60),.085,U,m,v=32); CY.append(c.data); b=ball((0,0,-60),1,m,32); BL.append(b.data)
    def flush(R,n,L):
        if R: a,b=R; c=new('c',CY[n%7]); c.location=(a+b)/2; c.scale=(1,1,(b-a).length/U); c.rotation_euler=(b-a).to_track_quat('Z','Y').to_euler(); L.append(c)
    def inst(at,n,r): o=new('b',BL[n%7]); o.location=at; o.scale=(r,)*3; return o
    for n in range(26):
        m=ms[n%7]; front=n>=18; p=(random.randint(-12,12),random.randint(0,9),random.randint(-4,4)) if not front else (random.randint(-3,3),random.randint(-2,0),random.randint(-3,3)); dr=None; RUN=None; tgt=random.randint(16,34)
        L=H if front else []
        for s in range(tgt):
            D=[d for d in [(1,0,0),(-1,0,0),(0,1,0),(0,-1,0),(0,0,1),(0,0,-1)] if dr is None or tuple(-k for k in d)!=dr]; random.shuffle(D)
            if dr and random.random()<.62: D=[dr]+D
            for d in D:
                q=tuple(a+b for a,b in zip(p,d))
                if q in occ or abs(q[0])>(13 if not front else 4) or not (-2<=q[1]<=11) or abs(q[2])>(5 if not front else 2) or (front and q[1]>1): continue
                break
            else: break
            occ.add(q); a,b=Vector(p)*U,Vector(q)*U; RUN=(RUN[0],b) if d==dr else (flush(RUN,n,L),(a,b))[1]
            if d!=dr: L.append(inst(a,n,.125 if (dr is None or random.random()<.5) else .087))
            p,dr=q,d
        flush(RUN,n,L)
        L.append(inst(Vector(p)*U,n,.125))
    area((-4,-6,5),(0,0,0),2.5,760,'#FFFFFF'); area((5,-2,1),(0,0,0),3,260,'#A0B8FF'); cam(.2,54,12,0,3.0); return dict(hero=H)
@scene
def broadcast():
    world('#0A1E5A',.45); env('studio',1.0,30,'#C8DCFF'); h,w=256,1024; Y,X=np.mgrid[0:h,0:w]/np.array([h,w]).reshape(2,1,1); d=np.hypot((X-.5)*3,(Y-.5)); a=C('#02081E')*(1-np.exp(-d**2*2.2))[...,None]+C('#1E6AF0')*np.exp(-d**2*2.2)[...,None]; ang=np.arctan2(Y-.5,(X-.5)*3); r_=gaussian_filter(np.random.default_rng(4).random(720),2.0,mode='wrap'); r_=(r_-r_.min())/(r_.max()-r_.min()); a+=(np.interp((ang+np.pi)/(2*np.pi)*719,np.arange(720),r_)**3*np.exp(-d*1.1)*.75)[...,None]*C('#5AB0FF'); plate(np.clip(a,0,1).astype(np.float32),16,h=12)
    H=[]; st=mat('st','#E8EEF8',.12,1.0); navy=mat('nv','#0A2470',.16,.3,Coat_Weight=1.0); red=mat('rd','#D00A20',.32,.0,Coat_Weight=.35); gl=glow('#6AC0FF',9)
    def slab(P,th,m,y,bev=.03):
        me=bpy.data.meshes.new('s'); n=len(P); me.from_pydata([(x,-th/2,z) for x,z in P]+[(x,th/2,z) for x,z in P],[],[tuple(range(n)),tuple(range(n,2*n))[::-1]]+[(k,k+n,(k+1)%n+n,(k+1)%n) for k in range(n)]); o=new('s',me); bm=bmesh.new(); bm.from_mesh(me); bmesh.ops.recalc_face_normals(bm,faces=bm.faces); bm.to_mesh(me); me.materials.append(m); o.location.y=y; b=o.modifiers.new('b','BEVEL'); b.width=bev; b.segments=4; smooth(o,0); return o
    # Speed blades sweeping out of the crest, the opening titles of a big game.
    for s in(-1,1):
        for z,l0,l1,hh,m,y in [(.42,.7,4.9,.30,navy,.9),(.02,.8,5.6,.34,red,.6),(-.38,.7,4.6,.28,navy,.9),(.72,.5,3.6,.10,st,.5),(-.68,.5,3.9,.10,st,.5)]:
            o=slab([(s*l0,z-hh/2),(s*l1,z-hh/2),(s*(l1+hh*.8),z+hh/2),(s*(l0+.0),z+hh/2)],.10,m,y); o.rotation_euler=(0,0,-s*.20)
            if m!=st: e=slab([(s*l0,z-hh/2-.018),(s*l1,z-hh/2-.018),(s*l1,z-hh/2+.012),(s*l0,z-hh/2+.012)],.12,gl,y-.02,.0); e.rotation_euler=(0,0,-s*.20)
    sh=lambda k:[(k*x,k*z+.02) for x,z in [(0,-1.02),(.42,-.72),(.74,-.28),(.86,.30),(.86,.72),(.44,.66),(0,.86),(-.44,.66),(-.86,.72),(-.86,.30),(-.74,-.28),(-.42,-.72)]]
    H+=[slab(sh(1.08),.26,st,.08,.05),slab(sh(.97),.30,navy,.0,.04),slab(sh(.86),.32,st,-.02,.03),slab(sh(.81),.34,mottle(red,'#B00A1E','#F0203A',1.2) if 0 else red,-.03,.03)]
    for s in(-1,1):
        P=[(-.66,.50),(-.60,.56),(.36,-.44),(.66,-.52),(.68,-.62),(.60,-.66),(.30,-.58)]; o=slab([(s*x,z) for x,z in P],.09,st,-.26-.06*(s>0),.018); H.append(o)
    pk=mat('pk','#0A0A0E',.35,Coat_Weight=.6); q=cyl((0,-.42,.02),.30,.15,pk,(68,0,14),.03,96); H.append(q); 
    fl=halo((0,.5,.05),3.2,'#5AB0FF',.55,1.8); halo((-2.6,-.1,.60),.5,'#FFFFFF',1.6,3); halo((2.9,-.1,-.50),.4,'#FFFFFF',1.4,3); halo((.62,-.7,.62),.42,'#FFFFFF',1.5,3)
    for i in range(70): x=random.choice([-1,1])*random.uniform(1,5); q=box((x,random.uniform(-2,3),random.uniform(-1,1)),(random.uniform(.08,.4),.006,.006),gl,(0,0,0),0)
    area((-4,-4,5),(0,0,0),2,330,'#FFFFFF'); area((4,3,3),(0,0,0),2.5,700,'#5AA0FF'); area((-4,3,-2),(0,0,0),2.5,700,'#FF4A5A'); cam(.05,54,12,-.2,1.6); return dict(hero=H)
@scene
def classic():
    # Greys only: the game washes it with the player's own colour. Quiet folds of satin, one soft light.
    world('#808080',.25); env('studio',.45,30); bpy.ops.mesh.primitive_grid_add(x_subdivisions=420,y_subdivisions=160,size=1,location=(0,1.5,0),rotation=(math.radians(76),0,0)); o=bpy.context.object; o.scale=(13,6,1)
    for v in o.data.vertices:
        x,y=v.co.x*13,v.co.y*6; u=x*.52+y*.75; w_=mathutils.noise.noise(Vector((x*.22,y*.30,2.2))); v.co.z=.34*math.sin(u*1.7+3.4*w_)+.15*math.sin(u*3.9+4*w_+1)+.10*math.sin(x*.5)
    smooth(o,1); o.data.materials.append(mat('sat','#9A9A9A',.34,.55,Sheen_Weight=.5)); area((-5,-5,5),(0,0,0),2.2,620,'#FFFFFF'); area((5,1,3),(0,0,0),2,420,'#FFFFFF'); cam(.1,54,12,0,3); return dict(hero=[])
@scene
def chalk_talk():
    from PIL import Image
    world('#4A4038',.5); a=np.asarray(Image.open('flat/chalk.png').convert('RGB'),np.float32)/255; W_,H_=9.2,2.3
    b=plate(a,0,h=H_,w=W_); m=b.data.materials[0]; n=m.node_tree.nodes; l=m.node_tree.links; t=[k for k in n if k.type=='TEX_IMAGE'][0]; p=n.new('ShaderNodeBsdfPrincipled'); p.inputs['Roughness'].default_value=.75; out=[k for k in n if k.type=='OUTPUT_MATERIAL'][0]; l.new(t.outputs[0],p.inputs['Base Color']); l.new(t.outputs[0],p.inputs['Emission Color']); p.inputs['Emission Strength'].default_value=.22; l.new(p.outputs[0],out.inputs[0]); b.location=(0,.35,.12)
    wd=wood('#5A3214','#A86A34',.35); box((0,.30,-.98),(11,.22,.16),wd,bev=.03); box((0,-.02,-1.02),(11,.72,.08),wd,bev=.03); H=[]
    for x,y,r,c in [(.55,-.20,14,'#FFFFFF'),(1.0,-.05,-32,'#FFD84A'),(-.6,-.12,60,'#FF7A8A'),(2.7,-.1,-10,'#7AD0FF'),(-2.9,-.15,20,'#FFFFFF')]: H.append(cyl((x,y,-.93),.050,.52,bump(mat('ck',c,.95),20,.4),(90,0,90+r),.012,24))
    H.append(box((-1.55,-.08,-.90),(.72,.30,.13),mat('er','#2A2A30',.95),(0,0,-8),.03)); H.append(box((-1.55,-.08,-.79),(.72,.30,.11),wood('#7A4A20','#C88A4A'),(0,0,-8),.03))
    H.append(cyl((1.75,-.08,-.90),.21,.12,mat('pk','#0C0C10',.4,Coat_Weight=.4),bev=.025,v=64)); area((-3,-6,4.5),(0,0,0),2,520,'#FFF0D8'); area((5,-3,3),(0,0,0),2,260,'#FFC890'); cam(.25,54,12,.2,1.6,look=(0,0,-.02)); return dict(hero=H)
if __name__=='__main__':
    import studio
    for id in (sys.argv[1:] or list(SCENES)):
        if id=='thunderstorm' and os.environ.get('Q')=='final':
            random.seed(5); reset(); studio.shoot('thunderstorm_lit',thunderstorm(True)['hero'],back_only=True); random.seed(5); reset(); studio.shoot(id,**thunderstorm(False))
        else: main([id])
