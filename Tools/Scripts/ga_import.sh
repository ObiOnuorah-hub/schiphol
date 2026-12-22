# ga_import.sh <log> <types>: imports Art/GA glbs (Art/GA/import_ga.py, GA_ONLY="SR22 P28A ..."), waits for "GA klaar", stops that run
source "$(dirname "${BASH_SOURCE[0]}")/env.sh"
L=Saved/Logs/$1.log; rm -f $L
(GA_ONLY="$2" "$UE_BIN/UnrealEditor-Cmd.exe" "$UPROJECT" -EnablePlugins=PythonScriptPlugin -nullrhi -unattended -nosound -nosplash -log=$1.log -ExecutePythonScript="$PROJ_WIN/Art/GA/import_ga.py" > /dev/null 2>&1 &)
wait_for $L "GA klaar|Traceback" 1800
sleep 8
stop_run $1
