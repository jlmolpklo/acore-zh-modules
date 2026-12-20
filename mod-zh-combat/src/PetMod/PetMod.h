#ifndef MODZH_COMBAT_PETMOD_H__
#define MODZH_COMBAT_PETMOD_H__

#include <mutex>
#include <unordered_map>

#include "Define.h"
#include "ObjectGuid.h"

class Guardian;
class Player;
class Unit;

// ==================================================================================================
// 宠物属性修正 (PetMod) —— 序位 22
//
// 旧核心位置: xiaohuaiazcore/src/server/scripts/Custom/PetMod/ (PetMod.h 27 + PetMod.cpp 160)
//
// 玩法: 按**宠物主人的职业**给宠物加属性, 配置表 `_属性调整_宠物` 每行一个职业。
//   * 物理伤害  += 主人某系强度 * 职业系数 (主人强度按职业取: 猎人远程AP / 牧师暗影法强 / ...
//     详见 PetMod.cpp::GetOwnerPowerBase)
//   * 最大血量  += 主人最大血量 * 血量百分比
//   * 护甲      = min(护甲, 护甲值上限)   —— 是**上限**不是加成, 且只有配置了该职业的行才生效
//   另有两个硬编码特例(见 PetMod.cpp 顶部常量区):
//   * 血虫(24207): 伤害系数固定 5%、血量系数固定 20%(覆盖配置表)
//   * 猎人主人的若干光环: 额外按主人远程伤害/最大血量再补一档百分比
//
// --------------------------------------------------------------------------------------------------
// 数据表 (世界库; 旧核心已有中文名, 零迁移)
//
//   `_属性调整_宠物`   旧名 `_pet`
//     职业索引                         主人职业 (Classes 枚举值)
//     根据玩家伤害增加物理伤害百分比    宠物物理伤害 = 主人强度 * 该百分比
//     根据玩家伤害增加法术伤害百分比    仅由 GetSpAddPct 读取(死代码, 见下), 本模块不再使用
//     根据玩家血量增加血量百分比        宠物血量 += 主人最大血量 * 该百分比
//     护甲值上限                       宠物护甲上限
//
//   列顺序必须与 PetMod.cpp::PetMod::Load 里的 SELECT 一致(内核按位置取值 fields[i])。
//   该表是运营手工配置, SQL 文件只写 CREATE TABLE IF NOT EXISTS, 绝不 DROP。
//
// --------------------------------------------------------------------------------------------------
// 与旧核心的差异 (核心零改动下的等价替代, 详见 PetModHooks.cpp 文件头)
//
//   旧核心把 3 个函数调用**插进核心** StatSystem.cpp 里宠物的属性计算过程中:
//       Guardian::UpdateArmor()           末尾  sPetMod->GetArmorLimit(this, value)
//       Guardian::UpdateMaxHealth()       末尾  sPetMod->GetHpMod(this, value)
//       Guardian::UpdateDamagePhysical()  末尾  sPetMod->GetMinDmgMod(this, mindamage, maxdamage)
//   新核心这三处**没有脚本钩子**, 且都是"算完 base 再加/再夹"的模式。
//   本模块改为在宠物属性被引擎重算**之后**补施加一次, 用"上次写入值"做脏值检测, 保证
//   既不重复累加、也不会漏掉引擎的重算。语义与旧核心一致, 差异只在时机(同一 tick 内稍晚)。
// ==================================================================================================

struct PetModTemplate
{
    float dmgAddPct;     // 根据玩家伤害增加物理伤害百分比
    float spAddPct;      // 根据玩家伤害增加法术伤害百分比 (仅 GetSpAddPct 使用)
    float hpAddPct;      // 根据玩家血量增加血量百分比
    float armorLimit;    // 护甲值上限
};

class PetMod
{
public:
    static PetMod* instance()
    {
        static PetMod instance;
        return &instance;
    }

    // 从 `_属性调整_宠物` 装载全部配置(旧 PetMod::Load)。
    // 挂载点: `WorldScript::OnLoadCustomDatabaseTable`(启动) + `WorldScript::OnAfterConfigLoad(reload=true)`
    //         (`.reload config`) —— 表已改为双缓冲, 可安全在运行期重跑(见 PetMod.cpp)。
    void Load();

