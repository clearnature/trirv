"""TriRV40G：40-trit 自举/裸机宿主基线 Profile（部分实现）。"""
from ..spec import ProfileSpec

PROFILE = ProfileSpec(
    id="tri_rv40g",
    name="TriRV40G",
    width_family=40,
    xlen_trit=40,
    word_trytes=8,
    nreg=32,
    extension_modules=(
        "TI", "TM", "TA", "TF", "TT", "T-PACK", "T-LIT", "TC",
        "Zicsr", "Zifencei", "M/U",
    ),
    privilege_modes=("M", "U"),
    implementation_status="partial",
    vm_available=True,
    pending_fields=("P1-0 软件基线收口",),
    notes="P0-1（2027-01-02 用户批复）冻结：40G v1.0 不含 PMP，PMP/Smepmp 归 40A/v2.0；TF 为当前已实现 TF 核心 + FMA 8 条，TF-full 缺项归 40A/v2.0；U-mode 是逻辑 U 态（CSR 权限 + trap 目标），不提供物理内存隔离保证。A 已补齐 11 条，FMA 长指令 8 条已实现（ADR-63）。状态保持 partial 直到 P1-0 软件基线收口；不能声称完整 40G。",
)
