"""Blender background script. Extract SI geometry from the delivered revision 1125 FBX."""
import bpy
import json
from pathlib import Path

root = Path(__file__).resolve().parents[1]
bpy.ops.wm.read_factory_settings(use_empty=True)
bpy.ops.import_scene.fbx(filepath=str(root / 'SourceAssets/PlantRevision1125/Plant.fbx'))
names = ['V102' + c + '_Disc' for c in 'ABCDEF']
names += ['BV122_210_Disc', 'BV122_211_Shaft', 'BV122_PS415_Closed_mark', 'BV122_PS416_Open_mark']
items = {}
for name in names:
    obj = bpy.data.objects[name]
    vertices = [list(obj.matrix_world @ v.co) for v in obj.data.vertices]
    items[name] = dict(matrix=[list(row) for row in obj.matrix_world], vertices=vertices)
dest = root / 'Intermediate/ManualValveSource/geometry.json'
dest.parent.mkdir(exist_ok=True, parents=True)
dest.write_text(json.dumps(items), encoding='utf8')
