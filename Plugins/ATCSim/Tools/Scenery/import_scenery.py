# Zet de gebouwen (meshes.js -> Saved/ATC/Scenery/*.glb) in Unreal en in de EHAM-map.
#   UnrealEditor-Cmd.exe Import_testing_obi.uproject -EnablePlugins=PythonScriptPlugin -nullrhi -unattended -nosplash -ExecutePythonScript="<dit bestand>"
# Maakt /Game/EHAM/Scenery/M_Scenery (ramen getekend uit UV en de alpha van de kleur), SM_Scn_* (Nanite) en per vak een actor
# met tag ATCScenery in map map Scenery/OSM. Oude ATCScenery-actors gaan eerst weg. Maak eerst een kopie van EHAM.umap.
import os
import unreal

ROOT = unreal.Paths.convert_relative_path_to_full(unreal.Paths.project_dir())
SRC = os.path.join(ROOT, 'Saved', 'ATC', 'Scenery')
FOLDER = '/Game/EHAM/Scenery'
MAP = '/Game/EHAM/EHAM'
tools = unreal.AssetToolsHelpers.get_asset_tools()
lib = unreal.EditorAssetLibrary
mel = unreal.MaterialEditingLibrary

# ---- gevels uit Blender (facades_blender.py) -------------------------------------------------------------------------------
# Lagen van de texture-array: zelfde volgorde als SLICES in facades_blender.py; breedte en hoogte in meter staan ook in FACADE_UVW.
FACADES = ['huis', 'flat', 'kantoor', 'golfplaat', 'kas', 'pannen', 'platdak']
FACE_DIR = os.path.join(SRC, 'Facades')

def import_png(path, name, normal):
    task = unreal.AssetImportTask()
    task.filename = path
    task.destination_path = FOLDER + '/Facades'
    task.destination_name = name
    task.automated = True
    task.replace_existing = True
    task.save = False
    tools.import_asset_tasks([task])
    t = unreal.load_asset(FOLDER + '/Facades/' + name)
    if normal:
        t.set_editor_property('compression_settings', unreal.TextureCompressionSettings.TC_NORMALMAP)
        t.set_editor_property('srgb', False)
        t.set_editor_property('flip_green_channel', True)   # Blender bakt OpenGL, Unreal wil DirectX
    else:
        t.set_editor_property('compression_settings', unreal.TextureCompressionSettings.TC_DEFAULT)
        t.set_editor_property('srgb', True)
    lib.save_loaded_asset(t)
    return t

def make_array(name, textures, normal):
    path = FOLDER + '/' + name
    if lib.does_asset_exist(path):
        arr = unreal.load_asset(path)
    else:
        arr = tools.create_asset(name, FOLDER, unreal.Texture2DArray, unreal.Texture2DArrayFactory())
    arr.set_editor_property('source_textures', textures)   # PostEditChange bouwt de lagen
    if normal:
        arr.set_editor_property('compression_settings', unreal.TextureCompressionSettings.TC_NORMALMAP)
        arr.set_editor_property('srgb', False)
    lib.save_loaded_asset(arr)
    unreal.log('SCENERY array %s: %d lagen' % (name, len(textures)))
    return arr

def make_arrays():
    albedo, normal = [], []
    for i, n in enumerate(FACADES):
        albedo.append(import_png(os.path.join(FACE_DIR, '%d_%s_albedo.png' % (i, n)), 'T_Facade_%d_%s' % (i, n), False))
        normal.append(import_png(os.path.join(FACE_DIR, '%d_%s_normal.png' % (i, n)), 'T_Facade_%d_%s_N' % (i, n), True))
    return make_array('T_Facades', albedo, False), make_array('T_Facades_N', normal, True)

