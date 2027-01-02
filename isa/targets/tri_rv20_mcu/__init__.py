"""TriRV20-MCU：20-trit 嵌入式 MCU Profile（规划，未实现）。"""
from ..spec import ProfileSpec

PROFILE = ProfileSpec(
    id="tri_rv20_mcu",
    name="TriRV20-MCU",
    width_family=20,
    xlen_trit=20,
    word_trytes=4,
    nreg=16,
    extension_modules=("TI-E", "TM", "TT", "M/U"),
    privilege_modes=("M", "U"),
    implementation_status="planned",
    vm_available=False,
    pending_fields=("TI-E 16 GPR 编码", "中断/外设/ACLINT 平台约定", "20-trit 数据通路"),
    notes="P0-1 D3（2027-01-02）：TriRV20-MCU = 基于 20E 的平台 Profile；ISA 与 20E 相同（nreg=16、TI-E + TM + TT + M/U），不新增指令；附加中断/外设/ACLINT 平台约定（平台约定不是新 ISA，也不进 extension_modules）；PMP 同 D1 后置 v2.0；当前无实现。",
)
