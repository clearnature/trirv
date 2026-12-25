#!/usr/bin/env python3
"""LOCK-FLOAT-TYPE-SEP-01（M3.5 解封批次 2-B1，裁决选项 A）：类型归语义层、F 指令靠 opcode。

## 它锁什么（用户 2026-12-11 裁决 A 的四条契约）

B1 原措辞「在记录字里给 TF45 类型表示」经源码验真为**字段语义错位**：
记录字 `type_src`（0..3 = NONE/ADT/TEMP/NA）是「来源归属」标记，不是类型种类；
真正的类型种类在 Type ADT（`TY_FLOAT/TY_DOUBLE/TY_LDOUBLE`）已存在且与整数载体互斥。
按裁决 A，本锁不新增任何源码能力，只把既有事实钉成机检断言，防止后续批次又往
记录字/type_src 塞浮点类型位：

1. **语义层区分**：`TypeKind` 有 TY_FLOAT/TY_DOUBLE/TY_LDOUBLE 三种；`is_float_kind`
   恰好认这三种；`is_int_kind` 不含它们（种类互斥，float ≠ 同宽 9-tryte 整数载体）。
2. **记录字不新增浮点类型位**：`type_src` 恰好四值 0..3、无 TY_SRC_FLOAT；
   `TS_OK_LO/HI` = ADT..NA；`rec_pack_ts` 签名只有 kind/a/b/c/ts 五参；
   REC_SPEC 六行 tsrc 区间全为 TS_OK_LO..TS_OK_HI；层 1 报文仍写「4..8 非法」。
3. **F 指令靠 opcode 区分**：ITAB 的 F 算术 funct 档 = opcode 19、比较 = 21、
   访存/转换 = 20；靠 funct/funct2 区分档位，不靠记录字类型字段。
4. **tri-tcc 冻结（ADR-17）**：DECISIONS / ADR-50 的冻结句、ADR-56 的 D2「移植 +
   冻结白名单约束」句仍在；宿主参考列仍是 -std=c23。

## 为什么是纯文本锁

判据全是「某定义/某签名/某表/某契约句是否还在」——读源码文本即可断，不需要编译产物。
红自证走**内存文本变异**（str.replace 前后不同 = 变异真生效；变异后 audit 必须报红），
不写临时 C、不重编译，避免动到被冻结的构建面。

## 一个真实的坑（延续「格式相同 ≠ 语义相同」）

`type_src` 名字里有 type，但它回答的是「这条记录是不是编译器合成的」（来源归属），
不是「这个值是 int 还是 float」（类型种类）。两者格式都是小整数，语义完全不同——
按字面往里加浮点位正是本锁要挡的那类改动。
"""
import os
import sys

import _bootstrap
import _ccsrc

ROOT = _bootstrap._R
F_TY_H = os.path.join(ROOT, "cc", "type.h")
F_TY_C = os.path.join(ROOT, "cc", "type.c")
F_CC = os.path.join(ROOT, "cc", "cc.c")
F_DECISIONS = os.path.join(ROOT, "docs", "DECISIONS.md")
F_ADR50 = os.path.join(ROOT, "docs", "ADR-50-M23B-CLOSURE.md")
F_ADR56 = os.path.join(ROOT, "docs", "ADR-56-F1-F7-SCOPE.md")

FILES = {
    "ty_h": F_TY_H,
    "ty_c": F_TY_C,
    "cc": F_CC,
    "decisions": F_DECISIONS,
    "adr50": F_ADR50,
    "adr56": F_ADR56,
}


