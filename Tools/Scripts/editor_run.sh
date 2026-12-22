# editor_run.sh <log> <exec cmds> <done pattern> [max s]: the editor with EHAM open (offscreen) for commands that change assets
# (ATC.SetupFleet, ATC.AddRunwayRoutes ...), waits for the pattern, then stops that run. Run it alone.
source "$(dirname "${BASH_SOURCE[0]}")/env.sh"
L=Saved/Logs/$1.log; rm -f $L
("$UE_BIN/UnrealEditor.exe" "$UPROJECT" /Game/EHAM/EHAM -RenderOffscreen -nohmd -unattended -nosound -nosplash -log=$1.log -ExecCmds="$2" > /dev/null 2>&1 &)
wait_for $L "$3" ${4:-1200}
sleep 5
stop_run $1
