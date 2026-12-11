#!/usr/bin/env python3
"""LOCK-2DSTR-01（DEF-INIT-2DSTR-01 定性销项 / I-12 边界登记）：
二维数组直接吃一个串 `char s[2][4] = "abcd"` 的**定性裁决**。

## 结论：不是静默错编，是「宿主严格档拒绝的扩展，语义确定且已守住」

实测（2026-12-11）：

| 形态 | clang/gcc `-std=c11 -pedantic-errors` | trirv_cc | 逐字节（VM 实跑） |
|---|---|---|---|
| `char s[2][4] = "abcd"` | **拒**（initializer must be an initializer list） | 接受 | `abcd\\0\\0\\0\\0` |
| `char s[2][4] = {"abcd"}` | 接受 | 接受 | `abcd\\0\\0\\0\\0`（与上同） |
| `char s[2][4] = {"ab","cd"}` | 接受 | 接受 | `ab\\0\\0cd\\0\\0` |
| `char s[2][4] = "abcdefgh"` | 拒 | **拒**（too long, array of 4） | —— |

关键：`unwrap_char_str` 把「裸串 / 单串花括号」交给同一条 char 数组路径；
`init_str_check` 按**行容量**（`type_base(tgt)` → char[4]）判超长，第 9 字符起报
`array of 4`，不是静默写到整块 8 字节。语义 = 只初始化第一行、其余行全 0，
与宿主接受的 `{"abcd"}` 逐字节相同。所以：

- **不是静默错编**：产物确定、与宿主合法写法一致、超长有诚实诊断。
- **不是明拒**：宿主严格档拒，但本实现明确接受且语义确定——按 I-12 的 `@limit` 精神，
  这是「宽于宿主严格档但不产生未定义结果」的扩展，销项不立项。

## 要守住的三条（本锁的判据）

1. `init_str_check` 按**行**取容量（`Type *row=type_base(tgt)`），不是整块数组；
   超长按行容量报 `too long`，第 9 字符起必须红。
2. 裸串 / `{"abcd"}` 两条写法**逐字节相同**（`unwrap_char_str` 同一条路径）。
3. `char` 系判定走 `is_char_t`（I-11 批 2 口径），unsigned/signed char 同样受守。

**红自证**：把行容量改成整块数组 → 超长例静默通过被抓；把超长诊断的 `return 1` 吞掉 →
越界写法静默通过被抓。每例先验变异生效。

**变异选点的教训**：`unwrap_char_str` 只服务**一维** char 数组，裸串与二维数组里的
`{"abcd"}` 走的是初始化表路径——关掉它不改这两个形态，变异虽生效但没命中判据。
这是「变异生效 ≠ 变异命中判据」的第三例（前两例：A15b 的 `break` 没退回旧行为、
`goto` 变异空格不匹配）。
"""
import os
import re
import shutil
import subprocess
import sys

import _bootstrap
import _trvio
from _build_cache import build_host_cc, HOST_STDCKDINT_INC

ROOT = _bootstrap._R
CC_SRC = os.path.join(ROOT, "cc", "trirv_cc.c")

ok = 0
bad = 0


def check(name, cond, detail=""):
    global ok, bad
    if cond:
        ok += 1
    else:
        bad += 1
        print("  FAIL %s%s" % (name, ("  <<< " + str(detail)[-300:]) if detail else ""))


def bytes_of(binp, name, decl):
    """拿到 8 个字符的实际字节；编译失败返回 None。"""
    d = _bootstrap.run_dir()
    cf = os.path.join(d, name + ".c")
    tf = os.path.join(d, name + ".trv")
    with open(cf, "w") as f:
        f.write(decl + "\nint main(void){ return s[0][0]; }\n")
    if os.path.exists(tf):
        os.remove(tf)
    c = subprocess.run([binp, cf, tf], capture_output=True, text=True, timeout=180)
    if c.returncode != 0 or not os.path.exists(tf):
        return None, c.stderr + c.stdout
    out = []
    for i in range(2):
        for j in range(4):
            with open(cf, "w") as f:
                f.write(decl + "\nint main(void){ return s[%d][%d]; }\n" % (i, j))
            c2 = subprocess.run([binp, cf, tf], capture_output=True, text=True, timeout=180)
            if c2.returncode != 0:
                return None, c2.stderr + c2.stdout
            v = _trvio.run_vm(tf)
            out.append(getattr(v, "exit_code", None))
    return out, ""


