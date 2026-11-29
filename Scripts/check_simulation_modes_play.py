"""Run only in a disposable EditorHost: operator mode, zero-count and persistence regression."""
import unreal as u
import json, time, traceback
from pathlib import Path

root = Path(u.Paths.project_dir()).resolve()
assert root.name == 'EditorHost' and root.parent.name == 'SimulationModes1130', 'Use the isolated test project'
out = root.parents[2]/'LocalArtifacts/SimulationModes1130'
out.mkdir(parents=True, exist_ok=True)
settings = root/'Saved/ProcessUI/ParticleCounts.json'
levels = u.get_editor_subsystem(u.LevelEditorSubsystem)
assert not levels.is_in_play_in_editor()
# This affects only the disposable process; never save editor preferences.
u.get_default_object(u.load_class(None, '/Script/UnrealEd.EditorPerformanceSettings')).set_editor_property('bThrottleCPUWhenNotForeground', False)
started = time.monotonic()
phase = 0
report = {}
handle = None

def finish(error=None):
    if error: report['failure'] = error
    report['passed'] = error is None
    report['wall_seconds'] = time.monotonic()-started
    out.joinpath('play_validation.json').write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding='utf-8')
    u.unregister_slate_post_tick_callback(handle)
    levels.editor_request_end_play()
    u.EditorPythonScripting.set_keep_python_script_alive(False)
    u.SystemLibrary.quit_editor()

def connect():
    global test, ui, service, widget, fields
    worlds = u.EditorLevelLibrary.get_pie_worlds(False)
    if not worlds: return False
    world = worlds[0]
    test = next(iter(u.GameplayStatics.get_all_actors_of_class(world, u.PowderPlantTest)), None)
    if not test or not test.get_simulation_snapshot().mixer_drive.supported: return False
    sub = next((o for o in u.ObjectIterator(u.ProcessUIStateSubsystem) if o.get_outer()==world), None)
    if not sub: return False
    ui = next((o for o in u.ObjectIterator() if o.get_outer()==sub and o.get_class().get_name()=='ProcessControlUI'), None)
    if not ui: return False
    service = next(o for o in u.ObjectIterator(u.ProcessControlService) if o.get_outer()==sub)
    widget = sub.get_editor_property('status_widget')
    widget.call_method('Show2D')
    ui.call_method('ToggleParticleSettings')
    fields = sorted([o for o in u.ObjectIterator(u.EditableTextBox) if o.get_name() in ['ParticleCount'+str(i) for i in range(6)] and widget.get_path_name() in o.get_path_name()], key=lambda o:o.get_name())
    assert len(fields)==6
    return True

def apply(counts):
    for field, value in zip(fields, counts): field.set_text(u.Text(str(value)))
    ui.call_method('ApplyParticleSettings')

def mode(): return test.get_editor_property('simulation_mode')
def text(name):
    return str(next(o for o in u.ObjectIterator(u.TextBlock) if o.get_name()==name and widget.get_path_name() in o.get_path_name()).get_text())
def recipe(): return [service.get_applied_recipe().export_text(), service.get_editor_property('recipe_revision')]
def ready():
    assert not str(test.get_editor_property('error')), str(test.get_editor_property('error'))
    return test.get_simulation_snapshot().mixer_drive.supported
def empty():
    snap = test.get_simulation_snapshot()
    assert snap.equipment_only and snap.total_particle_count==0
    assert 'CPU equipment only' in snap.gpu_device, snap.gpu_device
    assert u.SystemLibrary.get_console_variable_float_value('t.MaxFPS')==60
    assert not test.get_editor_property('demo_realtime')
    return snap

