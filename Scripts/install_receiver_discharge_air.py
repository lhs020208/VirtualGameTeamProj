"""Install the RH201 air branch in the production map. Re-runs reuse the saved meshes."""
from pathlib import Path
import unreal as u

root=Path(u.Paths.convert_relative_path_to_full(u.Paths.project_dir()))
base='/Game/ProcessPlant_20261111_LowPoly'
dest=base+'/ReceiverDischargeAir'
level=base+'/L_ProcessPlant_LowPoly_1111'
tag='ReceiverDischargeAir'
es=u.get_editor_subsystem(u.EditorActorSubsystem)
ls=u.get_editor_subsystem(u.LevelEditorSubsystem)
assert not ls.is_in_play_in_editor() and ls.load_level(level)
actors={a.get_actor_label():a for a in es.get_all_level_actors()}
control=actors['Plant_DisplayControls']
names=['AirBranch','FilterRegulator','NC_Solenoid','NonReturn','DownwardAirRing','VacuumIsolation','IsolationPilot']
names=['RH201_DA_'+n for n in names]
old={n for n in names if n in actors}
if not old:
    # Import into a blank world so no FBX-generated camera, material or root is saved in the plant.
    u.EditorLoadingAndSavingUtils.new_blank_map(False)
    m=u.InterchangeManager.get_interchange_manager_scripted()
    opt=u.ImportAssetParameters();opt.is_automated=True
    opt.override_pipelines=[u.SoftObjectPath('/Interchange/Pipelines/DefaultSceneAssetsPipeline.DefaultSceneAssetsPipeline'),
                            u.SoftObjectPath('/Interchange/Pipelines/DefaultSceneLevelPipeline.DefaultSceneLevelPipeline')]
    assert m.import_scene(dest,m.create_source_data(str(root/'SourceAssets/PlantRevision1125/RH201_DischargeAir.fbx')),opt)
    imported={a.get_actor_label():a for a in es.get_all_level_actors()}
    transforms={};paths={};save=[]
    for n in names:
        a=imported[n];mesh=a.static_mesh_component.static_mesh
        transforms[n]=a.get_actor_transform();paths[n]=mesh.get_path_name()
        # Use the existing unlit materials; do not save the imported FBX materials.
        for i,slot in enumerate(mesh.get_editor_property('static_materials')):
            colour=str(slot.get_editor_property("material_slot_name")).lower()
            assert colour in ('grey','blue','black','bronze','white'),colour
            cut=colour=='grey' and n.endswith(('DownwardAirRing','VacuumIsolation'))
            mat=u.load_asset(base+'/Revision1125/Materials/MI_'+colour+('_Cut' if cut else '_Solid'))
            assert mat
            mesh.set_material(i,mat)
        save.append(mesh)
    assert u.EditorAssetLibrary.save_loaded_assets(save,False)
    assert ls.load_level(level)
    actors={a.get_actor_label():a for a in es.get_all_level_actors()}
    control=actors['Plant_DisplayControls']
    parts=list(control.parts)
    for n in names:
        mesh=u.load_asset(paths[n]);t=transforms[n]
        a=es.spawn_actor_from_object(mesh,t.translation,t.rotation.rotator())
        a.set_actor_transform(t,False,False);a.set_actor_label(n)
        a.set_folder_path('Process/Equipment/RH201_DischargeAir')
        a.set_editor_property('tags',[u.Name(tag)])
        parent=actors['AIR_V01_Vacuum_spool_ID54' if n.endswith(('VacuumIsolation','IsolationPilot')) else 'DP_110_Upper_spool']
        keep=u.AttachmentRule.KEEP_WORLD
        a.attach_to_actor(parent,'None',keep,keep,keep,False)
        assert a.get_attach_parent_actor()==parent
        c=a.static_mesh_component;c.set_collision_profile_name('NoCollision')
        c.set_editor_property('generate_overlap_events',False);c.set_cast_shadow(False)
        part=u.PlantVisualPart();part.actor=a;part.frame=False
        part.cutaway=n.endswith(('DownwardAirRing','VacuumIsolation'))
        if part.cutaway:
            centre,_=a.get_actor_bounds(False)
            expected=u.Vector(300,0,203) if n.endswith('Ring') else u.Vector(331.8,0,357)
            assert centre.distance(expected)<8,(n,centre)
            part.local_plane_origin=t.inverse_transform_location(u.Vector(centre.x,0,centre.z))
            part.local_plane_normal=t.rotation.unrotate_vector(u.Vector(0,1,0))*t.scale3d
        parts.append(part)
    control.set_editor_property('parts',parts)
    control.set_view_mode(control.view_mode)
    assert ls.save_current_level()
else:
    assert old==set(names) and all(actors[n].actor_has_tag(tag) for n in names),'Partial or conflicting installation'
assert {part.actor.get_actor_label() for part in control.parts if part.actor and part.actor.actor_has_tag(tag)}==set(names)
print('RH201_DISCHARGE_AIR_INSTALLED',len(names))
