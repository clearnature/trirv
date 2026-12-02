#!/bin/sh
# build_native_selfhost.sh — TinyCC mob 分支 M2/ARM64 原生三段式自举
#
# 不切换、不污染 TriRV 的 tinycc 子模块：默认从 tinycc 仓库的
# upstream/mob 建一个 detached worktree 到 tmp/native/tinycc-mob。
#
# 三段式：
#   stage0: 宿主 clang 编译 mob tcc.c              （种子）
#   stage1: stage0 tcc 编译 tcc.c                 （第一次自举）
#   stage2: stage1 tcc 编译 tcc.c                 （第二次自举）
#   stage3: stage2 tcc 编译 tcc.c                 （第三次自举）
# 判据：stage1 ≡ stage2 ≡ stage3（完整文件字节相等）。
#
# 注意：macOS 的 tccmacho 会把输出文件名写进 ad-hoc 代码签名标识，
# 所以三代必须用相同的 basename（s1/tcc、s2/tcc、s3/tcc），否则
# 只有签名字符串不同，会误报“不相等”。
#
# 用法：
#   ./build_native_selfhost.sh
#   ./build_native_selfhost.sh --update --clean
#   JOBS=8 ./build_native_selfhost.sh
#   NATIVE_OUT=/path/to/out ./build_native_selfhost.sh
#
# 选项：
#   --update        fetch 并 checkout REF 到 worktree
#   --ref REF       分支/提交（默认 upstream/mob；也可 origin/mob）
#   --reconfigure   强制重新运行 configure
#   --clean         删除输出目录后重跑
#   --jobs N        make 并行度（默认 CPU 数）
#   --out DIR       输出目录（默认 tmp/native/out）
#   -h, --help      显示帮助
set -eu

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
TINYCC_REPO=${TINYCC_REPO:-"$ROOT/tinycc"}
WORK=${NATIVE_WORK:-"$ROOT/tmp/native"}
SRC=${NATIVE_TCC_SRC:-"$WORK/tinycc-mob"}
OUT=${NATIVE_OUT:-"$WORK/out"}
REF=${NATIVE_TCC_REF:-upstream/mob}
JOBS=${JOBS:-$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 4)}
CC=${CC:-clang}

UPDATE=0
RECONFIG=0
CLEAN=0

usage() {
    awk 'NR > 1 { if ($0 == "set -eu") exit; sub(/^# ?/, ""); print }' "$0"
}

die() {
    echo "error: $*" >&2
    exit 1
}

while [ $# -gt 0 ]; do
    case $1 in
        --update)      UPDATE=1 ;;
        --ref)         shift; [ $# -gt 0 ] || die "--ref 需要参数"; REF=$1 ;;
        --ref=*)       REF=${1#*=} ;;
        --reconfigure) RECONFIG=1 ;;
        --clean)       CLEAN=1 ;;
        --jobs)        shift; [ $# -gt 0 ] || die "--jobs 需要参数"; JOBS=$1 ;;
        --jobs=*)      JOBS=${1#*=} ;;
        --out)         shift; [ $# -gt 0 ] || die "--out 需要参数"; OUT=$1 ;;
        --out=*)       OUT=${1#*=} ;;
        -h|--help)     usage; exit 0 ;;
        *)             die "未知参数: $1" ;;
    esac
    shift
done

[ -n "$JOBS" ] || die "JOBS 为空"
[ -d "$TINYCC_REPO/.git" ] || die "找不到 tinycc 仓库: $TINYCC_REPO"

OS=$(uname -s)
ARCH=$(uname -m)
[ "$OS" = Darwin ] || die "此脚本面向 macOS，当前 OS=$OS；mob 的其他平台请直接 make"
[ "$ARCH" = arm64 ] || die "此脚本面向 Apple Silicon（arm64），当前 ARCH=$ARCH"

mkdir -p "$WORK" "$OUT"
[ "$CLEAN" = 1 ] && rm -rf "$OUT"
mkdir -p "$OUT"

