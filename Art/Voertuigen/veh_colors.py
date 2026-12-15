# Kleuren van de voertuigen: naam -> (kleur (lineair), ruwheid, metaal, vuil). De materiaalnamen in Blender zijn deze namen.
# Gebruikt door blender_parts.py (de voorbeeldplaatjes) en import_vehicles.py (MI_Veh_<naam> in Unreal). Vuil: 1 = onderaan
# het stof en het vuil van de weg (M_Veh_Paint, tot ongeveer 0,9 m), 0 = schoon (glas, lampen).
COLORS = {
    'Wit': ((0.72, 0.73, 0.72), 0.3, 0.0, 1.0),
    'Geel': ((0.85, 0.5, 0.02), 0.3, 0.0, 1.0),
    'Blauw': ((0.02, 0.12, 0.42), 0.3, 0.0, 1.0),
    'KLMBlauw': ((0.0, 0.33, 0.72), 0.3, 0.0, 1.0),
    'Rood': ((0.55, 0.02, 0.02), 0.3, 0.0, 1.0),
    'Groen': ((0.02, 0.28, 0.1), 0.3, 0.0, 1.0),
    'Oranjerood': ((0.9, 0.13, 0.02), 0.35, 0.0, 1.0),
    'Oranje': ((1.0, 0.28, 0.01), 0.35, 0.0, 0.7),
    'Bruin': ((0.16, 0.08, 0.03), 0.7, 0.0, 1.0),
    'Lak': ((0.3, 0.31, 0.33), 0.22, 0.0, 1.0),        # personenauto: het spel kiest per auto een kleur
    'Zwart': ((0.02, 0.02, 0.022), 0.55, 0.0, 0.6),    # kunststof, bumpers, grille
    'Grijs': ((0.22, 0.23, 0.24), 0.5, 0.0, 1.0),
    'Band': ((0.018, 0.018, 0.018), 0.88, 0.0, 0.5),
    'Rubber': ((0.03, 0.03, 0.03), 0.85, 0.0, 0.5),
    'Zeil': ((0.035, 0.14, 0.36), 0.85, 0.0, 0.8),     # dekzeil van de bagagekarren
    'Lichtgeel': ((0.8, 0.66, 0.22), 0.35, 0.0, 1.0),  # de-icing
    'Donkerblauw': ((0.006, 0.014, 0.06), 0.3, 0.0, 1.0),   # marechaussee
    'Paars': ((0.045, 0.03, 0.2), 0.35, 0.0, 1.0),     # Menzies
    'Aluminium': ((0.78, 0.79, 0.8), 0.32, 1.0, 0.8),
    'Chroom': ((0.92, 0.92, 0.94), 0.1, 1.0, 0.3),
    'Glas': ((0.008, 0.011, 0.016), 0.04, 0.0, 0.0),
    'Lamp': ((0.9, 0.9, 0.82), 0.1, 0.0, 0.0),
    'Blauwlicht': ((0.02, 0.1, 0.9), 0.15, 0.0, 0.0),
}
