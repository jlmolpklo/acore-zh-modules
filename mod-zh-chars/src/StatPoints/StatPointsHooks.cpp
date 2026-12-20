#include "StatPoints.h"

#include "Creature.h"
#include "Player.h"
#include "ScriptMgr.h"
#include "ScriptedGossip.h"

// ==================================================================================================
// 序位 38 StatPoints —— 核心钩子接入
//
// 旧调用点 -> 新钩子 对照表
// --------------------------------------------------------------------------------------------------
//   旧核心位置                                    | 新核心落点                            | 级别
//   ----------------------------------------------|---------------------------------------|------
//   DataLoader.cpp:228  sStatPoints->Load()       | WorldScript::OnLoadCustomDatabaseTable | (A)
//   StatPoints.cpp:327  OnLogin -> LoadPlayerData | PlayerScript::OnPlayerLogin            | (A)
//                       + Apply(true)
//   StatPoints.cpp:333  OnLogout -> UpdateDB      | PlayerScript::OnPlayerLogout           | (A)
//   GCAddon.cpp:126-137 GC_C_STATPOINTS 上行      | sStatPoints->RegisterToGCAddon()       | (A)
//   MainFunc.cpp:556    case MF_STATPOINTS        | sStatPoints->RegisterToMainFunc()      | (A)
//   Reward.cpp:207-222  奖励模板的斗气点(在线)     | sStatPoints->RegisterToReward()        | (A)
//   Reward.cpp:373-375  邮件奖励(在线 / 离线)      | sStatPoints->RegisterToReward()        | (A)
//   StatPoints.cpp:342  NPCStatPoints(CreatureScript)| CreatureScript("NPCStatPoints")     | (A)
//   CustomCommand.cpp   ._add sps / ._reset sps   | (GM 命令, 属命令批次; 本序位只提供 API) | —
//
//   (A) = 语义等价, 仅落点从"核心硬编码 / Player 字段"改为"钩子 / 注册表"。
//
// --------------------------------------------------------------------------------------------------
// ★ Load() 的钩子选型: OnLoadCustomDatabaseTable(不是 OnAfterConfigLoad)
// --------------------------------------------------------------------------------------------------
//   旧核心把 `sStatPoints->Load()` 放在 DataLoader(DataLoader.cpp:228)里, 与序位 29/30/33 的
//   三个 Load 同批。本模块沿用本域已确立的落点 `WORLDHOOK_ON_LOAD_CUSTOM_DATABASE_TABLE`。
//   ⚠️ 与序位 36 Talisman 的区别要说清楚: Talisman 的 `Load()` 里有
//   `sObjectMgr->GetItemTemplate(entry)` 过滤, 必须晚于 LoadItemTemplates ⇒ 才改挂
//   `OnBeforeWorldInitialized`。**本序位的 Load() 只查库**, 不涉及物品模板
//   ⇒ 不需要那个偏离, 用本域的常规落点即可。
//
// --------------------------------------------------------------------------------------------------
// ★ 刻意**不注册** PLAYERHOOK_ON_CREATURE_KILL
// --------------------------------------------------------------------------------------------------
//   旧 `StatPoints_PlayerScript::OnCreatureKill` 的**函数体整段被注释**
//   (`//player->stat_points[SPT_TOTLAL]++;`) ⇒ 击杀不掉斗气点。照旧不注册该钩子。
//
// --------------------------------------------------------------------------------------------------
// ★ 关于 gossip 重放(本序位**保留**旧行为, 已在 features.txt 登记)
// --------------------------------------------------------------------------------------------------
//   旧 `AddGosip` 每次点击后都会重建同一份菜单(sender 仍是 GOSSIP_SENDER_MAIN + id),
//   且没有任何"已消费"标记 ⇒ 同一个 `CMSG_GOSSIP_SELECT_OPTION` 包**重放**可以再扣一次点数。
//   判据(§8.2 第 6 条): 危害**不外溢** —— 扣的是玩家自己的斗气点, 且点数耗尽即止,
//   不产生他人可见的副作用、也不产生重复的数据库行 ⇒ 属"玩家自伤", 照旧保留,
//   在 features.txt 的"待拍板"里登记(若将来要修, 做法是给菜单加一次性令牌)。
// ==================================================================================================