# ---- materiaal ------------------------------------------------------------------------------------------------------------
# Alpha van de kleur: 0.2 golfplaat, 0.4 huis, 0.6 flat, 0.8 kantoor, 1 kas; daken (alpha 0) naar de normaal: plat of schuin.
# UV = meter langs de muur en omhoog (daken: meter). Alpha van de texture = muur: die krijgt de kleur van het gebouw.
FACADE_UVW = '''
float k = Kind; float nz = NZ; float2 uv = UV;
const float2 S[7] = { float2(7.2, 5.6), float2(10.8, 9.0), float2(6.4, 10.8), float2(4.0, 4.0), float2(3.2, 3.2), float2(3.0, 3.0), float2(8.0, 8.0) };
int s;
if (nz > 0.95)     s = k > 0.9 ? 4 : 6;
else if (nz > 0.3) s = k > 0.9 ? 4 : 5;
else if (k > 0.9)  s = 4;
else if (k > 0.7)  s = 2;
else if (k > 0.5)  s = 1;
else if (k > 0.3)  s = 0;
else               s = 3;
// huizen: de deur alleen beneden; hoger herhaalt de bovenverdieping
if (s == 0 && uv.y > 2.8) uv.y = 2.8 + fmod(uv.y - 2.8, 2.8);
return float3(uv.x / S[s].x, -uv.y / S[s].y, s);
'''
FACADE_SCALE = '''
const float2 S[7] = { float2(7.2, 5.6), float2(10.8, 9.0), float2(6.4, 10.8), float2(4.0, 4.0), float2(3.2, 3.2), float2(3.0, 3.0), float2(8.0, 8.0) };
return float3(UV.x / S[(int)Slice].x, -UV.y / S[(int)Slice].y, 0);
'''
TINT = '''
return lerp(Tex.rgb, Tex.rgb * Color * 2.0, Tex.a);
'''
ROUGH = '''
const float R[7] = { 0.85, 0.9, 0.45, 0.5, 0.1, 0.75, 0.92 };
return lerp(0.08, R[(int)(Slice + 0.5)], Mask);
'''
# Ramen die s nachts aan zijn (22-12-2026, verlichting: "Nacht: platform en gebouwen"): het glas van huizen, flats en kantoren
# (lagen 0-2), ongeveer een derde van de ramen, warm licht en soms koel, per raam en per gebouw anders. NightAmount uit MPC_Environment
# (0 overdag, 1 s nachts; de LightingRig zet hem), dus overdag niets.
WINDOWS = '''
if (Slice > 2.5 || Night <= 0.001) return float3(0, 0, 0);
float2 cell = floor(UVW.xy * (Slice < 0.5 ? float2(3.0, 2.0) : float2(4.0, 3.0)));
float3 p = floor(Pos / 400.0);
float h = frac(sin(dot(float4(cell, p.x + p.z * 7.0, p.y), float4(12.9898, 78.233, 37.719, 4.581))) * 43758.5453);
float lit = h < 0.33 ? 1.0 : 0.0;
float3 warm = frac(h * 17.0) > 0.75 ? float3(0.8, 0.88, 1.0) : float3(1.0, 0.7, 0.4);
return warm * lit * (1.0 - Mask) * Night * 3.0;
'''

def custom(mat, code, inputs, out_type, x, y):
    c = mel.create_material_expression(mat, unreal.MaterialExpressionCustom, x, y)
    c.set_editor_property('code', code)
    c.set_editor_property('output_type', out_type)
    ins = []
    for n in inputs:
        ci = unreal.CustomInput()
        ci.set_editor_property('input_name', n)
        ins.append(ci)
    c.set_editor_property('inputs', ins)
    return c

