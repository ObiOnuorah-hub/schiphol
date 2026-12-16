# Zet de kleine vliegtuigen van ga_flightgear.py in Unreal: per type /Game/Airports/GA/<ICAO>/ (vorm SM_<ICAO>_Basis en de
# textures) en per lak /Game/Airports/GA/<ICAO>_<lak>/SM_<ICAO>_<lak>: een kopie van de vorm met eigen materialen (MI_Sxx van
# M_GA: textuur x kleur). Alles in het project zelf (geen glTF-materialen van de engine-plugin). ATC.ParkAtHangars zet ze op
# het GA-platform; de ATR (AT75) gebruikt ATC.SetupFleet voor het verkeer.
# Helikopters: de losse delen (rotor, staartrotor, wielen) als SM_<ICAO>_<lak>_<deel>, met hun draaipunt als oorsprong; de romp
# krijgt per deel een socket op dat draaipunt (in Unreal-assen), met de as als richting (rotor: Z van de socket, de rest: X)
# en in de tag wat het doet: "spin <toeren per minuut>" (+ is rechtsom van boven in Unreal) of "gear <hoek in graden>".
# Het helikoptersysteem van ATCSim (HelicopterSubsystem) leest die sockets.
# Starten: UnrealEditor-Cmd.exe Import_testing_obi.uproject -EnablePlugins=PythonScriptPlugin -nullrhi -ExecutePythonScript="<dit bestand>"
# Alleen een paar types: zet eerst GA_ONLY=PC24,FA50.
import json
import os
import unreal

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = '/Game/Airports/GA'
tools = unreal.AssetToolsHelpers.get_asset_tools()
lib = unreal.EditorAssetLibrary
mel = unreal.MaterialEditingLibrary
info = json.load(open(os.path.join(HERE, 'ga.json')))
only = [x for x in os.environ.get('GA_ONLY', '').split(',') if x]

if lib.does_directory_exist('/Game/Airports/Zakenjets'):   # de eerste poging (glTF-materialen), weg
    lib.delete_directory('/Game/Airports/Zakenjets')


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
    return unreal.load_asset(folder + '/' + name)


def master():
    path = ROOT + '/M_GA'
    if lib.does_asset_exist(path):
        return unreal.load_asset(path)
    m = tools.create_asset('M_GA', ROOT, unreal.Material, unreal.MaterialFactoryNew())
    m.set_editor_property('used_with_nanite', True)
    m.set_editor_property('used_with_instanced_static_meshes', True)
    tex = mel.create_material_expression(m, unreal.MaterialExpressionTextureSampleParameter2D, -700, 0)
    tex.set_editor_property('parameter_name', 'Map')
    tex.set_editor_property('texture', unreal.load_asset('/Engine/EngineResources/WhiteSquareTexture'))
    col = mel.create_material_expression(m, unreal.MaterialExpressionVectorParameter, -700, 260)
    col.set_editor_property('parameter_name', 'Color')
    col.set_editor_property('default_value', unreal.LinearColor(1, 1, 1, 1))
    mul = mel.create_material_expression(m, unreal.MaterialExpressionMultiply, -350, 100)
    mel.connect_material_expressions(tex, 'RGB', mul, 'A')
    mel.connect_material_expressions(col, '', mul, 'B')
    mel.connect_material_property(mul, '', unreal.MaterialProperty.MP_BASE_COLOR)
    for name, value, y, prop in [('Roughness', 0.35, 420, unreal.MaterialProperty.MP_ROUGHNESS), ('Metallic', 0.0, 540, unreal.MaterialProperty.MP_METALLIC)]:
        e = mel.create_material_expression(m, unreal.MaterialExpressionScalarParameter, -350, y)
        e.set_editor_property('parameter_name', name)
        e.set_editor_property('default_value', value)
        mel.connect_material_property(e, '', prop)
    mel.recompile_material(m)
    lib.save_loaded_asset(m)
    return m


