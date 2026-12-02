#!/bin/sh
# Canonical T6b self-host entry. All flags/sources come from
# tools/selfhost_manifest.json; this script only dispatches subcommands.
set -e
cd "$(dirname "$0")"

usage() {
    echo "usage: $0 {check|stage1|stage2|stage3|compare12|fixedpoint|manifest-check|gate|watch PID}"
    exit 2
}

case "${1:-}" in
    check)          exec make -s check ;;
    manifest-check) exec make -s manifest-check ;;
    stage1)         exec make -s stage1 ;;
    stage2)         exec make -s stage2 ;;
    stage3)         exec make -s stage3 ;;
    compare12)      exec make -s compare12 ;;
    fixedpoint)     exec make -s fixedpoint ;;
    gate)           exec make -s gate ;;
    watch)
        [ -n "${2:-}" ] || usage
        exec make -s watch PID="$2"
        ;;
    *) usage ;;
esac
