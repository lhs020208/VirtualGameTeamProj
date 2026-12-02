"""20k end-to-end comparison in an isolated copy of the original map. Invoke with -ExecutePythonScript."""
import bisect
import json
import os
import time
import traceback
from pathlib import Path
import unreal as u

root = Path(u.Paths.project_dir()).resolve()
assert root.name == "EditorHost" and root.parent.name == "SimulationModes1130"
out = root.parents[2] / "LocalArtifacts/Simplified20k"
label = os.environ.get("PLANT_BENCH_LABEL", "")
if label:
    assert label.isalnum()
    out = out / label
out.mkdir(parents=True, exist_ok=True)
level = u.get_editor_subsystem(u.LevelEditorSubsystem)
u.get_default_object(u.load_class(None, "/Script/UnrealEd.EditorPerformanceSettings")).set_editor_property("bThrottleCPUWhenNotForeground",False)
settings = root / "Saved/ProcessUI/ParticleCounts.json"
sequence = os.environ.get("PLANT_BENCH_ORDER", "Simplified,Formal,Formal,Simplified").split(",")
assert all(x in ["Formal","Simplified"] for x in sequence)
start = time.perf_counter()
runs = []
phase = "connect"

def select_run():
    global last, samples, phase
    name = sequence[len(runs)]
    ui.call_method("Select"+name+"Simulation")
    for field,value in zip(fields,[10000,10000,0,0,0,0]):
        field.set_text(u.Text(str(value)))
    ui.call_method("ApplyParticleSettings")
    assert list(actor.get_initial_particle_counts()) == [10000,10000,0,0,0,0]
    assert actor.get_editor_property("simulation_mode") == getattr(u.PlantSimulationMode,name.upper())
    last = -1
    samples = []
    phase = "measure"

def cross(target):
    index = bisect.bisect_left([row[0] for row in samples],target)
    assert 0 < index < len(samples)
    p,t = samples[index-1]
    q,v = samples[index]
    return t+(target-p)*(v-t)/(q-p)

def tick(delta):
    global actor, ui, fields, phase, last, end_time
    try:
        now = time.perf_counter()
        if phase=="quit":
            if level.is_in_play_in_editor() or now-end_time<2: return
            u.unregister_slate_post_tick_callback(handle)
            u.EditorPythonScripting.set_keep_python_script_alive(False)
            return
        if now-start>1200: raise RuntimeError("benchmark timeout")
        if phase=="connect":
            worlds=u.EditorLevelLibrary.get_pie_worlds(False)
            if not worlds: return
            w=worlds[0]
            actor=next(iter(u.GameplayStatics.get_all_actors_of_class(w,u.PowderPlantTest)),None)
            if not actor or not actor.get_simulation_snapshot().mixer_drive.supported: return
            sub=next((o for o in u.ObjectIterator(u.ProcessUIStateSubsystem) if o.get_outer()==w),None)
            if not sub:return
            ui=next((o for o in u.ObjectIterator() if o.get_outer()==sub and o.get_class().get_name()=="ProcessControlUI"),None)
            if not ui:return
            widget=sub.get_editor_property("status_widget")
            widget.call_method("Show2D")
            ui.call_method("ToggleParticleSettings")
            fields=sorted((o for o in u.ObjectIterator(u.EditableTextBox) if o.get_name() in ["ParticleCount"+str(i) for i in range(6)] and widget.get_path_name() in o.get_path_name()),key=lambda o:o.get_name())
            assert len(fields)==6
            u.SystemLibrary.execute_console_command(actor,"plant.PaceReference 1")
            u.SystemLibrary.execute_console_command(actor,"plant.SimplifiedDuty 0.65")
            assert u.SystemLibrary.get_console_variable_int_value("plant.PaceReference")==1
            select_run()
        elif phase=="measure":
            error=str(actor.get_editor_property("error"))
            if error:raise RuntimeError(error)
            snap=actor.get_simulation_snapshot()
            if not snap.mixer_drive.supported or snap.total_particle_count!=20000:return
            assert not snap.equipment_only and not actor.get_editor_property("demo_realtime")
            sim=snap.physical_seconds
            if sim<=last:return
            samples.append([sim,now])
            last=sim
            long_run = len(runs)+1==len(sequence) and sequence[-1]=="Simplified" and os.environ.get("PLANT_BENCH_EXTENDED")=="1"
            if sim<(3.2 if long_run else .8):return
            a,b=cross(.08),cross(.8)
            runs.append(dict(mode=sequence[len(runs)],wall_s=b-a,sim_s=.72,rate=.72/(b-a),start_wall=a,end_wall=b,device=snap.gpu_device,count=snap.total_particle_count,
                             first_half_rate=.32/(cross(.4)-a),second_half_rate=.4/(b-cross(.4))))
            name=runs[-1]["mode"]
            snapshot_path=out/f"level_{len(runs)}_{name}.csv"
            assert actor.export_snapshot_to_file(str(snapshot_path))
            runs[-1]["snapshot"]=snapshot_path.name
            if long_run:
                runs[-1]["settled_end_wall"]=cross(3.2)
                runs[-1]["settled_rate_0_8_to_3_2"] = 2.4/(cross(3.2)-b)
            (out/"engine_runs.json").write_text(json.dumps(runs,indent=2))
            if len(runs)<len(sequence):
                select_run()
            else:
                ui.call_method("ClearParticleDraft")
                ui.call_method("ApplyParticleSettings")
                phase="empty"
        elif phase=="empty":
            snap=actor.get_simulation_snapshot()
            if not snap.equipment_only or not snap.mixer_drive.supported:return
            assert "CPU equipment only" in snap.gpu_device and u.SystemLibrary.get_console_variable_float_value("t.MaxFPS")==60
            ui.call_method("SelectFormalSimulation");ui.call_method("ApplyParticleSettings")
            phase="formal_empty"
        elif phase=="formal_empty":
            snap=actor.get_simulation_snapshot()
            if not snap.equipment_only or not snap.mixer_drive.supported:return
            assert "CPU equipment only" in snap.gpu_device and u.SystemLibrary.get_console_variable_float_value("t.MaxFPS")==60
            (out/"engine_result.json").write_text(json.dumps(dict(passed=True,zero_both=True,runs=runs),indent=2))
            phase="quit";end_time=now;level.editor_request_end_play()
    except Exception:
        (out/"engine_result.json").write_text(json.dumps(dict(error=traceback.format_exc(),runs=runs),indent=2))
        phase="quit";end_time=time.perf_counter();level.editor_request_end_play()

u.EditorPythonScripting.set_keep_python_script_alive(True)
handle=u.register_slate_post_tick_callback(tick)
level.editor_request_begin_play()
