from studio import *
@scene
def angry_goose():
    backdrop([(0,'#1A1206'),(.42,'#5A3E12'),(.52,'#FF9E3A'),(.62,'#FFD48A'),(.8,'#7E90B8'),(1,'#2A3A66')],y=30,h=30,z=1); world('#A08060',.6); ball((4.6,28,2.0),1.0,glow('#FFE0A0',12)); halo((4.6,27,2.0),7,'#FFA040',1.1,3)
    ground(-1.05,bump(mat('g','#2E3A14',.8),30,.6),60,rough=.2)
    blk=bump(mat('blk','#0C0C10',.35,Coat_Weight=.35),40,.25,2); wht=mat('wht','#F6F2E8',.5); H=[]
    b=blob([(.75,0,-.28,1.0,.50,.40,0,-6,0),(1.65,0,-.18,.45,.30,.22,0,-12,0),(.0,0,-.20,.42,.40,.42)],.03,10)
    tint(b,lambda x,y,z:'#0E0D0F' if x>1.85 else '#F4F0E6' if x>1.35 and z<-.05 else mixc('#D8C8AA','#6A4E36',(z+.55)*1.5),.6); bump(b.material_slots[0].material,13,.45,2,'voronoi',.05,(1,2,2)); H.append(b)
    nk=[(.12,0,-.14),(-.28,0,.42),(-.62,0,.62),(-1.0,0,.36),(-1.42,-.05,.28)]; H.append(tube(nk,.2,blk,radii=[1.7,1.15,.80,.70,.80]))
    hdp=blob([(-1.50,-.05,.30,.27,.19,.20,0,8,0),(-1.30,-.05,.30,.2,.17,.17)],.02,6); tint(hdp,lambda x,y,z:'#F6F2E8' if ((x+1.39)/.11)**2+((z-.22)/.13)**2<1 else '#0C0C10',.35); H.append(hdp)
    for up,rot,L in ((1,-9,.44),(0,20,.38)):
        q=blob([(0,0,0,.14,.10,.05),(-L*.45,0,0,L*.42,.065,.032)],.012,4); paint(q,blk); q.location=(-1.70,-.05,.30 if up else .24); q.rotation_euler=(0,math.radians(rot if up else -rot),0); H.append(q)
    tg=ball((-1.86,-.06,.27),.05,mat('tg','#E0465A',.2,Coat_Weight=1.0)); tg.scale=(3.6,.8,.40); H.append(tg)
    H+=eye((-1.555,-.205,.375),.040,'#C86A1A',(-.25,-1,0)); H.append(ball((-1.575,-.252,.392),.008,glow('#FFFFFF',10),8)); br=ball((-1.55,-.205,.418),1,blk,16); br.scale=(.075,.045,.014); br.rotation_euler=(.25,-.42,0); H.append(br)
    tw=mat('tw','#E8D8B8',.4)
    for k in range(9): t=k/8; c=cyl((-1.76-.22*t,-.105+.05*t,.235-.065*t),.008,.026,tw,v=6,r2=.001); H.append(c)
    fm=[bump(mat('f'+str(k),c,.5),18,.5,2,'wave',.02,(1,6,1)) for k,c in enumerate(['#8A6A4A','#B08E66','#4E3B2C','#D2B88E'])]
    for sy,base,tilt in ((1,(.55,.38,.12),0),(-1,(.45,-.36,.10),0)):
        for row,(n,L,w,c0) in enumerate([(9,1.35,.11,2),(8,.95,.12,0),(7,.72,.14,1),(6,.42,.13,3)]):
            for k in range(n):
                t=k/(n-1); an=math.radians(158-112*t+(8 if sy<0 else 0)); Lk=L*(1-.28*t); d=Vector((math.cos(an),sy*.35,math.sin(an))).normalized()
                q=ball(Vector(base)+Vector((.55*t,0,0))+d*Lk*.5+Vector((0,-sy*.02*row-.012*k*sy,0)),1,fm[c0],16); q.scale=(Lk*.52,.018,w*(.62 if row==0 else .8)); q.rotation_euler=(0,-math.atan2(d.z,d.x),0); H.append(q)
    for x,y in ((.62,-.18),(.98,.18)): H.append(tube([(x,y,-.7),(x+.05,y,-.88),(x-.02,y,-1.04)],.05,blk)); H.append(tube([(x,y,-1.03),(x-.25,y,-1.05)],.05,blk))
    e=group(H,(3.02,0,-.66),(0,0,-10),2.12); h=H
    grass=mat('gr','#6E7A24',.6,Subsurface_Weight=.2)
    for i in range(420):
        x=random.uniform(-5,5); y=random.uniform(-3,9); z=-1.05; t=random.uniform(.12,.5); tube([(x,y,z),(x+random.gauss(0,.05),y,z+t*.6),(x+random.gauss(.08,.12),y,z+t)],.012,grass,radii=[1,.7,.1],res=3)
    area((-5,-6,4),(0,0,0),3,800,'#FFE6C0'); area((3,6,4),(0,0,0),3,2600,'#FFA04A'); area((-2,-8,1.5),(0,0,0),3,420,'#FFF0DC'); area((6,-3,2),(0,0,0),4,350,'#6F9FFF')
    cam(-.35,54,12,-.5,1.0); return dict(hero=h)
