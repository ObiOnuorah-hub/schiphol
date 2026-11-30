# Leest vliegtuigmodellen uit naar <naam>.bin (alleen lezen)
import os, struct, unreal
HERE = os.path.dirname(os.path.abspath(__file__))
WANT = [l.split() for l in open(os.path.join(HERE, 'dump.txt')) if l.strip()]
for name, path in WANT:
    tmp = '/Game/_tmp_dump/' + name
    m = unreal.EditorAssetLibrary.duplicate_asset(path, tmp)   # alleen in het geheugen, wordt niet opgeslagen
    if m:
        ns = m.get_editor_property('nanite_settings')
        ns.set_editor_property('enabled', False)
        unreal.get_editor_subsystem(unreal.StaticMeshEditorSubsystem).set_nanite_settings(m, ns, True)
    if not m:
        unreal.log('DUMP geen %s' % path)
        continue
    b = m.get_bounding_box()
    n = m.get_num_sections(0)
    unreal.log('DUMP %s %s box %.0f %.0f %.0f .. %.0f %.0f %.0f sections %d tris %d slots %d' % (name, path, b.min.x, b.min.y, b.min.z, b.max.x, b.max.y, b.max.z, n, m.get_num_triangles(0), len(m.static_materials)))
    with open(os.path.join(HERE, name + '.bin'), 'wb') as f:
        f.write(struct.pack('<i', n))
        for i in range(n):
            v, t, nm, uv, tan = unreal.ProceduralMeshLibrary.get_section_from_static_mesh(m, 0, i)
            v = list(v); t = list(t); nm = list(nm); uv = list(uv)
            slot = m.static_materials[i] if i < len(m.static_materials) else None
            mi = slot.material_interface if slot else None
            col, tex = [], []
            if isinstance(mi, unreal.MaterialInstanceConstant):
                col = ['%s %.3f,%.3f,%.3f' % (x.parameter_info.name, x.parameter_value.r, x.parameter_value.g, x.parameter_value.b) for x in mi.get_editor_property('vector_parameter_values')][:2]
                tex = ['%s=%s' % (x.parameter_info.name, x.parameter_value.get_path_name()) for x in mi.get_editor_property('texture_parameter_values') if x.parameter_value][:2]
            if not v:
                f.write(struct.pack('<iii', 0, 0, 0))
                continue
            xs = [p.x for p in v]; ys = [p.y for p in v]; zs = [p.z for p in v]
            unreal.log('DUMP %s %d %s tris %d x %.0f..%.0f y %.0f..%.0f z %.0f..%.0f mat %s %s %s' % (name, i, slot.material_slot_name if slot else '-', len(t) // 3, min(xs), max(xs), min(ys), max(ys), min(zs), max(zs), mi.get_path_name().split('.')[0] if mi else '-', col, tex))
            nb = str(slot.material_slot_name).encode()
            f.write(struct.pack('<iii', len(nb), len(v), len(t)))
            f.write(nb)
            for p, q, u in zip(v, nm, uv):
                f.write(struct.pack('<8f', p.x, p.y, p.z, q.x, q.y, q.z, u.x, u.y))
            f.write(struct.pack('<%di' % len(t), *t))
unreal.EditorAssetLibrary.delete_directory('/Game/_tmp_dump')
unreal.log('DUMP done')
