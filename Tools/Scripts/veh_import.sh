# veh_import.sh <log> <names>: imports Art/Voertuigen glbs (import_vehicles.py, VEH_ONLY="TankwagenGAJet ..."), waits for "VEH done", stops that run
source "$(dirname "${BASH_SOURCE[0]}")/env.sh"
L=Saved/Logs/$1.log; rm -f $L
(VEH_ONLY="$2" "$UE_BIN/UnrealEditor-Cmd.exe" "$UPROJECT" -EnablePlugins=PythonScriptPlugin -nullrhi -unattended -nosound -nosplash -log=$1.log -ExecutePythonScript="$PROJ_WIN/Art/Voertuigen/import_vehicles.py" > /dev/null 2>&1 &)
wait_for $L "VEH done|Traceback" 1800
sleep 8
stop_run $1
