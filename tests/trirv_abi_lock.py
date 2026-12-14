#!/usr/bin/env python3
"""F5 ABI 机读表锁：abi/trirv_abi.json 与规范文本、目标实测三方一致。

三面核对：
  T  文本面：蓝图 STD-TRV-ABI-01 一节的度量表述与位运算黄金表逐条对得上 JSON；
  R  实测面：用被测编译器编探针、VM 跑退出码，sizeof / _Alignof / 成员偏移 /
     char 回绕 / 11 条位运算黄金例逐条等于 JSON（目标值是三值语义，宿主值是错的）；
  J  自洽面：trits_per_word = trits_per_tryte × trytes_per_word，tryte_states = 3^5，
     char.max = tryte_states - 1。

--red 变异自证（三面各一）：改 JSON 的 int.size、改文本黄金例、改实测期望，
任一面不同必须被报出；否则锁是假绿。

用法：python3 tests/trirv_abi_lock.py [--red]
环境变量 TRV_ABILOCK_CC 指定被测二进制。
"""
import json
import os
import re
import subprocess
import sys

import _bootstrap
from _build_cache import build_host_cc

ROOT = _bootstrap._R
VM = os.path.join(ROOT, "vm", "bin", "trirv_vm")
ABI_JSON = os.path.join(ROOT, "abi", "trirv_abi.json")
BLUEPRINT = os.path.join(ROOT, "docs", "ARCH-ROUTE-B-BLUEPRINT.md")

TYPE_SPELL = {
    "char": "char", "_Bool": "_Bool", "short": "short", "int": "int",
    "long": "long", "long long": "long long", "float": "float",
    "double": "double", "long double": "long double", "pointer": "void *",
}


def abi_section():
    text = open(BLUEPRINT, encoding="utf-8").read()
    i = text.index("### STD-TRV-ABI-01")
    j = text.index("### STD-TRV-LANG-02")
    return text[i:j]


def parse_golden(section):
    """从文本表取 (expr, trirv)；expr 里可能有转义的 \\|。"""
    rows = []
    for line in section.splitlines():
        m = re.match(r"^\|\s*`([^`]+)`\s*\|\s*(\d+)\s*\|\s*\*\*(\d+)\*\*\s*\|", line)
        if m:
            rows.append((m.group(1).replace("\\|", "|").strip(),
                         int(m.group(2)), int(m.group(3))))
    return rows


def compile_run(cc, scratch, tag, src):
    cf = os.path.join(scratch, "abi_" + tag + ".c")
    tf = os.path.join(scratch, "abi_" + tag + ".trv")
    if os.path.exists(tf):
        os.remove(tf)
    with open(cf, "w") as f:
        f.write(src + "\n")
    r = subprocess.run([cc, os.path.relpath(cf, ROOT), os.path.relpath(tf, ROOT),
                        "-I", "cpp/c/port"], cwd=ROOT, capture_output=True,
                       text=True, timeout=180)
    if r.returncode != 0 or not os.path.exists(tf):
        return None, ((r.stderr or "") + (r.stdout or ""))[-200:]
    v = subprocess.run([VM, "-m", "50000000", os.path.relpath(tf, ROOT)],
                       cwd=ROOT, capture_output=True, text=True, timeout=120)
    for line in v.stderr.splitlines():
        if "exit=" in line:
            return int(line.split("exit=")[-1].split()[0]) & 0xFF, ""
    return None, (v.stderr or "")[-160:]


def compile_only(cc, scratch, tag, src):
    cf = os.path.join(scratch, "abi_" + tag + ".c")
    tf = os.path.join(scratch, "abi_" + tag + ".trv")
    with open(cf, "w") as f:
        f.write(src + "\n")
    r = subprocess.run([cc, os.path.relpath(cf, ROOT), os.path.relpath(tf, ROOT),
                        "-I", "cpp/c/port"], cwd=ROOT, capture_output=True,
                       text=True, timeout=180)
    return r.returncode, ((r.stderr or "") + (r.stdout or ""))[-200:]


