#ifndef MODZH_COMBAT_ZONEAURA_H__
#define MODZH_COMBAT_ZONEAURA_H__

#include <unordered_map>

#include "Define.h"

class Map;
class Player;

// ==================================================================================================
// 区域平衡光环 (ZoneAura) —— 序位 21
//
// 旧核心位置: xiaohuaiazcore/src/server/scripts/Custom/ZoneAura/ (ZoneAura.h 20 + ZoneAura.cpp 115)
//
// 玩法: 在配置了"区域平衡光环"的地图上, 按**阵营人数差**给弱势方叠加光环层数。
//   某区域里 (联盟人数 - 部落人数) = stack:
//     stack > 0 (联盟多) -> 给部落每人叠 stack 层光环, 联盟清掉该光环
//     stack < 0 (部落多) -> 给联盟每人叠 -stack 层光环, 部落清掉该光环
//     stack = 0          -> 该区域所有人清掉该光环
//   统计口径: 只算"当前区域(zone)匹配"且"最大生命值 >= 玩家最小血量"的玩家
//   (血量门槛用于把小号/挂机排除在人数统计之外)。
//
// 换区域时先把所有已配置光环摘掉, 等下一轮(<= 2 秒)按新区域重新施加 —— 见 ZoneAuraHooks.cpp。
//
// --------------------------------------------------------------------------------------------------
// 数据表 (世界库; 旧核心已有中文名, 零迁移)
//
//   `_属性调整_区域平衡光环`   旧名 `_pvp_gap_aura`
//     区域ID          区域(zone) ID, 对应 AreaTable 里 zone == 0 的那一行
//     光环ID          弱势阵营叠加的光环(spell) ID
//     玩家最小血量    参与统计的最低最大生命值
//
//   列顺序必须与 ZoneAura.cpp::ZoneAura::Load 里的 SELECT 一致(内核按位置取值 fields[i])。
//   该表是运营手工配置, SQL 文件只写 CREATE TABLE IF NOT EXISTS, 绝不 DROP。
//
// --------------------------------------------------------------------------------------------------
// 与旧核心的差异(仅一处, 属零核心改动下的等价替代)
//
//   旧核心把配置表放在全局: `extern std::unordered_map<uint32, ZoneAuraTemplate> ZoneAuraMap;`
//   本模块改为模块自管, 并对外提供 `RemoveAllZoneAuras(Player*)`
//   (旧 `ZoneAuraScript::OnUpdateZone` 就是遍历该 map 逐个 `RemoveAura`, 行为完全等价)。
//   理由: 避免在全局命名空间暴露一个名字过于通用的可变变量。
//
//   ★★ 2026-09-28 追加(热重载): 该表**不再**是 `ZoneAura` 的成员, 已移入 `ZoneAura.cpp` 的
//      匿名命名空间, 走 **RCU-lite 双缓冲**("原子换指针 + 旧表永不释放")。
//      原因: 本序位补回了 `OnAfterConfigLoad(bool reload)` 钩子(数据源 `_属性调整_区域平衡光环`
//      会随 `.reload config` 变), 而原实现是无锁成员 + 地图线程读者 ⇒ 运行期 `clear()` = UB。
//      ⚠️ 表**不再导出**, 全部读者都是 `ZoneAura` 的成员函数(同文件) ⇒ 用局部名遮蔽即可,
//         **不需要**公开访问器。见 `ZoneAura.cpp` 的 `ZoneAuraTableRef()`。
// ==================================================================================================

struct ZoneAuraTemplate
{
    uint32 aura;      // 光环ID
    uint32 limitHP;   // 玩家最小血量
};

class ZoneAura
{
public:
    static ZoneAura* instance()
    {
        static ZoneAura instance;
        return &instance;
    }

    // 从 `_属性调整_区域平衡光环` 装载全部配置(旧 ZoneAura::Load)
    // 挂载点: `WorldScript::OnLoadCustomDatabaseTable`(启动) + `WorldScript::OnAfterConfigLoad(reload=true)`
    //         (`.reload config`) —— 表已改为双缓冲, 可安全在运行期重跑(见 ZoneAura.cpp)。
    void Load();

    // 统计某区域内 (联盟人数 - 部落人数); 旧 ZoneAura::GetAuraStack 逐行等价
    int32 GetAuraStack(Map* map, uint32 zone, uint32 limitHP);

    // 按人数差给该地图上各区域的玩家施加/移除平衡光环(旧 ZoneAura::UpdateAura)
    void UpdateAura(Map* map);

    // 摘掉该玩家身上所有"已配置"的平衡光环(旧 ZoneAuraScript::OnUpdateZone 的等价提取)
    void RemoveAllZoneAuras(Player* player);

    // ★ 2026-09-28: 配置表已从本类**移出**(见上方"与旧核心的差异"末段)。
    //   原为 `private:` 段的 `std::unordered_map<uint32, ZoneAuraTemplate> _zoneAuras;`
    //   —— 无锁, 读者在地图线程 ⇒ 补回 `OnAfterConfigLoad` 后运行期 `clear()` 即 UB。
    //   现走 `ZoneAura.cpp` 的"原子换指针 + 旧表永不释放"双缓冲(`ZoneAuraTableRef()`)。
    //   ⇒ 本类现在**无任何成员状态**, 只剩 `instance()` 与各方法。
};

#define sZoneAura ZoneAura::instance()

#endif // MODZH_COMBAT_ZONEAURA_H__
