"""Rebuild revised mixer boundaries; preserve the active charge and pressure routes."""
from pathlib import Path
import json, shutil, subprocess, sys
import numpy as np

root=Path(__file__).resolve().parents[1]
assets=root/'SourceAssets/PlantRevision1125/Simulation'
staging=root/'Intermediate/PlantRevisionRebuild'
hybrid=staging/'Hybrid'
out=staging/'Runtime'
doc=root/'LocalArtifacts/Docs/PlantRevision1125'
def run(*args):subprocess.run([sys.executable,*map(str,args)],cwd=root,check=True)
import argparse
parser=argparse.ArgumentParser()
parser.add_argument('--moving-wh-inlets',action='store_true',help='Build the six WH inlet drives only')
parser.add_argument('--legacy-eight',action='store_true',help='Reproduce the original fixed WH inlet geometry')
parser.add_argument('--source',type=Path,help='Directory of physics meshes exported from the current plant')
args=parser.parse_args()
expected=json.loads((assets/'manifest.json').read_text(encoding='utf8')).get('source_sha256')
candidates=[args.source] if args.source else [root/'Intermediate/Plant1202/Physics',root/'Intermediate/Plant1125/Physics']
raw=next((d for d in candidates if (d/'manifest.json').is_file() and
          (not expected or json.loads((d/'manifest.json').read_text(encoding='utf8'))['sha256']==expected)),None)
if raw is None:parser.error('Provide the matching physics mesh export with --source')
if args.legacy_eight and args.moving_wh_inlets:parser.error('Choose one layout')
if not args.legacy_eight and not (root/'Intermediate/ManualValveSource/geometry.json').exists():
    parser.error('Export measured discs with Scripts/export_manual_valve_geometry.py in Blender first')
run('Scripts/build_plant_runtime.py','--source',raw,'--rotary-weigher-outlet','--receiver-discharge-air','--mixer-pivot',3,0,.9)
shutil.copyfile(assets/'test_charge.csv',raw/'test_charge.csv')
run('Scripts/build_plant_hybrid.py','--source',raw,'--output',hybrid,
    '--weighing-load-cell','--retain-mesh','MX-301_Collision_Vessel','--retain-mesh','MX-301_Collision_Rotor')
run('Scripts/build_plant_wall_index.py',hybrid,out)
manifest=json.loads((raw/'runtime_manifest.json').read_text(encoding='utf8'))
assert not any(n.startswith('ENV_') for n in manifest['selected_meshes'])
shutil.copyfile(raw/'runtime_manifest.json',doc/'runtime_source.json')
probes=[]
for rotor,name in enumerate(['MX-301_Collision_Vessel','MX-301_Collision_Rotor']):
    mesh=json.loads((raw/(name+'.json')).read_text(encoding='utf8'))
    triangles=np.asarray(mesh['vertices'])[np.asarray(mesh['triangles'])][::3]
    normal=np.cross(triangles[:,1]-triangles[:,0],triangles[:,2]-triangles[:,0])
    length=np.linalg.norm(normal,axis=1);good=length>1e-10
    triangles=triangles[good];normal=normal[good]/length[good,None]
    for sign in [-1,1]:
        p=triangles.mean(axis=1)+sign*.001*normal
        probes.extend(np.column_stack([p,np.full(len(p),rotor)]).tolist())
np.asarray(probes,dtype='<f4').tofile(out/'mixer_surface_probes.bin')
if not args.legacy_eight:
    run('Scripts/pack_manual_valves.py','--directory',out)
    if not args.moving_wh_inlets:run('Scripts/pack_manual_valves.py','--directory',out,'--receiver-inlet')
for f in out.iterdir():
    if f.is_file():
        pending=assets/(f.name+'.pending')
        shutil.copyfile(f,pending)
        pending.replace(assets/f.name)
print('REVISED_RUNTIME_READY',out,'mixer probes',len(probes))
