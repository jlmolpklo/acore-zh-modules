#include "CharMod.h"

#include <unordered_map>

#include "GameTime.h"
#include "ObjectGuid.h"
#include "Player.h"
#include "ScriptMgr.h"
#include "SharedDefines.h"
#include "SpellInfo.h"
#include "Unit.h"

// ==================================================================================================
// 职业属性调整 (CharMod) —— 序位 25, 核心钩子接入
//
// 旧核心把补丁直接插进 StatSystem.cpp / Unit.cpp 的计算过程里, 新核心按"核心零改动"路线改挂脚本钩子。
// 下面按落点分类逐条说明与旧实现的差异。
//
// --------------------------------------------------------------------------------------------------
// (A) 有精确钩子 —— 语义完全等价
// --------------------------------------------------------------------------------------------------
//   额外攻强         旧 StatSystem.cpp:510   val2 += GetExtraAP()
//                    新 PlayerScript::OnPlayerBeforeUpdateAttackPowerAndDamage(float& val2)
//                    ✔ 该钩子在 `SetModifierValue(BASE_VALUE, val2)` 之前, 加的就是 base, 完全等价。
//
//   生命上限         旧 StatSystem.cpp:329   if (hpLimit > 0 && value > hpLimit) value = hpLimit
//                    新 PlayerScript::OnPlayerAfterUpdateMaxHealth(float& value)
//                    ✔ 同位置同语义。
//
//   法力上限         旧 StatSystem.cpp:351   同上
//                    新 PlayerScript::OnPlayerAfterUpdateMaxPower(Powers&, float& value)
//                    ✔ 同位置同语义。
//
// --------------------------------------------------------------------------------------------------
// (B) 有等价钩子 —— 数值等价, 时机不同
// --------------------------------------------------------------------------------------------------
// [已知差异 1] 伤害/治疗倍率与上限
//   旧核心的位置:
//     近战倍率   Unit.cpp:1425   MeleeDamageBonusDone 里, 在护甲减伤之前
//     法术倍率   Unit.cpp:10803  SpellDamageBonusDone 里, 在加成全部算完之后
//     治疗倍率   Unit.cpp:11588  HealBonusDone 里
//     伤害上限   Unit.cpp:913    DealDamage 开头(近战/法术按 damagetype 二选一)
//     治疗上限   Unit.cpp:10158  DealHeal 开头
//   新核心的落点统一是 UnitScript::ModifyMeleeDamage / ModifySpellDamageTaken / ModifyHealReceived,
//   它们在 `Calculate*DamageTaken` 里、CalcAbsorbResist **之前**触发。
//   ⇒ 倍率的乘法结果与旧核心一致(都是线性乘); 上限的夹取也一致。
//   ⇒ 差异: 旧的"上限"是在倍率之后单独夹一次, 新的实现顺序与本文件一致(先倍率后上限), 故等价。
//     唯一不等价的是抗性/护甲减伤基数: 旧核心先用原始伤害算护甲减伤, 本模块先用倍率改伤害再算护甲。
//
// [已知差异 2] 减伤百分比 (reduceDmgMod)
//   旧核心 Unit.cpp:2204 把减免**塞进 absorb**:  `*absorb = GetAbsorb() + GetDamage() * reduce / 100`
//   ⇒ 客户端飘字会显示"吸收 N", 且该减免不计入后续任何计算。
//   新核心没有 absorb 阶段的钩子, 本模块改为在 ModifyXxxDamage 里直接扣减伤害。
//   ⇒ 玩家实际掉血相同; 但**飘字不再显示"吸收"**, 而是伤害数字直接变小。
//
// --------------------------------------------------------------------------------------------------
// (C) 无钩子 —— 改为每 500ms 定期覆写(幂等)
// --------------------------------------------------------------------------------------------------
//   护甲上限/躲闪/招架/格挡/爆击上限   旧 StatSystem.cpp:280/678/718/814/822/859/866/885
//   额外法伤/额外治疗                 旧 Unit.cpp:11109 / 11854
//   这两类在旧核心是"算完 value 之后、写进字段之前"夹一下或加一下, 新核心全程无钩子。
//   本模块改为读回字段值再处理:
//     * 上限类是**幂等**的 clamp(超过才写, 不超过什么都不做), 重复执行不会累加;
//     * 加法类(法伤/治疗)用 CharMod 内 `_snapshots` 记录"上次加了多少",
//       先反推出 base 再加新值, 因此引擎重算后也不会重复累加(与序位 22 PetMod 同款手法)。
//   ⇒ 差异: 引擎重算属性后, 修正最快在下一个 500ms 窗口内生效(旧核心是同一次计算内立即生效)。
//
// [已知差异 3] 急速等级上限 (hasteLimit) —— 未实现
//   旧核心在 Player.cpp:6631/6636/6689 三处夹的是 `m_baseRatingValue[]`, 那是 Player 的私有成员,
//   新核心既没有钩子也没有公开的写入接口(`PLAYER_FIELD_COMBAT_RATING_1` 只是发给客户端的显示值,
//   改它不影响服务端计算)。⇒ 保留配置项与查询接口, 但**不生效**。
// ==================================================================================================

