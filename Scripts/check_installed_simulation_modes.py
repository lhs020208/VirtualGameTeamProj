"""Read-only installed-project startup/PIE check. Does not save assets or operator settings."""
from pathlib import Path
import ctypes, hashlib, json, time, traceback
import unreal as u

root=Path(u.Paths.project_dir()).resolve()
assert root==Path('D:/GitHub/VirtualGameTeamProj')
out=root/'LocalArtifacts/SimulationModesCrashFix1130'
out.mkdir(parents=True,exist_ok=True)
settings=root/'Saved/ProcessUI/ParticleCounts.json'
original=settings.read_bytes()
levels=u.get_editor_subsystem(u.LevelEditorSubsystem)
assert not levels.is_in_play_in_editor()
started=time.monotonic()
phase=0
report={}
handle=None

def plugin_modules():
    k=ctypes.WinDLL('kernel32',use_last_error=True)
    ps=ctypes.WinDLL('psapi',use_last_error=True)
    k.GetCurrentProcess.restype=ctypes.c_void_p
    k.GetModuleFileNameW.argtypes=[ctypes.c_void_p,ctypes.c_wchar_p,ctypes.c_ulong]
    ps.EnumProcessModulesEx.argtypes=[ctypes.c_void_p,ctypes.POINTER(ctypes.c_void_p),ctypes.c_ulong,ctypes.POINTER(ctypes.c_ulong),ctypes.c_ulong]
    modules=(ctypes.c_void_p*2048)();needed=ctypes.c_ulong()
    assert ps.EnumProcessModulesEx(k.GetCurrentProcess(),modules,ctypes.sizeof(modules),ctypes.byref(needed),3)
    assert needed.value<=ctypes.sizeof(modules)
    paths=[]
    for module in modules[:needed.value//ctypes.sizeof(ctypes.c_void_p)]:
        name=ctypes.create_unicode_buffer(32768)
        k.GetModuleFileNameW(module,name,len(name))
        if 'demprototype' in name.value.lower(): paths.append(name.value)
    return paths

def finish(error=None):
    global phase,mark
    if error: report['failure']=error
    report['passed']=error is None
    report['settings_unchanged']=settings.read_bytes()==original
    report['wall_seconds']=time.monotonic()-started
    (out/'installed_validation.json').write_text(json.dumps(report,indent=2,ensure_ascii=False),encoding='utf-8')
    levels.editor_request_end_play()
    mark=time.monotonic();phase=2

def tick(dt):
    global phase,mark,test,start_s,frames
    try:
        now=time.monotonic()
        if phase==2:
            if levels.is_in_play_in_editor() or now-mark<2: return
            u.unregister_slate_post_tick_callback(handle)
            u.EditorPythonScripting.set_keep_python_script_alive(False)
            u.SystemLibrary.quit_editor()
            return
        if now-started>90: raise RuntimeError('Timeout waiting for installed level')
        if phase==0:
            worlds=u.EditorLevelLibrary.get_pie_worlds(False)
            if not worlds:return
            world=worlds[0]
            test=next(iter(u.GameplayStatics.get_all_actors_of_class(world,u.PowderPlantTest)),None)
            if not test or not test.get_simulation_snapshot().mixer_drive.supported:return
            assert not str(test.get_editor_property('error'))
            sub=next((o for o in u.ObjectIterator(u.ProcessUIStateSubsystem) if o.get_outer()==world),None)
            if not sub:return
            ui=next((o for o in u.ObjectIterator() if o.get_outer()==sub and o.get_class().get_name()=='ProcessControlUI'),None)
            if not ui:return
            widget=sub.get_editor_property('status_widget')
            widget.call_method('Show2D');ui.call_method('ToggleParticleSettings')
            names={o.get_name() for o in u.ObjectIterator(u.Button) if widget.get_path_name() in o.get_path_name()}
            assert {'ParticleModeFormal','ParticleModeSimplified','ParticleApply'}<=names
            paths=plugin_modules()
            expected=root/'Plugins/DEMPrototype/Binaries/Win64/UnrealEditor-DEMPrototype.dll'
            assert len(paths)==1 and Path(paths[0])==expected, paths
            assert u.load_class(None,'/Script/DEMPrototype.DEMEmitter')
            report.update(plugin_modules=paths,plugin_sha256=hashlib.sha256(expected.read_bytes()).hexdigest(),selector_present=True)
            snap=test.get_simulation_snapshot()
            report['particle_count']=snap.total_particle_count
            if snap.total_particle_count==0:
                assert snap.equipment_only and 'CPU equipment only' in snap.gpu_device
                assert u.SystemLibrary.get_console_variable_float_value('t.MaxFPS')==60
                report['zero_particle_max_fps']=60
            mark,start_s,frames=now,snap.physical_seconds,0;phase=1
        elif phase==1:
            frames+=1
            if now-mark<3:return
            assert not str(test.get_editor_property('error'))
            report['physical_seconds_advanced']=test.get_simulation_snapshot().physical_seconds-start_s
            assert report['physical_seconds_advanced']>0
            finish()
    except Exception:finish(traceback.format_exc())

u.EditorPythonScripting.set_keep_python_script_alive(True)
handle=u.register_slate_post_tick_callback(tick)
levels.editor_request_begin_play()
