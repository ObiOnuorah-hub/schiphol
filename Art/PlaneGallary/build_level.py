# Stap 2 van Plane Gallary: bouwt de map /Game/PlaneGallary in D:/PlaneGallary: elk type een rij, elk vliegtuig met een naambordje.
# Starten: UnrealEditor.exe D:/PlaneGallary/PlaneGallary.uproject -EnablePlugins=PythonScriptPlugin -RenderOffscreen -ExecCmds="py <dit bestand>"
# Met GALLARY_PICS=<map> komen er ook proefbeelden.
import json
import math
import os
import unreal

HERE = os.path.dirname(os.path.abspath(__file__))
planes = json.load(open(os.path.join(HERE, 'planes.json')))
lib, mel = unreal.EditorAssetLibrary, unreal.MaterialEditingLibrary
tools = unreal.AssetToolsHelpers.get_asset_tools()
acts = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
levels = unreal.get_editor_subsystem(unreal.LevelEditorSubsystem)
M = 100.0


def asset(name, folder, cls, factory):
    path = folder + '/' + name
    return unreal.load_asset(path) if lib.does_asset_exist(path) else tools.create_asset(name, folder, cls, factory)


# vloer
floor_mat = asset('M_Vloer', '/Game/Gallary', unreal.Material, unreal.MaterialFactoryNew())
mel.delete_all_material_expressions(floor_mat)
c = mel.create_material_expression(floor_mat, unreal.MaterialExpressionConstant3Vector, -300, 0)
c.set_editor_property('constant', unreal.LinearColor(0.16, 0.165, 0.17, 1))
r = mel.create_material_expression(floor_mat, unreal.MaterialExpressionConstant, -300, 200)
r.set_editor_property('r', 0.9)
mel.connect_material_property(c, '', unreal.MaterialProperty.MP_BASE_COLOR)
mel.connect_material_property(r, '', unreal.MaterialProperty.MP_ROUGHNESS)
mel.recompile_material(floor_mat)
lib.save_loaded_asset(floor_mat)


def blueprint(name, parent):
    f = unreal.BlueprintFactory()
    f.set_editor_property('parent_class', parent)
    bp = asset(name, '/Game/Gallary', unreal.Blueprint, f)
    return bp, unreal.get_default_object(lib.load_blueprint_class('/Game/Gallary/' + name))


# Play: rondvliegen met WASD en de muis, snel genoeg voor een veld van een kilometer
pawn_bp, pawn = blueprint('BP_GallaryPawn', unreal.DefaultPawn)
pawn.get_editor_property('movement_component').set_editor_property('max_speed', 6000.0)
pawn.get_editor_property('movement_component').set_editor_property('acceleration', 12000.0)
lib.save_loaded_asset(pawn_bp)
mode_bp, mode = blueprint('BP_GallaryMode', unreal.GameModeBase)
mode.set_editor_property('default_pawn_class', lib.load_blueprint_class('/Game/Gallary/BP_GallaryPawn'))
lib.save_loaded_asset(mode_bp)

if lib.does_asset_exist('/Game/PlaneGallary'):
    levels.load_level('/Game/PlaneGallary')
    acts.destroy_actors([a for a in acts.get_all_level_actors() if not isinstance(a, (unreal.WorldSettings, unreal.Brush))])
else:
    levels.new_level('/Game/PlaneGallary', False)
world = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem).get_editor_world()
world.get_world_settings().set_editor_property('default_game_mode', lib.load_blueprint_class('/Game/Gallary/BP_GallaryMode'))


def spawn(cls, loc, rot=(0, 0, 0), label=None, folder=None):
    a = acts.spawn_actor_from_class(cls, unreal.Vector(*loc), unreal.Rotator(rot[0], rot[1], rot[2]))
    if label:
        a.set_actor_label(label)
    if folder:
        a.set_folder_path(folder)
    return a


