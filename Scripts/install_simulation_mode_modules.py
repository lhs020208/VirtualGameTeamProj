"""Install the tested editor module and its matching DEM plugin as one build.

Run with the project's editor closed. The plugin filename must match the main
DLL's import table; retaining a numbered hot-reload manifest loads it twice.
"""
from pathlib import Path
import hashlib, json, shutil, subprocess

root = Path(__file__).resolve().parents[1]
stage = root/'Intermediate/SimulationModes1130/EditorHost'
results = root/'LocalArtifacts/SimulationModes1130'
backup = root/'LocalArtifacts/SimulationModesCrashFix1130'
digest = lambda p: hashlib.sha256(p.read_bytes()).hexdigest()

processes = subprocess.check_output([
    'powershell', '-NoProfile', '-Command',
    "Get-CimInstance Win32_Process | Where-Object { $_.Name -in @('UnrealEditor.exe','UnrealEditor-Cmd.exe') } | Select-Object -ExpandProperty CommandLine"
], encoding='utf-8', errors='replace')
assert str(root).lower().replace('\\','/') not in processes.lower().replace('\\','/'), 'Close this project editor before installation'
assert json.loads((results/'play_validation.json').read_text(encoding='utf-8'))['passed']
run = json.loads((results/'play_process.json').read_text())
assert run['exit_code']==0 and run['main_map_and_settings_unchanged']
for relative, sha in json.loads((results/'source_hashes.json').read_text()).items():
    assert digest(root/relative)==sha, 'Source changed since verification: '+relative
for path in (root/'Plugins/DEMPrototype/Source').rglob('*'):
    if path.is_file():
        assert digest(path)==digest(stage/path.relative_to(root)), 'Plugin source changed since build'

module = stage/'Binaries/Win64/UnrealEditor-VirtualGameTeamProj.dll'
assert digest(module)==run['module_sha256']
main_manifest = root/'Binaries/Win64/UnrealEditor.modules'
plugin_dir = Path('Plugins/DEMPrototype/Binaries/Win64')
plugin_manifest = root/plugin_dir/'UnrealEditor.modules'
main = json.loads(main_manifest.read_text(encoding='utf-8-sig'))
built_main = json.loads((stage/'Binaries/Win64/UnrealEditor.modules').read_text(encoding='utf-8-sig'))
plugin = json.loads((stage/plugin_dir/'UnrealEditor.modules').read_text(encoding='utf-8-sig'))
assert main['BuildId']==built_main['BuildId']==plugin['BuildId']
plugin_name = plugin['Modules']['DEMPrototype']
assert plugin_name=='UnrealEditor-DEMPrototype.dll', 'Unexpected dependency name; inspect import table before installing'

# Keep original files for recovery. Copy dependencies before publishing manifests.
backup.mkdir(parents=True,exist_ok=True)
for path in [main_manifest, plugin_manifest, root/plugin_dir/plugin_name, root/plugin_dir/'UnrealEditor-DEMPrototype.pdb']:
    target = backup/path.relative_to(root)
    target.parent.mkdir(parents=True,exist_ok=True)
    if path.exists() and not target.exists(): shutil.copy2(path,target)
name = 'SimulationModes1130_VirtualGameTeamProj_'+digest(module)[:10]+'.dll'
shutil.copy2(module,main_manifest.parent/name)
for filename in [plugin_name,'UnrealEditor-DEMPrototype.pdb']:
    source = stage/plugin_dir/filename
    shutil.copy2(source,root/plugin_dir/filename)
    assert digest(source)==digest(root/plugin_dir/filename)
main['Modules']['VirtualGameTeamProj']=name
for path, data in [(plugin_manifest,plugin),(main_manifest,main)]:
    temp = path.with_suffix('.modules.tmp')
    temp.write_text(json.dumps(data,indent=2),encoding='utf-8')
    temp.replace(path)
receipt = dict(main_module=name,main_sha256=digest(module),plugin_module=plugin_name,
               plugin_sha256=digest(root/plugin_dir/plugin_name),backup=str(backup))
(backup/'installation.json').write_text(json.dumps(receipt,indent=2))
print(json.dumps(receipt,indent=2))
