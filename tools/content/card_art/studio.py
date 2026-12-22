"""Renders the card art: every scene is a set in front of one camera; the frame at the subject is 8 wide, 2 high, centred on (0,0,0)."""
from lib import *
import bmesh, glob, os, numpy as np, mathutils
from mathutils import Matrix, Euler
PACK={os.path.basename(f)[:-4]:f for f in glob.glob('cc0/*.glb')}   # public domain (CC0): no credit asked
PROPS={}; MADE={}   # our own (models.py)
_reset=reset
def reset(*a,**k): MADE.clear(); _reset(*a,**k)
def prop(f): PROPS[f.__name__.replace('_','-')]=f; return f
REPO=os.path.abspath(os.path.join(os.path.dirname(__file__),'../../..'))
def new(name,data=None):
    o=bpy.data.objects.new(name,data); bpy.context.collection.objects.link(o); return o
def load(short,size,at=(0,0,0),rot=(0,0,0),axis=2,sub=0,anchor='center',mats=None,bevel=0,pose=None):
    """A model as one object, `size` along `axis` (0 x, 1 y, 2 z, None the longest), turned, standing at `at`."""
    import models
    if short in PROPS: return own(short,size,at,rot,axis,anchor,mats)
    before=set(bpy.data.objects); bpy.ops.import_scene.gltf(filepath=PACK[short])
    objs=[o for o in bpy.data.objects if o not in before]; 
    if pose: pose(objs)
    bpy.context.view_layer.update(); dg=bpy.context.evaluated_depsgraph_get()
    bm=bmesh.new(); ms=[]
    for o in objs:
        if o.type!='MESH' or o.hide_render or o.name.startswith('Icosphere'): continue
        me=bpy.data.meshes.new_from_object(o.evaluated_get(dg),depsgraph=dg); me.transform(o.matrix_world)
        base=len(ms); ms+= [m for m in me.materials] or [None]
        for p in me.polygons: p.material_index+=base
        bm.from_mesh(me)
    if not sub==0: bmesh.ops.remove_doubles(bm,verts=bm.verts,dist=1e-4*max(1e-3,max(v.co.length for v in bm.verts)))
    me=bpy.data.meshes.new(short); bm.to_mesh(me); bm.free()
    for m in ms: me.materials.append(m)
    for o in objs: bpy.data.objects.remove(o,do_unlink=True)
    co=np.array([v.co[:] for v in me.vertices]); lo,hi=co.min(0),co.max(0); ext=hi-lo; k=size/(max(ext) if axis is None else ext[axis])
    c=(lo+hi)/2
    if anchor=='base': c[2]=lo[2]
    me.transform(Matrix.Scale(k,4)@Matrix.Translation(-Vector(c))); o=new(short,me)
    for p in me.polygons: p.use_smooth=bool(sub)
    if sub>0: s=o.modifiers.new('s','SUBSURF'); s.levels=s.render_levels=sub
    if bevel: b=o.modifiers.new('b','BEVEL'); b.width=bevel; b.segments=3; b.limit_method='ANGLE'; b.harden_normals=False
    o.location=at; o.rotation_euler=[math.radians(a) for a in rot]
    if mats: mats(o)
    return o
def own(short,size,at,rot,axis,anchor,mats):
    """One of models.py's, built once a scene, then copied."""
    if short not in MADE:
        before=set(bpy.data.objects); PROPS[short](); bpy.context.view_layer.update(); dg=bpy.context.evaluated_depsgraph_get(); ob=[o for o in bpy.data.objects if o not in before]; ms=[]
        for o in ob:
            if o.type in('MESH','CURVE'):
                me=bpy.data.meshes.new_from_object(o.evaluated_get(dg),depsgraph=dg); me.transform(o.matrix_world); ms.append(new('part',me))
        for o in ob: bpy.data.objects.remove(o,do_unlink=True)
        with bpy.context.temp_override(active_object=ms[0],object=ms[0],selected_objects=ms,selected_editable_objects=ms): bpy.ops.object.join()
        MADE[short]=ms[0].data; bpy.data.objects.remove(ms[0])
    me=MADE[short].copy(); co=np.empty(len(me.vertices)*3); me.vertices.foreach_get('co',co); co=co.reshape(-1,3); lo,hi=co.min(0),co.max(0); ext=hi-lo; k=size/(max(ext) if axis is None else ext[axis]); c=(lo+hi)/2
    if anchor=='base': c[2]=lo[2]
    me.transform(Matrix.Scale(k,4)@Matrix.Translation(-Vector(c))); o=new(short,me)
    for i,m in enumerate(me.materials): me.materials[i]=m.copy()
    o.location=at; o.rotation_euler=[math.radians(a) for a in rot]
    if mats: mats(o)
    return o
