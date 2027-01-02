"""TriRV20E：20-trit 极小面积 Profile（规划，未实现）。"""
from ..spec import ProfileSpec

PROFILE = ProfileSpec(
    id="tri_rv20e",
    name="TriRV20E",
    width_family=20,
    xlen_trit=20,
    word_trytes=4,
    nreg=16,
    extension_modules=("TI-E", "TM", "TT", "M/U"),
    privilege_modes=("M", "U"),
    implementation_status="planned",
    vm_available=False,
    pending_fields=("TI-E 16 GPR 编码", "TM/TT 实现", "20-trit 数据通路"),
    notes="P0-1 D3（2027-01-02）：TriRV20E = 最小 ISA 子集（nreg=16、TI-E + TM + TT + M/U）；PMP 同 D1 后置 v2.0；当前代码硬编码 TriRV40/32 GPR，无实现。",
)
