#ifndef MODZH_COMBAT_CHARMOD_H__
#define MODZH_COMBAT_CHARMOD_H__

#include <mutex>
#include <unordered_map>
#include <vector>

#include "Define.h"
#include "ObjectGuid.h"
#include "SharedDefines.h"

class Object;
class Player;
class Unit;

struct SpellInfo;

// ==================================================================================================
// 职业属性调整 (CharMod) —— 序位 25
//
// 旧核心位置: xiaohuaiazcore/src/server/scripts/Custom/UnitMod/CharMod/ (CharMod.h 137 + CharMod.cpp 500)
//
// 玩法: 按**玩家职业**配一行, 影响三类东西 ——
//   1) 额外属性: 把 力量/敏捷/智力/精神 按系数换算成 攻强 / 法伤 / 治疗强度
//   2) 属性上限: 护甲、生命、法力、急速等级、近战伤害、法术伤害、治疗量、躲闪、招架、格挡、爆击
//   3) 伤害倍率: 打玩家(PVP)与打怪(PVE)分别配一套 近战 / 法术 / 治疗 倍率, 外加一个受伤减免百分比
//
// --------------------------------------------------------------------------------------------------
// 数据表 (世界库)
//
//   `_属性调整_职业`   31 列, 每行一个职业; 列顺序必须与 CharMod::Load 的 SELECT 一致
//   `__转职保留技能`   转职时不清掉的法术白名单 (列名 `技能ID`)
//
// --------------------------------------------------------------------------------------------------
// ★ 旧核心里的死代码 (本模块**保留**了函数但不再接入, 详见 cpp 内各处说明)
//
//   1) `StaticStatsMap / StaticCombatRatingMap / StaticHealth / StaticSpellPower / StaticHealPower /
//      StaticAttackPower / StaticRangeAttackPower` 这一整套"按地图+VIP 覆写静态属性"的功能:
//      旧核心 `CharMod::Load` 里只做了 `StaticStatVec.clear()`, **从头到尾没有任何 SELECT 往里填数据**,
//      所以 `ModStats()` 恒走 else 分支把全部字段清零, 核心里的 `if (StaticXxx > 0)` 恒不成立。
//      ⇒ 该功能在旧核心就是死的, 本模块不再实现, 只保留 `ModStats()` 空壳与说明。
//   2) `p_sp / p_ap / p_heal` 三个玩家字段: 只在 `Player` 构造函数里被赋 0, 全库无赋值点,
//      故 `GetExtraSP/AP/Heal` 里与它们相加的一项恒为 0。系数项(精神转法伤 等)是活的。
//
// --------------------------------------------------------------------------------------------------
// ★ 与旧核心的差异 (核心零改动下的等价替代, 逐条见 CharModHooks.cpp 文件头)
//
//   旧核心把补丁插进 StatSystem.cpp / Unit.cpp 的计算过程里, 新核心这些位置多数没有钩子。
//   按"零改核近似复刻"路线, 落点分三类:
//     (A) 有精确钩子, 语义完全等价 —— 攻强、最大生命、最大法力
//     (B) 有等价钩子, 时机不同     —— 各项伤害倍率/上限 (旧核心在 DealDamage 前后, 新核心在伤害结算钩子)
//     (C) 无钩子, 改为定期覆写     —— 护甲/躲闪/招架/格挡/爆击 上限、额外法伤/治疗 (幂等或脏值检测)
//   (C) 类都实现成**幂等**操作(clamp 或直接比对后写), 因此可以安全重复执行, 不会累加。
// ==================================================================================================

// 旧 CharMod.h 的 StatLimitTypes
enum StatLimitTypes
{
    LIMIT_ARMOR,
    LIMIT_DODGE,
    LIMIT_PARRY,
    LIMIT_BLOCK,
    LIMIT_CRIT,
    LIMIT_HASTE,
    LIMIT_HP,
    LIMIT_MANA,
    LIMIT_MELEEDMG,
    LIMIT_SPELLDMG,
    LIMIT_HEAL
};