def tune(o,**k):
    """Change inputs of every material of `o`: Roughness=.2, Coat_Weight=1 ..."""
    for s in o.material_slots:
        if s.material and s.material.node_tree:
            for n in s.material.node_tree.nodes:
                if n.type=='BSDF_PRINCIPLED':
                    for a,v in k.items():
                        i=n.inputs[a.replace('_',' ')]
                        for l in list(i.links): s.material.node_tree.links.remove(l)
                        i.default_value=v if not isinstance(v,str) else (*rgb(v),1)
    return o
def paint(o,m):
    o.data.materials.clear(); o.data.materials.append(m)
    for p in o.data.polygons: p.material_index=0
    return o
def nodes(m): return m.node_tree.nodes, m.node_tree.links, m.node_tree.nodes['Principled BSDF']
def bump(m,scale=8,strength=.3,detail=6,kind='noise',dist=.05,stretch=(1,1,1),coord='Object'):
    n,l,b=nodes(m); tc=n.new('ShaderNodeTexCoord'); mp=n.new('ShaderNodeMapping'); mp.inputs['Scale'].default_value=stretch
    t=n.new({'noise':'ShaderNodeTexNoise','voronoi':'ShaderNodeTexVoronoi','wave':'ShaderNodeTexWave'}[kind]); t.inputs['Scale'].default_value=scale
    if kind=='noise': t.inputs['Detail'].default_value=detail
    bp=n.new('ShaderNodeBump'); bp.inputs['Strength'].default_value=strength; bp.inputs['Distance'].default_value=dist
    l.new(tc.outputs[coord],mp.inputs[0]); l.new(mp.outputs[0],t.inputs['Vector']); l.new(t.outputs[0],bp.inputs['Height']); l.new(bp.outputs[0],b.inputs['Normal']); return m
def mottle(m,a,b,scale=4,lo=.4,hi=.6,kind='noise',stretch=(1,1,1),coord='Object',sock='Base Color',detail=6):
    n,l,p=nodes(m); tc=n.new('ShaderNodeTexCoord'); mp=n.new('ShaderNodeMapping'); mp.inputs['Scale'].default_value=stretch
    t=n.new({'noise':'ShaderNodeTexNoise','voronoi':'ShaderNodeTexVoronoi','wave':'ShaderNodeTexWave'}[kind]); t.inputs['Scale'].default_value=scale
    if kind=='noise': t.inputs['Detail'].default_value=detail
    r=n.new('ShaderNodeValToRGB'); r.color_ramp.elements[0].position=lo; r.color_ramp.elements[1].position=hi
    r.color_ramp.elements[0].color=(*rgb(a),1); r.color_ramp.elements[1].color=(*rgb(b),1)
    l.new(tc.outputs[coord],mp.inputs[0]); l.new(mp.outputs[0],t.inputs['Vector']); l.new(t.outputs[0],r.inputs[0]); l.new(r.outputs[0],p.inputs[sock]); return m
def glow(color,strength):
    m=bpy.data.materials.new('glow'); m.use_nodes=True; b=m.node_tree.nodes['Principled BSDF']; b.inputs['Base Color'].default_value=(0,0,0,1)
    b.inputs['Emission Color'].default_value=(*rgb(color),1); b.inputs['Emission Strength'].default_value=strength; return m