def tick(dt):
    global phase, saved_recipe, epoch, mark, start_s, frames, saved, before_dt, before_iterations
    try:
        now = time.monotonic()
        if now-started>150: raise RuntimeError('Timeout phase '+str(phase))
        if phase==0:
            if not connect(): return
            empty()
            assert mode()==u.PlantSimulationMode.FORMAL, 'version 1 migration'
            report['legacy_settings_restore_formal'] = True
            saved_recipe = recipe()
            before_dt = test.get_editor_property('fixed_dt')
            before_iterations = test.get_editor_property('contact_iterations')
            epoch = test.get_simulation_snapshot().epoch
            ui.call_method('SelectSimplifiedSimulation')
            assert mode()==u.PlantSimulationMode.FORMAL and test.get_simulation_snapshot().epoch==epoch
            assert '간이' in text('ParticleModeStatus') and '아직 실행할 수 없습니다' in text('ParticleModeDescription')
            apply([0]*6); phase=1
        elif phase==1:
            if not ready(): return
            snap=empty();assert mode()==u.PlantSimulationMode.SIMPLIFIED
            saved=json.loads(settings.read_text(encoding='utf-8-sig'))
            assert saved['version']==2 and saved['simulation_mode']=='simplified'
            assert recipe()==saved_recipe
            mark, start_s, frames=now+2,None,0
            phase=2
        elif phase==2:
            if now<mark: return
            if start_s is None:
                mark,start_s=now,empty().physical_seconds
                return
            frames+=1
            if now-mark<5: return
            snap=empty();rate=(snap.physical_seconds-start_s)/(now-mark)
            assert .90<rate<1.10, rate
            report['simplified_zero'] = dict(device=snap.gpu_device,max_fps=60,sim_seconds_per_second=rate,editor_tick_fps=frames/(now-mark))
            epoch=snap.epoch
            apply([2,3,1,0,0,0])
            assert test.get_simulation_snapshot().epoch==epoch and mode()==u.PlantSimulationMode.SIMPLIFIED
            assert json.loads(settings.read_text(encoding='utf-8-sig'))==saved
            assert '준비 중' in text('ParticleSettingsMessage')
            test.set_particle_simulation_settings([1,0,0,0,0,0],u.PlantSimulationMode.SIMPLIFIED)
            assert test.get_simulation_snapshot().epoch==epoch
            report['unsupported_positive_rejected_without_reset_or_save']=True
            ui.call_method('SelectFormalSimulation');apply([-1,0,0,0,0,0])
            assert test.get_simulation_snapshot().epoch==epoch
            apply([2,3,1,0,0,0]);phase=3
        elif phase==3:
            if not ready(): return
            snap=test.get_simulation_snapshot()
            if snap.physical_seconds<=0: return
            assert mode()==u.PlantSimulationMode.FORMAL and not snap.equipment_only and snap.total_particle_count==6
            assert test.get_editor_property('compute_backend')==u.PlantComputeBackend.OPEN_CL
            assert 'CPU equipment only' not in snap.gpu_device
            assert test.get_editor_property('fixed_dt')==before_dt and test.get_editor_property('contact_iterations')==before_iterations
            assert u.SystemLibrary.get_console_variable_float_value('t.MaxFPS')==30
            assert recipe()==saved_recipe
            report['formal_positive']=dict(count=6,device=snap.gpu_device,dt=before_dt,iterations=before_iterations)
            apply([0]*6);phase=4
        elif phase==4:
            if not ready(): return
            snap=empty();assert mode()==u.PlantSimulationMode.FORMAL
            assert json.loads(settings.read_text(encoding='utf-8-sig'))['simulation_mode']=='formal'
            mark,start_s,frames=now+2,None,0;phase=5
        elif phase==5:
            if now<mark: return
            if start_s is None:
                mark,start_s=now,empty().physical_seconds
                return
            frames+=1
            if now-mark<5: return
            snap=empty();rate=(snap.physical_seconds-start_s)/(now-mark)
            assert .90<rate<1.10, rate
            report['formal_zero']=dict(device=snap.gpu_device,max_fps=60,sim_seconds_per_second=rate,editor_tick_fps=frames/(now-mark))
            ui.call_method('SelectSimplifiedSimulation');apply([0]*6)
            levels.editor_request_end_play();mark=now;phase=6
        elif phase==6:
            if levels.is_in_play_in_editor() or now-mark<1: return
            levels.editor_request_begin_play();phase=7
        elif phase==7:
            if not connect(): return
            empty();assert mode()==u.PlantSimulationMode.SIMPLIFIED
            assert '간이' in text('ParticleModeStatus')
            report['simplified_zero_restored_next_play']=True
            ui.call_method('SelectFormalSimulation')
            ui.call_method('ToggleParticleSettings');ui.call_method('ToggleParticleSettings')
            assert text('ParticleModeStatus').startswith('선택: 간이'), 'unapplied draft leaked'
            report['unapplied_choice_does_not_change_execution']=True
            u.SystemLibrary.execute_console_command(test, 'Shot SHOWUI filename='+str(out/'particle_modes.png')+' -nosuffix')
            mark=now;phase=8
        elif phase==8:
            if now-mark<1: return
            finish()
    except Exception: finish(traceback.format_exc())

u.EditorPythonScripting.set_keep_python_script_alive(True)
handle=u.register_slate_post_tick_callback(tick)
levels.editor_request_begin_play()
