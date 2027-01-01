"""TriRV80：80-trit HPC Profile（规划，未实现）。"""
from ..spec import ProfileSpec

PROFILE = ProfileSpec(
    id="tri_rv80",
    name="TriRV80",
    width_family=80,
    xlen_trit=80,
    word_trytes=16,
    nreg=32,
    extension_modules=(
        "TriRV40A 超集", "80-trit satp/PTE 同构扩宽", "原生全 64 位覆盖",
        "TF80", "TB",
    ),
    privilege_modes=("M", "U", "S", "H", "VS", "VU"),
    implementation_status="planned",
    vm_available=False,
    pending_fields=("80-trit 数据通路/算术", "80-trit satp/PTE", "TF80", "TB"),
    notes="规范表为 TriRV40A 超集 + 原生全 64 位覆盖 + TF80；当前无 80-trit 数据通路；nreg=32 继承自 40A 规划，待 P0 确认。",
)