class ZhCharsStatPoints_WorldScript : public WorldScript
{
public:
    ZhCharsStatPoints_WorldScript() : WorldScript("ZhCharsStatPoints_WorldScript", {
        WORLDHOOK_ON_LOAD_CUSTOM_DATABASE_TABLE,
        WORLDHOOK_ON_AFTER_CONFIG_LOAD
    }) { }

    void OnLoadCustomDatabaseTable() override
    {
        sStatPoints->Load();
    }

    // 旧 `DataLoader.cpp:281 DataLoaderWorldScript::OnAfterConfigLoad(bool)` —— 手工 `.reload config`。
    // ⚠️ `if (reload)` 守卫**必需**: 启动时本钩子(`World.cpp:297`, 实参 `false`)**早于**
    //    `OnLoadCustomDatabaseTable`(`:376`), 不加守卫会在启动时把表白读一遍。
    void OnAfterConfigLoad(bool reload) override
    {
        if (reload)
            sStatPoints->Load();
    }
};

class ZhCharsStatPoints_PlayerScript : public PlayerScript
{
public:
    ZhCharsStatPoints_PlayerScript() : PlayerScript("ZhCharsStatPoints_PlayerScript", {
        PLAYERHOOK_ON_LOGIN, PLAYERHOOK_ON_LOGOUT
    }) { }

    // 旧核心: Player 对象自带 stat_points 字段, 登录时由 `LoadPlayerData` 从
    // `characters.stat_points` 填充, 然后 `Apply(player, true)` 施加属性。
    // 新核心 Player 无该字段 ⇒ 由本模块的 `_states` 承载, 在此处填充 + 施加。
    void OnPlayerLogin(Player* player) override
    {
        sStatPoints->OnLogin(player);
    }

    // 旧核心: 登出时 `UpdateDB(player)` 写回 characters。
    // 新核心改为写入模块自管表 `_斗气`, 并在落库后 erase 本条内存记录
    // (避免 ObjectGuid 复用导致的脏读)。
    void OnPlayerLogout(Player* player) override
    {
        sStatPoints->OnLogout(player);
    }
};

// 旧 StatPoints.cpp:342 `class NPCStatPoints : public CreatureScript`。
// 脚本名**必须**保持 "NPCStatPoints" —— 线上 creature_template.ScriptName 就是这么填的,
// 改名会让已配置的 NPC 直接失去入口(静默失效)。
class ZhCharsStatPointsNpc : public CreatureScript
{
public:
    ZhCharsStatPointsNpc() : CreatureScript("NPCStatPoints") { }

    // 旧核心逐字: `sStatPoints->OpenPanel(player); return true;`
    // ⚠️ `return true;` **之后**的 `ClearMenus() + AddGosip()` 是不可达的死代码, 不搬。
    // ⇒ 与旧核心一致: 点 NPC 只发一份 addon 面板数据, 不弹 gossip 菜单。
    bool OnGossipHello(Player* player, Creature* /*creature*/) override
    {
        sStatPoints->OpenPanel(player);
        return true;
    }

    bool OnGossipSelect(Player* player, Creature* creature, uint32 sender, uint32 /*action*/) override
    {
        ClearGossipMenuFor(player);

        // 旧核心: 第 0 条(sender = GOSSIP_SENDER_MAIN)点击后只是重建菜单。
        if (sender == uint32(GOSSIP_SENDER_MAIN))
        {
            sStatPoints->AddGosip(player, creature);
            return true;
        }

        sStatPoints->AddPoints(player, sender);

        // 旧核心: AddPoints 内部 CLOSE_GOSSIP_MENU 之后, 这里又清一次菜单再重建
        // ⇒ 净效果是"刷新菜单"。照抄该顺序。
        ClearGossipMenuFor(player);
        sStatPoints->AddGosip(player, creature);
        return true;
    }
};

void AddSC_zh_chars_statpoints()
{
    new ZhCharsStatPoints_WorldScript();
    new ZhCharsStatPoints_PlayerScript();
    new ZhCharsStatPointsNpc();

    // 旧 GCAddon.cpp 里硬编码的上行分支, 改为向 framework 注册。
    sStatPoints->RegisterToGCAddon();

    // 旧 MainFunc.cpp:556 的 `case MF_STATPOINTS`, 改为向 framework 的 MainFunc 注册表注册。
    sStatPoints->RegisterToMainFunc();

    // 旧 Reward.cpp 的两处直调, 改为向 framework 的 Reward 注册表注册两个回调。
    sStatPoints->RegisterToReward();
}
