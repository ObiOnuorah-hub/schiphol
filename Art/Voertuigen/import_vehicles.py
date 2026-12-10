# Zet de grondvoertuigen (vehicles.js en vehicles_blender.py) in Unreal: /Game/Airports/Vehicles/SM_Veh_<naam>, neus naar +X.
# Starten: UnrealEditor-Cmd.exe Import_testing_obi.uproject -EnablePlugins=PythonScriptPlugin -nullrhi -ExecutePythonScript="<dit bestand>"
import os
import unreal

HERE = os.path.dirname(os.path.abspath(__file__))
FOLDER = '/Game/Airports/Vehicles'
tools = unreal.AssetToolsHelpers.get_asset_tools()
lib = unreal.EditorAssetLibrary
mel = unreal.MaterialEditingLibrary
paint = unreal.load_asset('/Game/Aircraft/Fleet/KLM/M_KLM_Paint')
COLORS = {
    'Wit': ((0.72, 0.73, 0.72), 0.45), 'Geel': ((0.85, 0.5, 0.02), 0.45), 'Blauw': ((0.02, 0.12, 0.42), 0.45), 'Zwart': ((0.02, 0.02, 0.022), 0.6), 'Grijs': ((0.22, 0.23, 0.24), 0.5),
    'Band': ((0.018, 0.018, 0.018), 0.9), 'Glas': ((0.008, 0.011, 0.016), 0.08), 'Oranje': ((1.0, 0.28, 0.01), 0.35), 'Oranjerood': ((0.9, 0.13, 0.02), 0.5), 'Rood': ((0.55, 0.02, 0.02), 0.4),
    'Groen': ((0.02, 0.28, 0.1), 0.45), 'Lamp': ((0.9, 0.9, 0.82), 0.2), 'Blauwlicht': ((0.02, 0.1, 0.9), 0.25), 'Bruin': ((0.16, 0.08, 0.03), 0.7), 'Aluminium': ((0.55, 0.57, 0.59), 0.35),
    'Lak': ((0.3, 0.31, 0.33), 0.3)}   # personenauto: het spel kiest per auto een kleur


def instance(name, color, rough):
    path = FOLDER + '/MI_Veh_' + name
    mi = unreal.load_asset(path) if lib.does_asset_exist(path) else tools.create_asset('MI_Veh_' + name, FOLDER, unreal.MaterialInstanceConstant, unreal.MaterialInstanceConstantFactoryNew())
    mel.set_material_instance_parent(mi, paint)
    mel.set_material_instance_vector_parameter_value(mi, 'Color', unreal.LinearColor(color[0], color[1], color[2], 1))
    mel.set_material_instance_scalar_parameter_value(mi, 'Roughness', rough)
    lib.save_loaded_asset(mi)
    return mi


mats = {k: instance(k, *v) for k, v in COLORS.items()}
for f in sorted(os.listdir(HERE)):
    if not f.endswith('.glb'):
        continue
    pipe = unreal.InterchangeGenericAssetsPipeline()
    pipe.mesh_pipeline.combine_static_meshes = True
    pipe.mesh_pipeline.import_skeletal_meshes = False
    pipe.mesh_pipeline.build_nanite = True
    pipe.mesh_pipeline.collision = False
    pipe.common_meshes_properties.recompute_normals = False
    pipe.common_meshes_properties.recompute_tangents = True
    pipe.material_pipeline.import_materials = False
    pipe.material_pipeline.texture_pipeline.import_textures = False
    pipe.animation_pipeline.import_animations = False
    stack = unreal.InterchangePipelineStackOverride()
    stack.add_pipeline(pipe)
    task = unreal.AssetImportTask()
    task.filename = os.path.join(HERE, f)
    task.destination_path = FOLDER
    task.destination_name = 'SM_Veh_' + f[:-4]
    task.automated = True
    task.replace_existing = True
    task.save = True
    task.options = stack
    tools.import_asset_tasks([task])
    mesh = unreal.load_asset(FOLDER + '/SM_Veh_' + f[:-4])
    for i, s in enumerate(mesh.static_materials):
        name = str(s.material_slot_name)
        if name in mats:
            mesh.set_material(i, mats[name])
        else:
            unreal.log_warning('VEH geen kleur %s in %s' % (name, f))
    lib.save_loaded_asset(mesh)
    b = mesh.get_bounding_box()
    unreal.log('VEH %s maat %.0f %.0f %.0f .. %.0f %.0f %.0f' % (f[:-4], b.min.x, b.min.y, b.min.z, b.max.x, b.max.y, b.max.z))
unreal.log('VEH done')