def main():
    global ok, bad
    src_text = open(CC_SRC, encoding="utf-8").read()
    binp = build_host_cc()

    # ---------- A 组：静态判据（按形态锚定，不核行号） ----------
    body = re.search(r"static int init_str_check\(Type\*tgt,Node\*str\)\s*\{.*?\n\}", src_text, re.S)
    body = body.group(0) if body else ""
    check("A init_str_check 按行取容量（type_base(tgt) → row）",
          re.search(r"Type\s*\*row\s*=\s*type_base\(tgt\)", body) is not None, body[-200:])
    check("A 超长按行容量判（type_size(row) 不是 type_size(tgt)）",
          re.search(r"type_size\(row\)", body) is not None
          and not re.search(r"str->slen-1\s*>\s*cap\s*\*", body), body[-200:])
    check("A 超长诊断字符串在（too long / array of）",
          "initializer-string for char array is too long" in body)
    check("A char 系判定走 is_char_t（I-11 批 2 口径）",
          re.search(r"is_char_t\(in\)", body) is not None)
    uw = re.search(r"static Node \*unwrap_char_str\(Node \*init, int is_char_array\)\s*\{.*?\n\}", src_text, re.S)
    check("A 相邻不变量仍在：unwrap_char_str 把单串花括号剥成裸串（I-11 一维路径）",
          uw is not None and re.search(r"k!=N_INITLIST", uw.group(0)) is not None
          and re.search(r"k==N_STR\s*\?", uw.group(0)) is not None)

    # ---------- B 组：端到端（VM 逐字节） ----------
    plain, e1 = bytes_of(binp, "dstr_plain", 'char s[2][4] = "abcd";')
    braced, e2 = bytes_of(binp, "dstr_braced", 'char s[2][4] = {"abcd"};')
    inner, e3 = bytes_of(binp, "dstr_inner", 'char s[2][4] = {"ab","cd"};')
    short, e4 = bytes_of(binp, "dstr_short", 'char s[2][4] = "abc";')
    empty, e5 = bytes_of(binp, "dstr_empty", 'char s[2][4] = "";')
    check("B 裸串 `\"abcd\"` → abcd + 三零（只初始化第一行）",
          plain == [97, 98, 99, 100, 0, 0, 0, 0], (plain, e1))
    check("B `{\"abcd\"}` 与裸串逐字节相同（同一路径）",
          braced == plain, (braced, e2))
    check("B `{\"ab\",\"cd\"}` → ab\\0\\0 cd\\0\\0",
          inner == [97, 98, 0, 0, 99, 100, 0, 0], (inner, e3))
    check("B 短串 `\"abc\"` → abc\\0 + 整行零",
          short == [97, 98, 99, 0, 0, 0, 0, 0], (short, e4))
    check("B 空串 `\"\"` → 全 0",
          empty == [0] * 8, (empty, e5))

    # 超长：第 9 字符起必须按行容量 4 报错，不能静默写进 8 字节
    for lit, nchar in [('"abcdefgh"', 8), ('"abcdefghi"', 9)]:
        d = _bootstrap.run_dir()
        cf = os.path.join(d, "dstr_long.c")
        tf = os.path.join(d, "dstr_long.trv")
        with open(cf, "w") as f:
            f.write('char s[2][4] = %s;\nint main(void){ return 0; }\n' % lit)
        c = subprocess.run([binp, cf, tf], capture_output=True, text=True, timeout=180)
        msg = c.stderr + c.stdout
        check("B 超长 %s 诚实拒绝且报 array of 4" % lit,
              c.returncode != 0 and "too long" in msg and "array of 4" in msg, msg[-200:])

    # ---------- C 组：变异红自证 ----------
    if "--red" in sys.argv:
        rd = _bootstrap.run_dir()

        def build_mut(tag, mutated):
            d2 = os.path.join(rd, "d2str_red_" + re.sub(r"\W+", "_", tag))
            shutil.rmtree(d2, ignore_errors=True)
            shutil.copytree(os.path.join(ROOT, "cc"), d2)
            sp2 = os.path.join(d2, "trirv_cc.c")
            with open(sp2, "w") as fp:
                fp.write(mutated)
            b2 = os.path.join(d2, "cc")
            rb = subprocess.run(["gcc", "-std=gnu11", "-O2"] + HOST_STDCKDINT_INC + ["-o", b2, sp2],
                                capture_output=True, text=True, timeout=300)
            return (b2 if rb.returncode == 0 else None), rb

        def red_case(tag, mutated, name, decl, want_ok):
            check("C 变异生效：%s" % tag, mutated != src_text)
            b2, rb = build_mut(tag, mutated)
            if not b2:
                check("C 变异体构建：%s" % tag, False, rb.stderr[-200:])
                return
            got, out = bytes_of(b2, name, decl)
            check("C 红自证：%s → 行为与裁决分叉" % tag,
                  (got is not None) == want_ok, (got, out[-200:]))

        # 1) 行容量改成整块数组 → 超长例不再报（静默写 8 字节）
        mut1 = src_text.replace("int es=(int)type_size(in), cap=es>0?(int)(type_size(row)/es):0;",
                                "int es=(int)type_size(in), cap=es>0?(int)(type_size(tgt)/es):0;", 1)
        check("C 变异生效：行容量 → 整块数组", mut1 != src_text)
        b2, rb = build_mut("whole_array_cap", mut1)
        if b2:
            d = _bootstrap.run_dir()
            cf = os.path.join(d, "red_long.c")
            tf = os.path.join(d, "red_long.trv")
            with open(cf, "w") as f:
                f.write('char s[2][4] = "abcdefgh";\nint main(void){ return 0; }\n')
            c = subprocess.run([b2, cf, tf], capture_output=True, text=True, timeout=180)
            check("C 红自证：整块容量 → 超长例静默通过（旧行为复现）",
                  c.returncode == 0, (c.stderr + c.stdout)[-200:])
        else:
            check("C 变异体构建：整块容量", False, rb.stderr[-200:])

        # 2) 超长诊断吞掉（return 1 → 0）→ 8 字符静默写进第一行，越过行容量
        #    注意：unwrap_char_str 只服务一维 char 数组，裸串与 `{"abcd"}` 在二维数组里
        #    走的是初始化表路径，关掉它不改这两个形态——变异选点错了就抓不到判据。
        # cx_errorf 自己会置全局错误态，光把 return 1 改 0 不够（err_gate 仍拦）——
        # 要把整个诊断块拿掉才算真「静默」。这也是「变异生效 ≠ 变异命中判据」的一部分。
        def drop_diag(text):
            pat = r"if\(str->slen-1>cap\)\{.*?\n\s*\}"
            new, n = re.subn(pat, "if(0){}", text, count=1, flags=re.S)
            return new if n else text

        mut2 = drop_diag(src_text)
        check("C 变异生效：整块超长诊断被拿掉", mut2 != src_text)
        b2, rb = build_mut("swallow_diag", mut2)
        if b2:
            d = _bootstrap.run_dir()
            cf = os.path.join(d, "red_swallow.c")
            tf = os.path.join(d, "red_swallow.trv")
            with open(cf, "w") as f:
                f.write('char s[2][4] = "abcdefgh";\nint main(void){ return 0; }\n')
            c = subprocess.run([b2, cf, tf], capture_output=True, text=True, timeout=180)
            check("C 红自证：吞掉超长诊断 → 越界写法静默通过",
                  c.returncode == 0, (c.stderr + c.stdout)[-200:])
        else:
            check("C 变异体构建：吞掉超长诊断", False, rb.stderr[-200:])

    print("D2STR_LOCK %s  %d PASS / %d FAIL" % ("--red" if "--red" in sys.argv else "", ok, bad))
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