def main():
    red = "--red" in sys.argv
    cc = os.environ.get("TRV_ABILOCK_CC") or build_host_cc()
    scratch = _bootstrap.run_dir()
    rows = []

    def check(tag, ok, detail=""):
        rows.append(bool(ok))
        print("%s %s%s" % ("PASS" if ok else "FAIL", tag,
                           (": " + " ".join(str(detail).split())[-240:]) if not ok else ""))

    abi = json.load(open(ABI_JSON, encoding="utf-8"))
    sec = abi_section()

    # ---- J 自洽面 ----
    m = abi["machine"]
    check("J1 机器常数自洽：trits = trytes × trits_per_tryte = 45",
          m["trits_per_word"] == m["trytes_per_word"] * m["trits_per_tryte"] == 45)
    check("J2 tryte 状态数 = 3^5 = 243，char 值域 0..242",
          m["tryte_states"] == 3 ** m["trits_per_tryte"] == 243
          and abi["types"]["char"]["min"] == 0
          and abi["types"]["char"]["max"] == m["tryte_states"] - 1)

    # ---- T 文本面 ----
    check("T1 文本含 char 度量「1 tryte（243 态，值域 0..242）」",
          "1 tryte（243 态，值域 `0..242`）" in sec)
    check("T2 文本含机器字度量「1 机器字（9 tryte = 45 trit）」",
          "1 机器字（9 tryte = 45 trit）" in sec)
    check("T3 文本含 TF45 度量与「聚合体成员对齐 默认 9」",
          "TF45（9 tryte）" in sec and "聚合体成员对齐" in sec and "默认 9" in sec)
    for name in ("short", "int", "long", "long long", "指针"):
        if name not in sec:
            check("T4 文本列出类型 %r" % name, False)
    tg = parse_golden(sec)
    jg = [(g["expr"], g["binary"], g["trirv"]) for g in abi["bitwise_golden"]]
    check("T5 文本黄金表 %d 行与 JSON 逐条相同" % len(tg), tg == jg, "text=%r json=%r" % (tg[:3], jg[:3]))
    check("T6 文本黄金表行数 = 11", len(tg) == 11, len(tg))

    if red:  # 文本面变异：把一条黄金例的实测值改掉必须被报出
        bad = sec.replace("**3**", "**2**", 1)
        check("T-red 篡改文本黄金例被报出", parse_golden(bad) != jg)

    # ---- R 实测面 ----
    for tname, spell in TYPE_SPELL.items():
        t = abi["types"][tname]
        got, err = compile_run(cc, scratch, "sz_" + tname.replace(" ", "_"),
                               "int main(void){ return sizeof(%s); }" % spell)
        check("R sizeof(%s) = %d" % (tname, t["size"]), got == t["size"], err or "got=%r" % got)
    for tname in ("char", "_Bool", "int", "long long", "double", "pointer"):
        t = abi["types"][tname]
        got, err = compile_run(cc, scratch, "al_" + tname.replace(" ", "_"),
                               "int main(void){ return _Alignof(%s); }" % TYPE_SPELL[tname])
        check("R _Alignof(%s) = %d" % (tname, t["align"]), got == t["align"], err or "got=%r" % got)
    p = abi["aggregate"]["probe"]
    got, err = compile_run(cc, scratch, "sz_probe",
                           "%s; int main(void){ return sizeof(struct S); }" % p["struct"])
    check("R 聚合体探针 sizeof = %d" % p["size"], got == p["size"], err or "got=%r" % got)
    got, err = compile_run(cc, scratch, "al_probe",
                           "%s; int main(void){ return _Alignof(struct S); }" % p["struct"])
    check("R 聚合体探针 _Alignof = %d" % p["align"], got == p["align"], err or "got=%r" % got)
    got, err = compile_run(
        cc, scratch, "off_probe",
        "%s; int main(void){ struct S s; return (char *)&s.b - (char *)&s.a; }" % p["struct"])
    check("R 聚合体探针成员偏移 b = %d" % p["offset_b"], got == p["offset_b"], err or "got=%r" % got)
    got, err = compile_run(cc, scratch, "char_neg1",
                           "int main(void){ char c = -1; return c; }")
    check("R char 回绕 -1 -> %d" % abi["types"]["char"]["max"], got == abi["types"]["char"]["max"],
          err or "got=%r" % got)

    for k, g in enumerate(abi["bitwise_golden"]):
        tag = "bw%02d" % k
        got, err = compile_run(cc, scratch, tag,
                               "int main(void){ return %s; }" % g["expr"])
        check("R 位运算 %s = %d" % (g["expr"], g["trirv"]), got == g["trirv"], err or "got=%r" % got)

    bad_rc, _ = compile_only(cc, scratch, "bitint65",
                             "int main(void){ _BitInt(65) x = 1; return (int)x; }")
    check("R _BitInt(65) 编译期拒绝", bad_rc != 0, "rc=%r" % bad_rc)
    ok_rc, _ = compile_only(cc, scratch, "bitint64",
                            "int main(void){ _BitInt(64) x = 1; return (int)x; }")
    check("R _BitInt(64) 接受", ok_rc == 0, "rc=%r" % ok_rc)

    if red:  # 实测面变异：期望改一位必须被报出
        g0 = dict(abi["bitwise_golden"][0])
        g0["trirv"] = 2
        got, _ = compile_run(cc, scratch, "bw_red",
                             "int main(void){ return 1 << 1; }")
        check("R-red 期望值与实测不符被报出", got != g0["trirv"])
        t = dict(abi["types"]["int"])
        t["size"] = 8
        got, _ = compile_run(cc, scratch, "sz_red", "int main(void){ return sizeof(int); }")
        check("R-red sizeof 期望值与实测不符被报出", got != t["size"])

    passed = sum(rows)
    print("ABI lock (STD-TRV-ABI-01): RESULT PASS %d / FAIL %d" % (passed, len(rows) - passed))
    return 0 if passed == len(rows) else 1


if __name__ == "__main__":
    sys.exit(main())
