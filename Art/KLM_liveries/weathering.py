# Lichte vervuiling op de verf (M_KLM_Paint): vage strepen in de vliegrichting, meer aan de onderkant. Parameter Dirt: 0 = schoon.
# Passagiers 0.22 tot 0.4, vracht 0.6 tot 0.8 (elke beschildering een beetje anders). Starten zoals import_bodies.py.
import unreal

lib, mel = unreal.EditorAssetLibrary, unreal.MaterialEditingLibrary
mat = unreal.load_asset('/Game/Aircraft/Fleet/KLM/M_KLM_Paint')
names = [str(n) for n in mel.get_scalar_parameter_names(mat)]
if 'Dirt' not in names:
    base = mel.get_material_property_input_node(mat, unreal.MaterialProperty.MP_BASE_COLOR)
    pin = mel.get_material_property_input_node_output_name(mat, unreal.MaterialProperty.MP_BASE_COLOR)

    def node(cls, x, y):
        return mel.create_material_expression(mat, cls, x, y)

    local = node(unreal.MaterialExpressionLocalPosition, -1400, 700)
    normal = node(unreal.MaterialExpressionVertexNormalWS, -1400, 900)
    dirt = node(unreal.MaterialExpressionScalarParameter, -1100, 1100)
    dirt.set_editor_property('parameter_name', 'Dirt')
    dirt.set_editor_property('default_value', 0.0)
    streak = node(unreal.MaterialExpressionCustom, -1100, 700)
    streak.set_editor_property('output_type', unreal.CustomMaterialOutputType.CMOT_FLOAT1)
    streak.set_editor_property('description', 'Streaks')
    streak.set_editor_property('code', '''
float3 p = Place * float3(0.011, 0.0009, 0.011);
float3 q = Place * float3(0.045, 0.006, 0.045);
float a = 0.0, w = 0.6;
for (int k = 0; k < 2; k++)
{
    float3 s = k == 0 ? p : q;
    float3 i = floor(s), f = frac(s); f = f * f * (3.0 - 2.0 * f);
    float n = 0.0;
    for (int c = 0; c < 8; c++)
    {
        float3 o = float3(c & 1, (c >> 1) & 1, (c >> 2) & 1);
        float3 h = i + o;
        float r = frac(sin(dot(h, float3(127.1, 311.7, 74.7))) * 43758.5453);
        float3 m = lerp(1.0 - f, f, o);
        n += r * m.x * m.y * m.z;
    }
    a += n * w; w = 0.4;
}
float under = saturate(0.35 - 0.8 * Up.z);
return saturate((a - 0.3) * 1.6) * (0.3 + 0.9 * under);
''')
    inputs = []
    for nm in ('Place', 'Up'):
        ci = unreal.CustomInput()
        ci.set_editor_property('input_name', nm)
        inputs.append(ci)
    streak.set_editor_property('inputs', inputs)
    mel.connect_material_expressions(local, '', streak, 'Place')
    mel.connect_material_expressions(normal, '', streak, 'Up')
    amount = node(unreal.MaterialExpressionMultiply, -800, 800)
    mel.connect_material_expressions(streak, '', amount, 'A')
    mel.connect_material_expressions(dirt, '', amount, 'B')
    grime = node(unreal.MaterialExpressionConstant3Vector, -800, 600)
    grime.set_editor_property('constant', unreal.LinearColor(0.62, 0.6, 0.56, 1))
    darker = node(unreal.MaterialExpressionMultiply, -600, 550)
    mel.connect_material_expressions(base, pin, darker, 'A')
    mel.connect_material_expressions(grime, '', darker, 'B')
    mix = node(unreal.MaterialExpressionLinearInterpolate, -350, 600)
    mel.connect_material_expressions(base, pin, mix, 'A')
    mel.connect_material_expressions(darker, '', mix, 'B')
    mel.connect_material_expressions(amount, '', mix, 'Alpha')
    mel.connect_material_property(mix, '', unreal.MaterialProperty.MP_BASE_COLOR)
    mel.recompile_material(mat)
    lib.save_loaded_asset(mat)
    unreal.log('VUIL materiaal aangepast')

CARGO = ('CLX', 'GTI', 'UPS', 'MPH', 'AZG', 'FDX', 'NCA')
for d in lib.list_assets('/Game/Aircraft/Fleet/Liveries', True) + lib.list_assets('/Game/Aircraft/Fleet/KLM', True) + ['/Game/Aircraft/Fleet/Bodies/MI_Body_Wit']:
    mi = unreal.load_asset(d)
    if not isinstance(mi, unreal.MaterialInstanceConstant):
        continue
    name = mi.get_name()
    code = name.split('_')[-1]
    cargo = code in CARGO or name.startswith('MI_b744_')
    spread = (sum(ord(c) * (i + 7) for i, c in enumerate(name)) % 100) / 100.0
    value = (0.6 + 0.2 * spread) if cargo else (0.22 + 0.18 * spread)
    mel.set_material_instance_scalar_parameter_value(mi, 'Dirt', value)
    lib.save_loaded_asset(mi)
    unreal.log('VUIL %s %.2f' % (name, value))
unreal.log('VUIL done')
