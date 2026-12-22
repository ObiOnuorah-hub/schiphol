# build.sh [lines]: builds the editor (Import_testing_obiEditor, Development). Close the Unreal editor first.
source "$(dirname "${BASH_SOURCE[0]}")/env.sh"
"$(cygpath -u "$UE_ROOT")/Engine/Build/BatchFiles/Build.bat" Import_testing_obiEditor Win64 Development -Project="$UPROJECT" -WaitMutex -NoHotReload -NoHotReloadFromIDE 2>&1 | grep -E "error|warning C|Result|Unable|Total execution|LNK" | head -${1:-40}
