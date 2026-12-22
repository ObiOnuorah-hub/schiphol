# game_run.sh <log> <exec cmds> <done pattern> [max s]: plays EHAM (-game, offscreen 1280x720), waits for the pattern, then stops that run.
# Commands comma-separated, e.g. "slomo 4,ATC.After 60 ATC.Shot test,ATC.After 70 quit" and pattern "LogExit". Screenshots: Saved/Screenshots/ATC
source "$(dirname "${BASH_SOURCE[0]}")/env.sh"
L=Saved/Logs/$1.log; rm -f $L
("$UE_BIN/UnrealEditor.exe" "$UPROJECT" /Game/EHAM/EHAM -game -RenderOffscreen -nohmd -ResX=1280 -ResY=720 -windowed -unattended -nosound -log=$1.log $EXTRA -ExecCmds="$2" > /dev/null 2>&1 &)
wait_for $L "$3" ${4:-900}
sleep 3
stop_run $1