# ---- 1. 准备 mob worktree（不碰子模块当前 trirv 分支） ----
fetch_ref() {
    case $REF in
        */*) git -C "$TINYCC_REPO" fetch "${REF%%/*}" "${REF#*/}" ;;
        *)   git -C "$TINYCC_REPO" fetch upstream "$REF" ;;
    esac
}

if [ ! -e "$SRC/.git" ]; then
    if ! git -C "$TINYCC_REPO" rev-parse --verify "$REF" >/dev/null 2>&1; then
        echo "[native] fetch $REF"
        fetch_ref
    fi
    echo "[native] worktree $SRC <- $REF"
    git -C "$TINYCC_REPO" worktree add --detach "$SRC" "$REF"
elif [ "$UPDATE" = 1 ]; then
    echo "[native] update $SRC <- $REF"
    fetch_ref
    git -C "$SRC" checkout --detach "$REF"
fi

MOB_COMMIT=$(git -C "$SRC" rev-parse HEAD)
MOB_SUBJECT=$(git -C "$SRC" log -1 --format='%s')
echo "[native] mob $MOB_COMMIT $MOB_SUBJECT"

# ---- 2. configure + 宿主 stage0 ----
if [ "$RECONFIG" = 1 ] || [ ! -f "$SRC/config.mak" ]; then
    echo "[native] configure (CC=$CC)"
    ( cd "$SRC" && ./configure --cc="$CC" --prefix="$SRC/install" ) \
        > "$OUT/configure.log" 2>&1 || {
            cat "$OUT/configure.log" >&2
            die "configure 失败"
        }
fi

echo "[native] make clean + make -j$JOBS (stage0 by $CC)"
( cd "$SRC" && make clean ) > "$OUT/clean.log" 2>&1 || true
( cd "$SRC" && /usr/bin/time -p make -j"$JOBS" ) > "$OUT/build.log" 2>&1 || {
    tail -40 "$OUT/build.log" >&2
    die "stage0 构建失败"
}

STAGE0="$SRC/tcc"
[ -x "$STAGE0" ] || die "stage0 未生成: $STAGE0"
STAGE0_VERSION=$("$STAGE0" -v 2>&1 | head -1)
echo "[native] $STAGE0_VERSION"

# ---- 3. 三段式自举 ----
# 三代产物使用相同 basename "tcc"，避免 Mach-O 代码签名标识随文件名变化。
stage_compile() {
    label=$1
    compiler=$2
    dest=$3
    log="$OUT/$label.log"
    mkdir -p "$(dirname "$dest")"
    echo "[native] $label: $compiler -> $dest"
    # 在 $SRC 内用相对路径编译，避免把 worktree 绝对路径写进 DWARF。
    if ! ( cd "$SRC" && /usr/bin/time -p "$compiler" \
        -B. -I. -DONE_SOURCE=1 \
        tcc.c -o "$dest" -lm -ldl -lpthread ) \
        > "$log.out" 2> "$log"; then
        echo "---- $label stderr ----" >&2
        cat "$log" >&2
        die "$label 编译失败"
    fi
    [ -x "$dest" ] || die "$label 未生成可执行文件: $dest"
}

stage_compile s1 "$STAGE0" "$OUT/s1/tcc"
stage_compile s2 "$OUT/s1/tcc" "$OUT/s2/tcc"
stage_compile s3 "$OUT/s2/tcc" "$OUT/s3/tcc"

time_field() {
    awk -v k="$2" '$1 == k { print $2; exit }' "$1" 2>/dev/null || echo "-"
}

real_time() {
    time_field "$1" real
}

size_of() {
    wc -c < "$1" | tr -d ' '
}

hash_of() {
    if command -v shasum >/dev/null 2>&1; then
        shasum -a 256 "$1" | awk '{print $1}'
    else
        sha256sum "$1" | awk '{print $1}'
    fi
}

# ---- 4. 功能冒烟：三代各编译并运行同一个 hello.c ----
cat > "$OUT/hello.c" <<'EOF'
#include <stdio.h>
int main(void)
{
    printf("native-selfhost-ok\n");
    return 0;
}
EOF

