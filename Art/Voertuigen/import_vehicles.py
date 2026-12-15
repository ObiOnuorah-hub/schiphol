# Zet de grondvoertuigen (vehicles.js en vehicles_blender.py) in Unreal: /Game/Airports/Vehicles/SM_Veh_<naam>, neus naar +X.
# Starten: UnrealEditor-Cmd.exe Import_testing_obi.uproject -EnablePlugins=PythonScriptPlugin -nullrhi -ExecutePythonScript="<dit bestand>"
# Alleen een paar: zet eerst VEH_ONLY=Tankwagen,TankwagenWerk (de namen van de glb's).
import os
import sys
import unreal

HERE = os.path.dirname(os.path.abspath(__file__))
FOLDER = '/Game/Airports/Vehicles'
tools = unreal.AssetToolsHelpers.get_asset_tools()
lib = unreal.EditorAssetLibrary
mel = unreal.MaterialEditingLibrary
sys.path.insert(0, HERE)
from veh_colors import COLORS   # noqa: E402  naam -> (kleur, ruwheid, metaal, vuil)


def paint_material():
    """M_Veh_Paint: kleur, ruwheid en metaal per MI, en onderaan (tot ~0,9 m boven de grond van het model) het vuil van de weg:
    donkerder, bruiniger en minder glans, naar 'Dirt' (0 = schoon). Ook voor instanced meshes (de geparkeerde auto's) en Nanite."""
    path = FOLDER + '/M_Veh_Paint'
    m = unreal.load_asset(path) if lib.does_asset_exist(path) else tools.create_asset('M_Veh_Paint', FOLDER, unreal.Material, unreal.MaterialFactoryNew())
    mel.delete_all_material_expressions(m)
    m.set_editor_property('used_with_instanced_static_meshes', True)
    m.set_editor_property('used_with_nanite', True)

    def node(cls, x, y, **props):
        e = mel.create_material_expression(m, cls, x, y)
        for k, v in props.items():
            e.set_editor_property(k, v)
        return e

    def link(a, b, pin=''):
        mel.connect_material_expressions(a, '', b, pin)

    color = node(unreal.MaterialExpressionVectorParameter, -1100, -300, parameter_name='Color', default_value=unreal.LinearColor(0.5, 0.5, 0.5, 1))
    rough = node(unreal.MaterialExpressionScalarParameter, -1100, 0, parameter_name='Roughness', default_value=0.4)
    metal = node(unreal.MaterialExpressionScalarParameter, -1100, 150, parameter_name='Metallic', default_value=0.0)
    dirt = node(unreal.MaterialExpressionScalarParameter, -1100, 300, parameter_name='Dirt', default_value=1.0)
    pos = node(unreal.MaterialExpressionLocalPosition, -1500, 500)
    z = node(unreal.MaterialExpressionComponentMask, -1300, 500, r=False, g=False, b=True, a=False)
    link(pos, z)
    height = node(unreal.MaterialExpressionDivide, -1100, 500, const_b=90.0)
    link(z, height, 'A')
    clean = node(unreal.MaterialExpressionSaturate, -950, 500)
    link(height, clean)
    low = node(unreal.MaterialExpressionOneMinus, -800, 500)
    link(clean, low)
    grime = node(unreal.MaterialExpressionMultiply, -650, 400)
    link(low, grime, 'A')
    link(dirt, grime, 'B')
    dark = node(unreal.MaterialExpressionMultiply, -800, -200, const_b=0.55)
    link(color, dark, 'A')
    dust = node(unreal.MaterialExpressionAdd, -650, -200, const_b=0.0)
    brown = node(unreal.MaterialExpressionConstant3Vector, -800, -80, constant=unreal.LinearColor(0.034, 0.029, 0.021, 1))
    link(dark, dust, 'A')
    link(brown, dust, 'B')
    base = node(unreal.MaterialExpressionLinearInterpolate, -400, -300)
    link(color, base, 'A')
    link(dust, base, 'B')
    link(grime, base, 'Alpha')
    matt = node(unreal.MaterialExpressionAdd, -800, 80, const_b=0.3)
    link(rough, matt, 'A')
    matt1 = node(unreal.MaterialExpressionSaturate, -650, 80)
    link(matt, matt1)
    gloss = node(unreal.MaterialExpressionLinearInterpolate, -400, 0)
    link(rough, gloss, 'A')
    link(matt1, gloss, 'B')
    link(grime, gloss, 'Alpha')
    mel.connect_material_property(base, '', unreal.MaterialProperty.MP_BASE_COLOR)
    mel.connect_material_property(gloss, '', unreal.MaterialProperty.MP_ROUGHNESS)
    mel.connect_material_property(metal, '', unreal.MaterialProperty.MP_METALLIC)
    mel.recompile_material(m)
    lib.save_loaded_asset(m)
    return m


paint = paint_material()


def instance(name, color, rough, metal, dirt):
    path = FOLDER + '/MI_Veh_' + name
    mi = unreal.load_asset(path) if lib.does_asset_exist(path) else tools.create_asset('MI_Veh_' + name, FOLDER, unreal.MaterialInstanceConstant, unreal.MaterialInstanceConstantFactoryNew())
    mel.set_material_instance_parent(mi, paint)
    mel.set_material_instance_vector_parameter_value(mi, 'Color', unreal.LinearColor(color[0], color[1], color[2], 1))
    mel.set_material_instance_scalar_parameter_value(mi, 'Roughness', rough)
    mel.set_material_instance_scalar_parameter_value(mi, 'Metallic', metal)
    mel.set_material_instance_scalar_parameter_value(mi, 'Dirt', dirt)
    lib.save_loaded_asset(mi)
    return mi


mats = {k: instance(k, *v) for k, v in COLORS.items()}
ONLY = [n for n in os.environ.get('VEH_ONLY', '').split(',') if n]
for f in sorted(os.listdir(HERE)):
    if not f.endswith('.glb') or (ONLY and f[:-4] not in ONLY):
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