namespace
{
    // (C) 类覆写的执行间隔
    constexpr uint32 CLAMP_INTERVAL = 500;
}

// --------------------------------------------------------------------------------------------------
// 配置装载
// --------------------------------------------------------------------------------------------------
class ZhCombatCharMod_WorldScript : public WorldScript
{
public:
    // ⚠️ 钩子列表是**显式**的 ⇒ 每个要用的钩子都必须登记, 漏登记 = 静默不触发
    ZhCombatCharMod_WorldScript() : WorldScript("ZhCombatCharMod_WorldScript", {
        WORLDHOOK_ON_LOAD_CUSTOM_DATABASE_TABLE,
        WORLDHOOK_ON_AFTER_CONFIG_LOAD
    }) { }

    void OnLoadCustomDatabaseTable() override
    {
        sCharMod->Load();
    }

    // ==============================================================================================
    // ★★ 2026-09-28 补回热重载 —— 取代 2026-09-20 跨批清账的"**刻意不补**"
    //
    //   旧决定(理由**当时成立**): 旧核心把自定义表装载统一挂在 `DataLoader.cpp:281
    //   DataLoaderWorldScript::OnAfterConfigLoad`(启动 + `.reload config` 都跑), 本序位只挂启动钩子
    //   ⇒ 相对旧核心**少了手工重载**; 但**不能**照 PetMod / SpellMod 那样简单补上, 因为
    //   `CharMod::Load()` 不是线程安全的:
    //     `Load()` 开头 `_templates.clear()` / `_altClassSpells.clear()`, 而 `_mutex` 直到函数末尾
    //     才取(且只为清 `_snapshots`); `_templates` 的读者 `GetTemplate()` **完全不取锁**, 由
    //     `GetLimit()` 在**地图线程的每 tick 属性计算**路径上调用; `_altClassSpells` 的读者同样无锁。
    //   ⇒ 运行期重载 = 在别的线程 `find()` / `std::find()` 的同时 `clear()` 整张容器 = **UB**。
    //
    //   ★ 本次采用的方案: 两张表改为 **RCU-lite 双缓冲**("原子换指针 + 旧表永不释放",
    //     与 base 的 `Switch` / `String` / DataLoader 及本模块的 ZoneAura 同款)。
    //     读者只做一次 `acquire` load ⇒ **零阻塞、零调用方改动**。
    //     落点: `CharMod.cpp` 的匿名命名空间(`CharModTableRef()` / `CharModSpellListRef()`)。
    //     ⚠️ 两张表已**不再**是 `CharMod` 的成员; 全部读者都是 `CharMod` 的成员函数(同文件)
    //        ⇒ 用局部名遮蔽即可, **不需要**公开访问器。
    //     ★ "旧表永不释放"在本序位**尤其关键**: `GetTemplate()` 返回的是**表内条目的指针**
    //       (`&itr->second`), 调用方会持有它跨越若干语句 ⇒ 若旧表被释放就是悬垂指针。
    //     ⚠️ `_snapshots`(真·运行期可变状态)仍由 `_mutex` 保护, **本次未改**。
    //
    //   ⚠️ `if (reload)` 守卫**必需**(与 base 三个类一致): 启动时本钩子(`World.cpp:297`, 实参 false)
    //      **早于** `OnLoadCustomDatabaseTable`(`:376`) ⇒ 不加守卫会在开服时白读一遍两张表。
    //
    //   ★ 拓扑顺序: 本序位的**唯一**数据源是世界库表 `_属性调整_职业` / `__转职保留技能`
    //     (`WorldDatabase` 直查), **不依赖任何其它模块的装载结果** ⇒ 与 base/framework 的钩子顺序无关。
    //     (⚠️ 但 `ModClass()` 运行时读 `sSwitch`(`ST_ALT_CLASS`)与 `sReq` —— 那是**使用期**依赖,
    //      与装载期钩子顺序无关。)
    //
    //   ★ 语义改进(顺带): 原实现先 `clear()` 再查库 ⇒ 重载期间存在"空表窗口";
    //     双缓冲改为"先建满新表 → 最后一步发布" ⇒ 读者全程只见到**完整的旧版或新版**。
    // ==============================================================================================
    void OnAfterConfigLoad(bool reload) override
    {
        if (reload)
            sCharMod->Load();
    }
};

// --------------------------------------------------------------------------------------------------
// (A) 精确钩子 + (C) 定期覆写
// --------------------------------------------------------------------------------------------------
class ZhCombatCharMod_PlayerScript : public PlayerScript
{
public:
    ZhCombatCharMod_PlayerScript() : PlayerScript("ZhCombatCharMod_PlayerScript", {
        PLAYERHOOK_ON_LOGIN,
        PLAYERHOOK_ON_LOGOUT,
        PLAYERHOOK_ON_UPDATE,
        PLAYERHOOK_ON_BEFORE_UPDATE_ATTACK_POWER_AND_DAMAGE,
        PLAYERHOOK_ON_AFTER_UPDATE_MAX_HEALTH,
        PLAYERHOOK_ON_AFTER_UPDATE_MAX_POWER
    }) { }

