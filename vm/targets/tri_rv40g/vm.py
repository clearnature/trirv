"""TriRV40G VM 目标入口（Profile ID: tri_rv40g）。

共享执行入口在 vm/core；本目录只绑定 Profile，不复制执行引擎。
当前状态：部分可用（TriRV40 已实现子集）；见 isa/targets/tri_rv40g。
未实现的 Profile 调用 VM(...) 会抛 ProfileNotImplementedError，
不会静默降级到 TriRV40。
"""
from vm.core.runtime import create_vm, get_target

TARGET_ID = "tri_rv40g"
PROFILE = get_target("tri_rv40g")


def VM(*args, **kwargs):
    """兼容 legacy VM 构造签名；返回绑定本 Profile 的 VM 实例。"""
    return create_vm("tri_rv40g", *args, **kwargs)


__all__ = ["TARGET_ID", "PROFILE", "VM"]
