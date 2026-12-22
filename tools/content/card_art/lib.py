import bpy, math, random, sys, time
from mathutils import Vector
def reset(w=1024,h=256,samples=48,look='AgX - Punchy',transparent=False):
    bpy.ops.wm.read_factory_settings(use_empty=True)
    s=bpy.context.scene; s.render.engine='CYCLES'; c=s.cycles; c.device='CPU'; c.samples=samples; c.use_denoising=True
    c.max_bounces=8; s.render.resolution_x=w; s.render.resolution_y=h; s.render.film_transparent=transparent
    s.view_settings.view_transform='Khronos PBR Neutral'
    try: pass
    except Exception as e: print(e)
    s.world=bpy.data.worlds.new('w'); return s
def mat(name,color,rough=.4,metal=0,**k):
    m=bpy.data.materials.new(name); m.use_nodes=True; b=m.node_tree.nodes['Principled BSDF']
    b.inputs['Base Color'].default_value=(*rgb(color),1); b.inputs['Roughness'].default_value=rough; b.inputs['Metallic'].default_value=metal
    for a,v in k.items(): b.inputs[a.replace('_',' ')].default_value=v if not isinstance(v,str) else (*rgb(v),1)
    return m
def rgb(h):
    if not isinstance(h,str): return h[:3]
    h=h.lstrip('#'); return tuple((lambda c:c/12.92 if c<=.04045 else ((c+.055)/1.055)**2.4)(int(h[i:i+2],16)/255) for i in (0,2,4))
def area(loc,to,size,power,color='#ffffff'):
    l=bpy.data.lights.new('a','AREA'); l.size=size; l.energy=power; l.color=rgb(color); o=bpy.data.objects.new('a',l)
    bpy.context.collection.objects.link(o); o.location=loc; o.rotation_euler=(Vector(to)-Vector(loc)).to_track_quat('-Z','Y').to_euler(); return o
def world(color,strength=1):
    w=bpy.context.scene.world; w.use_nodes=True; n=w.node_tree.nodes; bg=n.get('Background') or n.new('ShaderNodeBackground')
    bg.inputs[0].default_value=(*rgb(color),1); bg.inputs[1].default_value=strength
def camera(loc,to,lens=50,focus=None,f=2.8):
    c=bpy.data.cameras.new('c'); c.lens=lens; o=bpy.data.objects.new('c',c); bpy.context.collection.objects.link(o); o.location=loc
    o.rotation_euler=(Vector(to)-Vector(loc)).to_track_quat('-Z','Y').to_euler(); bpy.context.scene.camera=o
    if focus is not None: c.dof.use_dof=True; c.dof.focus_distance=(Vector(focus)-Vector(loc)).length; c.dof.aperture_fstop=f
    return o
def smooth(o,sub=2):
    for p in o.data.polygons: p.use_smooth=True
    if sub: m=o.modifiers.new('s','SUBSURF'); m.levels=m.render_levels=sub
    return o
def render(path):
    t=time.time(); bpy.context.scene.render.filepath=path; bpy.ops.render.render(write_still=True); print('RENDER',path,round(time.time()-t,1))
