# Zet de rompen (<type>_body.glb) en de beschilderingen (textures/atlas/*.png) in Unreal:
#   /Game/Aircraft/Fleet/Bodies/SM_Body_<type>  en  /Game/Aircraft/Fleet/Liveries/MI_<type>_<maatschappij>
# Starten: UnrealEditor-Cmd.exe Import_testing_obi.uproject -EnablePlugins=PythonScriptPlugin -nullrhi -ExecutePythonScript="<dit bestand>"
# KLM_ONLY=b738,a320 : alleen die types (of één beschildering: b744_CND); KLM_SKIP=bodies : alleen de beschilderingen
import os
import unreal

HERE = os.path.dirname(os.path.abspath(__file__))
tools = unreal.AssetToolsHelpers.get_asset_tools()
lib = unreal.EditorAssetLibrary
mel = unreal.MaterialEditingLibrary
BODIES = {
    'b738': ('SM_Body_B738', '/Game/Datasmith/Vliegtuigen/737-8_Transavia/737-8_Transavia/Geometries/Group_219'),
    'a320': ('SM_Body_A320', '/Game/staticmeshplane/A320IBERIA'),
    'b744': ('SM_Body_B748F', '/Game/staticmeshplane/747nca'),   # 01-12-2026: de NCA 747-8F is nu de 747-romp
    'b77w': ('SM_Body_B77W', '/Game/Aircraft/Fleet/SM_KLM_B77W_HQ'),
    'b789': ('SM_Body_B789', '/Game/Aircraft/Fleet/SM_KLM_B789_HQ'),
    'a333': ('SM_Body_A333', '/Game/staticmeshplane/a330airdelta'),
    'a359': ('SM_Body_A359', '/Game/staticmeshplane/a350finnair'),
    'e190': ('SM_Body_E190', '/Game/Datasmith/Vliegtuigen/KLM_Cityhopper/KLM_Cityhopper/Geometries/Group_281'),
    # eigen beschildering, alleen gerepareerd (banden, motoren, zwarte buik)
    'b738tra': ('SM_Fleet_B738_Transavia', '/Game/Datasmith/Vliegtuigen/737-8_Transavia/737-8_Transavia/Geometries/Group_219'),
    'b788nax': ('SM_Fleet_B788_Norwegian', '/Game/staticmeshplane/787norwegian'),
    'a320ezy': ('SM_Fleet_A320_easyJet', '/Game/Datasmith/Vliegtuigen/A320_Easyjet/A320_Easyjet/Geometries/Group_294'),
    'a333dal': ('SM_Fleet_A333_Delta', '/Game/staticmeshplane/a330airdelta'),
    'a359sia': ('SM_Fleet_A359_Singapore', '/Game/staticmeshplane/a350singaporeairlines'),
    'a359qtr': ('SM_Fleet_A359_Qatar', '/Game/staticmeshplane/a350qatar'),
    'b744cal': ('SM_Fleet_B744_ChinaAirlines', '/Game/staticmeshplane/747chinaairlinescargo'),
    # 01-12-2026: met echte motoren (engines.js)
    'b77wkal': ('SM_Fleet_B77W_Korean', '/Game/staticmeshplane/777koreanair'),
    'b77wanz': ('SM_Fleet_B77W_AirNewZealand', '/Game/staticmeshplane/777airnewzealand'),
    'b77waal': ('SM_Fleet_B77W_American', '/Game/staticmeshplane/777americanairline'),
    'b77lfdx': ('SM_Fleet_B77L_FedEx', '/Game/staticmeshplane/777fedex'),
    'b77wklm': ('SM_Fleet_B77W_KLM', '/Game/Aircraft/Fleet/SM_KLM_B77W_HQ'),
    'b789klm': ('SM_Fleet_B789_KLM', '/Game/Aircraft/Fleet/SM_KLM_B789_HQ'),
    'a388uae': ('SM_Fleet_A388_Emirates', '/Game/Aircraft/Fleet/SM_UAE_A388_HQ'),
    'a320vlg': ('SM_Fleet_A320_Vueling', '/Game/Datasmith/Vliegtuigen/A320_Vueling/A320_Vueling/Geometries/Group_144'),
    'e190klc': ('SM_Fleet_E190_KLM', '/Game/Datasmith/Vliegtuigen/KLM_Cityhopper/KLM_Cityhopper/Geometries/Group_281'),
    'a320ibs': ('SM_Fleet_A320_Iberia', '/Game/staticmeshplane/A320IBERIA'),
    'b738tui': ('SM_Fleet_B738_TUI', '/Game/Datasmith/Vliegtuigen/737_TUI/737_TUI/Geometries/Group_281'),
    'a359fin': ('SM_Fleet_A359_Finnair', '/Game/staticmeshplane/a350finnair'),
}
only = [x for x in os.environ.get('KLM_ONLY', '').split(',') if x]
skip = os.environ.get('KLM_SKIP', '')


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