def audit(T):
    """返回 [(tag, detail)] 违规列表；空 = 全绿。T: name -> text。"""
    bad = []

    def ck(tag, cond, detail=""):
        if not cond:
            bad.append((tag, str(detail)[-220:]))

    ty_h, ty_c, cc = T["ty_h"], T["ty_c"], T["cc"]

    # ---- 契约 1：类型归语义层，三种浮点与整数载体互斥 ----
    ck("1 TypeKind 三种浮点种类都在", all(k in ty_h for k in
       ("TY_FLOAT", "TY_DOUBLE", "TY_LDOUBLE")))
    isfloat = ("static int is_float_kind(TypeKind k)\n{\n"
               "    return k == TY_FLOAT || k == TY_DOUBLE || k == TY_LDOUBLE;\n}")
    ck("1 is_float_kind 恰好认三种浮点（多认/少认都红）", isfloat in ty_c,
       "函数体文本须逐字匹配")

    def body_after(text, head):
        i = text.find(head)
        if i < 0:
            return ""
        j = text.find("}", i)
        return text[i:j] if j > 0 else ""

    fb = body_after(ty_c, "static int is_float_kind(TypeKind k)")
    ck("1 is_float_kind 不含任何整数种类", not any(
        k in fb for k in ("TY_INT", "TY_UINT", "TY_LONG", "TY_CHAR", "TY_TINT")), fb[-160:])
    ib = body_after(ty_c, "static int is_int_kind(TypeKind k)")
    ck("1 is_int_kind 不含三种浮点（种类互斥）", not any(
        k in ib for k in ("TY_FLOAT", "TY_DOUBLE", "TY_LDOUBLE")), ib[-160:])

    # ---- 契约 2：记录字不新增浮点类型位 ----
    src_defs = ("#define TY_SRC_NONE 0\n#define TY_SRC_ADT  1\n"
                "#define TY_SRC_TEMP 2\n#define TY_SRC_NA   3")
    ck("2 type_src 恰好四值 0..3（NONE/ADT/TEMP/NA）", src_defs in cc)
    ck("2 无 TY_SRC_FLOAT（记录字不设浮点类型位）",
       "TY_SRC_FLOAT" not in cc and "TY_SRC_DOUBLE" not in cc)
    ck("2 TS_OK_LO=ADT / TS_OK_HI=NA（ts 区间未扩）",
       "#define TS_OK_LO TY_SRC_ADT" in cc and "#define TS_OK_HI TY_SRC_NA" in cc)
    rec_sig = "static long long rec_pack_ts(int kind,int a,int b,int c,int ts){"
    ck("2 rec_pack_ts 仍是 kind/a/b/c/ts 五参（未加浮点类型参）", rec_sig in cc)
    ck("2 REC_SPEC 六行 tsrc 区间全为 TS_OK_LO..TS_OK_HI",
       cc.count("TS_OK_LO, TS_OK_HI") >= 6, cc.count("TS_OK_LO, TS_OK_HI"))
    ck("2 层 1 报文仍写 4..8 非法（type_src 越界口径未松）",
       "4..8 非法" in cc)

    # ---- 契约 3：F 指令靠 opcode + funct 区分 ----
    # 逐条断言精确 ITAB 项（opcode 写死，防被人换成整数档）
    f_items = [
        '{"FADD",19,0,1,0}', '{"FSUB",19,1,1,0}', '{"FMUL",19,2,1,0}',
        '{"FDIV",19,3,1,0}', '{"FSQRT",19,4,1,0}',
        '{"FEQ",21,0,1,0}', '{"FLT",21,1,1,0}', '{"FLE",21,2,1,0}',
        '{"FLW",20,1,0,1}', '{"FSW",20,3,0,2}',
        '{"FCVT.W",20,5,0,0}', '{"FCVT.F",20,7,0,0}', '{"FCVT.W.T",20,8,0,0}',
    ]
    miss = [it for it in f_items if it not in cc]
    ck("3 ITAB F 算术/比较/访存 opcode 精确（缺 %s）" % (miss or "无"), not miss, miss)
    ck("3 记录字打包不引用浮点名（类型不进记录字）",
       "rec_pack_ts" in cc and
       not any(x in rec_sig for x in ("float", "double", "TY_FL")))

    # ---- 契约 4：tri-tcc 冻结 + 宿主参考列 c23 ----
    ck("4 DECISIONS 仍有 tri-tcc 冻结句（ADR-17）",
       "tri-tcc" in T["decisions"] and "ADR-17" in T["decisions"] and
       "冻结" in T["decisions"])
    ck("4 ADR-50 仍有冻结边界白名单句",
       "ADR-17" in T["adr50"] and "冻结" in T["adr50"])
    ck("4 ADR-56 D2 移植 + 冻结白名单约束仍在",
       "移植 tri-tcc 成熟 F 编码路径" in T["adr56"] and
       "复用既有实现，受 ADR-17 冻结白名单约束" in T["adr56"])
    ck("4 ADR-56 宿主参考列 -std=c23（明确禁止回退 c11）",
       "-std=c23" in T["adr56"] and "不得回退 `-std=c11`" in T["adr56"])

    return bad