@scene
def space_cat():
    world('#0A1024',.35); backdrop([(0,'#02030A'),(.5,'#0A0F2C'),(1,'#02030A')],y=40,h=40)
    st=glow('#ffffff',5)
    for i in range(240): ball((random.uniform(-14,14),38,random.uniform(-4,4)),random.choice([.012,.018,.03,.045]),st,6)
    pl=ball((3.6,16,.4),3.1,bump(mottle(mat('pl','#D8703A',.7),'#8A2E3A','#FFB870',1.2,.3,.7,stretch=(.35,.35,3)),2,.2),64); 
    bpy.ops.mesh.primitive_torus_add(major_radius=4.7,minor_radius=.5,major_segments=128,location=(3.6,16,.4),rotation=(1.35,.35,0)); rg=bpy.context.object; rg.scale.z=.02; rg.data.materials.append(mottle(mat('rg','#E8C8A0',.6),'#6E4A5A','#FFE2B8',7,.3,.7,'wave')); smooth(rg,0)
    suit=bump(mat('suit','#F2F2F4',.45,Coat_Weight=.2),18,.3,3)
    c=blob([(0,-.02,-.10,.60,.52,.50),(-.30,-.22,-.26,.28,.26,.22),(.30,-.22,-.26,.28,.26,.22),(-.12,-.50,-.24,.15,.13,.115),(.12,-.50,-.24,.15,.13,.115),(0,-.44,-.36,.13,.12,.09),(0,.0,-.62,.44,.36,.36)]+[(q*(.37+.02*k),-.04,.30+.085*k,.21-.036*k,.10-.014*k,.13,0,q*14,0) for q in(-1,1) for k in range(5)],.022,7)
    def coat(x,y,z):
        if z>.30 and y<-.085 and abs(abs(x)-.40)<.13-.30*(z-.30)*.5: return '#F0A8A0'
        w=.06+.30*max(0,-.02-z)*1.6+(.05 if z<-.05 else 0)
        if y<-.1 and (abs(x)<w or z<-.27): return '#FFF9F0'
        st=math.sin(x*26+3*math.sin(z*9)) if z>.08 else math.sin(z*30+abs(x)*8)
        return mixc('#E8862E','#B8551A',max(0,min(1,(st-.25)*2)))
    tint(c,coat,.7); furry(c,.05,9000,children=30,lenf=lambda x,y,z:.25 if y<-.40 or z>.42 else (.10 if (abs(x)-.235)**2+(z+.04)**2<.022 and y<-.2 else 1),root=.012)
    fc=[]
    for q in(-1,1):
        fc+=eye((q*.235,-.445,-.035),.128,'#5AD83A',(-q*.05,-1,.02),shine=.35); fc+=[ball((q*.235+.045,-.590,.035),.026,glow('#FFFFFF',9),12)]
        fc+=[tube([(q*.16,-.60,-.24+.03*k),(q*.42,-.62,-.24+.07*k),(q*.68,-.54,-.29+.12*k)],.0045,mat('whisker','#FFFFFF',.4),radii=[1,.8,.2]) for k in(-1,0,1)]
    ns=ball((0,-.632,-.175),.045,mat('nose','#F07A80',.25,Coat_Weight=1.0)); ns.scale=(1.25,.7,.8); fc+=[ns,tube([(-.13,-.615,-.315),(-.055,-.64,-.335),(0,-.64,-.26),(.055,-.64,-.335),(.13,-.615,-.315)],.009,mat('mouth','#6A2A2A',.5))]
    gl=ball((0,0,.05),1.02,glass('#F4FAFF',0,1.06),64); gl.visible_shadow=False
    neck=blob([(0,.12,-.95,.62,.45,.42)],.05); paint(neck,suit)
    org=mat('org','#FF6A1A',.25,Coat_Weight=.8); chrome=mat('chr','#D8DCE4',.12,1.0)
    for z,r,m,t in [(-.84,.72,chrome,.09),(-.98,.84,org,.12)]:
        bpy.ops.mesh.primitive_torus_add(major_radius=r,minor_radius=t,major_segments=96,minor_segments=24,location=(0,0,z)); q=bpy.context.object; q.data.materials.append(m); smooth(q,0)
    b=blob([(0,.1,-1.9,1.35,.8,.95),(-1.25,0,-1.75,.5,.5,.8),(1.25,0,-1.75,.5,.5,.8)],.05); paint(b,suit)
    box((.62,-.72,-1.0),(.3,.05,.14),org,(20,0,10)); 
    sun=bpy.data.lights.new('sun','SUN'); sun.energy=3.2; sun.color=rgb('#FFE8D0'); so=new('sun',sun); so.rotation_euler=(.9,-.7,0)
    area((-3,-7,1.5),(0,0,0),2.5,700,'#FFF0E0'); area((5,5,2),(0,0,0),3,2400,'#FF8A4A'); area((-5,4,3),(0,0,0),3,1500,'#4F7AFF')
    cam(0,54,12,-.7,1.0); return dict(solid=[gl],hero=[c,gl,b,neck]+fc+[o for o in bpy.data.objects if o.name.startswith(('Torus','Cube')) and abs(o.location.y)<2])