def picture(file, folder, name):
    bring_in(file, folder, name)
    t = unreal.load_asset(folder + '/' + name)
    # Unreal ziet lichtblauwe plaatjes aan voor een normal map: gewoon kleur, en altijd scherp (ook op de GMI-schermen)
    t.set_editor_property('compression_settings', unreal.TextureCompressionSettings.TC_DEFAULT)
    t.set_editor_property('srgb', True)
    t.set_editor_property('lod_group', unreal.TextureGroup.TEXTUREGROUP_VEHICLE)
    t.set_editor_property('never_stream', True)
    lib.save_loaded_asset(t)
    return t


paint = unreal.load_asset('/Game/Aircraft/Fleet/KLM/M_KLM_Paint')
if not paint.get_editor_property('two_sided'):
    paint.set_editor_property('two_sided', True)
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


white = instance('/Game/Aircraft/Fleet/Bodies', 'MI_Body_Wit', None, (0.82, 0.84, 0.86))
tyre = instance('/Game/Aircraft/Fleet/Bodies', 'MI_Body_Band', None, (0.02, 0.02, 0.022), 0.85)
glass = instance('/Game/Aircraft/Fleet/Bodies', 'MI_Body_Glas', None, (0.006, 0.009, 0.015), 0.07)
OWN = {'PAINT': white, 'WIT': white, 'NACELLE': white, 'TYRE': tyre, 'GLASS': glass,
       'CORE': instance('/Game/Aircraft/Fleet/Bodies', 'MI_Body_Kern', None, (0.42, 0.43, 0.45), 0.3),
       'PLUG': instance('/Game/Aircraft/Fleet/Bodies', 'MI_Body_Uitlaat', None, (0.07, 0.066, 0.062), 0.45),
       'LIP': instance('/Game/Aircraft/Fleet/Bodies', 'MI_Body_Inlaat', None, (0.52, 0.54, 0.57), 0.28),
       'FAN': instance('/Game/Aircraft/Fleet/Bodies', 'MI_Body_Fan', None, (0.16, 0.17, 0.19), 0.35),
       'SPIN': instance('/Game/Aircraft/Fleet/Bodies', 'MI_Body_Spinner', None, (0.012, 0.012, 0.014), 0.45),
       'SWIRL': instance('/Game/Aircraft/Fleet/Bodies', 'MI_Body_Krul', None, (0.8, 0.8, 0.8), 0.5),
       'DUCT': instance('/Game/Aircraft/Fleet/Bodies', 'MI_Body_Gondel', None, (0.16, 0.165, 0.175), 0.5)}
for key, (mesh_name, original) in BODIES.items():
    if skip == 'bodies' or (only and key not in only):
        continue
    folder = '/Game/Aircraft/Fleet/Bodies'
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
    bring_in(os.path.join(HERE, key + '_body.glb'), folder, mesh_name, stack)
    mesh = unreal.load_asset(folder + '/' + mesh_name)
    source = unreal.load_asset(original)
    for i, s in enumerate(mesh.static_materials):
        name = str(s.material_slot_name)
        if name in OWN:
            mesh.set_material(i, OWN[name])
        elif name.startswith('S') and name[1:3].isdigit():
            mesh.set_material(i, source.static_materials[int(name[1:3])].material_interface)
    n = mesh.get_editor_property('nanite_settings')
    n.set_editor_property('enabled', True)
    n.set_editor_property('fallback_target', unreal.NaniteFallbackTarget.PERCENT_TRIANGLES)
    n.set_editor_property('fallback_percent_triangles', 0.5)
    unreal.get_editor_subsystem(unreal.StaticMeshEditorSubsystem).set_nanite_settings(mesh, n, True)
    lib.save_loaded_asset(mesh)
    b = mesh.get_bounding_box()
    unreal.log('BODY %s maat %.0f %.0f %.0f .. %.0f %.0f %.0f slots %d paint %s' % (key, b.min.x, b.min.y, b.min.z, b.max.x, b.max.y, b.max.z, len(mesh.static_materials), 'PAINT' in [str(s.material_slot_name) for s in mesh.static_materials]))

