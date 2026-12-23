# ops_run.sh <log> [game minutes] [slomo]: a long operation of EHAM (-game, offscreen) with every ground check on, for before/after
# measurements. First half: the normal runway rotation; second half: peak hour (18R + 18C landing). Ends with all reports.
# Memory of the run every 30 s in Saved/Logs/<log>_mem.txt (MB). Default: 60 game minutes at slomo 4 (about 15 real minutes).
source "$(dirname "${BASH_SOURCE[0]}")/env.sh"
MIN=${2:-60}; SLOMO=${3:-4}; END=$(( MIN * 60 )); HALF=$(( END / 2 ))
C="atc.CheckTaxiRules 1,slomo $SLOMO,r.MotionBlurQuality 0,ATC.After 5 ATC.GroundCheck start,ATC.After 5 ATC.RoadCheck start,ATC.After 5 ATC.RightOfWay start,ATC.After 5 ATC.OnTaxiways start"
C="$C,ATC.After 15 ATC.CheckPlanned departures,ATC.After 25 ATC.CheckPlanned landings all"
C="$C,ATC.After 60 ATC.Heli patrol,ATC.After 420 ATC.GA depart any,ATC.After 560 ATC.Tow any,ATC.After 800 ATC.Heli dsi"
C="$C,ATC.After $HALF ATC.GroundCheck,ATC.After $HALF ATC.Status,ATC.After $(( HALF + 1 )) ATC.Op runways Peak,ATC.After $(( HALF + 600 )) ATC.GA depart any"
C="$C,ATC.After $END ATC.GroundCheck,ATC.After $END ATC.RoadCheck,ATC.After $END ATC.RightOfWay,ATC.After $END ATC.OnTaxiways,ATC.After $END ATC.TaxiRules"
C="$C,ATC.After $END ATC.Routes,ATC.After $END ATC.NetworkCheck,ATC.After $END ATC.Network,ATC.After $END ATC.Status,ATC.After $(( END + 40 )) quit"
C="$C${OPS_CMDS:+,$OPS_CMDS}"   # extra commands for one run, e.g. OPS_CMDS="set TrafficDirector CrossingMarginSeconds 15"
L=Saved/Logs/$1.log; M=Saved/Logs/$1_mem.txt; rm -f $L $M
("$UE_BIN/UnrealEditor.exe" "$UPROJECT" /Game/EHAM/EHAM -game -RenderOffscreen -nohmd -ResX=1280 -ResY=720 -windowed -unattended -nosound -log=$1.log $EXTRA -ExecCmds="$C" > /dev/null 2>&1 &)
for i in $(seq 1 $(( (END / SLOMO + 600) / 30 ))); do
	sleep 30
	powershell.exe -NoProfile -Command "Get-CimInstance Win32_Process -Filter \"Name like 'UnrealEditor%'\" | Where-Object { \$_.CommandLine -like '*-log=$1.log*' } | ForEach-Object { '{0} {1:N0}' -f (Get-Date -Format HH:mm:ss), (\$_.WorkingSetSize / 1MB) }" >> $M
	grep -qE "LogExit|Fatal error" $L 2>/dev/null && break
done
sleep 3
stop_run $1
