"""Install the receiver air branch, or update the two pieces moved onto the RH cone."""
from pathlib import Path
import unreal as u

root=Path(u.Paths.convert_relative_path_to_full(u.Paths.project_dir()))
base='/Game/ProcessPlant_20261111_LowPoly'
dest=base+'/ReceiverDischargeAir'
level=base+'/L_ProcessPlant_LowPoly_1111'
tag='ReceiverDischargeAir'
cone='RH201_130_Conical_reducer'
names=['RH201_DA_'+n for n in ('AirBranch','FilterRegulator','NC_Solenoid','NonReturn','DownwardAirRing','VacuumIsolation','IsolationPilot')]
hose,ring=names[3:5]
es=u.get_editor_subsystem(u.EditorActorSubsystem)
ls=u.get_editor_subsystem(u.LevelEditorSubsystem)
def level_actors():
    return {a.get_actor_label():a for a in es.get_all_level_actors()}
def verify(actors):
    parts=[p for p in actors['Plant_DisplayControls'].parts if p.actor and p.actor.actor_has_tag(tag)]
    assert len(parts)==len(names) and {p.actor.get_actor_label() for p in parts}==set(names)
    assert all(actors[n].get_attach_parent_actor()==actors[cone] for n in (hose,ring))
    center,extent=actors[ring].get_actor_bounds(False)
    assert center.distance(u.Vector(300,0,237))<.5 and center.z-extent.z>229.9,(center,extent)
    print('RH201_DISCHARGE_AIR_INSTALLED cone ring centre/extents cm',center,extent)
def install():
    assert not ls.is_in_play_in_editor() and ls.load_level(level)
    actors=level_actors()
    existing=set(names).intersection(actors)
    assert not existing or (existing==set(names) and all(actors[n].actor_has_tag(tag) for n in names))
    if existing and actors[ring].get_attach_parent_actor()==actors[cone]:
        verify(actors)
        return
    selected=[hose,ring] if existing else names
    # Upgrade existing mesh objects in place so their references and material overrides survive.
    output='/Temp/ReceiverAirConeImport' if existing else dest
    u.EditorLoadingAndSavingUtils.new_blank_map(False)
    m=u.InterchangeManager.get_interchange_manager_scripted()
    opt=u.ImportAssetParameters();opt.is_automated=True
    opt.override_pipelines=[u.SoftObjectPath('/Interchange/Pipelines/DefaultSceneAssetsPipeline.DefaultSceneAssetsPipeline'),
                            u.SoftObjectPath('/Interchange/Pipelines/DefaultSceneLevelPipeline.DefaultSceneLevelPipeline')]
    assert m.import_scene(output,m.create_source_data(str(root/'SourceAssets/PlantRevision1125/RH201_DischargeAir.fbx')),opt)
    imported=level_actors()
    transforms={};save=[]
    for n in selected:
        a=imported[n];mesh=a.static_mesh_component.static_mesh
        transforms[n]=a.get_actor_transform()
        for i,slot in enumerate(mesh.get_editor_property('static_materials')):
            colour=str(slot.get_editor_property('material_slot_name')).lower()
            assert colour in ('grey','blue','black','bronze','white'),colour
            cut=colour=='grey' and n.endswith(('DownwardAirRing','VacuumIsolation'))
            mat=u.load_asset(base+'/Revision1125/Materials/MI_'+colour+('_Cut' if cut else '_Solid'))
            assert mat
            mesh.set_material(i,mat)
        if existing:
            saved=u.load_asset(dest+'/'+n)
            assert saved and u.get_editor_subsystem(u.StaticMeshEditorSubsystem).set_lod_from_static_mesh(saved,0,mesh,0,True)==0
            mesh=saved
        save.append(mesh)
    assert u.EditorAssetLibrary.save_loaded_assets(save,False)
    assert ls.load_level(level)
    actors=level_actors()
    control=actors['Plant_DisplayControls']
    parts=list(control.parts)
    for n in selected:
        t=transforms[n]
        if existing:
            a=actors[n];part=next(p for p in parts if p.actor==a)
        else:
            a=es.spawn_actor_from_object(u.load_asset(dest+'/'+n),t.translation,t.rotation.rotator())
            a.set_actor_label(n);a.set_folder_path('Process/Equipment/RH201_DischargeAir')
            a.set_editor_property('tags',[u.Name(tag)])
            part=u.PlantVisualPart();part.actor=a;part.frame=False
            part.cutaway=n.endswith(('DownwardAirRing','VacuumIsolation'))
            parts.append(part)
        keep=u.AttachmentRule.KEEP_WORLD
        mount=cone if n in (hose,ring) else ('AIR_V01_Vacuum_spool_ID54' if n.endswith(('VacuumIsolation','IsolationPilot')) else 'DP_110_Upper_spool')
        a.attach_to_actor(actors[mount],'None',keep,keep,keep,False)
        a.set_actor_transform(t,False,False)
        c=a.static_mesh_component;c.set_collision_profile_name('NoCollision')
        c.set_editor_property('generate_overlap_events',False);c.set_cast_shadow(False)
        if part.cutaway:
            centre,_=a.get_actor_bounds(False)
            part.local_plane_origin=t.inverse_transform_location(u.Vector(centre.x,0,centre.z))
            part.local_plane_normal=t.rotation.unrotate_vector(u.Vector(0,1,0))*t.scale3d
    control.set_editor_property('parts',parts);control.set_view_mode(control.view_mode)
    verify(level_actors())
    assert ls.save_current_level()
install()