M = master()
for kind, entry in info.items():
    if only and kind not in only:
        continue
    folder = '%s/%s' % (ROOT, kind)
    # textures (licht blauwe texturen niet als normal map)
    textures = {}
    tex_dir = os.path.join(HERE, 'Textures', kind)
    for f in sorted(os.listdir(tex_dir)):
        name = 'T_' + os.path.splitext(f)[0].replace('.', '_')
        t = bring_in(os.path.join(tex_dir, f), folder + '/Textures', name)
        t.set_editor_property('compression_settings', unreal.TextureCompressionSettings.TC_DEFAULT)
        t.set_editor_property('srgb', True)
        lib.save_loaded_asset(t)
        textures[f] = t
    # de vorm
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
    def shape(file, name):
        mesh = bring_in(os.path.join(HERE, file), folder, name, stack)
        if mesh:
            n = mesh.get_editor_property('nanite_settings')
            n.set_editor_property('enabled', True)
            mesh.set_editor_property('nanite_settings', n)
            lib.save_loaded_asset(mesh)
        return mesh

    base = shape(kind + '.glb', 'SM_%s_Basis' % kind)
    if not base:
        unreal.log_error('GA %s: geen vorm na import' % kind)
        continue
    parts = entry.get('parts', {})
    pieces = {}
    for part, p in sorted(parts.items()):
        if p['kind'] != 'light':
            pieces[part] = shape('%s_%s.glb' % (kind, part), 'SM_%s_Basis_%s' % (kind, part))
        # Blender (x vooruit, y links, z omhoog, m) -> Unreal (X vooruit, Y rechts, Z omhoog, cm): y omgekeerd, en
        # daardoor draait alles de andere kant op (hoek * -1)
        at = unreal.Vector(p['pivot'][0] * 100, -p['pivot'][1] * 100, p['pivot'][2] * 100)
        axis = unreal.Vector(p['axis'][0], -p['axis'][1], p['axis'][2])
        old = base.find_socket(part)
        if old:
            base.remove_socket(old)
        socket = unreal.StaticMeshSocket(base)
        socket.set_editor_property('socket_name', part)
        socket.set_editor_property('relative_location', at)
        socket.set_editor_property('relative_rotation', unreal.MathLibrary.make_rot_from_z(axis) if part == 'Rotor' else unreal.MathLibrary.make_rot_from_x(axis))
        socket.set_editor_property('tag', 'spin %g' % -p['rpm'] if p['kind'] == 'spin' else 'gear %g' % -p['angle'] if p['kind'] == 'gear' else 'light')
        base.add_socket(socket)
    lib.save_loaded_asset(base)
    slots = [str(s.material_slot_name) for s in base.static_materials]
    # per lak: materialen en een kopie van de vorm
    for livery, changed in entry['liveries'].items():
        lf = '%s/%s_%s' % (ROOT, kind, livery)
        mesh_path = '%s/SM_%s_%s' % (lf, kind, livery)
        # de materialen van deze lak: een voor elk vak van het type (romp en losse delen)
        mis = {}
        for slot, s in entry['slots'].items():
            mi_path = '%s/MI_%s' % (lf, slot)
            mi = unreal.load_asset(mi_path) if lib.does_asset_exist(mi_path) else tools.create_asset('MI_' + slot, lf, unreal.MaterialInstanceConstant, unreal.MaterialInstanceConstantFactoryNew())
            mel.set_material_instance_parent(mi, M)
            tex = changed.get(s['tex'], s['tex']) if s['tex'] else None
            if tex in textures:
                mel.set_material_instance_texture_parameter_value(mi, 'Map', textures[tex])
            mel.set_material_instance_vector_parameter_value(mi, 'Color', unreal.LinearColor(s['rgb'][0], s['rgb'][1], s['rgb'][2], 1))
            mel.set_material_instance_scalar_parameter_value(mi, 'Roughness', 0.05 if s['glass'] else 0.35)
            lib.save_loaded_asset(mi)
            mis[slot] = mi
        for source, target in [(base, mesh_path)] + [(piece, '%s_%s' % (mesh_path, part)) for part, piece in pieces.items() if piece]:
            if lib.does_asset_exist(target):
                lib.delete_asset(target)
            copy = lib.duplicate_asset(source.get_path_name().split('.')[0], target)
            for i, slot in enumerate(str(m.material_slot_name) for m in copy.static_materials):
                if slot in mis:
                    copy.set_material(i, mis[slot])
                else:
                    unreal.log_warning('GA %s: %s heeft vak %s, dat staat niet in ga.json' % (kind, target, slot))
            lib.save_loaded_asset(copy)
        mesh = unreal.load_asset(mesh_path)
        box = mesh.get_bounding_box()
        unreal.log('GA %s_%s: %d vakken, %.1f x %.1f x %.1f m' % (kind, livery, len(slots), (box.max.x - box.min.x) / 100, (box.max.y - box.min.y) / 100,
                                                               (box.max.z - box.min.z) / 100))
unreal.log('GA klaar')
