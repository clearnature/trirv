#!/usr/bin/env python3
"""musl 目录批量编译统计（string + stdlib）"""
import os, subprocess, sys

_SCRIPT = os.path.dirname(os.path.abspath(__file__))
_ROOT = os.path.dirname(_SCRIPT)                 # 仓库根
PP = os.path.join(_SCRIPT, "preprocess_musl.py")
# 产物目录：默认落仓库根 tmp/（.gitignore 已忽略）——/tmp 重启即清，不放项目产物。
# argv[1] 可指定：测试套件把 TRVO 产进各自的草稿目录，互不干扰。
OUTDIR = sys.argv[1] if len(sys.argv) > 1 else os.path.join(_ROOT, "tmp", "musl_batch")
os.makedirs(OUTDIR, exist_ok=True)
CC = os.path.join(_ROOT, "cc", "bin", "trirv_cc")

DIRS = [os.path.join(_ROOT, "third_party", "musl", "src", d) for d in ("string", "stdlib")]

# 三进制原生重写表：这些文件的语义适配版在 musl_tri/（纯三进制实现，
# 与上游差异逐条注释）。批处理跳过上游版本、编译 tri 版。
import os as _os

_PATH_BOOTSTRAP_ = 1
import os as _os, sys as _sys
_R = _os.path.abspath(_os.path.join(_os.path.dirname(__file__), ""))
for _d in ("isa", "vm", "float", "cc", "tools", "wasm", "debugger"):
    _p = _os.path.join(_R, _d)
    if _p not in _sys.path:
        _sys.path.insert(0, _p)
_SCRIPT = _os.path.dirname(_os.path.abspath(__file__))
TRI_REWRITE = {
    "memset.c": f"{_SCRIPT}/musl_tri/memset.c",
    "memcpy.c": f"{_SCRIPT}/musl_tri/memcpy.c",
    "strcspn.c": f"{_SCRIPT}/musl_tri/strcspn.c",
    "strspn.c": f"{_SCRIPT}/musl_tri/strspn.c",
    "strstr.c": f"{_SCRIPT}/musl_tri/strstr.c",
    "memmem.c": f"{_SCRIPT}/musl_tri/memmem.c",
    "div.c": f"{_SCRIPT}/musl_tri/div.c",
    "ldiv.c": f"{_SCRIPT}/musl_tri/ldiv.c",
    "lldiv.c": f"{_SCRIPT}/musl_tri/lldiv.c",
    "imaxdiv.c": f"{_SCRIPT}/musl_tri/imaxdiv.c",
    "qsort.c": f"{_SCRIPT}/musl_tri/qsort.c",
    "strtol.c": f"{_SCRIPT}/musl_tri/strtol.c",
    "strsignal.c": f"{_SCRIPT}/musl_tri/strsignal.c",
    "strtod.c": f"{_SCRIPT}/musl_tri/strtod.c",
    "atof.c": f"{_SCRIPT}/musl_tri/strtod.c",
    "ecvt.c": f"{_SCRIPT}/musl_tri/ecvt.c",
    "fcvt.c": f"{_SCRIPT}/musl_tri/ecvt_mono.c",
    "gcvt.c": f"{_SCRIPT}/musl_tri/ecvt_mono.c",
}

# 浮点接口单元登记表（TRV-TEMP-FLOAT-GUARD）：这三个 tri 重写单元的 musl 原型是 double 形参——在本目标上
# 是 TF45 raw 载体（9 tryte），库体是纯整数代码。2026-12-06 用户拍板：trirv_cc 的临时浮点拦截改在语义层
# （只拒浮点算术 / 比较 / 真值 / 整浮转换），同类型载体搬运放行，所以源文件原生编译，不再经 long long
# 载体副本。仍单独列出：这几个单元在门禁里显式在册（tests/trirv_musl_wide_e2e.py 断言恰好是它们）。
FLOAT_INTERFACE = ("ecvt.c", "fcvt.c", "gcvt.c")

ok, fail, skip = [], [], []
float_ifc = []          # 浮点接口单元：单独列出，不混在 OK 数里无声通过
details = {}
total = 0
for d in DIRS:
    files = sorted(f for f in os.listdir(d)
                   if f.endswith('.c') and not f.startswith(('wc','wcs','wmem')))
    for fn in files:
        total += 1
        if fn in TRI_REWRITE:
            # 三进制原生重写版：直接编译（无需预处理——已是 TriRV C 子集）。
            # 浮点接口单元（ecvt/fcvt/gcvt：double 形参 = TF45 raw 载体）同样原生编译，见 FLOAT_INTERFACE。
            tvo = os.path.join(OUTDIR, fn.replace('.c', '.trvo'))
            rc = subprocess.run([CC, TRI_REWRITE[fn], tvo], capture_output=True, text=True)
            if rc.returncode == 0:
                ok.append(d.split('/')[-1]+'/'+fn+' [tri]')
                if fn in FLOAT_INTERFACE:
                    float_ifc.append(d.split('/')[-1]+'/'+fn)
                    details[fn] = "double 形参 = TF45 raw 载体（原生编译）"
            else:
                fail.append(d.split('/')[-1]+'/'+fn+' [tri]')
                details[fn] = rc.stderr.strip().split('\n')[0][:90]
            continue
        src = os.path.join(d, fn)
        pp = os.path.join(OUTDIR, fn)
        r = subprocess.run([sys.executable, PP, src], capture_output=True, text=True)
        if r.returncode != 0:
            fail.append(d.split('/')[-1]+'/'+fn); details[fn] = f"PP: {r.stderr[:60]}"
            continue
        with open(pp, 'w') as f: f.write(r.stdout)
        if 'TRIRV_SKIP' in r.stdout:
            reason = r.stdout.split('TRIRV_SKIP', 1)[1].lstrip(':')
            reason = reason.split('\n')[0]
            skip.append(d.split('/')[-1] + '/' + fn)
            details[d.split('/')[-1] + '/' + fn] = reason
            continue
        tvo = os.path.join(OUTDIR, fn.replace('.c', '.trvo'))
        rc = subprocess.run([CC, pp, tvo], capture_output=True, text=True)
        if rc.returncode == 0:
            ok.append(d.split('/')[-1]+'/'+fn)
        else:
            fail.append(d.split('/')[-1]+'/'+fn)
            err = rc.stderr.strip().split('\n')[0][:90]
            details[d.split('/')[-1]+'/'+fn] = err

print(f"OK: {len(ok)}  SKIP: {len(skip)}  FAIL: {len(fail)}  (total {total})")
for fn in skip: print(f"  ⊘ SKIP {fn}: {details.get(fn,'')}")
print(f"浮点接口单元（trirv_cc 列原生编译，TRV-TEMP-FLOAT-GUARD）：{len(float_ifc)}")
for fn in float_ifc: print(f"  ≈ {fn}: {details.get(fn.split('/')[-1],'')}")
print(f"FAIL: {len(fail)}")
for fn in fail: print(f"  ✗ {fn}: {details.get(fn,'')}")
sys.exit(1 if fail else 0)