    void OnPlayerLogin(Player* player) override
    {
        sCharMod->OnPlayerLogin(player);
    }

    void OnPlayerLogout(Player* player) override
    {
        sCharMod->OnPlayerLogout(player);
        _timers.erase(player->GetGUID());
    }

    void OnPlayerUpdate(Player* player, uint32 diff) override
    {
        uint32& timer = _timers[player->GetGUID()];
        timer += diff;

        if (timer < CLAMP_INTERVAL)
            return;

        timer = 0;
        sCharMod->PeriodicApply(player);
    }

    void OnPlayerBeforeUpdateAttackPowerAndDamage(Player* player, float& /*level*/, float& val2, bool ranged) override
    {
        sCharMod->ModifyAttackPowerBase(player, val2, ranged);
    }

    void OnPlayerAfterUpdateMaxHealth(Player* player, float& value) override
    {
        sCharMod->ClampMaxHealth(player, value);
    }

    void OnPlayerAfterUpdateMaxPower(Player* player, Powers& power, float& value) override
    {
        sCharMod->ClampMaxPower(player, power, value);
    }

private:
    // 玩家 GUID -> (C) 类覆写的累计时间
    std::unordered_map<ObjectGuid, uint32> _timers;
};

// --------------------------------------------------------------------------------------------------
// (B) 伤害 / 治疗结算
// --------------------------------------------------------------------------------------------------
class ZhCombatCharMod_UnitScript : public UnitScript
{
public:
    ZhCombatCharMod_UnitScript() : UnitScript("ZhCombatCharMod_UnitScript", true, {
        UNITHOOK_MODIFY_MELEE_DAMAGE,
        UNITHOOK_MODIFY_SPELL_DAMAGE_TAKEN,
        UNITHOOK_MODIFY_PERIODIC_DAMAGE_AURAS_TICK,
        UNITHOOK_MODIFY_HEAL_RECEIVED
    }) { }

    void ModifyMeleeDamage(Unit* target, Unit* attacker, uint32& damage) override
    {
        sCharMod->ModifyMeleeDamage(attacker, target, damage);

        // [已知差异 2] 受击侧的减伤百分比
        sCharMod->ModifyDamageTaken(target, damage);
    }

    void ModifySpellDamageTaken(Unit* target, Unit* attacker, int32& damage, SpellInfo const* /*spellInfo*/) override
    {
        sCharMod->ModifySpellDamage(attacker, target, damage);

        if (damage > 0)
        {
            uint32 taken = uint32(damage);
            sCharMod->ModifyDamageTaken(target, taken);
            damage = int32(taken);
        }
    }

    void ModifyPeriodicDamageAurasTick(Unit* target, Unit* attacker, uint32& damage,
                                       SpellInfo const* /*spellInfo*/) override
    {
        // 旧核心的伤害/治疗倍率作用于 `SpellDamageBonusDone`, 而 DOT 的每一跳在**施法时**就已经算过
        // 加成了, 这里如果再乘一次会重复。故周期伤害只应用受击侧的减伤百分比。
        sCharMod->ModifyDamageTaken(target, damage);
    }

    void ModifyHealReceived(Unit* target, Unit* healer, uint32& heal, SpellInfo const* /*spellInfo*/) override
    {
        if (!healer)
            return;

        sCharMod->ModifyHeal(healer->ToPlayer(), target, heal);
    }
};

// --------------------------------------------------------------------------------------------------
// 转职菜单的响应端
//
// 旧核心由 MainFunc 统一分发(sender == SENDER_ALT_CLASS 时调 sCharMod->ModClass)。
// 本模块只提供**响应**, 菜单入口 `CharMod::AddClassChangeGossip` 由 mod-zh-framework 的 MainFunc
// 调用(跨模块调用, 与序位 23 AntiFarm 反向依赖 framework 的情形相同)。
// --------------------------------------------------------------------------------------------------
class ZhCombatCharMod_GossipScript : public PlayerScript
{
public:
    ZhCombatCharMod_GossipScript() : PlayerScript("ZhCombatCharMod_GossipScript", {
        PLAYERHOOK_ON_GOSSIP_SELECT
    }) { }

    void OnPlayerGossipSelect(Player* player, uint32 /*menuId*/, uint32 sender, uint32 action) override
    {
        if (sender != GOSSIP_SENDER_ALT_CLASS)
            return;

        if (action < CLASS_WARRIOR || action > CLASS_DRUID)
            return;

        sCharMod->ModClass(player, uint8(action));
    }

private:
    // 与 CharMod.cpp 内 `GOSSIP_SENDER_ALT_CLASS` 保持一致(旧 FunctionCollection.h 的 SENDER_ALT_CLASS)
    static constexpr uint32 GOSSIP_SENDER_ALT_CLASS = 8002;
};

void AddSC_zh_combat_charmod()
{
    new ZhCombatCharMod_WorldScript();
    new ZhCombatCharMod_PlayerScript();
    new ZhCombatCharMod_UnitScript();
    new ZhCombatCharMod_GossipScript();
}
