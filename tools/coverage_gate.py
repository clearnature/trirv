#!/usr/bin/env python3
"""宿主 trirv_cc 的行 / 分支覆盖率——M3.5 闸门 4「覆盖率刷新与外部基准固化」的可复现入口。

方法沿用蓝图 §5.1 记的首测（2026-12-05）：Apple clang 插桩 → 全量门禁 → llvm-profdata merge → llvm-cov。
插桩经环境变量 TRV_CC_HOST_FLAGS 注入 tests/_build_cache.host_extra（键与命令一起变），
套件自己调 build_host_cc() 时拿到的就是插桩版，不污染常规缓存。

两个口径，一起报：
  · 门禁口径：只收全量门禁跑出来的 profile（与首测同口径，可比）。
    只有经 build_host_cc() 取编译器的套件产生 profile；自建宿主编译器的套件（L3、堆探针、锁的宿主列）
    和直接用规范产物 cc/bin/trirv_cc 的套件不插桩（规范产物有内容绑定契约，不能换成插桩版）。
    所以自举那份输入不在这个口径里。
  · 门禁 + 自举输入：再加一份「插桩版编译 cc/cc.c」的 profile（宿主直接编，不进 VM）。

注意：全量套数、耗时、FAIL 以 runner 的输出为准（见 <out>/run.log），本脚本不替它下结论。
蓝图 §5.1 记过「插桩版下深度 / 栈安全契约套件会 FAIL」——2026-12-10 实测 191 / 0，没有 FAIL；以当次 run.log 为准。

用法：python3 tools/coverage_gate.py [--jobs 4] [--out tmp/coverage] [--report-only] [--no-self]
产物：<out>/run.log、<out>/prof/*.profraw、<out>/gate.profdata、<out>/with_self.profdata、<out>/report_*.txt、<out>/summary.json
"""
import argparse
import glob
import json
import os
import subprocess
import sys
import time

_PATH_BOOTSTRAP_ = 1
import os as _os, sys as _sys
_R = _os.path.abspath(_os.path.join(_os.path.dirname(__file__), ".."))
for _d in ("isa", "vm", "float", "cc", "tools", "wasm", "debugger"):
    _p = _os.path.join(_R, _d)
    if _p not in _sys.path:
        _sys.path.insert(0, _p)

ROOT = os.path.abspath(subprocess.check_output(
    ['git', '-C', os.path.dirname(os.path.abspath(__file__)), 'rev-parse', '--show-toplevel'], text=True).strip())
FLAGS = ['-O0', '-g', '-fprofile-instr-generate', '-fcoverage-mapping']
ENV_FLAGS = 'TRV_CC_HOST_FLAGS'
SOURCES = ['cc/cc.c', 'cc/type.c', 'cc/arena.c', 'cc/cg/trirv_isa.h', 'cc/cg/be_asm.c', 'cc/cg/be_tvo.c', 'cc/cg/be_obj.c', 'cc/cg/be_float.c', 'cc/cg/be_obj_write.c', 'cc/driver/be_runtime.c', 'cc/driver/cc_driver.c', 'cc/cg/be_shared.h', 'cc/cg/be_cg_types.h', 'cc/cg/be_link_types.h', 'cc/cg/be_cg_state.c', 'cc/cg/be_cg_record_emit.c', 'cc/cg/be_cg_eval.c', 'cc/cg/be_cg_hir.c', 'cc/hir/hir_loader.h', 'cc/hir/hir_loader.c', 'cc/hir/hir_gen.c', 'cc/opt/opt_pass.c', 'cc/opt/peephole.c', 'cc/fe_c/fe_c.c']
SELF_PREFIX = 'self_'


def tool(name):
    p = subprocess.run(['xcrun', '--find', name], capture_output=True, text=True)
    if p.returncode or not p.stdout.strip():
        sys.exit('找不到 %s（xcrun --find 失败）' % name)
    return p.stdout.strip()


def build():
    """按套件同一条路取插桩版编译器（不传 extra，让环境变量注入，键才与套件一致）。"""
    sys.path.insert(0, os.path.join(ROOT, 'tests'))
    os.environ[ENV_FLAGS] = ' '.join(FLAGS)
    import _build_cache
    have = _build_cache.build_host_cc()
    del os.environ[ENV_FLAGS]
    want = _build_cache.build_host_cc(list(FLAGS))
    if os.path.abspath(have) != os.path.abspath(want):
        sys.exit('tests/_build_cache 没有按 %s 注入：插桩键不一致（%s vs %s）' % (ENV_FLAGS, have, want))
    return have