# licht en lucht
sun = spawn(unreal.DirectionalLight, (0, 0, 5000), (0, -38, 212), 'Zon', 'Licht')
sc = sun.get_component_by_class(unreal.DirectionalLightComponent)
sc.set_mobility(unreal.ComponentMobility.MOVABLE)
sc.set_editor_property('intensity', 6.0)
sc.set_editor_property('atmosphere_sun_light', True)
sc.set_editor_property('dynamic_shadow_distance_movable_light', 100000.0)
fill = spawn(unreal.DirectionalLight, (0, 0, 5000), (0, -25, 120), 'Tweede licht (schaduwkant)', 'Licht').get_component_by_class(unreal.DirectionalLightComponent)
fill.set_mobility(unreal.ComponentMobility.MOVABLE)
fill.set_editor_property('intensity', 2.0)
fill.set_editor_property('atmosphere_sun_light', False)
fill.set_editor_property('cast_shadows', False)
spawn(unreal.SkyAtmosphere, (0, 0, 0), label='Lucht', folder='Licht')
sky = spawn(unreal.SkyLight, (0, 0, 3000), label='Hemellicht', folder='Licht').get_component_by_class(unreal.SkyLightComponent)
sky.set_mobility(unreal.ComponentMobility.MOVABLE)
sky.set_editor_property('real_time_capture', True)
sky.set_editor_property('intensity', 1.6)
fog = spawn(unreal.ExponentialHeightFog, (0, 0, 0), label='Nevel', folder='Licht').get_component_by_class(unreal.ExponentialHeightFogComponent)
fog.set_editor_property('fog_density', 0.002)
spawn(unreal.VolumetricCloud, (0, 0, 0), label='Wolken', folder='Licht')
pp = spawn(unreal.PostProcessVolume, (0, 0, 0), label='Beeld', folder='Licht')
pp.set_editor_property('unbound', True)
s = pp.get_editor_property('settings')
for k, v in (('auto_exposure_bias', 0.3), ('motion_blur_amount', 0.0), ('auto_exposure_speed_up', 20.0), ('auto_exposure_speed_down', 20.0)):
    s.set_editor_property('override_' + k, True)
    s.set_editor_property(k, v)
pp.set_editor_property('settings', s)


def words(text, x, y, z, size, color, label, folder):
    a = spawn(unreal.TextRenderActor, (x, y, z), (0, 0, 0), label, folder)
    t = a.get_component_by_class(unreal.TextRenderComponent)
    t.set_editor_property('text', text)
    t.set_editor_property('world_size', size)
    t.set_editor_property('horizontal_alignment', unreal.HorizTextAligment.EHTA_CENTER)
    t.set_editor_property('vertical_alignment', unreal.VerticalTextAligment.EVRTA_TEXT_BOTTOM)
    t.set_editor_property('text_render_color', unreal.Color(color[2], color[1], color[0], 255))
    return a


# F-16 met de wielen in: een kopie zonder de losse stukken van het landingsgestel (wielen, poten, stangen, kleppen). Dat zijn de
# stukken die helemaal in een van deze blokken liggen (cm: onder de neus en rond de hoofdwielen; uitgezocht op plaatjes van het
# model), behalve de rompbak en de pylons (extra1_0).
GEAR = [[-45, -305, -10, 45, -115, 115], [-160, -60, -10, 160, 180, 150]]
# het neuswielluik zat aan de poot vast, dus zonder poot zit er een gat in de buik. Alle open randen in dit blok (cm) zijn de rand
# van dat gat; daar komt een plat luik in, in de kleur van de buik ernaast.
HOLE = [-30, -273, 85, 30, -115, 105]


