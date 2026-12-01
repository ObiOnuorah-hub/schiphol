# Stap 1 van Plane Gallary: alle vliegtuigen van het verkeer met hun model en beschildering, gekopieerd naar het losse project.
# Starten: UnrealEditor-Cmd.exe Import_testing_obi.uproject -EnablePlugins=PythonScriptPlugin -nullrhi -ExecutePythonScript="<dit bestand>"
import json
import os
import unreal

DEST = 'D:/PlaneGallary'
TYPES = ['E190', 'A320', 'B738', 'B788', 'B789', 'B78X', 'A333', 'A359', 'B77W', 'B77L', 'B744', 'A388']
# het eigen model van een type hoort bij deze maatschappij
OWN = {'E190': None, 'A320': 'IBS', 'B738': 'TRA', 'B788': 'NAX', 'B789': 'KLM', 'B78X': 'KLM', 'A333': 'DAL', 'A359': 'FIN', 'B77W': 'KAL', 'B77L': 'FDX', 'B744': 'CAL', 'A388': 'UAE'}
NAMES = {
    'KLM': 'KLM', 'KLC': 'KLM Cityhopper', 'TRA': 'Transavia', 'TFL': 'TUI fly', 'THY': 'Turkish Airlines', 'PGT': 'Pegasus', 'IBS': 'Iberia Express', 'EZY': 'easyJet', 'VLG': 'Vueling',
    'WZZ': 'Wizz Air', 'DLH': 'Lufthansa', 'SAS': 'SAS', 'FIE': 'FlyOne Armenia', 'NAX': 'Norwegian', 'AAL': 'American Airlines', 'UAL': 'United', 'LOT': 'LOT', 'LAN': 'LATAM', 'DAL': 'Delta',
    'CES': 'China Eastern', 'CAL': 'China Airlines', 'TSC': 'Air Transat', 'FIN': 'Finnair', 'QTR': 'Qatar Airways', 'SIA': 'Singapore Airlines', 'CPA': 'Cathay Pacific', 'UAE': 'Emirates', 'THA': 'Thai Airways',
    'HVN': 'Vietnam Airlines', 'KAL': 'Korean Air', 'ANZ': 'Air New Zealand', 'BAW': 'British Airways', 'EVA': 'EVA Air', 'FDX': 'FedEx', 'NCA': 'Nippon Cargo', 'CLX': 'Cargolux', 'GTI': 'Atlas Air', 'UPS': 'UPS',
    'MPH': 'Martinair Cargo', 'AZG': 'Silk Way West', 'CND': 'Corendon', 'AUA': 'Austrian', 'DLA': 'Air Dolomiti', 'OAW': 'Helvetic'}

planes, packages = [], set()


def add(kind, data, code, soft_mesh, offset, paint, extra=''):
    mesh = soft_mesh if isinstance(soft_mesh, unreal.StaticMesh) else unreal.load_asset(str(soft_mesh.get_path_name()) if soft_mesh else '')
    if not mesh:
        unreal.log_warning('GALLARY geen model %s %s' % (kind, code))
        return
    name = NAMES.get(code, code)
    if kind == 'B744' and code in ('CAL', 'CPA'):
        name += ' Cargo'
    t, r, s = offset.translation, offset.rotation.rotator(), offset.scale3d
    packages.add(mesh.get_path_name().split('.')[0])
    if paint:
        packages.add(paint.get_path_name().split('.')[0])
    planes.append({'type': kind, 'typename': str(data.get_editor_property('display_name')), 'airline': name + extra, 'mesh': mesh.get_path_name(), 'paint': paint.get_path_name() if paint else None,
                   'loc': [t.x, t.y, t.z], 'rot': [r.roll, r.pitch, r.yaw], 'scale': [s.x, s.y, s.z], 'span': data.get_editor_property('wingspan_m'), 'length': data.get_editor_property('length_m'), 'wheelbase': data.get_editor_property('wheelbase_m')})


for kind in TYPES:
    data = unreal.load_asset('/Game/Aircraft/%s/DA_AircraftType_%s' % (kind, kind))
    liveries = data.get_editor_property('liveries')
    if OWN[kind] and not any(l.get_editor_property('airline') == OWN[kind] and l.get_editor_property('one_in') <= 1 for l in liveries):
        add(kind, data, OWN[kind], data.get_editor_property('mesh'), data.get_editor_property('mesh_offset'), None)
    for l in liveries:
        paint = l.get_editor_property('paint')
        extra = (' 100 jaar' if paint and 'K100' in paint.get_name() else ' OrangePride') if l.get_editor_property('one_in') > 1 else ''
        add(kind, data, l.get_editor_property('airline'), l.get_editor_property('mesh'), l.get_editor_property('mesh_offset'), paint, extra)

# de Corendon-747 van het hotel (geen verkeer): dezelfde romp en plek als de geschilderde 747's, met rode motoren
cnd = unreal.load_asset('/Game/Aircraft/Fleet/Liveries/MI_b744_CND')
b744 = unreal.load_asset('/Game/Aircraft/B744/DA_AircraftType_B744')
for l in b744.get_editor_property('liveries') if cnd else []:
    m = l.get_editor_property('mesh')
    m = m if isinstance(m, unreal.StaticMesh) else unreal.load_asset(str(m.get_path_name())) if m else None
    if m and 'SM_Body_B748F' in m.get_path_name():
        add('B744', b744, 'CND', m, l.get_editor_property('mesh_offset'), cnd, ' (hotel)')
        planes[-1]['slots'] = {'NACELLE': '/Game/Aircraft/Fleet/Liveries/MI_b744_CND_Motor.MI_b744_CND_Motor'}
        packages.add('/Game/Aircraft/Fleet/Liveries/MI_b744_CND_Motor')
        break

os.makedirs(DEST + '/Content', exist_ok=True)
json.dump(planes, open(os.path.join(os.path.dirname(os.path.abspath(__file__)), 'planes.json'), 'w'), indent=1)
opt = unreal.MigrationOptions()
opt.prompt = False
opt.ignore_dependencies = False
opt.asset_conflict = unreal.AssetMigrationConflict.OVERWRITE
unreal.AssetToolsHelpers.get_asset_tools().migrate_packages(sorted(packages), DEST + '/Content', opt)
# waar hangt het nog aan vast buiten /Game
reg = unreal.AssetRegistryHelpers.get_asset_registry()
seen, todo, outside = set(), list(packages), set()
while todo:
    p = todo.pop()
    if p in seen:
        continue
    seen.add(p)
    for d in reg.get_dependencies(p, unreal.AssetRegistryDependencyOptions()) or []:
        d = str(d)
        if d.startswith('/Game/'):
            todo.append(d)
        elif not d.startswith(('/Script', '/Engine/')):
            outside.add(d)
unreal.log('GALLARY %d vliegtuigen, %d pakketten, buiten het project: %s' % (len(planes), len(seen), sorted(outside)))
unreal.log('GALLARY done')