def run_full(out, jobs):
    prof = os.path.join(out, 'prof')
    os.makedirs(prof, exist_ok=True)
    for f in glob.glob(os.path.join(prof, '*.profraw')):
        os.remove(f)
    env = dict(os.environ)
    env[ENV_FLAGS] = ' '.join(FLAGS)
    env['LLVM_PROFILE_FILE'] = os.path.join(prof, '%p.profraw')
    env.pop('TRV_GATE_FULL', None)
    log = os.path.join(out, 'run.log')
    t0 = time.time()
    cmd = [sys.executable, os.path.join(ROOT, 'tests', 'run_all_tests.py'), '--jobs', str(jobs)]
    with open(log, 'w') as fp:
        fp.write('命令：%s\n插桩：%s\n' % (' '.join(cmd), env[ENV_FLAGS]))
        fp.flush()
        rc = subprocess.run(cmd, cwd=ROOT, env=env, stdout=fp, stderr=subprocess.STDOUT).returncode
    with open(log, 'a') as fp:
        fp.write('COVERAGE-RUN exit=%d 用时 %ds\n' % (rc, time.time() - t0))
    return rc, log


def run_self(binp, out):
    """插桩版编一份自举输入（只编到目标文件，不进 VM），profile 单独命名。"""
    prof = os.path.join(out, 'prof')
    os.makedirs(prof, exist_ok=True)
    for f in glob.glob(os.path.join(prof, SELF_PREFIX + '*.profraw')):
        os.remove(f)
    env = dict(os.environ)
    env[ENV_FLAGS] = ' '.join(FLAGS)
    env['LLVM_PROFILE_FILE'] = os.path.join(prof, SELF_PREFIX + '%p.profraw')
    o = os.path.join(out, 'self.trvo')
    if os.path.exists(o):
        os.remove(o)
    r = subprocess.run([binp, 'cc/cc.c', o, '-I', 'cpp/c/port', '-I', 'cc'], cwd=ROOT, env=env,
                       capture_output=True, timeout=900)
    if r.returncode:
        sys.exit('插桩版编自举输入失败 rc=%d：%s' % (r.returncode, r.stderr.decode('utf-8', 'replace')[-400:]))


def summarize(log):
    total, fails = None, []
    with open(log, encoding='utf-8', errors='replace') as fp:
        for ln in fp:
            if ln.startswith('合计 '):
                total = ln.strip()
            elif ln.startswith('  FAIL '):
                fails.append(ln.split()[2] if len(ln.split()) > 2 else ln.strip())
    return total, fails


def collect(binp, raws, merged, tag, out):
    profdata, cov = tool('llvm-profdata'), tool('llvm-cov')
    subprocess.run([profdata, 'merge', '-sparse', '-o', merged] + raws, check=True)
    txt = subprocess.run([cov, 'report', binp, '-instr-profile=' + merged],
                         capture_output=True, text=True, check=True).stdout
    with open(os.path.join(out, 'report_%s.txt' % tag), 'w', encoding='utf-8') as fp:
        fp.write(txt)
    exp = subprocess.run([cov, 'export', binp, '-instr-profile=' + merged],
                         capture_output=True, text=True, check=True).stdout
    data = json.loads(exp)['data'][0]
    rel = lambda p: os.path.relpath(os.path.abspath(p), ROOT)

    def row(s):
        # 各版本 llvm-cov 的 summary 键不齐：branches 带 notcovered，逐文件的 lines 不带——缺的自己减
        return {'lines_covered': s['lines']['covered'], 'lines': s['lines']['count'],
                'lines_notcovered': s['lines'].get('notcovered', s['lines']['count'] - s['lines']['covered']),
                'branches_covered': s['branches']['covered'], 'branches': s['branches']['count'],
                'functions_executed': s['functions']['covered'], 'functions': s['functions']['count']}

    def pct(a, b):
        return round(100.0 * a / b, 1) if b else 0.0

    def finish(r):
        r['lines_pct'] = pct(r['lines_covered'], r['lines'])
        r['branches_pct'] = pct(r['branches_covered'], r['branches'])
        return r

    rows = []
    for f in data.get('files', []):
        name = rel(f['filename'])
        if name in SOURCES:
            rows.append(dict(file=name, **finish(row(f['summary']))))
    rows.sort(key=lambda r: SOURCES.index(r['file']))
    # 合计只算编译器三份源码（与蓝图 §5.1 首测表同口径）；llvm-cov 的 TOTAL 还含 unity 进来的 <stdckdint.h>
    total = finish({k: sum(r[k] for r in rows) for k in
                    ('lines_covered', 'lines', 'lines_notcovered', 'branches_covered', 'branches',
                     'functions_executed', 'functions')})
    never = {}
    for fn in data.get('functions', []):
        if fn['count']:
            continue
        names = [rel(p) for p in fn.get('filenames', [])]
        name = next((x for x in names if x in SOURCES), None)
        if name:
            never.setdefault(name, []).append({'line': fn['regions'][0][0], 'name': fn['name'].split('cc.c:')[-1]})
    for v in never.values():
        v.sort(key=lambda x: x['line'])
    with open(os.path.join(out, 'never_executed_%s.json' % tag), 'w', encoding='utf-8') as fp:
        json.dump(never, fp, ensure_ascii=False, indent=1)
        fp.write('\n')
    total['never_executed_functions'] = {k: len(v) for k, v in never.items()}
    return rows, total