// 旧 CharMod.h 的 StatModTypes
enum StatModTypes
{
    CHAR_MOD_PVP_MELEE_DMG,
    CHAR_MOD_PVP_SPELL_DMG,
    CHAR_MOD_PVP_HEAL,
    CHAR_MOD_PVE_MELEE_DMG,
    CHAR_MOD_PVE_SPELL_DMG,
    CHAR_MOD_PVE_HEAL,
    CHAR_MOD_REDUCE_DMG
};

// 旧 CharMod.h 的 SwitchStatTypes —— 属性换算系数
enum SwitchStatTypes
{
    SWITCH_SPIRIT2SP,
    SWITCH_SPIRIT2HEAL,
    SWITCH_INTELLECT2SP,
    SWITCH_INTELLECT2HEAL,
    SWITCH_STRENGTH2AP,
    SWITCH_AGILITY2AP,
    SWITCH_SPIRIT2AP,
    SWITCH_INTELLECT2AP,
    SWITCH_STRENGTH2SP,
    SWITCH_AGILITY2SP,
    SWITCH_STRENGTH2HEAL,
    SWITCH_AGILITY2HEAL
};

// `_属性调整_职业` 的一行。字段名与表列名一一对应。
struct CharStatTemplate
{
    uint8 classIndex = 0;

    // 伤害/治疗倍率: 打玩家 与 打怪 各一套
    float meleePVPDmgMod = 1.0f;
    float spellPVPDmgMod = 1.0f;
    float healPVPMod     = 1.0f;
    float meleePVEDmgMod = 1.0f;
    float spellPVEDmgMod = 1.0f;
    float healPVEMod     = 1.0f;

    // 受伤减免百分比(0~100)
    float reduceDmgMod = 0.0f;

    // 上限类
    float   armorLimit    = 1000000.0f;
    float   dodgeLimit    = 1000000.0f;
    float   parryLimit    = 1000000.0f;
    float   blockLimit    = 1000000.0f;
    float   critLimit     = 1000000.0f;
    uint32  hasteLimit    = 0;
    uint32  hpLimit       = 0;
    uint32  manaLimit     = 0;
    uint32  meleeDmgLimit = 0;
    uint32  spellDmgLimit = 0;
    uint32  healLimit     = 0;

    // 属性换算系数
    float spirit2SP       = 0.0f;
    float spirit2Heal     = 0.0f;
    float intellect2SP    = 0.0f;
    float intellect2Heal  = 0.0f;
    float strength2AP     = 0.0f;
    float agility2AP      = 0.0f;
    float spirit2AP       = 0.0f;
    float intellect2AP    = 0.0f;
    float strength2SP     = 0.0f;
    float agility2SP      = 0.0f;
    float strength2Heal   = 0.0f;
    float agility2Heal    = 0.0f;
};

class CharMod
{
public:
    static CharMod* instance()
    {
        static CharMod instance;
        return &instance;
    }

    // 从 `_属性调整_职业` / `__转职保留技能` 装载配置。
    // 挂载点: `WorldScript::OnLoadCustomDatabaseTable`(启动) + `WorldScript::OnAfterConfigLoad(reload=true)`
    //         (`.reload config`) —— 两张表已改为双缓冲, 可安全在运行期重跑(见 CharMod.cpp)。
    // 重载后会把在线玩家的快照清空, 使其在下一轮 `PeriodicApply` 按新配置重算。
    void Load();

    // 玩家上线: 建立档案并施加一次(旧 CharModPlayerScript::OnLogin -> ModLimit)
    void OnPlayerLogin(Player* player);
    // 玩家下线: 丢弃档案
    void OnPlayerLogout(Player* player);

    // ----------------------------------------------------------------------------------------------
    // (A) 精确钩子: 语义与旧核心完全一致
    // ----------------------------------------------------------------------------------------------

    // 旧 StatSystem.cpp:510 `val2 += sCharMod->GetExtraAP(this)` —— 攻强 base 值
    void ModifyAttackPowerBase(Player* player, float& baseValue, bool ranged);

    // 旧 StatSystem.cpp:329-330 生命上限
    void ClampMaxHealth(Player* player, float& value);
    // 旧 StatSystem.cpp:351-352 法力上限
    void ClampMaxPower(Player* player, Powers power, float& value);

