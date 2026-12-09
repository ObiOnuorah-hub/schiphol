# Zet de duif (pigeon.js) in Unreal: /Game/Airports/Pigeon/SM_Pigeon_<deel> met materiaal M_Pigeon (kleur per hoekpunt).
# Starten: UnrealEditor-Cmd.exe Import_testing_obi.uproject -EnablePlugins=PythonScriptPlugin -nullrhi -ExecutePythonScript="<dit bestand>"
import os
import unreal

HERE = os.path.dirname(os.path.abspath(__file__))
FOLDER = '/Game/Airports/Pigeon'
tools = unreal.AssetToolsHelpers.get_asset_tools()
lib = unreal.EditorAssetLibrary
mel = unreal.MaterialEditingLibrary

# Materiaal: de kleur van het model (per hoekpunt), mat als veren
path = FOLDER + '/M_Pigeon'
if lib.does_asset_exist(path):
    mat = unreal.load_asset(path)
    mel.delete_all_material_expressions(mat)
else:
    mat = tools.create_asset('M_Pigeon', FOLDER, unreal.Material, unreal.MaterialFactoryNew())
color = mel.create_material_expression(mat, unreal.MaterialExpressionVertexColor, -400, 0)
# De eerste uitgang (RGB) heeft geen naam
mel.connect_material_property(color, '', unreal.MaterialProperty.MP_BASE_COLOR)
rough = mel.create_material_expression(mat, unreal.MaterialExpressionConstant, -400, 200)
rough.set_editor_property('r', 0.72)
mel.connect_material_property(rough, '', unreal.MaterialProperty.MP_ROUGHNESS)
spec = mel.create_material_expression(mat, unreal.MaterialExpressionConstant, -400, 300)
spec.set_editor_property('r', 0.35)
mel.connect_material_property(spec, '', unreal.MaterialProperty.MP_SPECULAR)
mel.recompile_material(mat)
lib.save_loaded_asset(mat)

for f in sorted(os.listdir(HERE)):
    if not f.endswith('.glb'):
        continue
    name = 'SM_' + f[:-4]
    pipe = unreal.InterchangeGenericAssetsPipeline()
    pipe.mesh_pipeline.combine_static_meshes = True
    pipe.mesh_pipeline.import_skeletal_meshes = False
    pipe.mesh_pipeline.build_nanite = False
    pipe.mesh_pipeline.collision = False
    pipe.common_meshes_properties.recompute_normals = False
    pipe.common_meshes_properties.recompute_tangents = True
    pipe.common_meshes_properties.vertex_color_import_option = unreal.InterchangeVertexColorImportOption.IVCIO_REPLACE
    pipe.material_pipeline.import_materials = False
    pipe.material_pipeline.texture_pipeline.import_textures = False
    pipe.animation_pipeline.import_animations = False
    stack = unreal.InterchangePipelineStackOverride()
    stack.add_pipeline(pipe)
    task = unreal.AssetImportTask()
    task.filename = os.path.join(HERE, f)
    task.destination_path = FOLDER
    task.destination_name = name
    task.automated = True
    task.replace_existing = True
    task.save = True
    task.options = stack
    tools.import_asset_tasks([task])
    mesh = unreal.load_asset(FOLDER + '/' + name)
    for i in range(len(mesh.static_materials)):
        mesh.set_material(i, mat)
    lib.save_loaded_asset(mesh)
    b = mesh.get_bounding_box()
    unreal.log('PIGEON %s maat %.1f %.1f %.1f .. %.1f %.1f %.1f' % (name, b.min.x, b.min.y, b.min.z, b.max.x, b.max.y, b.max.z))
unreal.log('PIGEON basiskleur %s' % mel.get_material_property_input_node(mat, unreal.MaterialProperty.MP_BASE_COLOR))
unreal.log('PIGEON done')