@scene
def trash_panda():
    backdrop([(0,'#05070E'),(.5,'#0E1830'),(.7,'#1B2C52'),(1,'#060A18')],y=16,h=16); world('#1C2C50',.45)
    for i in range(26): halo((random.uniform(-9,9),15,random.uniform(-1.6,2.6)),random.uniform(.2,.5),random.choice(['#FFB454','#FF6A3A','#6FA8FF','#FFE2A0']),1.6,.35)
    hd=blob([(0,.05,0,.80,.62,.62),(-.42,-.12,-.12,.42,.40,.36),(.42,-.12,-.12,.42,.40,.36),(0,-.52,-.20,.25,.42,.20),(0,-.86,-.17,.13,.14,.11),(-.60,.0,.50,.24,.10,.30,0,-28,0),(.60,.0,.50,.24,.10,.30,0,28,0),(0,.7,-.9,1.1,.8,1.0)],.03,10)
    def col(x,y,z):
        ax=abs(x)
        if y<-.88 and z>-.24: return '#08080A'
        if z>.40 and ax>.36: return '#F4EEE2' if (z>.70 or ax>.80) else '#3A3430'
        if z<-.55: return mixc('#6E665C','#3A3632',(ax)/1.2)
        if ax<.09 and z>-.1: return '#2A2623'
        m=(ax-.36)/.36; band=-.03-.28*max(0,ax-.3)
        if abs(z-band)<.17-.05*max(0,ax-.5) and ax>.10: return '#0B0A0B'
        if z>band and z<band+.36: return '#F2EDE2'
        if y<-.45 and z<=-.12: return '#EFEAE0'
        if z<band-.10 and z>band-.34: return '#DAD3C6'
        return mixc('#A39A8E','#6A625A',(z-.2)*1.6)
    tint(hd,col,.7); furry(hd,.15,9000,children=36,lenf=lambda x,y,z:.05 if (abs(x)-.30)**2+(z+.02)**2<.03 and y<-.3 else max(.12,min(1,(y+1.0)/.95)) if y<0 else 1,root=.018)
    nose=ball((0,-1.0,-.13),.085,mat('nose','#060606',.12,Coat_Weight=1.0)); nose.scale=(1.25,.8,.85)
    ey=eye((-.30,-.585,-.02),.125,'#FF9A1E',(.12,-1,.05),shine=.5)+eye((.30,-.585,-.02),.125,'#FF9A1E',(-.12,-1,.05),shine=.5)
    for sx in(-1,1): ball((sx*.30+.04,-.725,.045),.022,glow('#FFFFFF',12),10)
    g=group([hd,nose]+ey,(0,-.1,.02),(4,0,-8),1.02)
    tin=bump(mat('tin','#9AA4AE',.28,1.0),3,.25,4); lid=mat('lid','#8A94A0',.25,1.0)
    c=cyl((0,.25,-1.75),1.42,2.0,tin,v=96); bpy.ops.mesh.primitive_torus_add(major_radius=1.44,minor_radius=.07,major_segments=96,location=(0,.25,-.76)); q=bpy.context.object; q.data.materials.append(tin); smooth(q,0)
    paw=mat('paw','#15120F',.5,Coat_Weight=.3); ps=[]
    for sx in(-1,1):
        for k in range(5): a=sx*(.62+.105*(k-2)); ps.append(tube([(a,-1.02,-.60),(a*1.01,-1.22,-.60),(a*1.02,-1.30,-.76),(a*1.02,-1.28,-.92)],.052,paw,radii=[1,1,.85,.35]))
    ld=cyl((2.7,1.4,-.75),1.25,.1,lid,(68,0,-28),.04,96); hn=tube([(2.5,1.0,-.5),(2.45,.75,-.45),(2.75,.7,-.6),(2.8,.95,-.65)],.05,lid)
    piz=load('pizza-slice',1.5,(-2.5,-.6,-.75),(15,0,40),axis=None); ban=load('banana',1.0,(-3.5,.6,-.8),(0,0,20),axis=None,sub=2)
    bag=bump(mat('bag','#0E1014',.18,Coat_Weight=.6),4,.9,5,dist=.2)
    for x,y,s in [(-3.6,2,1.3),(-5.2,2.6,1.5),(4.9,2.4,1.4)]: b=ball((x,y,-.75),s,bag); b.scale=(1,1,.8)
    ground(-1.6,mat('gd','#10141C',.15),40)
    area((-3,-7,3.5),(0,0,0),2,900,'#FFE4C0'); area((4,5,3),(0,0,0),3,2600,'#FFA040'); area((-5,4,3),(0,0,0),3,2200,'#3F7CFF')
    cam(.1,54,12,-.6,.9); return dict(hero=[hd,nose]+ey+ps+[o for o in bpy.data.objects if o.name.startswith('Sphere') and o.location.y<-.6 and o.scale.x==1 and o.dimensions.x<.06])
