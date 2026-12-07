"""Generate the RH201 reversible-operation retrofit as an additive FBX, in Blender metres."""
import math
from pathlib import Path
import bpy
from mathutils import Vector

out=Path(__file__).resolve().parents[1]/'SourceAssets/PlantRevision1125/RH201_DischargeAir.fbx'
# A fresh scene keeps this generator independent of the user's open source model.
bpy.ops.wm.read_factory_settings(use_empty=True)
materials={n:bpy.data.materials.new(n) for n in ('grey','blue','black','bronze','white')}
groups={}
def part(group,colour):
    obj=bpy.context.object
    obj.data.materials.append(materials[colour])
    groups.setdefault(group,[]).append(obj)
    return obj
def tube(group,a,b,r,colour='grey',sides=16):
    a,b=Vector(a),Vector(b)
    bpy.ops.mesh.primitive_cylinder_add(vertices=sides,radius=r,depth=(b-a).length,location=(a+b)/2)
    obj=part(group,colour)
    obj.rotation_euler=(b-a).to_track_quat('Z','Y').to_euler()
def box(group,centre,size,colour):
    bpy.ops.mesh.primitive_cube_add(size=1,location=centre)
    part(group,colour).dimensions=size
def torus(group,centre,major,minor):
    bpy.ops.mesh.primitive_torus_add(location=centre,major_segments=48,minor_segments=10,major_radius=major,minor_radius=minor)
    part(group,'grey')

# The AIR101 riser has a straight vertical run at (4.60, .60). Take the
# motive-air branch there, upstream of the existing vacuum generator.
g='RH201_DA_AirBranch'
tube(g,(4.60,.60,2.11),(4.60,.60,2.18),.014)
for a,b in [((4.60,.60,2.145),(4.60,.31,2.145)),((4.60,.31,2.145),(3.49,.31,2.145))]:
    tube(g,a,b,.009,'blue')
g='RH201_DA_FilterRegulator'
box(g,(3.45,.31,2.145),(.09,.066,.064),'grey')
tube(g,(3.45,.31,2.172),(3.45,.31,2.22),.024,'black')
tube(g,(3.45,.31,2.065),(3.45,.31,2.119),.021)
tube(g,(3.45,.33,2.145),(3.45,.365,2.145),.027,'black')
tube(g,(3.45,.364,2.145),(3.45,.367,2.145),.023,'white')
tube(g,(3.45,.369,2.145),(3.461,.369,2.157),.0018,'black')
g='RH201_DA_NC_Solenoid'
tube(g,(3.41,.31,2.145),(3.34,.31,2.145),.015,'bronze')
box(g,(3.366,.31,2.174),(.043,.039,.046),'black')
g='RH201_DA_NonReturn'
tube(g,(3.34,.31,2.145),(3.285,.31,2.145),.018,'bronze',6)
tube(g,(3.285,.31,2.145),(3.245,.31,2.145),.009,'blue')
# Rise outside the valve actuator and enter the receiver cone above the disc sweep.
tube(g,(3.245,.31,2.145),(3.245,.31,2.370),.009,'blue')
tube(g,(3.245,.31,2.370),(3.141,.179,2.370),.009,'blue')
tube(g,(3.141,.179,2.370),(3.117,.149,2.370),.016,'bronze',6)
# Annular exterior manifold. The flush jets never obstruct the product bore.
g='RH201_DA_DownwardAirRing'
torus(g,(3,0,2.370),.190,.012)
for j in range(12):
    angle=j*math.tau/12
    def at(r,z):return (3+r*math.cos(angle),r*math.sin(angle),z)
    tube(g,at(.191,2.374),at(.172,2.360),.004,'bronze')
# Normally closed pilot-operated shutoff installed in the existing ID54 clean
# suction spool. The operator bonnet and end collars are outside the air bore.
g='RH201_DA_VacuumIsolation'
for x in (3.285,3.351):
    tube(g,(x-.005,0,3.537),(x+.005,0,3.537),.042)
tube(g,(3.292,0,3.537),(3.345,0,3.537),.036)
tube(g,(3.318,0,3.561),(3.318,0,3.611),.015,'bronze')
box(g,(3.318,0,3.633),(.077,.062,.049),'black')
box(g,(3.318,0,3.666),(.041,.04,.019),'blue')
# Pilot hose from the VG air service to the vacuum isolation actuator.
g='RH201_DA_IsolationPilot'
for a,b in [((3.56,.03,3.292),(3.56,.115,3.292)),((3.56,.115,3.292),(3.32,.115,3.292)),((3.32,.115,3.292),(3.32,.115,3.633)),((3.32,.115,3.633),(3.32,.031,3.633))]:
    tube(g,a,b,.0035,'blue',10)

for name,objects in groups.items():
    bpy.ops.object.select_all(action='DESELECT')
    for obj in objects:obj.select_set(True)
    bpy.context.view_layer.objects.active=objects[0]
    bpy.ops.object.join()
    obj=bpy.context.object
    bpy.ops.object.transform_apply(location=False,rotation=True,scale=True)
    bpy.ops.object.origin_set(type='ORIGIN_GEOMETRY',center='BOUNDS')
    obj.name=obj.data.name=name
bpy.ops.export_scene.fbx(filepath=str(out),axis_forward='-Y',axis_up='Z',bake_anim=False,add_leaf_bones=False)