    // 宠物属性被引擎重算后补施加本模块的修正; 内部做脏值检测, 可每 tick 安全调用
    // (旧核心是在 Guardian::UpdateArmor / UpdateMaxHealth / UpdateDamagePhysical 里各调一个函数)
    void ApplyMods(Guardian* guardian);

    // 宠物离开世界时丢弃它的脏值快照, 避免容器无界增长
    void ForgetGuardian(ObjectGuid const& guid);

    // 旧 PetMod::GetSpAddPct —— 全库**无调用点**(旧核心与新核心都没有人调它), 按"死代码保留"
    // 处理: 原样保留, 等后续功能接入时直接可用。启用方式见 PetMod.cpp 中该函数上方的注释。
    float GetSpAddPct(Unit* owner);

private:
    // 本模块上一次写进宠物属性字段的值, 用于判断"引擎是否刚重算过"
    struct GuardianSnapshot
    {
        float  minDamage = 0.0f;
        float  maxDamage = 0.0f;
        uint32 maxHealth = 0;
        uint32 armor     = 0;
    };

    // 取某职业的配置行; 未配置返回 nullptr
    PetModTemplate const* GetTemplate(uint8 unitClass) const;

    // 旧 PetMod::GetMinDmgMod 里 switch(owner->getClass()) 的那段: 按职业取"主人强度"
    int32 GetOwnerPowerBase(Player* owner) const;

    void ApplyDamageMod(Guardian* guardian, Player* owner, PetModTemplate const* temp,
                        float& minDamage, float& maxDamage) const;
    void ApplyHealthMod(Guardian* guardian, Player* owner, PetModTemplate const* temp, float& maxHealth) const;
    void ApplyArmorLimit(Guardian* guardian, PetModTemplate const* temp, float& armor) const;

    // ★ 2026-09-28: 配置表已从本类**移出** —— 改为 `PetMod.cpp` 匿名命名空间里的
    //   "原子换指针 + 旧表永不释放"双缓冲(`PetModTableRef()`), 与 CharMod / CreatureMod / ZoneAura 同款。
    //
    //   移出前是:
    //     std::unordered_map<uint8, PetModTemplate> _templates;   // `_属性调整_宠物` 全表
    //   ⚠️ 原文写的是"只在 `Load()` 里写, 之后只读; 读者侧不加锁(因为 `Load()` 早于地图线程)" ——
    //      前半句对, 后半句的**前提已被 reload 钩子打破**, 且原文另一处更严重的断言"读者全在锁内"
    //      **是错的**。逐条:
    //     ① `Load()` 确实取 `_mutex`, 但 `GetTemplate()`(`PetMod.cpp:106`) 读 `_templates`
    //        **完全不持锁**, 两处调用点(`ApplyMods` 的 `:247` 与 `GetSpAddPct` 的 `:316`)
    //        也都在锁外 ⇒ 那把锁**从未保护过** `_templates`(它保护的是 `_applied`);
    //     ② 读者 `ApplyMods()` 跑在**地图线程**(`OnAllCreatureUpdate`, 跨地图并发),
    //        而本序位**有** reload 钩子 ⇒ 运行期 `clear()` = 遍历时销毁容器 = **UB**;
    //     ③ 更糟的是 `GetTemplate()` 返回的是**表内条目的指针**(`&itr->second`), 调用方
    //        (`ApplyMods`) 会持有它跨越 `ApplyDamageMod` / `ApplyHealthMod` / `ApplyArmorLimit`
    //        三次调用 ⇒ 旧表被释放即**悬垂指针**。
    //   ⇒ 结论: 本序位**不是"加一把锁"能解决的**(见上 ③ —— 锁在 `GetTemplate()` 里放掉之后,
    //     调用方手里的指针依然悬空), 必须用"旧表永不释放"的双缓冲。
    //
    //   ⚠️ 本双缓冲**只**覆盖"装载后不可变"的配置表; `_applied`(宠物 GUID -> 上次写入的属性值,
    //      跨地图并行更新)是**真·可变状态**, 仍由 `_mutex` 保护, **不变**。
    std::unordered_map<ObjectGuid, GuardianSnapshot> _applied;
    std::mutex                                       _mutex;
};

#define sPetMod PetMod::instance()

#endif // MODZH_COMBAT_PETMOD_H__