def gear_up(src, dst):
    path = dst.split('.')[0]
    if lib.does_asset_exist(path):
        lib.delete_asset(path)
    m = lib.duplicate_asset(src.split('.')[0], path)
    md = m.get_static_mesh_description(0)
    slots = [str(s.material_slot_name) for s in m.static_materials]
    n = md.get_polygon_count()
    parent = list(range(n))

    def find(a):
        while parent[a] != a:
            parent[a] = parent[parent[a]]
            a = parent[a]
        return a
    owner, polys = {}, []
    for i in range(n):
        vs = [v.id_value for v in md.get_polygon_vertices(unreal.PolygonID(i))]
        polys.append((vs, slots[md.get_polygon_polygon_group(unreal.PolygonID(i)).id_value]))
        for v in vs:
            if v in owner:
                parent[find(i)] = find(owner[v])
            else:
                owner[v] = i
    pos = {}
    for v in owner:
        p = md.get_vertex_position(unreal.VertexID(v))
        pos[v] = (p.x, p.y, p.z)
    parts = {}
    for i, (vs, mat) in enumerate(polys):
        c = parts.setdefault(find(i), {'polys': [], 'lo': [1e9] * 3, 'hi': [-1e9] * 3, 'mats': set()})
        c['polys'].append(i)
        c['mats'].add(mat)
        for v in vs:
            for a in range(3):
                c['lo'][a] = min(c['lo'][a], pos[v][a])
                c['hi'][a] = max(c['hi'][a], pos[v][a])
    gone = []
    for c in parts.values():
        inside = any(all(b[a] <= c['lo'][a] and c['hi'][a] <= b[a + 3] for a in range(3)) for b in GEAR)
        if (inside and 'extra1_0' not in c['mats']) or c['mats'] == {'wheel_0'}:
            gone += c['polys']
    gone_set = set(gone)
    # rand van het gat: randen die maar bij een overgebleven vlak horen, (a, b, vlak) met a -> b zoals in dat vlak
    count, rim = {}, []
    for i, (vs, mat) in enumerate(polys):
        if i not in gone_set:
            for k in range(len(vs)):
                e = tuple(sorted((vs[k], vs[k - 1])))
                count[e] = count.get(e, 0) + 1
    for i, (vs, mat) in enumerate(polys):
        if i not in gone_set:
            for k in range(len(vs)):
                a, b = vs[k - 1], vs[k]
                if count[tuple(sorted((a, b)))] == 1 and all(HOLE[x] <= pos[v][x] <= HOLE[x + 3] for v in (a, b) for x in range(3)):
                    rim.append((a, b, i))
    rim_vs = sorted({v for a, b, i in rim for v in (a, b)})
    mid = [sum(pos[v][x] for v in rim_vs) / max(len(rim_vs), 1) for x in range(3)]
    dump = os.environ.get('GALLARY_F16_DUMP')
    if dump:
        import struct
        with open(dump, 'wb') as f:
            f.write(struct.pack('<i', 3))
            for name, tris in (('kept', [polys[i][0][:3] for i in range(n) if i not in gone_set]), ('gone', [polys[i][0][:3] for i in gone]),
                               ('lid', [(b, a, 'mid') for a, b, i in rim])):
                f.write(struct.pack('<iii', len(name), 3 * len(tris), 3 * len(tris)))
                f.write(name.encode())
                for t in tris:
                    for v in t:
                        p = mid if v == 'mid' else pos[v]
                        f.write(struct.pack('<8f', p[0], p[1], p[2], 0, 0, 0, 0, 0))
                f.write(struct.pack('<%di' % (3 * len(tris)), *range(3 * len(tris))))
    for i in gone:
        md.delete_polygon(unreal.PolygonID(i))
    # het luik: driehoeken van elke rand naar het midden, andersom dan het vlak ernaast (zelfde kant buiten), overal de kleur van
    # een punt op de rand
    if rim:
        uv = md.get_vertex_instance_uv(md.get_vertex_instance_for_polygon_vertex(unreal.PolygonID(rim[0][2]), unreal.VertexID(rim[0][0])), 0)
        group = md.get_polygon_polygon_group(unreal.PolygonID(rim[0][2]))
        c = md.create_vertex()
        md.set_vertex_position(c, unreal.Vector(*mid))
        inst = {}
        for v in rim_vs + [c.id_value]:
            inst[v] = md.create_vertex_instance(unreal.VertexID(v))
            md.set_vertex_instance_uv(inst[v], uv, 0)
        for a, b, i in rim:
            md.create_triangle(group, [inst[b], inst[a], inst[c.id_value]])
    m.build_from_static_mesh_descriptions([md])
    lib.save_loaded_asset(m)
    unreal.log('GALLARY %s: %d van de %d vlakken weg (landingsgestel), %d stukken, luik van %d randen' % (path, len(gone), n, len(parts), len(rim)))


for p in planes:
    if p.get('gear_up_of'):
        gear_up(p['gear_up_of'], p['mesh'])

# de rijen: neus naar +X, de kleinste vliegtuigen vooraan
types = []
for p in planes:
    if p['type'] not in types:
        types.append(p['type'])
x = 0.0
half = 0.0
for kind in types:
    row = [p for p in planes if p['type'] == kind]
    step = row[0]['span'] + 10.0
    width = step * (len(row) - 1)
    half = max(half, width / 2 + row[0]['span'])
    nose = row[0]['wheelbase'] + 0.12 * row[0]['length']
    folder = row[0]['typename']
    for i, p in enumerate(row):
        y = -width / 2 + step * i
        mesh = unreal.load_asset(p['mesh'])
        a = spawn(unreal.StaticMeshActor, (0, 0, 0), label='%s %s' % (p['airline'], kind), folder=folder)
        a.set_folder_path(folder)
        comp = a.static_mesh_component
        comp.set_mobility(unreal.ComponentMobility.MOVABLE)
        comp.set_static_mesh(mesh)
        t = unreal.Transform(unreal.Vector(p['loc'][0] + (x - nose) * M, p['loc'][1] + y * M, p['loc'][2]), unreal.Rotator(p['rot'][0], p['rot'][1], p['rot'][2]), unreal.Vector(*p['scale']))
        a.set_actor_transform(t, False, True)
        slots = [str(m.material_slot_name) for m in mesh.static_materials]
        if p['paint']:
            comp.set_material(slots.index('PAINT'), unreal.load_asset(p['paint']))
        # losse vlakken met een eigen kleur (de rode motoren van Corendon)
        for slot, mat in (p.get('slots') or {}).items():
            if slot in slots:
                comp.set_material(slots.index(slot), unreal.load_asset(mat))
        # losse delen (rotors en wielen van de helikopters) op hun socket
        for part in p.get('parts') or []:
            pa = spawn(unreal.StaticMeshActor, (0, 0, 0), label='%s %s %s' % (p['airline'], kind, part['name']), folder=folder)
            pa.static_mesh_component.set_mobility(unreal.ComponentMobility.MOVABLE)
            pa.static_mesh_component.set_static_mesh(unreal.load_asset(part['mesh']))
            pa.attach_to_actor(a, '', unreal.AttachmentRule.KEEP_RELATIVE, unreal.AttachmentRule.KEEP_RELATIVE, unreal.AttachmentRule.KEEP_RELATIVE, False)
            pa.set_actor_relative_location(unreal.Vector(*part['loc']), False, True)
        words(p['airline'], (x + 7) * M, y * M, 260, 260, (255, 255, 255), 'Bordje %s %s' % (p['airline'], kind), folder + '/Bordjes')
        words(p['typename'], (x + 7) * M, y * M, 110, 130, (190, 205, 220), 'Type %s %s' % (p['airline'], kind), folder + '/Bordjes')
    x -= row[0]['length'] + 32.0
