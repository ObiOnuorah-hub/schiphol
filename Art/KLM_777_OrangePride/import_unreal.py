# Zet de KLM 777 "OrangePride" uit SketchUp in het Unreal-project: /Game/Aircraft/Fleet/OrangePride
# Starten: UnrealEditor-Cmd.exe Import_testing_obi.uproject -EnablePlugins=PythonScriptPlugin -nullrhi -ExecutePythonScript="<dit bestand>"
import os
import unreal

HERE = os.path.dirname(os.path.abspath(__file__))
DEST = '/Game/Aircraft/Fleet/OrangePride'
tools = unreal.AssetToolsHelpers.get_asset_tools()
lib = unreal.EditorAssetLibrary
mel = unreal.MaterialEditingLibrary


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


# 1. texturen
textures = {}
for f in ['op_left', 'op_right', 'fin_left', 'fin_right', 'engine_left', 'engine_right', 'fan', 'wing']:
    bring_in(os.path.join(HERE, 'textures', f + '.png'), DEST + '/Textures', 'T_OP_' + f)
    textures[f] = unreal.load_asset(DEST + '/Textures/T_OP_' + f)

# 2. een eenvoudige lak: textuur x kleur, glans en metaal
mat_path = DEST + '/M_OrangePride'
mat = unreal.load_asset(mat_path) if lib.does_asset_exist(mat_path) else None
if not mat:
    mat = tools.create_asset('M_OrangePride', DEST, unreal.Material, unreal.MaterialFactoryNew())
    mat.set_editor_property('used_with_nanite', True)
    tex = mel.create_material_expression(mat, unreal.MaterialExpressionTextureSampleParameter2D, -600, 0)
    tex.set_editor_property('parameter_name', 'Map')
    tex.set_editor_property('texture', unreal.load_asset('/Engine/EngineResources/WhiteSquareTexture'))
    col = mel.create_material_expression(mat, unreal.MaterialExpressionVectorParameter, -600, 250)
    col.set_editor_property('parameter_name', 'Color')
    col.set_editor_property('default_value', unreal.LinearColor(1, 1, 1, 1))
    mul = mel.create_material_expression(mat, unreal.MaterialExpressionMultiply, -300, 100)
    mel.connect_material_expressions(tex, 'RGB', mul, 'A')
    mel.connect_material_expressions(col, '', mul, 'B')
    mel.connect_material_property(mul, '', unreal.MaterialProperty.MP_BASE_COLOR)
    for name, value, y, prop in [('Roughness', 0.3, 400, unreal.MaterialProperty.MP_ROUGHNESS), ('Metallic', 0.0, 500, unreal.MaterialProperty.MP_METALLIC)]:
        e = mel.create_material_expression(mat, unreal.MaterialExpressionScalarParameter, -300, y)
        e.set_editor_property('parameter_name', name)
        e.set_editor_property('default_value', value)
        mel.connect_material_property(e, '', prop)
    mel.recompile_material(mat)
    lib.save_loaded_asset(mat)


def lin(c):
    v = [(x / 255.0) for x in c]
    v = [x / 12.92 if x <= 0.04045 else ((x + 0.055) / 1.055) ** 2.4 for x in v]
    return unreal.LinearColor(v[0], v[1], v[2], 1.0)