HELLO_STATUS=ok
for s in s1 s2 s3; do
    "$OUT/$s/tcc" -B"$SRC" -I"$SRC" "$OUT/hello.c" -o "$OUT/$s/hello" \
        > "$OUT/$s/hello.log" 2>&1 || {
            cat "$OUT/$s/hello.log" >&2
            HELLO_STATUS="fail($s compile)"
            continue
        }
    got=$("$OUT/$s/hello" 2>/dev/null || true)
    [ "$got" = "native-selfhost-ok" ] || HELLO_STATUS="fail($s run: $got)"
done

# ---- 5. 固定点判定与报告 ----
FIXED=no
if cmp -s "$OUT/s1/tcc" "$OUT/s2/tcc" && cmp -s "$OUT/s2/tcc" "$OUT/s3/tcc"; then
    FIXED=yes
fi

S1_HASH=$(hash_of "$OUT/s1/tcc")
S2_HASH=$(hash_of "$OUT/s2/tcc")
S3_HASH=$(hash_of "$OUT/s3/tcc")
S1_SIZE=$(size_of "$OUT/s1/tcc")
S2_SIZE=$(size_of "$OUT/s2/tcc")
S3_SIZE=$(size_of "$OUT/s3/tcc")
S0_REAL=$(real_time "$OUT/build.log")
S1_REAL=$(real_time "$OUT/s1.log")
S2_REAL=$(real_time "$OUT/s2.log")
S3_REAL=$(real_time "$OUT/s3.log")
S1_USER=$(time_field "$OUT/s1.log" user)
S2_USER=$(time_field "$OUT/s2.log" user)
S3_USER=$(time_field "$OUT/s3.log" user)
S1_SYS=$(time_field "$OUT/s1.log" sys)
S2_SYS=$(time_field "$OUT/s2.log" sys)
S3_SYS=$(time_field "$OUT/s3.log" sys)
T1=$(hash_of "$OUT/s1/hello" 2>/dev/null || echo "-")
T2=$(hash_of "$OUT/s2/hello" 2>/dev/null || echo "-")
T3=$(hash_of "$OUT/s3/hello" 2>/dev/null || echo "-")

{
    echo "TinyCC native ARM64 three-stage bootstrap"
    echo "date:       $(date '+%Y-%m-%d %H:%M:%S %z')"
    echo "host:       $(uname -srm)"
    echo "cc:         $CC"
    echo "mob:        $MOB_COMMIT $MOB_SUBJECT"
    echo "worktree:   $SRC"
    echo "stage0:     $STAGE0_VERSION"
    echo "stage0 make: ${S0_REAL}s ($CC, clean build)"
    echo "note:       real 包含 macOS ad-hoc codesign；user/sys 是编译器本身"
    echo ""
    printf '%-6s %8s %8s %8s %12s %-64s %s\n' stage real_s user_s sys_s size_bytes sha256 hello_sha256
    printf '%-6s %8s %8s %8s %12s %-64s %s\n' s1 "$S1_REAL" "$S1_USER" "$S1_SYS" "$S1_SIZE" "$S1_HASH" "$T1"
    printf '%-6s %8s %8s %8s %12s %-64s %s\n' s2 "$S2_REAL" "$S2_USER" "$S2_SYS" "$S2_SIZE" "$S2_HASH" "$T2"
    printf '%-6s %8s %8s %8s %12s %-64s %s\n' s3 "$S3_REAL" "$S3_USER" "$S3_SYS" "$S3_SIZE" "$S3_HASH" "$T3"
    echo ""
    echo "cmp s1 s2: $(cmp -s "$OUT/s1/tcc" "$OUT/s2/tcc" && echo equal || echo DIFFER)"
    echo "cmp s2 s3: $(cmp -s "$OUT/s2/tcc" "$OUT/s3/tcc" && echo equal || echo DIFFER)"
    echo "fixed_point: $FIXED"
    echo "hello:      $HELLO_STATUS"
} | tee "$OUT/report.txt"

[ "$FIXED" = yes ] || exit 1
[ "$HELLO_STATUS" = ok ] || exit 1
exit 0