back = x
words('Plane Gallary', 4500, 0, 600, 900, (255, 255, 255), 'Titel', None)
floor = spawn(unreal.StaticMeshActor, ((back / 2) * M, 0, 0), label='Vloer')
fc = floor.static_mesh_component
fc.set_static_mesh(unreal.load_asset('/Engine/BasicShapes/Plane'))
fc.set_material(0, floor_mat)
floor.set_actor_scale3d(unreal.Vector(12000, 12000, 1))
spawn(unreal.PlayerStart, (9500, 0, 1800), (0, -6, 180), 'Start')
unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem).set_level_viewport_camera_info(unreal.Vector(14500, 0, 4800), unreal.Rotator(0, -14, 180))
levels.save_current_level()
lib.save_directory('/Game/Gallary')
unreal.log('GALLARY map klaar: %d vliegtuigen, %.0f x %.0f m' % (len(planes), abs(back), half * 2))

pics = os.environ.get('GALLARY_PICS')
if not pics:
    unreal.log('GALLARY done')
else:
    cap = acts.spawn_actor_from_class(unreal.SceneCapture2D, unreal.Vector(0, 0, 10000), unreal.Rotator(0, 0, 0), True)
    cc = cap.get_component_by_class(unreal.SceneCaptureComponent2D)
    rt = unreal.RenderingLibrary.create_render_target2d(world, 1920, 1080, unreal.TextureRenderTargetFormat.RTF_RGBA8_SRGB, unreal.LinearColor(0, 0, 0, 1), False)
    cc.set_editor_property('texture_target', rt)
    cc.set_editor_property('capture_source', unreal.SceneCaptureSource.SCS_FINAL_COLOR_LDR)
    cc.set_editor_property('capture_every_frame', False)
    cc.set_editor_property('capture_on_movement', False)
    cc.set_editor_property('always_persist_rendering_state', True)
    cc.set_editor_property('fov_angle', 60)
    views = [('overzicht', (190, 0, 75), (-250, 0, 0)), ('opzij', (60, -half - 60, 70), (-320, 60, 0))]
    xx = 0.0
    for kind in types:
        row = [p for p in planes if p['type'] == kind]
        width = (row[0]['span'] + 10.0) * (len(row) - 1)
        n = max(1, math.ceil(len(row) / 3.0))
        for k in range(n):
            mid = -width / 2 + (row[0]['span'] + 10.0) * min(k * 3 + 1, len(row) - 1)
            d = row[0]['span'] * 1.4
            views.append(('%s_%d' % (kind, k), (xx + d * 0.45, mid + d * 0.95, d * 0.22), (xx - row[0]['length'] * 0.36, mid, 4.0)))
        xx -= row[0]['length'] + 32.0
    st = {'i': 0, 't': 0.0, 'n': 0}

    def aim():
        e, t = views[st['i']][1], views[st['i']][2]
        e, t = unreal.Vector(*[q * M for q in e]), unreal.Vector(*[q * M for q in t])
        cap.set_actor_location_and_rotation(e, unreal.MathLibrary.find_look_at_rotation(e, t), False, True)

    def tick(dt):
        st['t'] += dt
        st['n'] += 1
        cc.capture_scene()
        if st['t'] > (float(os.environ.get('GALLARY_WAIT', '150')) if st['i'] == 0 else 4.0) and st['n'] > 30:
            unreal.RenderingLibrary.export_render_target(world, rt, pics, 'gal_%s.png' % views[st['i']][0])
            st.update(i=st['i'] + 1, t=0.0, n=0)
            if st['i'] >= len(views):
                unreal.unregister_slate_post_tick_callback(handle)
                unreal.log('GALLARY done')
                return
            aim()
    aim()
    handle = unreal.register_slate_post_tick_callback(tick)