def make_material(albedo, normal):
    path = FOLDER + '/M_Scenery'
    if lib.does_asset_exist(path):
        mat = unreal.load_asset(path)
        mel.delete_all_material_expressions(mat)
    else:
        mat = tools.create_asset('M_Scenery', FOLDER, unreal.Material, unreal.MaterialFactoryNew())
    T = unreal.CustomMaterialOutputType
    vc = mel.create_material_expression(mat, unreal.MaterialExpressionVertexColor, -1400, 0)
    uv = mel.create_material_expression(mat, unreal.MaterialExpressionTextureCoordinate, -1400, 250)
    nrm = mel.create_material_expression(mat, unreal.MaterialExpressionVertexNormalWS, -1400, 400)
    nz = mel.create_material_expression(mat, unreal.MaterialExpressionComponentMask, -1250, 400)
    nz.set_editor_property('r', False); nz.set_editor_property('g', False); nz.set_editor_property('b', True)
    mel.connect_material_expressions(nrm, '', nz, '')
    uvw = custom(mat, FACADE_UVW, ['UV', 'Kind', 'NZ'], T.CMOT_FLOAT3, -1000, 200)
    mel.connect_material_expressions(uv, '', uvw, 'UV')
    mel.connect_material_expressions(vc, 'A', uvw, 'Kind')
    mel.connect_material_expressions(nz, '', uvw, 'NZ')
    slice_ = mel.create_material_expression(mat, unreal.MaterialExpressionComponentMask, -800, 450)
    slice_.set_editor_property('r', False); slice_.set_editor_property('g', False); slice_.set_editor_property('b', True)
    mel.connect_material_expressions(uvw, '', slice_, '')
    # mip-niveau uit de doorlopende UV (zonder de sprong van de huisdeur): geen naadlijntjes
    scaled = custom(mat, FACADE_SCALE, ['UV', 'Slice'], T.CMOT_FLOAT3, -800, 600)
    mel.connect_material_expressions(uv, '', scaled, 'UV')
    mel.connect_material_expressions(slice_, '', scaled, 'Slice')
    ddx = mel.create_material_expression(mat, unreal.MaterialExpressionDDX, -600, 600)
    ddy = mel.create_material_expression(mat, unreal.MaterialExpressionDDY, -600, 700)
    mel.connect_material_expressions(scaled, '', ddx, '')
    mel.connect_material_expressions(scaled, '', ddy, '')
    samples = []
    for i, (tex, st) in enumerate(((albedo, unreal.MaterialSamplerType.SAMPLERTYPE_COLOR), (normal, unreal.MaterialSamplerType.SAMPLERTYPE_NORMAL))):
        t = mel.create_material_expression(mat, unreal.MaterialExpressionTextureSample, -400, i * 350)
        t.set_editor_property('texture', tex)
        t.set_editor_property('sampler_type', st)
        t.set_editor_property('mip_value_mode', unreal.TextureMipValueMode.TMVM_DERIVATIVE)
        mel.connect_material_expressions(uvw, '', t, 'UVs')
        mel.connect_material_expressions(ddx, '', t, 'DDX(UVs)')
        mel.connect_material_expressions(ddy, '', t, 'DDY(UVs)')
        samples.append(t)
    tint = custom(mat, TINT, ['Tex', 'Color'], T.CMOT_FLOAT3, -100, 0)
    mel.connect_material_expressions(samples[0], 'RGBA', tint, 'Tex')
    mel.connect_material_expressions(vc, '', tint, 'Color')
    rough = custom(mat, ROUGH, ['Slice', 'Mask'], T.CMOT_FLOAT1, -100, 250)
    mel.connect_material_expressions(slice_, '', rough, 'Slice')
    mel.connect_material_expressions(samples[0], 'A', rough, 'Mask')
    mel.connect_material_property(tint, '', unreal.MaterialProperty.MP_BASE_COLOR)
    mel.connect_material_property(rough, '', unreal.MaterialProperty.MP_ROUGHNESS)
    mel.connect_material_property(samples[1], 'RGB', unreal.MaterialProperty.MP_NORMAL)
    night = mel.create_material_expression(mat, unreal.MaterialExpressionCollectionParameter, -400, 800)
    night.set_editor_property('collection', unreal.load_asset('/ATCSim/Environment/MPC_Environment'))
    night.set_editor_property('parameter_name', 'NightAmount')
    pos = mel.create_material_expression(mat, unreal.MaterialExpressionWorldPosition, -400, 900)
    win = custom(mat, WINDOWS, ['UVW', 'Slice', 'Mask', 'Night', 'Pos'], T.CMOT_FLOAT3, -100, 500)
    mel.connect_material_expressions(uvw, '', win, 'UVW')
    mel.connect_material_expressions(slice_, '', win, 'Slice')
    mel.connect_material_expressions(samples[0], 'A', win, 'Mask')
    mel.connect_material_expressions(night, '', win, 'Night')
    mel.connect_material_expressions(pos, '', win, 'Pos')
    mel.connect_material_property(win, '', unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    for prop in ('used_with_nanite',):
        try:
            mat.set_editor_property(prop, True)
        except Exception as e:
            unreal.log_warning('SCENERY %s: %s' % (prop, e))
    mel.recompile_material(mat)
    lib.save_loaded_asset(mat)
    unreal.log('SCENERY material: basecolor %s normal %s' % (mel.get_material_property_input_node(mat, unreal.MaterialProperty.MP_BASE_COLOR), mel.get_material_property_input_node(mat, unreal.MaterialProperty.MP_NORMAL)))
    return mat

def import_tile(name, mat):
    pipe = unreal.InterchangeGenericAssetsPipeline()
    pipe.mesh_pipeline.combine_static_meshes = True
    pipe.mesh_pipeline.import_skeletal_meshes = False
    pipe.mesh_pipeline.build_nanite = True
    pipe.mesh_pipeline.collision = False
    pipe.common_meshes_properties.recompute_normals = False
    pipe.common_meshes_properties.recompute_tangents = True
    pipe.common_meshes_properties.vertex_color_import_option = unreal.InterchangeVertexColorImportOption.IVCIO_REPLACE
    for prop in ('generate_lightmap_u_vs', 'generate_lightmap_uvs'):
        try:
            pipe.mesh_pipeline.set_editor_property(prop, False)
        except Exception:
            pass
    pipe.material_pipeline.import_materials = False
    pipe.material_pipeline.texture_pipeline.import_textures = False
    pipe.animation_pipeline.import_animations = False
    stack = unreal.InterchangePipelineStackOverride()
    stack.add_pipeline(pipe)
    task = unreal.AssetImportTask()
    task.filename = os.path.join(SRC, name + '.glb')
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
    return mesh

if os.environ.get('SCENERY_ONLY') == 'material':   # alleen het materiaal opnieuw (de arrays bestaan al)
    make_material(unreal.load_asset(FOLDER + '/T_Facades'), unreal.load_asset(FOLDER + '/T_Facades_N'))
    unreal.log('SCENERY done: material only')
    raise SystemExit
albedo_arr, normal_arr = make_arrays()
mat = make_material(albedo_arr, normal_arr)
tiles = []
for line in open(os.path.join(SRC, 'tiles.txt')):
    p = line.split()
    if p and not p[0].startswith('#'):
        tiles.append((p[0], float(p[1]), float(p[2])))
meshes = {}
for n, (name, x, y) in enumerate(tiles):
    meshes[name] = import_tile(name, mat)
    if n % 20 == 0:
        unreal.log('SCENERY imported %d/%d' % (n + 1, len(tiles)))

unreal.EditorLoadingAndSavingUtils.load_map(MAP)
actors = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
old = [a for a in actors.get_all_level_actors() if a.tags and 'ATCScenery' in [str(t) for t in a.tags]]
for a in old:
    actors.destroy_actor(a)
for name, x, y in tiles:
    a = actors.spawn_actor_from_object(meshes[name], unreal.Vector(x * 100.0, y * 100.0, 0.0))
    a.set_actor_label(name.replace('SM_', 'Scenery_'))
    a.set_folder_path('Scenery/OSM')
    a.tags = [unreal.Name('ATCScenery')]
    c = a.static_mesh_component
    c.set_editor_property('mobility', unreal.ComponentMobility.STATIC)
    c.set_editor_property('cast_shadow', True)
unreal.EditorLoadingAndSavingUtils.save_dirty_packages(True, True)
unreal.log('SCENERY done: %d tiles, %d old actors removed' % (len(tiles), len(old)))
