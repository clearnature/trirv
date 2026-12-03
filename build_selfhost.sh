#!/bin/sh
# Canonical T6b self-host build entry (POSIX sh, no Python in the build path).
#
# 所有 flags / 源文件顺序 / VM / 步数上限来自 tools/selfhost_manifest.json；
# 本脚本只做：preflight -> 精确输入缓存 -> 调 VM -> 进度监视 -> SHA。
#
# 用法：
#   ./build_selfhost.sh --compiler tmp/probe/nc_v11.trv --out tmp/probe/stage1.trv
#   ./build_selfhost.sh --compiler A.trv --out B.trv --vm tmp/probe/trirv_vm_s
#   ./build_selfhost.sh --compiler A.trv --out B.trv --no-cache
#   ./build_selfhost.sh --compiler A.trv --version
#   ./build_selfhost.sh --compare A.trv B.trv
#   ./build_selfhost.sh --check --compiler A.trv
#   ./build_selfhost.sh --seed [--out tmp/probe/seed.trv]
#   ./build_selfhost.sh --parallel [--jobs N] --compiler SEED --out STAGE
#
# 环境：TRV_STACK_POISON / TRV_HEAP_POISON / TRV_PROFILE* 会进入缓存键。
# 依赖：jq（解析 manifest）、shasum、lsof（进度可选）。
set -eu

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
MANIFEST=${MANIFEST:-"$ROOT/tools/selfhost_manifest.json"}
JQ=${JQ:-jq}
COMPILER=
OUT=
VM=
STEPS=
PROGRESS=
NO_CACHE=0
MODE=build
CMP_A=
CMP_B=
WATCH_PID=
PARALLEL=0
JOBS=

usage() {
    awk 'NR > 1 && /^#/ { sub(/^# ?/, ""); print; next } NR > 1 { exit }' "$0"
}

die() { echo "error: $*" >&2; exit 2; }

# 兼容旧入口：build_selfhost.sh stage1|stage2|stage3|check|...
if [ $# -gt 0 ]; then
    case $1 in
        stage1|stage2|stage3|compare12|fixedpoint|check|manifest-check|gate|seed)
            exec make -s "$1" ;;
        watch)
            [ $# -ge 2 ] || die "watch needs a PID"
            exec "$0" --watch-pid "$2" ;;
    esac
fi

while [ $# -gt 0 ]; do
    case $1 in
        --compiler) shift; [ $# -gt 0 ] || die "--compiler needs a value"; COMPILER=$1 ;;
        --out)      shift; [ $# -gt 0 ] || die "--out needs a value"; OUT=$1 ;;
        --vm)       shift; [ $# -gt 0 ] || die "--vm needs a value"; VM=$1 ;;
        --manifest) shift; [ $# -gt 0 ] || die "--manifest needs a value"; MANIFEST=$1 ;;
        --steps)    shift; [ $# -gt 0 ] || die "--steps needs a value"; STEPS=$1 ;;
        --progress) shift; [ $# -gt 0 ] || die "--progress needs a value"; PROGRESS=$1 ;;
        --no-cache) NO_CACHE=1 ;;
        --parallel) PARALLEL=1 ;;
        --jobs)     shift; [ $# -gt 0 ] || die "--jobs needs a value"; JOBS=$1 ;;
        --seed)     MODE=seed ;;
        --check)    MODE=check ;;
        --version)  MODE=version ;;
        --watch-pid) shift; [ $# -gt 0 ] || die "--watch-pid needs a value"; MODE=watch; WATCH_PID=$1 ;;
        --compare)  shift; [ $# -ge 2 ] || die "--compare needs A B"; MODE=compare; CMP_A=$1; CMP_B=$2; shift ;;
        -h|--help)  usage; exit 0 ;;
        *)          die "unknown argument: $1" ;;
    esac
    shift
done

[ -f "$MANIFEST" ] || die "manifest not found: $MANIFEST"
command -v "$JQ" >/dev/null 2>&1 || die "jq is required for manifest parsing"

