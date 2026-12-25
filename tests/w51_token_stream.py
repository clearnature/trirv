#!/usr/bin/env python3
"""W5.1 token 段内存治理锁（2026-12-22，用户裁决：token 段 ≤5M、总峰值 ≤40%）。

按需 lex 行为锁：
  A 默认按需：生成 ~2 万 token 的模块；`TRV_TABLE_DEBUG=1` 的 `seg_live_peak` 必须远小于总段数
    （≤4 段；段 4096 token × 45 tryte = 184,320 tryte），且 token 段峰值字节 ≤5,000,000。
  B 两轨同字节：同一输入在默认（按需）与 `TRV_LEX_EAGER=1`（一次性 lex，测试/兜底）下产物逐字节相同。
  C 段表自检仍在：`TRV_TOK_SELFTEST=1` 对同一大输入通过（4095/4096、8191/8192、保存栈、越界哨兵）。
  D 源码结构锚：`tok_at` 必须按需调 `lex_more(i+1)`；main 必须在 `parse_program()` 之后释放源文本；
    解析器的四个前瞻循环不得再以 `LEX.NTOK` 为界（按需 lex 下它会截断前瞻）。
  --red：三处内存变异（删 tok_at 的按需调用 / 把 free(src) 提到 parse 前 / 恢复 NTOK 定界循环）
    必须被结构检查报出；全部在内存字符串上做，不改仓库文件。

硬门（用户 2026-12-22 裁决）：377K 输入 token 段 15.67M → ≤5M、总峰值 ≤40%；
本锁是常态护栏（~2 万 token 输入 + 主机 dev 路径），377K 自举实测见
docs/arch/w5.1-token-segment-recon.md / w5-merge-wall-measurement.md。
"""
import os
import re
import subprocess
import sys

import _bootstrap
import _ccsrc
from _build_cache import build_host_cc

ROOT = _bootstrap._R
CCSRC = os.path.join(ROOT, "cc", "cc.c")
VM = os.path.join(ROOT, "vm", "bin", "trirv_vm")

TOK_SEG_SIZE = 4096
TOK_BYTES = 45
SEG_BYTES = TOK_SEG_SIZE * TOK_BYTES          # 184,320 tryte / 段（guest Token 45 tryte）
TOKEN_BUDGET = 5_000_000                      # 用户硬门：token 段 ≤5M tryte
MAX_LAZY_SEGS = 4                             # 当前实测 2 段；留一倍余量仍远低于 27 段（≈4.98M）


def make_source(nfuncs=600):
    parts = []
    for i in range(nfuncs):
        parts.append("static int f%d(int a,int b){ int x=a+b; if(x>%d){x=x-1;} return x; }" % (i, i))
    parts.append("int main(void){ int s=0; for(int i=0;i<10;i=i+1) s=s+f0(i,1); return s; }")
    return "\n".join(parts) + "\n"


def compile_one(cc, src, out, env_extra=None, timeout=60):
    env = dict(os.environ, TRV_TABLE_DEBUG="1")
    if env_extra:
        env.update(env_extra)
    return subprocess.run([cc, src, out], cwd=ROOT, env=env,
                          capture_output=True, text=True, timeout=timeout)


def parse_debug(stderr):
    m = re.search(r"\[tables\] seg_freed=(\d+) nseg=(\d+) ntok=(\d+) "
                  r"seg_live=(\d+) seg_live_peak=(\d+)", stderr)
    if not m:
        return None
    keys = ("seg_freed", "nseg", "ntok", "seg_live", "seg_live_peak")
    return dict(zip(keys, (int(x) for x in m.groups())))


def source_problems(text):
    """按需 lex 的结构锚；返回问题列表（空 = 通过）。"""
    bad = []
    m = re.search(r"static Token \*tok_at\(int i\)\{(.*?)\n\}", text, re.S)
    if not m:
        bad.append("找不到 tok_at 定义")
    elif "lex_more(i+1)" not in m.group(1):
        bad.append("tok_at 未按需调用 lex_more(i+1)")
    p_parse = text.find("        parse_program();\n")
    p_free = text.find("        LEX.P=NULL; LEX.LEX_DONE=1; free(src);\n")
    if p_parse < 0 or p_free < 0 or p_free < p_parse:
        bad.append("main 源文本未在 parse_program 之后释放")
    for pat, tag in (
            (r"for\(i=LEX\.IPOS\+1;i<LEX\.NTOK", "param_fn_suffix 仍按 NTOK 定界"),
            (r"for\(i=lp;i<LEX\.NTOK", "params_then_body 仍按 NTOK 定界"),
            (r"for\(;q<LEX\.NTOK", "_Generic 限定符扫描仍按 NTOK 定界"),
            (r"while\(q<LEX\.NTOK", "is_vla_decl_ahead 仍按 NTOK 定界")):
        if re.search(pat, text):
            bad.append(tag)
    return bad


