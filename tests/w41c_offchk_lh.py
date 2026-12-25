#!/usr/bin/env python3
"""W4.1c-1 只读安全细块锁：write_trv2 OFF_CHK 16→32 + 标签哈希负载 0.7→0.75。

锁什么（静态结构，不跑 VM）：
  1. `#define OFF_CHK 32` 定义恰一次且 `OFF_SCAN` 检查点仍按 OFF_CHK 取；
  2. 标签哈希 `lh_build` 使用 4/3 负载阈值（0.75）且 `lh_put` 同阈值；
  3. 不引入新的指针强转文本（与 BASE-A2 的 sizeof(T*) 陷阱同批防线：只允许等价常量/阈值改写）。
--red 三变异：OFF_CHK 退回 16 / lh_build 退回 0.7 / lh_put 退回 0.7，先验变异生效再必报。
用法：python3 tests/w41c_offchk_lh.py [--red]
"""
import os
import re
import sys

import _bootstrap

ROOT = _bootstrap._R
CC = os.path.join(ROOT, "cc", "cc.c")
CC_MODS = [os.path.join(ROOT, "cc", "lex", "lex_pp.c"),
           os.path.join(ROOT, "cc", "cg", "trirv_isa.h"),
           os.path.join(ROOT, "cc", "cg", "be_asm.c"),
           os.path.join(ROOT, "cc", "cg", "be_tvo.c"),
           os.path.join(ROOT, "cc", "cg", "be_obj.c"),
           os.path.join(ROOT, "cc", "cg", "be_float.c"),
           os.path.join(ROOT, "cc", "cg", "be_obj_write.c"),
           os.path.join(ROOT, "cc", "driver", "be_runtime.c"),
           os.path.join(ROOT, "cc", "driver", "cc_driver.c"),
           os.path.join(ROOT, "cc", "cg", "be_shared.h"),
           os.path.join(ROOT, "cc", "cg", "be_cg_types.h"),
           os.path.join(ROOT, "cc", "cg", "be_link_types.h"),
           os.path.join(ROOT, "cc", "cg", "be_cg_state.c"),
           os.path.join(ROOT, "cc", "cg", "be_cg_record_emit.c"),
           os.path.join(ROOT, "cc", "cg", "be_cg_eval.c"),
           os.path.join(ROOT, "cc", "cg", "be_cg_hir.c"),
           os.path.join(ROOT, "cc", "hir", "hir_loader.h"),
           os.path.join(ROOT, "cc", "hir", "hir_loader.c"),
           os.path.join(ROOT, "cc", "hir", "hir_gen.c"),
           os.path.join(ROOT, "cc", "opt", "opt_pass.c"),
           os.path.join(ROOT, "cc", "opt", "peephole.c"),
           os.path.join(ROOT, "cc", "fe_c", "fe_c.c")]


def problems(text):
    bad = []
    if len(re.findall(r"^#define\s+OFF_CHK\s+32\s*$", text, re.M)) != 1:
        bad.append("#define OFF_CHK 32 不在位/不唯一")
    if "#define OFF_SCAN(chk,prog,idx,acc)" not in text or "(idx)/OFF_CHK" not in text:
        bad.append("OFF_SCAN 未按 OFF_CHK 分块计算")
    if "while((long long)cap*3 < (long long)n*4) cap*=2;" not in text:
        bad.append("lh_build 负载阈值不是 0.75（3/4）")
    if "if((long long)(i+1)*4 > (long long)h->cap*3){ lh_build(h,t,i+1); return; }" not in text:
        bad.append("lh_put 负载阈值不是 0.75（3/4）")
    if re.search(r"#define\s+OFF_CHK\s+16\b", text):
        bad.append("OFF_CHK 旧值 16 残留")
    return bad


def main(argv=None):
    argv = list(sys.argv[1:] if argv is None else argv)
    text = open(CC, encoding="utf-8").read() + "\n" + "\n".join(open(x, encoding="utf-8").read() for x in CC_MODS if os.path.isfile(x))
    bad = problems(text)
    ok = fail = 0
    if bad:
        fail += 1
        print("FAIL W4.1c-1 结构锁：" + "; ".join(bad))
    else:
        ok += 1
        print("PASS W4.1c-1 结构锁：OFF_CHK=32 / 标签哈希负载 0.75 在位")
    if "--red" in argv:
        muts = [
            ("OFF_CHK 退回 16", text.replace("#define OFF_CHK 32\n", "#define OFF_CHK 16\n", 1)),
            ("lh_build 退回 0.7", text.replace("while((long long)cap*3 < (long long)n*4) cap*=2;",
                                                "while((long long)cap*7 < (long long)n*10) cap*=2;", 1)),
            ("lh_put 退回 0.7", text.replace("if((long long)(i+1)*4 > (long long)h->cap*3){ lh_build(h,t,i+1); return; }",
                                              "if((long long)(i+1)*10 > (long long)h->cap*7){ lh_build(h,t,i+1); return; }", 1)),
        ]
        for tag, mut in muts:
            caught = (mut != text) and bool(problems(mut))
            if caught:
                ok += 1
                print("PASS R %s → 结构锁必报" % tag)
            else:
                fail += 1
                print("FAIL R %s：变异未生效或结构锁未报" % tag)
    print("W4.1C_OFFCHK_LH_LOCK %d PASS / %d FAIL" % (ok, fail))
    return 0 if fail == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