def glass(color='#ffffff',rough=0,ior=1.45): return mat('glass',color,rough,Transmission_Weight=1.0,IOR=ior)
def backdrop(stops,y=14,z=0,h=14,w=60,strength=1,angle=0,cx=.5):
    """A painted sky far behind: colours bottom to top [(pos,color)], unlit."""
    me=bpy.data.meshes.new('bd'); me.from_pydata([(-w/2,y,z-h/2),(w/2,y,z-h/2),(w/2,y,z+h/2),(-w/2,y,z+h/2)],[],[(0,1,2,3)]); o=new('bd',me)
    m=bpy.data.materials.new('bd'); m.use_nodes=True; n=m.node_tree.nodes; l=m.node_tree.links; n.clear()
    out=n.new('ShaderNodeOutputMaterial'); e=n.new('ShaderNodeEmission'); e.inputs[1].default_value=strength; tc=n.new('ShaderNodeTexCoord'); sx=n.new('ShaderNodeSeparateXYZ'); r=n.new('ShaderNodeValToRGB')
    l.new(tc.outputs['Generated'],sx.inputs[0]); l.new(sx.outputs[2],r.inputs[0]); l.new(r.outputs[0],e.inputs[0]); l.new(e.outputs[0],out.inputs[0])
    el=r.color_ramp.elements
    while len(el)<len(stops): el.new(.5)
    for x,(p,c) in zip(el,sorted(stops)): pass
    for i,(p,c) in enumerate(sorted(stops)): el[i].position=p; el[i].color=(*rgb(c),1)
    o.data.materials.append(m); o.visible_shadow=False; o.visible_diffuse=False; return o
def halo(at,r,color,strength=1,power=2.0):
    """A soft disc of light facing the camera (sun, glow in mist)."""
    bpy.ops.mesh.primitive_plane_add(size=2*r,location=at,rotation=(math.pi/2,0,0)); o=bpy.context.object
    m=bpy.data.materials.new('halo'); m.use_nodes=True; n=m.node_tree.nodes; l=m.node_tree.links; n.clear()
    out=n.new('ShaderNodeOutputMaterial'); e=n.new('ShaderNodeEmission'); e.inputs[0].default_value=(*rgb(color),1); tr=n.new('ShaderNodeBsdfTransparent'); ad=n.new('ShaderNodeAddShader')
    tc=n.new('ShaderNodeTexCoord'); g=n.new('ShaderNodeTexGradient'); g.gradient_type='SPHERICAL'; mp=n.new('ShaderNodeMapping'); p=n.new('ShaderNodeMath'); p.operation='POWER'; p.inputs[1].default_value=power; mu=n.new('ShaderNodeMath'); mu.operation='MULTIPLY'; mu.inputs[1].default_value=strength
    mp.inputs['Scale'].default_value=(1/r,1/r,1/r)
    l.new(tc.outputs['Object'],mp.inputs[0]); l.new(mp.outputs[0],g.inputs[0]); l.new(g.outputs[1],p.inputs[0]); l.new(p.outputs[0],mu.inputs[0]); l.new(mu.outputs[0],e.inputs[1]); l.new(e.outputs[0],ad.inputs[0]); l.new(tr.outputs[0],ad.inputs[1]); l.new(ad.outputs[0],out.inputs[0])
    o.data.materials.append(m); o.visible_shadow=False; o.visible_diffuse=False; o.visible_glossy=False; return o
