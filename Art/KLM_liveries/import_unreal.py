# Zet de OrangePride in het Unreal-project: /Game/Aircraft/Fleet/KLM/<toestel>
# Starten: UnrealEditor-Cmd.exe Import_testing_obi.uproject -EnablePlugins=PythonScriptPlugin -nullrhi -ExecutePythonScript="<dit bestand>"
import os
import unreal

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = '/Game/Aircraft/Fleet/KLM'
tools = unreal.AssetToolsHelpers.get_asset_tools()
lib = unreal.EditorAssetLibrary
mel = unreal.MaterialEditingLibrary

# toestel: (origineel model, map met texturen, {onderdeel: textuur})
NORMAL = {'SKIN_LEFT': 'skin_left', 'SKIN_RIGHT': 'skin_right', 'FIN_LEFT': 'fin_left', 'FIN_RIGHT': 'fin_right', 'ENGINE_LEFT': 'engine_left', 'ENGINE_RIGHT': 'engine_right'}
PLANES = {
    'b77w_orange': ('SM_KLM_B77W_OrangePride', '/Game/Aircraft/Fleet/SM_KLM_B77W_HQ', '../KLM_777_OrangePride/textures', {'SKIN_LEFT': 'op_left', 'SKIN_RIGHT': 'op_right'}),
}


def bring_in(file, folder, name, options=None):
    task = unreal.AssetImportTask()
    task.filename = file
    task.destination_path = folder
    task.destination_name = name
    task.automated = True
    task.replace_existing = True
    task.save = True
    if options:
        task.options = options
    tools.import_asset_tasks([task])
    return [str(p) for p in task.get_editor_property('imported_object_paths')]


# eenvoudige lak: textuur x kleur, glans
paint_path = ROOT + '/M_KLM_Paint'
paint = unreal.load_asset(paint_path) if lib.does_asset_exist(paint_path) else None
if not paint:
    paint = tools.create_asset('M_KLM_Paint', ROOT, unreal.Material, unreal.MaterialFactoryNew())
    paint.set_editor_property('used_with_nanite', True)
    tex = mel.create_material_expression(paint, unreal.MaterialExpressionTextureSampleParameter2D, -600, 0)
    tex.set_editor_property('parameter_name', 'Map')
    tex.set_editor_property('texture', unreal.load_asset('/Engine/EngineResources/WhiteSquareTexture'))
    col = mel.create_material_expression(paint, unreal.MaterialExpressionVectorParameter, -600, 250)
    col.set_editor_property('parameter_name', 'Color')
    col.set_editor_property('default_value', unreal.LinearColor(1, 1, 1, 1))
    mul = mel.create_material_expression(paint, unreal.MaterialExpressionMultiply, -300, 100)
    mel.connect_material_expressions(tex, 'RGB', mul, 'A')
    mel.connect_material_expressions(col, '', mul, 'B')
    mel.connect_material_property(mul, '', unreal.MaterialProperty.MP_BASE_COLOR)
    rough = mel.create_material_expression(paint, unreal.MaterialExpressionScalarParameter, -300, 400)
    rough.set_editor_property('parameter_name', 'Roughness')
    rough.set_editor_property('default_value', 0.3)
    mel.connect_material_property(rough, '', unreal.MaterialProperty.MP_ROUGHNESS)
    mel.recompile_material(paint)
    lib.save_loaded_asset(paint)


def instance(folder, name, texture=None, color=None, rough=0.3):
    path = folder + '/' + name
    mi = unreal.load_asset(path) if lib.does_asset_exist(path) else tools.create_asset(name, folder, unreal.MaterialInstanceConstant, unreal.MaterialInstanceConstantFactoryNew())
    mel.set_material_instance_parent(mi, paint)
    if texture:
        mel.set_material_instance_texture_parameter_value(mi, 'Map', texture)
    if color:
        mel.set_material_instance_vector_parameter_value(mi, 'Color', unreal.LinearColor(color[0], color[1], color[2], 1))
    mel.set_material_instance_scalar_parameter_value(mi, 'Roughness', rough)
    lib.save_loaded_asset(mi)
    return mi


white = instance(ROOT, 'MI_KLM_Wit', None, (0.82, 0.84, 0.86))
tyre = instance(ROOT, 'MI_KLM_Band', None, (0.02, 0.02, 0.022), 0.85)
only = os.environ.get('KLM_ONLY')
for key, (mesh_name, original, tex_dir, parts) in PLANES.items():
    if only and key not in only.split(','):
        continue
    folder = ROOT + '/' + key
    mats = {'PAINT_WHITE': white}
    for part, file in parts.items():
        src = os.path.join(HERE, tex_dir, file + '.png')
        name = 'T_' + key + '_' + file
        bring_in(src, folder, name)
        t = unreal.load_asset(folder + '/' + name)
        t.set_editor_property('never_stream', True)   # altijd scherp, ook op de GMI-schermen
        lib.save_loaded_asset(t)
        mats[part] = instance(folder, 'MI_' + key + '_' + part.lower(), t, None, 0.28 if 'SKIN' in part else 0.32)
    # het model zelf (Interchange), zonder eigen materialen en texturen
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
    path = folder + '/' + mesh_name
    made = bring_in(os.path.join(HERE, key + '.glb'), folder, mesh_name, stack)
    found = [a for a in lib.list_assets(folder, True) if isinstance(unreal.load_asset(a), unreal.StaticMesh)]
    unreal.log('KLM %s gemaakt %s gevonden %s' % (key, made, found))
    if not found:
        continue
    mesh = unreal.load_asset(found[0])
    if found[0].split('.')[0] != path:
        lib.rename_asset(found[0].split('.')[0], path)
        mesh = unreal.load_asset(path)
    source = unreal.load_asset(original)
    slots = []
    for i, s in enumerate(mesh.static_materials):
        name = str(s.material_slot_name)
        if name in mats:
            mesh.set_material(i, mats[name])
        elif name.startswith('S') and name[1:3].isdigit():
            mi = source.static_materials[int(name[1:3])].material_interface
            mesh.set_material(i, mi)
        else:
            slots.append(name)
    n = mesh.get_editor_property('nanite_settings')
    n.set_editor_property('enabled', True)
    n.set_editor_property('fallback_target', unreal.NaniteFallbackTarget.PERCENT_TRIANGLES)
    n.set_editor_property('fallback_percent_triangles', 1.0)
    unreal.get_editor_subsystem(unreal.StaticMeshEditorSubsystem).set_nanite_settings(mesh, n, True)
    lib.save_loaded_asset(mesh)
    b = mesh.get_bounding_box()
    unreal.log('KLM %s maat %.0f %.0f %.0f .. %.0f %.0f %.0f tris %d slots %d onbekend %s' % (key, b.min.x, b.min.y, b.min.z, b.max.x, b.max.y, b.max.z, mesh.get_num_triangles(0), len(mesh.static_materials), slots))
unreal.log('KLM done')