@scene
def capybara_spa():
    backdrop([(0,'#0A1420'),(.5,'#142A3A'),(.62,'#2A5A6E'),(1,'#0A1626')],y=22,h=20); world('#2A4A5E',.6)
    for x,y in [(-7,14),(-4.5,16),(-1.5,17),(2,16),(5,15),(8,14),(10,17),(-10,16)]: load('snow-laden-spruce',random.uniform(3.4,5),(x,y,-1.2),(0,0,x*50),anchor='base')
    water(-.55,scale=1.6,strength=.22,color='#0A3A40',rough=.05)
    def capy(at,s,r,seed=0):
        b=blob([(0,.9,-.55,.72,1.35,.62),(0,-.45,-.05,.46,.62,.46),(0,-.98,-.12,.37,.44,.38),(0,-1.28,-.02,.33,.20,.24),(0,-1.26,-.24,.32,.20,.24),(.16,-1.32,-.10,.18,.16,.26),(-.16,-1.32,-.10,.18,.16,.26),(-.33,-.02,.36,.10,.07,.13),(.33,-.02,.36,.10,.07,.13)],.035,8)
        tint(b,lambda x,y,z:mixc(mixc('#8E6A46','#D2A872',(z+.4)*1.2),'#6A4A30',(-y-1.12)*2.2),.7); furry(b,.13,11000,children=32,lenf=lambda x,y,z:.08 if (y+.70)**2+(z-.17)**2<.028 and abs(x)>.22 else max(.16,min(1,(y+1.6)/.8)),root=.02)
        dk=mat('dk','#120A08',.25,Coat_Weight=.6); obs=[b]
        for sx in(-1,1):
            obs.append(ball((sx*.400,-.70,.16),.095,mat('ey','#0A0605',.03,Coat_Weight=1.0),24)); obs.append(ball((sx*.485,-.735,.185),.018,glow('#FFFFFF',9),8)); l=ball((sx*.405,-.70,.225),.115,mat('lid','#C08A56',.8),24); l.scale=(.95,1.05,.50); obs.append(l)
            n=ball((sx*.17,-1.475,.05),.042,dk,12); n.scale=(1,.45,.7); obs.append(n)
        yz=ball((0,-.42,.55),.20,bump(mat('yz','#FF9A12',.3,Coat_Weight=.5,Subsurface_Weight=.2),40,.25,2,'voronoi',.01)); lf=ball((.05,-.42,.76),.07,mat('lf','#2E7A2A',.4)); lf.scale=(1.6,.7,.25); obs+=[yz,lf]
        group(obs,at,r,s); return obs
    h=capy((.15,.1,-.02),1.18,(0,0,-56)); capy((-2.7,2.2,-.15),.95,(0,0,48)); capy((3.2,2.8,-.2),.9,(0,0,-66))
    ym=bump(mat('yz','#FF9A12',.3,Coat_Weight=.6),40,.25,2,'voronoi',.01)
    for x,y in [(-1.3,-1.2),(1.7,-1.0),(-3.4,-.6),(3.2,.2),(-.9,1.8),(4,-1.2),(1.5,2.6)]: ball((x,y,-.53),.17,ym,24)
    rk=bump(mat('rk','#3A4248',.6),4,.6); sn=mat('sn','#F2F8FF',.5,Subsurface_Weight=.4)
    for x,y,s in [(-5.2,4,1.2),(-3.6,5.5,1.1),(5.4,4.5,1.3),(3.4,6,1.0),(0,7,1.2),(-1.9,6.6,.9),(1.9,6.8,1)]:
        ball((x,y,-.6),s*.8,rk,24).scale=(1.2,1,.7); ball((x,y+.05,-.42),s*.76,sn,24).scale=(1.15,1,.62)
    for i in range(9): halo((random.uniform(-4,4),random.uniform(.8,5),random.uniform(-.5,.5)),random.uniform(1.0,1.8),'#BFE8F0',.10,1)
    snowfall(140); area((-3,-7,3),(0,0,0),3,1250,'#FFEBD4'); area((4,5,3),(0,0,0),3,1700,'#FFB060'); area((-6,4,3),(0,0,0),3,1400,'#5FB0FF')
    cam(.25,54,12,-.8,1.0); return dict(hero=h)