# SketchUp-materiaal: (textuur, kleur, ruwheid, metaal)
LOOK = {
    'OP_Romp_Links': ('op_left', None, 0.28, 0), 'OP_Romp_Rechts': ('op_right', None, 0.28, 0), 'OP_Kiel_Links': ('fin_left', None, 0.3, 0),
    'OP_Kiel_Rechts': ('fin_right', None, 0.3, 0), 'OP_Motor_Links': ('engine_left', None, 0.3, 0), 'OP_Motor_Rechts': ('engine_right', None, 0.3, 0),
    'OP_Fan': ('fan', None, 0.35, 0.4), 'OP_Vleugel_Boven': ('wing', None, 0.4, 0), 'OP_Vleugel': (None, (176, 181, 186), 0.4, 0),
    'OP_Metaal': (None, (206, 209, 212), 0.28, 0.75), 'OP_Buik': (None, (205, 209, 212), 0.32, 0), 'OP_Pyloon': (None, (196, 200, 203), 0.35, 0),
    'OP_Inlaat': (None, (150, 154, 158), 0.5, 0.2), 'OP_Donker': (None, (28, 30, 33), 0.7, 0), 'OP_Uitlaat': (None, (120, 112, 104), 0.45, 0.8),
    'OP_Spinner': (None, (52, 55, 60), 0.4, 0.1), 'OP_Band': (None, (24, 25, 27), 0.85, 0), 'OP_Velg': (None, (170, 174, 178), 0.4, 0.5),
    'OP_Poot': (None, (188, 192, 196), 0.4, 0.1), 'OP_Chroom': (None, (220, 222, 224), 0.15, 1.0), 'OP_Wit': (None, (240, 242, 244), 0.3, 0),
    'OP_Glas': (None, (14, 18, 24), 0.08, 0), 'OP_Lamp': (None, (255, 250, 235), 0.3, 0), 'OP_Rood': (None, (200, 20, 24), 0.3, 0), 'OP_Groen': (None, (20, 150, 70), 0.3, 0),
}
instances = {}
for name, (tex, color, rough, metal) in LOOK.items():
    path = DEST + '/Materials/MI_' + name
    mi = unreal.load_asset(path) if lib.does_asset_exist(path) else tools.create_asset('MI_' + name, DEST + '/Materials', unreal.MaterialInstanceConstant, unreal.MaterialInstanceConstantFactoryNew())
    mel.set_material_instance_parent(mi, mat)
    if tex:
        mel.set_material_instance_texture_parameter_value(mi, 'Map', textures[tex])
    if color:
        mel.set_material_instance_vector_parameter_value(mi, 'Color', lin(color))
    mel.set_material_instance_scalar_parameter_value(mi, 'Roughness', rough)
    mel.set_material_instance_scalar_parameter_value(mi, 'Metallic', metal)
    lib.save_loaded_asset(mi)
    instances[name] = mi

# 3. het model
ui = unreal.FbxImportUI()
ui.import_mesh = True
ui.import_as_skeletal = False
ui.import_materials = False
ui.import_textures = False
ui.import_animations = False
ui.mesh_type_to_import = unreal.FBXImportType.FBXIT_STATIC_MESH
d = ui.static_mesh_import_data
d.combine_meshes = True
d.generate_lightmap_u_vs = False
d.auto_generate_collision = False
d.build_nanite = True
d.convert_scene = True
d.convert_scene_unit = True
d.import_uniform_scale = 100.0   # SketchUp schrijft meters
d.normal_import_method = unreal.FBXNormalImportMethod.FBXNIM_IMPORT_NORMALS
made = bring_in(os.path.join(HERE, 'KLM_777_OrangePride.fbx'), DEST, 'SM_KLM_B77W_OrangePride', ui)
unreal.log('OP gemaakt: %s' % made)
for a in lib.list_assets(DEST, True):
    unreal.log('OP asset %s' % a)
mesh = unreal.load_asset(DEST + '/SM_KLM_B77W_OrangePride')
if mesh:
    for i, s in enumerate(mesh.static_materials):
        slot = str(s.material_slot_name)
        key = next((k for k in sorted(instances, key=len, reverse=True) if slot == k or slot.startswith(k)), None)
        if key:
            mesh.set_material(i, instances[key])
        unreal.log('OP slot %d %s -> %s' % (i, slot, key))
    nan = mesh.get_editor_property('nanite_settings')
    nan.set_editor_property('enabled', True)
    nan.set_editor_property('fallback_target', unreal.NaniteFallbackTarget.PERCENT_TRIANGLES)
    nan.set_editor_property('fallback_percent_triangles', 1.0)
    sub = unreal.get_editor_subsystem(unreal.StaticMeshEditorSubsystem)
    sub.set_nanite_settings(mesh, nan, True)
    lib.save_loaded_asset(mesh)
    b = mesh.get_bounding_box()
    unreal.log('OP maat %.0f %.0f %.0f .. %.0f %.0f %.0f tris %d' % (b.min.x, b.min.y, b.min.z, b.max.x, b.max.y, b.max.z, mesh.get_num_triangles(0)))
unreal.log('OP done')
