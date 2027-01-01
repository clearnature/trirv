"""TriRV `misa`（D-06）CSR 值计算。

规范：docs/trirv-privileged-spec-v1.0.md §11（D-02 二进制位布局）。
当前只有 tri_rv40g 为 partial 可执行；planned Profile 只回报 MXL，不虚报扩展位。
"""
from __future__ import annotations


MXL_BITS = {20: 0, 40: 1, 80: 2}


def misa_value(profile) -> int:
    """返回该 Profile 的只读 misa 值（bit 63:62=MXL + 扩展位）。"""
    mxl = MXL_BITS.get(profile.xlen_trit, 3)
    value = mxl << 62
    if profile.implementation_status == "planned":
        return value
    ext = set(profile.extension_modules)
    priv = set(profile.privilege_modes)
    if "TA" in ext or "A" in ext:
        value |= 1 << 0       # TA
    if "TC" in ext:
        value |= 1 << 2       # TC
    if "TF" in ext or "TF80" in ext:
        value |= 1 << 5       # TF
    if "HS/VS/VU/H" in ext or "H" in priv:
        value |= 1 << 7       # H（当前 TriRV40G 不置位）
    if "TI" in ext or "TI-E" in ext:
        value |= 1 << 8       # TI
    if "TM" in ext:
        value |= 1 << 12      # TM
    if "S" in priv:
        value |= 1 << 18      # S
    if "U" in priv:
        value |= 1 << 20      # U
    if "TT" in ext:
        value |= 1 << 26      # TT (T-LOGIC)
    if "T-PACK" in ext:
        value |= 1 << 27      # T-PACK
    if "T-LIT" in ext:
        value |= 1 << 28      # T-LIT
    if "TLW4" in ext or "TI" in ext:
        value |= 1 << 29      # TLW4
    if "Zicsr" in ext:
        value |= 1 << 30      # Zicsr
    if "Zifencei" in ext:
        value |= 1 << 31      # Zifencei
    # bits 32..42：规划扩展发现位，当前未实现，始终读 0（规范 §11）。
    return value


__all__ = ["MXL_BITS", "misa_value"]