    // ----------------------------------------------------------------------------------------------
    // (B) 伤害/治疗结算钩子: 与旧核心同数值, 时机不同(见 CharModHooks.cpp 文件头)
    // ----------------------------------------------------------------------------------------------

    void ModifyMeleeDamage(Unit* attacker, Unit* victim, uint32& damage);
    void ModifySpellDamage(Unit* attacker, Unit* victim, int32& damage);
    void ModifyHeal(Player* healer, Unit* target, uint32& heal);

    // 受击侧的"减伤百分比"。旧核心把它算进 absorb(客户端飘字显示"吸收"), 本模块改为直接减伤害,
    // 数值等价但**显示不同** —— 见 CharModHooks.cpp 文件头 [已知差异 2]。
    void ModifyDamageTaken(Unit* victim, uint32& damage);

    // ----------------------------------------------------------------------------------------------
    // (C) 定期覆写: 幂等, 由 OnPlayerUpdate 按 CLAMP_INTERVAL 节流调用
    // ----------------------------------------------------------------------------------------------

    void PeriodicApply(Player* player);

    // ----------------------------------------------------------------------------------------------
    // 转职 (旧 CharMod::ModClass / AddGossip)
    // ----------------------------------------------------------------------------------------------

    void ModClass(Player* player, uint8 targetClass);
    void AddClassChangeGossip(Player* player, Object* obj);

    // ----------------------------------------------------------------------------------------------
    // 查询接口: 供其它序位复用(旧 GetLimit / GetMod / GetValue)
    // ----------------------------------------------------------------------------------------------

    float GetLimit(StatLimitTypes type, uint8 unitClass) const;
    float GetMod(StatModTypes type, uint8 unitClass) const;
    float GetValue(SwitchStatTypes type, uint8 unitClass) const;

    int32 GetExtraSP(Player* player) const;
    int32 GetExtraAP(Player* player) const;
    int32 GetExtraHeal(Player* player) const;

private:
    // 每玩家一份: 记住本模块上一次写进去的"额外法伤/额外治疗", 用于把引擎的重算结果还原成 base
    struct PlayerSnapshot
    {
        int32 extraSpellPower = 0;
        int32 extraHealPower  = 0;
    };

    CharStatTemplate const* GetTemplate(uint8 unitClass) const;

    // 幂等 clamp: 值超过上限才写, 不超过什么都不做
    void ApplyArmorLimit(Player* player, CharStatTemplate const* temp) const;
    void ApplyPercentageLimits(Player* player, CharStatTemplate const* temp) const;
    void ApplySpellPowerBonus(Player* player, CharStatTemplate const* temp);

    // 旧 CharMod::CheckSkill —— 转职时判定"这个法术是不是专业技能/坐骑/小宠物(要保留)"
    static bool IsPreservedSpell(SpellInfo const* spellInfo);

    // ★ 2026-09-28: 两张配置表已从本类**移出** —— 改为 `CharMod.cpp` 匿名命名空间里的
    //   "原子换指针 + 旧表永不释放"双缓冲(`CharModTableRef()` / `CharModSpellListRef()`)。
    //   原为:
    //     std::unordered_map<uint8, CharStatTemplate> _templates;
    //     std::vector<uint32>                         _altClassSpells;   // `__转职保留技能`
    //   ⇒ 二者**无锁**, 而 `_templates` 的读者(`GetTemplate()` ← `GetLimit()` / `GetMod()` /
    //     `GetValue()` / `PeriodicApply()`)在**地图线程的每 tick 属性计算**路径上
    //     ⇒ 补回 `OnAfterConfigLoad` 后运行期 `clear()` 即 UB。
    //   ⚠️ 与下面 `_snapshots` 的区别: `_snapshots` 是**真·运行期可变状态**(地图线程与登出并发写),
    //     仍由 `_mutex` 保护, **不变**。双缓冲只覆盖两张"装载后不可变"的配置表。

    std::unordered_map<ObjectGuid, PlayerSnapshot>    _snapshots;
    std::mutex                                        _mutex;
};

#define sCharMod CharMod::instance()

#endif // MODZH_COMBAT_CHARMOD_H__