# de modellen die hun eigen mesh houden: alleen de ramen donker (het oude materiaal staat in ramen_oud.json)
WINDOWS = {
    '/Game/Aircraft/Fleet/SM_KLM_B789_HQ': [7], '/Game/Aircraft/Fleet/SM_KLM_B77W_HQ': [19], '/Game/Aircraft/Fleet/SM_UAE_A388_HQ': [11],
    '/Game/staticmeshplane/777koreanair': [4], '/Game/staticmeshplane/777airnewzealand': [6], '/Game/staticmeshplane/777americanairline': [10], '/Game/staticmeshplane/777fedex': [19], '/Game/staticmeshplane/747nca': [14],
    '/Game/Datasmith/Vliegtuigen/A320_Vueling/A320_Vueling/Geometries/Group_144': [5], '/Game/Datasmith/Vliegtuigen/KLM_Cityhopper/KLM_Cityhopper/Geometries/Group_281': [4],
    '/Game/Aircraft/Fleet/KLM/b77w_orange/SM_KLM_B77W_OrangePride': ['S19'],
}
if skip != 'windows':
    import json
    note = os.path.join(HERE, 'ramen_oud.json')
    old = json.load(open(note)) if os.path.exists(note) else {}
    for path, slots in WINDOWS.items():
        mesh = unreal.load_asset(path) if lib.does_asset_exist(path) else None
        if not mesh:
            unreal.log_warning('RAMEN geen model %s' % path)
            continue
        names = [str(s.material_slot_name) for s in mesh.static_materials]
        changed = False
        for s in slots:
            i = names.index(s) if isinstance(s, str) else s
            was = mesh.static_materials[i].material_interface
            if was != glass:
                old.setdefault(path, {})[str(i)] = was.get_path_name() if was else None
                mesh.set_material(i, glass)
                changed = True
        if changed:
            lib.save_loaded_asset(mesh)
        unreal.log('RAMEN %s %s' % (path, changed))
    json.dump(old, open(note, 'w'), indent=1)

folder = '/Game/Aircraft/Fleet/Liveries'
# beschilderingen met gekleurde motoren die niet in de atlas zitten (747): een eigen materiaal MI_<naam>_Motor, lineaire kleur
ENGINE_COLOR = {'b744_CND': (0.76, 0.018, 0.024)}
for f in sorted(os.listdir(os.path.join(HERE, 'textures', 'atlas'))):
    name = f[:-4]
    if not f.endswith('.png') or (only and name not in only and name.split('_')[0] not in only):
        continue
    t = picture(os.path.join(HERE, 'textures', 'atlas', f), folder, 'T_' + name)
    instance(folder, 'MI_' + name, t, None, 0.28)
    if name in ENGINE_COLOR:
        instance(folder, 'MI_' + name + '_Motor', None, ENGINE_COLOR[name], 0.3)
    unreal.log('LIVERY %s' % name)
# de vier losse toestellen: dezelfde textuur-instellingen
for d in lib.list_assets('/Game/Aircraft/Fleet/KLM', True):
    t = unreal.load_asset(d)
    if isinstance(t, unreal.Texture2D) and t.get_editor_property('compression_settings') != unreal.TextureCompressionSettings.TC_DEFAULT:
        t.set_editor_property('compression_settings', unreal.TextureCompressionSettings.TC_DEFAULT)
        t.set_editor_property('srgb', True)
        t.set_editor_property('lod_group', unreal.TextureGroup.TEXTUREGROUP_VEHICLE)
        lib.save_loaded_asset(t)
        unreal.log('FIX %s' % d)
unreal.log('KLM done')