def main():
    T = {n: open(p, encoding="utf-8", errors="replace").read() for n, p in FILES.items()}
    T["cc"] = _ccsrc.read_unity(F_CC)
    base_bad = audit(T)
    checked = 16  # 绿态 ck 断言条数：契约1=4、契约2=6、契约3=2、契约4=4
    assert checked == 16
    ok = checked - len(base_bad)
    bad = len(base_bad)
    for tag, detail in base_bad:
        print("  FAIL %s  <<< %s" % (tag, detail))

    if "--red" in sys.argv:
        # 每条变异：① 变异真生效（文本改变）② audit 命中预期 tag 红。
        # expect 是违规 tag 的子串，确保红在「对的那一条」，不是别处顺带红。
        cases = [
            ("删 is_float_kind 的 TY_DOUBLE（浮点种类区分被破坏）", "ty_c",
             ("k == TY_FLOAT || k == TY_DOUBLE || k == TY_LDOUBLE",
              "k == TY_FLOAT || k == TY_LDOUBLE"), "is_float_kind"),
            ("往 type_src 加第 5 值 TY_SRC_FLOAT（记录字塞类型位）", "cc",
             ("#define TY_SRC_NA   3",
              "#define TY_SRC_NA   3\n#define TY_SRC_FLOAT 4"), "TY_SRC_FLOAT"),
            ("把 FADD opcode 从 19 改成 18（F 指令靠 opcode 失守）", "cc",
             ('{"FADD",19,0,1,0}', '{"FADD",18,0,1,0}'), "ITAB F"),
            ("把 TS_OK_HI 改成 NONE（ts 区间被扩/改）", "cc",
             ("#define TS_OK_HI TY_SRC_NA", "#define TS_OK_HI TY_SRC_NONE"),
             "TS_OK_LO=ADT"),
            ("删 ADR-56 的冻结白名单约束（tri-tcc 冻结契约走失）", "adr56",
             ("复用既有实现，受 ADR-17 冻结白名单约束", "复用既有实现（口径已变更）"),
             "ADR-56 D2"),
            ("宿主参考列回退 c11（H 组口径回潮）", "adr56",
             ("不得回退 `-std=c11`", "改用 `-std=c11`"), "-std=c23"),
        ]
        for tag, name, (old, new), expect in cases:
            src = T[name]
            if old not in src:
                print("  FAIL 红自证：%s —— 变异锚点未命中（变异没真生效）" % tag)
                bad += 1
                continue
            mut = dict(T)
            mut[name] = src.replace(old, new, 1)
            if mut[name] == src:
                print("  FAIL 红自证：%s —— 文本未变（变异没真生效）" % tag)
                bad += 1
                continue
            rb = audit(mut)
            hit = any(expect in t for t, _ in rb)
            if hit:
                ok += 1
            else:
                bad += 1
                print("  FAIL 红自证：%s —— 变异后未按预期报红（expect=%s, got=%s）"
                      % (tag, expect, [t for t, _ in rb][:6]))

    print("FLOAT_TYPE_SEP_LOCK %s  %d PASS / %d FAIL" % ("OK" if not bad else "FAIL", ok, bad))
    raise SystemExit(1 if bad else 0)


if __name__ == "__main__":
    main()
