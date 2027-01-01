"""7 个 TriRV Profile 的 VM 入口包。

每个子目录只做 Profile 绑定；共享执行入口在 vm/core，目标事实在 isa/targets。
"""
from .tri_rv20e import VM as VM20E  # noqa: F401
from .tri_rv20_mcu import VM as VM20MCU  # noqa: F401
from .tri_rv40g import VM as VM40G  # noqa: F401
from .tri_rv40a import VM as VM40A  # noqa: F401
from .tri_rv80 import VM as VM80  # noqa: F401
from .tri_rv320v import VM as VM320V  # noqa: F401
from .tri_rv640v import VM as VM640V  # noqa: F401

__all__ = ["VM20E", "VM20MCU", "VM40G", "VM40A", "VM80", "VM320V", "VM640V"]
