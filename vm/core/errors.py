"""VM 目标选择相关异常。"""
from __future__ import annotations


class TargetError(Exception):
    """VM 目标层错误基类。"""


class UnknownTargetError(TargetError, KeyError):
    """请求了未登记的 Profile ID/名称。"""


class ProfileNotImplementedError(TargetError, NotImplementedError):
    """Profile 已登记但当前还没有可执行的 VM 后端。"""
