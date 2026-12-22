# env.sh: paths for the other scripts (they source this). Unreal somewhere else? Set UE_ROOT first, e.g. UE_ROOT="E:/UE_5.6".
export MSYS_NO_PATHCONV=1
PROJ_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
PROJ_WIN="$(cygpath -m "$PROJ_DIR")"
UPROJECT="$PROJ_WIN/Import_testing_obi.uproject"
UE_ROOT="${UE_ROOT:-D:/UE_5.6}"
UE_BIN="$(cygpath -u "$UE_ROOT")/Engine/Binaries/Win64"
cd "$PROJ_DIR"

# stop_run <log>: stops only the Unreal process started with this -log name (never other Unreal windows)
stop_run() {
	powershell.exe -NoProfile -Command "Get-CimInstance Win32_Process -Filter \"Name like 'UnrealEditor%'\" | Where-Object { \$_.CommandLine -like '*-log=$1.log*' } | ForEach-Object { Stop-Process -Id \$_.ProcessId -Force; 'stopped' }"
}

# wait_for <log file> <pattern> <max s>: waits until the pattern (or a fatal error) is in the log
wait_for() {
	for i in $(seq 1 $(( $3 / 5 ))); do sleep 5; [ -f "$1" ] && grep -qE "$2|Fatal error" "$1" && break; done
}