def show(title, rows, total, n):
    print('%s（%d 个 profile）' % (title, n))
    print('  %-16s %7s %13s %8s %9s' % ('文件', '行覆盖', '行(未执行)', '分支', '函数执行'))
    for r in rows:
        print('  %-16s %6.1f%% %6d(%5d) %7.1f%% %5d / %d' % (
            r['file'], r['lines_pct'], r['lines'], r['lines_notcovered'], r['branches_pct'],
            r['functions_executed'], r['functions']))
    print('  %-16s %6.1f%% %6d(%5d) %7.1f%% %5d / %d   （三份源码合计；从未执行的函数 %s）' % (
        '合计', total['lines_pct'], total['lines'], total['lines_notcovered'], total['branches_pct'],
        total['functions_executed'], total['functions'],
        ' / '.join('%s %d' % (os.path.basename(k), v) for k, v in sorted(total['never_executed_functions'].items()))))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--jobs', type=int, default=4)
    ap.add_argument('--out', default=os.path.join('tmp', 'coverage'))
    ap.add_argument('--report-only', action='store_true', help='不重跑全量，只用已有 profile 出报告')
    ap.add_argument('--no-self', action='store_true', help='不加自举输入那一份 profile')
    a = ap.parse_args()
    out = os.path.abspath(os.path.join(ROOT, a.out))
    os.makedirs(out, exist_ok=True)

    binp = build()
    print('插桩版编译器：%s' % os.path.relpath(binp, ROOT))
    log = os.path.join(out, 'run.log')
    if not a.report_only:
        print('全量门禁（插桩版，比常规慢）：jobs=%d' % a.jobs)
        rc, log = run_full(out, a.jobs)
        print('  runner 退出码 %d' % rc)
    if os.path.exists(log):
        total, fails = summarize(log)
        if total:
            print('  %s' % total)
        for f in fails:
            print('  FAIL：%s' % f)
    if not a.no_self:
        run_self(binp, out)

    gate = [p for p in sorted(glob.glob(os.path.join(out, 'prof', '*.profraw')))
            if not os.path.basename(p).startswith(SELF_PREFIX)]
    if not gate:
        sys.exit('没有门禁口径的 profile：%s 下无 .profraw' % os.path.join(out, 'prof'))
    summary = {}
    rows, total = collect(binp, gate, os.path.join(out, 'gate.profdata'), 'gate', out)
    show('【门禁口径】与 2026-12-05 首测同口径', rows, total, len(gate))
    summary['gate'] = {'files': rows, 'total': total, 'profiles': len(gate)}
    both = sorted(glob.glob(os.path.join(out, 'prof', '*.profraw')))
    if len(both) > len(gate):
        rows2, total2 = collect(binp, both, os.path.join(out, 'with_self.profdata'), 'with_self', out)
        show('【门禁 + 自举输入】', rows2, total2, len(both))
        summary['with_self'] = {'files': rows2, 'total': total2, 'profiles': len(both)}
    with open(os.path.join(out, 'summary.json'), 'w', encoding='utf-8') as fp:
        json.dump(summary, fp, ensure_ascii=False, indent=2)
        fp.write('\n')


if __name__ == '__main__':
    main()