def main():
    ok = bad = 0

    def check(tag, cond, detail=""):
        nonlocal ok, bad
        if cond:
            ok += 1
            print("PASS %s" % tag)
        else:
            bad += 1
            print("FAIL %s%s" % (tag, (": " + str(detail)[-400:]) if detail else ""))

    cc = build_host_cc()
    src = _bootstrap.scratch("w51_token_stream", "w51_big.c")
    d = os.path.dirname(src)
    with open(src, "w", encoding="utf-8") as fp:
        fp.write(make_source())
    lazy_out = os.path.join(d, "lazy.trvo")
    eager_out = os.path.join(d, "eager.trvo")

    r_lazy = compile_one(cc, src, lazy_out)
    dbg_lazy = parse_debug(r_lazy.stderr)
    check("A 默认按需编译成功且输出调试读数", r_lazy.returncode == 0 and dbg_lazy is not None,
          "rc=%r stderr=%r" % (r_lazy.returncode, r_lazy.stderr[-200:]))
    r_eager = compile_one(cc, src, eager_out, {"TRV_LEX_EAGER": "1"})
    dbg_eager = parse_debug(r_eager.stderr)
    check("B eager 对照编译成功且输出调试读数", r_eager.returncode == 0 and dbg_eager is not None,
          "rc=%r stderr=%r" % (r_eager.returncode, r_eager.stderr[-200:]))
    if dbg_lazy and dbg_eager and r_lazy.returncode == 0 and r_eager.returncode == 0:
        check("C 两轨产物逐字节相同（按需 lex vs eager）",
              os.path.getsize(lazy_out) > 1000 and
              open(lazy_out, "rb").read() == open(eager_out, "rb").read(),
              "sizes %s/%s" % (os.path.getsize(lazy_out), os.path.getsize(eager_out)))
        check("A 输入规模超过 8193 token 且跨段（ntok=%d, nseg=%d）" %
              (dbg_lazy["ntok"], dbg_lazy["nseg"]),
              dbg_lazy["ntok"] > 8193 and dbg_lazy["nseg"] > MAX_LAZY_SEGS and
              dbg_lazy["ntok"] == dbg_eager["ntok"] and dbg_lazy["nseg"] == dbg_eager["nseg"])
        check("A 按需 lex 段峰值 ≤ %d 且 < eager 总段数（lazy %d / eager %d）" %
              (MAX_LAZY_SEGS, dbg_lazy["seg_live_peak"], dbg_eager["seg_live_peak"]),
              dbg_lazy["seg_live_peak"] <= MAX_LAZY_SEGS and
              dbg_lazy["seg_live_peak"] < dbg_eager["seg_live_peak"] and
              dbg_eager["seg_live_peak"] == dbg_eager["nseg"])
        tok_bytes = dbg_lazy["seg_live_peak"] * SEG_BYTES
        check("A token 段峰值 %d 段 = %d tryte ≤ 5,000,000（硬门）" % (dbg_lazy["seg_live_peak"], tok_bytes),
              tok_bytes <= TOKEN_BUDGET, tok_bytes)
    else:
        print("  （跳过依赖两轨编译成功的读数项）")

    # 段表自检（4095/4096、8191/8192、保存栈、越界哨兵）在同一大输入上仍过
    env = dict(os.environ, TRV_TOK_SELFTEST="1")
    r_ts = subprocess.run([cc, src, os.path.join(d, "ts.trvo")], cwd=ROOT, env=env,
                          capture_output=True, text=True, timeout=60)
    check("C TRV_TOK_SELFTEST 大输入通过（%s）" % r_ts.stdout.strip().splitlines()[-1:],
          r_ts.returncode == 0 and "TRV_TOK_SELFTEST ok" in r_ts.stdout and
          "seg_size=4096" in r_ts.stdout, (r_ts.stdout + r_ts.stderr)[-200:])

    # 结构锚
    text = _ccsrc.read_unity(CCSRC)
    sp = source_problems(text)
    check("D 按需 lex 结构锚（tok_at→lex_more、src parse 后释放、四前瞻不定界 NTOK）",
          not sp, "; ".join(sp))

    if "--red" in sys.argv:
        # 红自证：三处变异必须被 source_problems 报出（不落盘改源码）
        m1 = text.replace("if(i>=0&&i>=LEX.NTOK&&!LEX.LEX_DONE) lex_more(i+1);\n", "", 1)
        check("R 删 tok_at 按需调用必被报出", bool(source_problems(m1)), source_problems(m1))
        m2 = text.replace("        parse_program();\n        LEX.P=NULL; LEX.LEX_DONE=1; free(src);\n",
                          "        free(src);\n        parse_program();\n", 1)
        check("R 把 free(src) 提到 parse 前必被报出",
              any("源文本" in x for x in source_problems(m2)), source_problems(m2))
        m3 = text.replace("    for(i=LEX.IPOS+1;;i++){\n        if(tok_at(i)->kind==TK_EOF) return 0;",
                          "    for(i=LEX.IPOS+1;i<LEX.NTOK;i++){\n        if(tok_at(i)->kind==TK_EOF) return 0;", 1)
        check("R 恢复 param_fn_suffix 的 NTOK 定界必被报出",
              any("param_fn_suffix" in x for x in source_problems(m3)), source_problems(m3))

    print("W5.1_TOKEN_STREAM_LOCK %d PASS / %d FAIL" % (ok, bad))
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
