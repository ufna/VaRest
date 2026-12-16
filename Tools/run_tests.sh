#!/usr/bin/env bash
# Linux compatibility entry point. The portable runner accepts an already built
# project and engine on Windows, macOS and Linux. Preserve the legacy build
# default only for the Linux host and refuse a build under an open editor.
set -euo pipefail

export VAREST_ENGINE="${VAREST_ENGINE:-/w/Unreal/UnrealEngine}"
project="${VAREST_PROJECT:-${VAREST_HOST:-/w/Unreal/VaRestHost}/VaRestHost.uproject}"
tools_dir="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
command -v python3 >/dev/null || { echo "run_tests: python3 is required" >&2; exit 2; }
build=1
selections=0
args=()
for arg in "$@"; do
    case "$arg" in
        --no-build) build=0 ;;
        --json) args+=("$arg") ;;
        --smoke) args+=("$arg"); ((++selections)) ;;
        --) ;;
        -*) echo "run_tests: unknown option $arg" >&2; exit 2 ;;
        *) args+=("$arg"); ((++selections)) ;;
    esac
done
if (( selections > 1 )); then
    echo "run_tests: choose --smoke or a single automation filter" >&2
    exit 2
fi
if (( build )) && [[ ! -f "$project" ]]; then
    echo "run_tests: host project not found: $project" >&2
    exit 2
fi
# Linux truncates the process name to 15 characters.
if pgrep -x 'UnrealEditor|UnrealEditor-Cm' >/dev/null; then
    echo "run_tests: an editor is running" >&2
    exit 2
fi
if (( build )); then
    [[ -z "${VAREST_PROJECT:-}" ]] || { echo "run_tests: build custom targets separately, then use --no-build" >&2; exit 2; }
    "$VAREST_ENGINE/Engine/Build/BatchFiles/Linux/Build.sh" VaRestHostEditor Linux Development \
        -project="$project" >&2 || { echo "run_tests: build failed" >&2; exit 2; }
fi
exec python3 -I "$tools_dir/run_tests.py" --project "$project" "${args[@]}"