@scene
def yeti_sighting():
    backdrop([(0,'#0A1A2E'),(.4,'#1C3E5E'),(.56,'#3F7CA8'),(.75,'#1C3E62'),(1,'#0A1830')],y=20,h=18); world('#3A6A96',.55); halo((.2,12,.3),3.6,'#9FD0F0',.7,1.6)
    ground(-1.1,bump(mat('snow','#E8F2FF',.5,Subsurface_Weight=.4),5,.4),60,rough=.5)
    for x,y in [(-6,8),(-4.4,10),(5,9),(6.8,8),(-8,11),(3.4,12),(8.6,11)]: load('snow-laden-spruce',random.uniform(3.6,5.4),(x,y,-1.4),(0,0,x*50),anchor='base')
    y=blob([(0,.35,-1.1,1.15,.75,1.1),(-.85,.25,-.42,.62,.55,.52),(.85,.25,-.42,.62,.55,.52),(0,.1,.30,.50,.52,.56),(0,-.15,.05,.40,.42,.34),(-1.35,.0,-1.15,.36,.40,.85,0,10,0),(1.35,.0,-1.15,.36,.40,.85,0,-10,0),(0,-.30,.36,.36,.20,.10)],.04,8)
    face=lambda x,yy,z: (x/.33)**2+((z-.13)/.30)**2<1 and yy<-.1
    tint(y,lambda x,yy,z:'#2A3848' if face(x,yy,z) else '#F2F7FF',.7); furry(y,.42,9000,children=34,lenf=lambda x,yy,z:.02 if face(x,yy,z) else .45 if z>-.2 and yy<0 else 1,root=.022,rough=.08)
    sk=bump(mat('skin','#3E5266',.45,Coat_Weight=.4,Subsurface_Weight=.2),14,.5)
    obs=[y]; nz=ball((0,-.58,.14),.11,sk); nz.scale=(1.2,.7,.8); obs.append(nz)
    for sx in(-1,1): obs+=eye((sx*.17,-.47,.27),.062,'#7FE8FF',(0,-1,0),shine=2.2)
    m=ball((0,-.52,-.06),.2,mat('mouth','#1A0A10',.3)); m.scale=(1.1,.5,.42); obs.append(m); tth=mat('t','#FFF8E8',.2,Coat_Weight=.6)
    for sx in(-1,1): obs.append(cyl((sx*.13,-.64,-.08),.035,.15,tth,(0,0,0),v=12,r2=.004)); 
    group(obs,(0,0,.02),(0,0,-10),1.16)
    snowfall(420,r=(.006,.028)); area((-4,-7,3),(0,0,0),3,420,'#FFE8D0'); area((4,5,4),(0,0,0),3,1300,'#8FD0FF'); area((-5,4,3),(0,0,0),3,1100,'#5F9CFF')
    cam(0,54,12,-.4,1.1); return dict(hero=obs)
if __name__=='__main__': main(sys.argv[1:] or list(SCENES))
