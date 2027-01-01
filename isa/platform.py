"""TriRV VM 平台内存映射（模拟器默认平台）。

D-05 ACLINT MTIMER 过渡：标准 ACLINT 将 MTIME 与 MTIMECMP 放在独立基址；
TriRV40 的架构字是 40 trit（8 tryte），因此 VM 平台把每个寄存器适配为
一个 40-trit 字（不是 ACLINT 的 64-bit 宽度），地址布局/角色保持 ACLINT
的独立基址模型。基址位于 64 MiB guest RAM 之外。
"""
from __future__ import annotations

ACLINT_MTIME_BASE = 0x10000000
ACLINT_MTIMECMP_BASE = 0x10001000
ACLINT_REGISTER_WORD_TRYTES = 8

__all__ = [
    "ACLINT_MTIME_BASE",
    "ACLINT_MTIMECMP_BASE",
    "ACLINT_REGISTER_WORD_TRYTES",
]