def ball(at,r,m,seg=32):
    bpy.ops.mesh.primitive_uv_sphere_add(segments=seg,ring_count=seg//2,radius=r,location=at); o=bpy.context.object; smooth(o,0); o.data.materials.append(m); return o
def cyl(at,r,h,m,rot=(0,0,0),bev=0,v=48,r2=None):
    bpy.ops.mesh.primitive_cone_add(vertices=v,radius1=r,radius2=r if r2 is None else r2,depth=h,location=at,rotation=[math.radians(a) for a in rot]); o=bpy.context.object; o.data.materials.append(m)
    if bev: b=o.modifiers.new('b','BEVEL'); b.width=bev; b.segments=4; b.limit_method='ANGLE'
    bpy.ops.object.shade_auto_smooth(angle=.7) if hasattr(bpy.ops.object,'shade_auto_smooth') else None; return o
def box(at,dim,m,rot=(0,0,0),bev=.02):
    bpy.ops.mesh.primitive_cube_add(size=1,location=at,rotation=[math.radians(a) for a in rot]); o=bpy.context.object; o.scale=dim; bpy.ops.object.transform_apply(location=False,rotation=False,scale=True); o.data.materials.append(m)
    if bev: b=o.modifiers.new('b','BEVEL'); b.width=bev; b.segments=4
    for p in o.data.polygons: p.use_smooth=True
    if bev: o.modifiers.new('w','WEIGHTED_NORMAL')
    return o
def tube(pts,r,m,cyc=False,res=12,radii=None):
    cu=bpy.data.curves.new('t','CURVE'); cu.dimensions='3D'; cu.bevel_depth=r; cu.bevel_resolution=6; cu.resolution_u=res; s=cu.splines.new('NURBS'); s.points.add(len(pts)-1)
    for i,p in enumerate(pts): s.points[i].co=(*p,1); s.points[i].radius=radii[i] if radii else 1
    s.use_endpoint_u=not cyc; s.use_cyclic_u=cyc; s.order_u=min(4,len(pts)); cu.use_fill_caps=True; o=new('t',cu); cu.materials.append(m); return o
def text(t,at,size,m,rot=(90,0,0),ext=.05,bev=.01,font=None):
    c=bpy.data.curves.new('x','FONT'); c.body=t; c.size=size; c.extrude=ext; c.bevel_depth=bev; c.align_x='CENTER'; c.align_y='CENTER'
    if font: c.font=bpy.data.fonts.load(font)
    o=new('x',c); o.location=at; o.rotation_euler=[math.radians(a) for a in rot]; c.materials.append(m); return o
def water(z,m=None,size=80,scale=1.5,strength=.35,color='#04222E',y=20,stretch=(1,1.6,1),rough=.04):
    bpy.ops.mesh.primitive_plane_add(size=size,location=(0,y,z)); o=bpy.context.object
    m=m or bump(mat('water',color,rough,Specular_IOR_Level=.8),scale,strength,4,dist=.25,stretch=stretch); o.data.materials.append(m); return o
def ground(z,m,size=80,y=20,rough=0,cuts=120,scale=.4):
    bpy.ops.mesh.primitive_grid_add(x_subdivisions=cuts,y_subdivisions=cuts,size=size,location=(0,y,z)); o=bpy.context.object; o.data.materials.append(m)
    if rough:
        for v in o.data.vertices: v.co.z+=rough*mathutils.noise.fractal(Vector((v.co.x*scale,v.co.y*scale,3.1)),1,2,4)
    for p in o.data.polygons: p.use_smooth=True
    return o
def fur(o,length,count,m=None,children=20,root=.02,rough=.03,dens=None):
    bpy.context.view_layer.objects.active=o; ps=o.modifiers.new('fur','PARTICLE_SYSTEM').particle_system; s=ps.settings; s.type='HAIR'; s.count=count; s.hair_length=length; s.child_type='INTERPOLATED'; s.rendered_child_count=children; s.child_length=1
    s.roughness_1=rough; s.roughness_2=rough; s.roughness_endpoint=rough; s.clump_factor=.3; s.root_radius=root; s.tip_radius=0; s.radius_scale=.1; s.render_step=3; s.use_modifier_stack=True
    s.tangent_factor=0; return s
def cam(h=.25,lens=54,dist=12,focus=0,f=1.0,look=(0,0,0),x=0):
    return camera((x,-dist,h),look,lens,(0,focus,0),f)
def rig(key='#FFE2C0',rim='#4FA8FF',kp=900,rp=1400,fill='#5060A0',fp=150,kat=(-5,-7,6),rat=(5,5,4)):
    area(kat,(0,0,0),3,kp,key); area(rat,(0,0,0),3,rp,rim); area((0,-9,-2),(0,0,0),6,fp,fill)
OUT=os.environ.get('CARD_OUT','out'); os.makedirs(OUT,exist_ok=True)
def shoot(id,hero=(),back_only=False,solid=()):
    """draft: one quick picture. final: the back without its hero, then the hero alone, cut out where something stands before it.
    solid: glass the hero is inside of; what shows through it stays in the hero's picture, so it keeps its bends and shine."""
    q=os.environ.get('Q','draft'); s=bpy.context.scene; w,h,n={'draft':(640,160,24),'final':(1024,256,56)}[q]; s.render.resolution_x=w; s.render.resolution_y=h; s.cycles.samples=n
    s.render.image_settings.file_format='PNG'; s.render.image_settings.color_depth='8'
    if q=='draft': render(f'{OUT}/{id}_all.png'); return
    if solid: render(f'{OUT}/{id}_all.png')
    for o in hero: o.visible_camera=False
    render(f'{OUT}/{id}_back.png')
    if back_only or not hero: return
    H=set(hero)
    for o in list(bpy.data.objects):
        if o in H: o.visible_camera=True
        elif o.type in('MESH','CURVE','FONT'): o.is_holdout=True
    s.render.film_transparent=True; s.cycles.film_transparent_glass=True; s.render.image_settings.color_mode='RGBA'
    for o in solid: o.data.materials.clear(); o.data.materials.append(mat('plain','#808080'))
    render(f'{OUT}/{id}_hero.png')
    if solid:
        from PIL import Image
        a=Image.open(f'{OUT}/{id}_hero.png').getchannel('A'); im=Image.open(f'{OUT}/{id}_all.png').convert('RGB'); im.putalpha(a); im.save(f'{OUT}/{id}_hero.png')
def env(name,strength=1.0,turn=0,tint='#FFFFFF'):
    """What shiny things reflect: a CC0 studio picture. The camera and soft light still see the plain world colour."""
    w=bpy.context.scene.world; w.use_nodes=True; n=w.node_tree.nodes; l=w.node_tree.links; bg=n.get('Background'); out=[k for k in n if k.type=='OUTPUT_WORLD'][0]
    tc=n.new('ShaderNodeTexCoord'); mp=n.new('ShaderNodeMapping'); mp.inputs['Rotation'].default_value=(0,0,math.radians(turn)); t=n.new('ShaderNodeTexEnvironment'); t.image=bpy.data.images.load(os.path.abspath(f'env/{name}.exr'),check_existing=True)
    mx=n.new('ShaderNodeMix'); mx.data_type='RGBA'; mx.blend_type='MULTIPLY'; mx.inputs[0].default_value=1; mx.inputs[7].default_value=(*rgb(tint),1); b2=n.new('ShaderNodeBackground'); b2.inputs[1].default_value=strength
    lp=n.new('ShaderNodeLightPath'); ms=n.new('ShaderNodeMixShader'); l.new(tc.outputs['Generated'],mp.inputs[0]); l.new(mp.outputs[0],t.inputs[0]); l.new(t.outputs[0],mx.inputs[6]); l.new(mx.outputs[2],b2.inputs[0]); l.new(lp.outputs['Is Glossy Ray'],ms.inputs[0]); l.new(bg.outputs[0],ms.inputs[1]); l.new(b2.outputs[0],ms.inputs[2]); l.new(ms.outputs[0],out.inputs[0])
SCENES={}
def scene(f): SCENES[f.__name__]=f; return f
def main(argv):
    for id in argv:
        random.seed(5); reset()
        try: r=SCENES[id]() or {}; shoot(id,**r)
        except Exception as e: import traceback; traceback.print_exc(); print('FAIL',id,e)
def bones(action=None,frame=0,**rot):
    """For load(pose=): an action's frame, then extra turns (degrees, bone-local) and lengths ({'Neck':((0,0,0),2)})."""
    def f(objs):
        arm=[o for o in objs if o.type=='ARMATURE'][0]
        for t in (arm.animation_data.nla_tracks if arm.animation_data else []): t.mute=True
        if arm.animation_data: arm.animation_data.action=None
        if action:
            a=[a for a in bpy.data.actions if a.name.split('.')[0]==action or a.name.startswith(action)][-1]; arm.animation_data.action=a
            if hasattr(arm.animation_data,'action_slot') and a.slots: arm.animation_data.action_slot=a.slots[0]
            lo,hi=a.frame_range; bpy.context.scene.frame_set(int(lo+(hi-lo)*frame)); bpy.context.view_layer.update()
            keep={b.name:b.matrix_basis.copy() for b in arm.pose.bones}; arm.animation_data.action=None
            for b in arm.pose.bones: b.matrix_basis=keep[b.name]
        for n,v in rot.items():
            b=arm.pose.bones[n]; b.rotation_mode='XYZ' if b.rotation_mode!='XYZ' else 'XYZ'; e,k=(v if isinstance(v[0],tuple) else (v,1))
            b.matrix_basis=b.matrix_basis@Euler([math.radians(x) for x in e]).to_matrix().to_4x4()@Matrix.Scale(k,4,(0,1,0))
        bpy.context.view_layer.update()
    return f
def blob(parts,voxel=.04,smoothing=12):
    """One organic body from ellipsoids (x,y,z, rx,ry,rz[, turn x,y,z degrees]) melted together."""
    global _S
    if '_S' not in globals(): q=bmesh.new(); bmesh.ops.create_uvsphere(q,u_segments=24,v_segments=12,radius=1); _S=([v.co.copy() for v in q.verts],[[v.index for v in f.verts] for f in q.faces]); q.free()
    vs=[];fs=[]
    for p in parts:
        t=Matrix.Translation(p[:3])@Euler([math.radians(a) for a in (p[6:9] if len(p)>6 else (0,0,0))]).to_matrix().to_4x4()@Matrix.Diagonal((*p[3:6],1)); k=len(vs); vs+=[t@v for v in _S[0]]; fs+=[[a+k for a in f] for f in _S[1]]
    me=bpy.data.meshes.new('blob'); me.from_pydata(vs,[],fs); o=new('blob',me)
    r=o.modifiers.new('r','REMESH'); r.mode='VOXEL'; r.voxel_size=voxel; r.use_smooth_shade=True; s=o.modifiers.new('s','SMOOTH'); s.factor=.6; s.iterations=smoothing
    dg=bpy.context.evaluated_depsgraph_get(); m2=bpy.data.meshes.new_from_object(o.evaluated_get(dg)); bpy.data.objects.remove(o); o=new('blob',m2)
    for p in m2.polygons: p.use_smooth=True
    return o
def tint(o,f,rough=.6,**k):
    """A material whose colour is f(x,y,z) -> hex or rgb at each point (fur takes it from the skin below)."""
    me=o.data; a=me.color_attributes.new('tint','BYTE_COLOR','CORNER'); me.color_attributes.active_color=a; me.color_attributes.render_color_index=0
    cs=[(lambda c:(*(rgb(c) if isinstance(c,str) else c),1))(f(*v.co)) for v in me.vertices]
    for l in me.loops: a.data[l.index].color=cs[l.vertex_index]
    m=mat('tint','#ffffff',rough,**k); n,l,b=nodes(m); q=n.new('ShaderNodeVertexColor'); q.layer_name='tint'; l.new(q.outputs[0],b.inputs['Base Color']); return paint(o,m)
def mixc(a,b,t): t=max(0,min(1,t)); a,b=[rgb(x) if isinstance(x,str) else x for x in (a,b)]; return tuple(p+(q-p)*t for p,q in zip(a,b))
def lengths(o,f):
    """Fur length factor f(x,y,z) 0..1 over the body."""
    g=o.vertex_groups.new(name='len')
    for v in o.data.vertices: g.add([v.index],max(0,min(1,f(*v.co))),'REPLACE')
    return lambda ps: None
def furry(o,length,count,lenf=None,**k):
    if lenf: lengths(o,lenf)
    fur(o,length,count,**k); p=o.particle_systems[0]
    if lenf: p.vertex_group_length='len'; p.vertex_group_density='len'
    return o
def eye(at,r,color,look=(0,-1,0),dark='#050505',slit=False,shine=0):
    e=ball(at,r,mat('eye',color,.05,Coat_Weight=1.0,**({'Emission_Color':color,'Emission_Strength':shine} if shine else {}))); d=Vector(look).normalized(); p=ball(Vector(at)+d*r*.55,r*.62,mat('pup',dark,.02,Coat_Weight=1.0)); p.scale=(.45,1,1) if slit else (1,1,1); return [e,p]
def group(objs,at=(0,0,0),rot=(0,0,0),scale=1):
    e=new('g'); 
    for o in objs:
        if o.parent is None: o.parent=e
    e.location=at; e.rotation_euler=[math.radians(a) for a in rot]; e.scale=(scale,)*3; return e
def snowfall(n,m=None,x=4.5,y=(-6,8),z=1.3,r=(.006,.02)):
    m=m or mat('flake','#ffffff',.5,Emission_Color='#ffffff',Emission_Strength=.6)
    return [ball((random.uniform(-x,x),random.uniform(*y),random.uniform(-z,z)),random.uniform(*r),m,8) for _ in range(n)]
