# Verbergt de nep-woonwijken van de map (ResidentialCluster: losse blokjes die niet op echte straten staan),
# zodat de echte OSM-huizen daar komen. Niets wordt weggegooid: FILLER=show zet ze weer aan.
# Draaien (editor dicht, maak eerst een backup van Content/EHAM/EHAM.umap):
#   UnrealEditor-Cmd.exe <uproject> -EnablePlugins=PythonScriptPlugin -nullrhi -unattended -nosplash -ExecutePythonScript=<dit bestand>
# Daarna: ATC.MapGrids 14 5 in de editor, dan buildings.js, meshes.js en import_scenery.py opnieuw.
import os
import re
import unreal

MAP = '/Game/EHAM/EHAM'
KEEP = ('ResidentialCluster3216',)   # ligt 16-18 km naar het zuiden, buiten de OSM-data
TAG = 'ATCHiddenFiller'
show = os.environ.get('FILLER') == 'show'

unreal.EditorLoadingAndSavingUtils.load_map(MAP)
count = 0
for a in unreal.get_editor_subsystem(unreal.EditorActorSubsystem).get_all_level_actors():
    label = a.get_actor_label()
    if not re.match(r'^(pasted__)?ResidentialCluster\d+$', label) or label in KEEP:
        continue
    a.modify()
    a.root_component.set_visibility(show, True)
    a.set_actor_hidden_in_game(not show)
    a.set_actor_enable_collision(show)
    tags = [t for t in a.tags if str(t) != TAG]
    if not show:
        tags.append(TAG)
    a.tags = tags
    count += 1
unreal.EditorLoadingAndSavingUtils.save_dirty_packages(True, True)
unreal.log('FILLER %s: %d actors' % ('shown' if show else 'hidden', count))
