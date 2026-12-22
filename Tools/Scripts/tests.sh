# tests.sh <log> [tests]: runs the automation tests (default ATCSim) headless and prints "success X of Y" and the failures
source "$(dirname "${BASH_SOURCE[0]}")/env.sh"
L=Saved/Logs/$1.log; rm -f $L
("$UE_BIN/UnrealEditor-Cmd.exe" "$UPROJECT" -ExecCmds="Automation RunTests ${2:-ATCSim};Quit" -TestExit="Automation Test Queue Empty" -nullrhi -nosound -unattended -nosplash -FORCELOGFLUSH -log=$1.log > /dev/null 2>&1 &)
sleep 25
for i in $(seq 1 400); do powershell.exe -NoProfile -Command "if (Get-CimInstance Win32_Process -Filter \"Name like 'UnrealEditor%'\" | Where-Object { \$_.CommandLine -like '*$1.log*' }) { exit 0 } else { exit 1 }" || break; grep -q "Fatal error" $L && break; sleep 4; done; sleep 2
stop_run $1
echo "success: $(grep -c 'Result={Success}' $L) of $(grep -c 'Result={' $L)"; grep -E "Result=\{" $L | grep -v Success | sed 's/.*LogAutomationController: //' | cut -c1-160; grep -c "Fatal error" $L