# manifest 数据（数组按换行读取；当前 flags/sources 无空格）
FLAGS=$(jq -r '.build.flags[]' "$MANIFEST")
SOURCES=$(jq -r '.build.sources[]' "$MANIFEST")
[ -n "$STEPS" ] || STEPS=$(jq -r '.build.steps' "$MANIFEST")
[ -n "$PROGRESS" ] || PROGRESS=$(jq -r '.build.progress_sec // 0' "$MANIFEST")
[ -n "$VM" ] || VM=$(jq -r '.build.vm' "$MANIFEST")
case $VM in /*) ;; *) VM="$ROOT/$VM" ;; esac
PAR_SOURCES=$(jq -r '.build.parallel.sources[]?' "$MANIFEST")
PAR_REMOVE=$(jq -r '.build.parallel.flags_remove[]?' "$MANIFEST")
PAR_ADD=$(jq -r '.build.parallel.flags_add[]?' "$MANIFEST")
[ -n "$JOBS" ] || JOBS=$(jq -r '.build.parallel.jobs // 8' "$MANIFEST")

if [ "$MODE" = watch ]; then
    [ -n "$WATCH_PID" ] || die "--watch-pid needs a PID"
    last=
    while kill -0 "$WATCH_PID" 2>/dev/null; do
        cur=$(lsof -p "$WATCH_PID" 2>/dev/null | awk -v root="$ROOT/" \
              '$NF ~ /\.c$/ {print $NF}' | sed "s#^$ROOT/##" | tail -1)
        if [ -n "$cur" ] && [ "$cur" != "$last" ]; then
            echo "[watch] file $cur" >&2
            last=$cur
        fi
        sleep 2
    done
    exit 0
fi

hash_file() {
    shasum -a 256 "$1" | awk '{print $1}'
}

# 并行模式：tabula rasa flags = build.flags - flags_remove + flags_add
if [ "$PARALLEL" = 1 ]; then
    [ -n "$PAR_SOURCES" ] || die "manifest has no build.parallel.sources"
    PFLAGS=
    oldifs=$IFS
    IFS='
'
    for f in $FLAGS; do
        skip=0
        for r in $PAR_REMOVE; do
            [ "$f" = "$r" ] && skip=1
        done
        [ "$skip" = 1 ] || PFLAGS="${PFLAGS}${PFLAGS:+
}$f"
    done
    for a in $PAR_ADD; do
        PFLAGS="${PFLAGS}${PFLAGS:+
}$a"
    done
    IFS=$oldifs
fi

if [ "$MODE" = seed ]; then
    HOST_TCC=$(jq -r '.build.seed_build.host_compiler // "tinycc/trirv-tcc"' "$MANIFEST")
    case $HOST_TCC in /*) ;; *) HOST_TCC="$ROOT/$HOST_TCC" ;; esac
    [ -x "$HOST_TCC" ] || die "host seed compiler not found: $HOST_TCC"
    [ -n "$OUT" ] || OUT=$(jq -r '.build.seed_build.output // "tmp/probe/seed.trv"' "$MANIFEST")
    case $OUT in /*) OUT_ABS=$OUT ;; *) OUT_ABS="$ROOT/$OUT" ;; esac
    OUT_GUEST=${OUT_ABS#"$ROOT"/}
    case $OUT_GUEST in "$OUT_ABS"|..*) die "output must be inside repo: $OUT" ;; esac
    mkdir -p "$(dirname "$OUT_ABS")"
    oldifs=$IFS
    IFS='
'
    for s in $SOURCES; do
        [ -f "$ROOT/$s" ] || die "missing source: $s"
    done
    IFS=$oldifs
    SEED_ENV=$(jq -r '.build.seed_build.env // {} | to_entries[] | "\(.key)=\(.value)"' "$MANIFEST")
    LOG="$ROOT/tmp/seed_build.$$.log"
    : > "$LOG"
    echo "[seed] host=$HOST_TCC out=$OUT_GUEST"
    oldifs=$IFS
    IFS='
'
    (
        for kv in $SEED_ENV; do export "$kv"; done
        # shellcheck disable=SC2086
        "$HOST_TCC" $FLAGS $SOURCES -o "$OUT_GUEST" >"$LOG" 2>&1
    )
    RC=$?
    IFS=$oldifs
    if [ "$RC" -ne 0 ] || [ ! -f "$OUT_ABS" ]; then
        echo "seed build failed rc=$RC out=$OUT_GUEST" >&2
        tail -20 "$LOG" >&2
        exit 1
    fi
    echo "built $OUT_GUEST size=$(wc -c < "$OUT_ABS" | tr -d ' ') sha256=$(hash_file "$OUT_ABS")"
    exit 0
fi

[ -n "$COMPILER" ] || die "--compiler is required"
case $COMPILER in /*) ;; *) COMPILER="$ROOT/$COMPILER" ;; esac
[ -f "$COMPILER" ] || die "compiler not found: $COMPILER"
[ -x "$VM" ] || die "vm not found: $VM"

if [ "$PARALLEL" = 1 ]; then
    BUILD_SOURCES=$PAR_SOURCES
    BUILD_FLAGS=$PFLAGS
    [ -n "$JOBS" ] && [ "$JOBS" -gt 0 ] 2>/dev/null || die "bad --jobs: $JOBS"
else
    BUILD_SOURCES=$SOURCES
    BUILD_FLAGS=$FLAGS
fi

preflight() {
    [ -f "$COMPILER" ] || die "compiler not found: $COMPILER"
    [ -x "$VM" ] || die "vm not found: $VM"
    oldifs=$IFS
    IFS='
'
    for s in $BUILD_SOURCES; do
        [ -f "$ROOT/$s" ] || die "missing source: $s"
    done
    IFS=$oldifs
    # -I 目录预检
    prev=
    IFS='
'
    for f in $BUILD_FLAGS; do
        if [ "$prev" = "-I" ]; then
            [ -d "$ROOT/$f" ] || die "missing include dir: $f"
        fi
        prev=$f
    done
    IFS=$oldifs
}

cache_key() {
    out_guest=$1
    keyfile="$ROOT/tmp/selfhost_cache/key.$$"
    mkdir -p "$(dirname "$keyfile")"
    : > "$keyfile"
    {
        echo "compiler $(hash_file "$COMPILER")"
        echo "vm $(hash_file "$VM")"
        echo "mode $MODE parallel=$PARALLEL"
        echo "flags:"
        printf '%s\n' "$BUILD_FLAGS"
        echo "sources:"
        for s in $BUILD_SOURCES; do echo "$s $(hash_file "$ROOT/$s")"; done
        echo "out $out_guest"
        for k in TRV_BINARY_INT TRV_BINARY_CHAR TRV_NO_HW_DIV \
                 TRV_STACK_POISON TRV_HEAP_POISON TRV_PROFILE \
                 TRV_PROFILE_SAMPLE TRV_PROFILE_OUT; do
            eval "v=\${$k-}"
            echo "env $k=$v"
        done
    } >> "$keyfile"
    hash_file "$keyfile"
    rm -f "$keyfile"
}

if [ "$MODE" = compare ]; then
    [ -f "$CMP_A" ] || die "missing $CMP_A"
    [ -f "$CMP_B" ] || die "missing $CMP_B"
    ha=$(hash_file "$CMP_A"); hb=$(hash_file "$CMP_B")
    echo "A $CMP_A size=$(wc -c < "$CMP_A" | tr -d ' ') sha256=$ha"
    echo "B $CMP_B size=$(wc -c < "$CMP_B" | tr -d ' ') sha256=$hb"
    if [ "$ha" = "$hb" ]; then
        echo "FIXED-POINT: byte-identical"
        exit 0
    fi
    echo "DIFF: not byte-identical"
    exit 1
fi

if [ "$MODE" = version ]; then
    "$VM" -m 10000000 "$COMPILER" -- --version
    exit $?
fi

preflight
if [ "$MODE" = check ]; then
    echo "preflight: ok"
    exit 0
fi

[ -n "$OUT" ] || die "--out is required"
case $OUT in /*) OUT_ABS=$OUT ;; *) OUT_ABS="$ROOT/$OUT" ;; esac
OUT_GUEST=${OUT_ABS#"$ROOT"/}
case $OUT_GUEST in "$OUT_ABS"|..*) die "output must be inside repo: $OUT" ;; esac
mkdir -p "$(dirname "$OUT_ABS")"

KEY=$(cache_key "$OUT_GUEST")
CACHE_DIR="$ROOT/tmp/selfhost_cache"
CACHE_FILE="$CACHE_DIR/$KEY.trv"
if [ "$NO_CACHE" = 0 ] && [ -f "$CACHE_FILE" ]; then
    cp "$CACHE_FILE" "$OUT_ABS"
    echo "[cache] hit key=$(printf '%s' "$KEY" | cut -c1-16) -> $OUT_GUEST"
    echo "built $OUT_GUEST size=$(wc -c < "$OUT_ABS" | tr -d ' ') sha256=$(hash_file "$OUT_ABS")"
    exit 0
fi

if [ "$PARALLEL" = 1 ]; then
    OBJDIR="$ROOT/tmp/selfhost_obj/$KEY"
    OBJDIR_REL=${OBJDIR#"$ROOT"/}
    rm -rf "$OBJDIR"
    mkdir -p "$OBJDIR"
    LOG="$ROOT/tmp/selfhost_parallel.$$.log"
    : > "$LOG"
    echo "[parallel] out=$OUT_GUEST compiler=$COMPILER vm=$VM jobs=$JOBS"
    i=0
    OBJS=
    oldifs=$IFS
    IFS='
'
    for src in $BUILD_SOURCES; do
        i=$((i + 1))
        name=$(printf '%02d_%s' "$i" "$(basename "$src" .c)")
        # shellcheck disable=SC2086
        ( "$VM" -m "$STEPS" "$COMPILER" -- $BUILD_FLAGS -c \
            -o "$OBJDIR_REL/$name.trvo" "$src" >"$OBJDIR/$name.log" 2>&1;
          echo $? > "$OBJDIR/$name.rc" ) &
        if [ $((i % JOBS)) -eq 0 ]; then
            wait
            echo "[parallel] batch $((i / JOBS)) done" >&2
        fi
    done
    wait
    IFS=$oldifs
    bad=0
    i=0
    IFS='
'
    for src in $BUILD_SOURCES; do
        i=$((i + 1))
        name=$(printf '%02d_%s' "$i" "$(basename "$src" .c)")
        rc=1
        [ -f "$OBJDIR/$name.rc" ] && rc=$(cat "$OBJDIR/$name.rc")
        [ -f "$OBJDIR/$name.trvo" ] || rc=1
        if [ "$rc" -ne 0 ]; then
            bad=1
            echo "parallel compile failed: $src" >&2
            tail -20 "$OBJDIR/$name.log" >&2 || true
        fi
        OBJS="$OBJS $OBJDIR_REL/$name.trvo"
    done
    IFS=$oldifs
    if [ "$bad" -ne 0 ]; then
        echo "parallel build failed (objects in $OBJDIR)" >&2
        exit 1
    fi
    # shellcheck disable=SC2086
    if ! "$VM" -m "$STEPS" "$COMPILER" -- -o "$OUT_GUEST" $OBJS >"$LOG" 2>&1; then
        echo "parallel link failed" >&2
        tail -20 "$LOG" >&2
        exit 1
    fi
    if [ ! -f "$OUT_ABS" ]; then
        echo "parallel link produced no output" >&2
        exit 1
    fi
    if [ "$NO_CACHE" = 0 ]; then
        mkdir -p "$CACHE_DIR"
        cp "$OUT_ABS" "$CACHE_FILE.tmp.$$"
        mv "$CACHE_FILE.tmp.$$" "$CACHE_FILE"
        echo "[cache] store key=$(printf '%s' "$KEY" | cut -c1-16)"
    fi
    echo "built $OUT_GUEST size=$(wc -c < "$OUT_ABS" | tr -d ' ') sha256=$(hash_file "$OUT_ABS")"
    exit 0
fi

LOG="$ROOT/tmp/selfhost_build.$$.log"
: > "$LOG"
echo "[build] out=$OUT_GUEST"
echo "[build] compiler=$COMPILER"
echo "[build] vm=$VM"

# 以换行分隔展开 flags/sources；当前 manifest 不含空格路径。
oldifs=$IFS
IFS='
'
# shellcheck disable=SC2086
TRV_PROGRESS_SEC=$PROGRESS "$VM" -m "$STEPS" "$COMPILER" -- $FLAGS $SOURCES \
    -o "$OUT_GUEST" >"$LOG" 2>&1 &
PID=$!
IFS=$oldifs

watch_files() {
    last=
    while kill -0 "$PID" 2>/dev/null; do
        cur=$(lsof -p "$PID" 2>/dev/null | awk -v root="$ROOT/" '$NF ~ /\.c$/ {print $NF}' \
              | sed "s#^$ROOT/##" | tail -1)
        if [ -n "$cur" ] && [ "$cur" != "$last" ]; then
            echo "[build] file $cur" >&2
            last=$cur
        fi
        sleep 3
    done
}
watch_files &
WPID=$!

if wait "$PID"; then RC=0; else RC=$?; fi
wait "$WPID" 2>/dev/null || true

if [ "$RC" -ne 0 ] || [ ! -f "$OUT_ABS" ]; then
    echo "build failed rc=$RC out=$OUT_GUEST" >&2
    tail -20 "$LOG" >&2
    exit 1
fi

if [ "$NO_CACHE" = 0 ]; then
    mkdir -p "$CACHE_DIR"
    cp "$OUT_ABS" "$CACHE_FILE.tmp.$$"
    mv "$CACHE_FILE.tmp.$$" "$CACHE_FILE"
    echo "[cache] store key=$(printf '%s' "$KEY" | cut -c1-16)"
fi
echo "built $OUT_GUEST size=$(wc -c < "$OUT_ABS" | tr -d ' ') sha256=$(hash_file "$OUT_ABS")"
