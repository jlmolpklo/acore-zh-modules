#include "Recruit.h"

#include "Item.h"
#include "Player.h"
#include "ScriptMgr.h"

// ==================================================================================================
// 序位 37 Recruit —— 核心钩子接入
//
// 旧调用点 -> 新钩子 对照表
// --------------------------------------------------------------------------------------------------
//   旧核心位置                                             | 新核心落点                                | 级别
//   -------------------------------------------------------|-----------------------------------------|------
//   DataLoader.cpp:217  sRecruit->Load()                   | WorldScript::OnAfterConfigLoad            | (A)
//   (DataLoader.cpp:283 忽略 reload 参数, 每次都 LoadAll)   |   -> 同样无条件调用(见下注 ①)              | (A)
//   MainFunc.cpp:517    case MF_RECRUIT                    | sRecruit->RegisterToMainFunc()            | (B)
//   MainFunc.cpp:626/665/705  物品/NPC/物体 gossip 选择     | sMF->RegisterSender(SENDER_RECRUIT_*)     | (B)
//   MainFunc.cpp:642/683/722  同一三处的输入框分支          | sMF->RegisterCodeSender(SENDER_RECRUIT_NEW)| (B)★
//   MiscHandler.cpp:112  RecruitAcceptOrCancel(早派发)      | PlayerScript::OnPlayerGossipSelect        | (A)★
//   Player.cpp:26328     RecruitItemReward                 | PlayerScript::OnPlayerLootItem            | (A)
//   Player.cpp:592       RecruitXPReward(击杀经验)          | PlayerScript::OnPlayerGiveXP(KILL)        | (A)★
//   Player.cpp:8021      RecruitXPReward(战场荣誉折算经验)   | PlayerScript::OnPlayerGiveXP(BATTLEGROUND)| (A)★
//   LootHandler.cpp:188/204/384/400  RecruitMoneyReward     | PlayerScript::OnPlayerBeforeLootMoney     | (A)★
//   Player.cpp:8007      RecruitHonorReward                 | **无可用钩子** -> [已知差异 B]             | (C)
//
//   (A) = 语义等价, 仅落点从"核心硬编码"改为"钩子/注册表"。
//   (B) = 跨模块, 必须走 framework 注册表(见 .h 的"侵入面 3/4/5"与 .cpp 的 RegisterToMainFunc)。
//   (C) = 无法复刻, 已登记已知差异(见 .h 的 [已知差异 B])。
//   ★   = 含刻意偏离/关键手法, 逐条见 .h 的"(a)~(d)"与 features.txt 的三段式留痕。
//
// --------------------------------------------------------------------------------------------------
// 注 ①: 为什么 `OnAfterConfigLoad` 在这里是**正确**的落点(与序位 36 Talisman 不同)
// --------------------------------------------------------------------------------------------------
//   序位 36 的 Talisman 必须改挂 `OnBeforeWorldInitialized`, 因为它的 `Load()` 里有一句
//   `if (sObjectMgr->GetItemTemplate(entry))` —— 而 `OnAfterConfigLoad`(World.cpp:297, 由
//   `SetInitialWorldSettings` 里的 `LoadConfigSettings()` 驱动)早于 `LoadItemTemplates()`
//   (World.cpp:525), 那时物品模板还没加载 ⇒ 整个功能静默空载。
//
//   本序位的 `Recruit::Load()` **只查数据库**(`character_recruit` / `__招募` /
//   `__招募_掉落共享`), 不碰物品模板、不碰 DBC ⇒ 没有这个陷阱。
//   而且数据库在 `OnAfterConfigLoad` 之前就已就绪:
//       Main.cpp:278  StartDB()                        <- 三个库在这里连上
//       Main.cpp:308  sWorld->SetInitialWorldSettings()
//         World.cpp:318  LoadConfigSettings()
//           World.cpp:297  sScriptMgr->OnAfterConfigLoad(reload)
//   ⇒ 直接沿用旧钩子, 不做刻意偏离。
//
//   注 ①-1: 旧 `DataLoaderWorldScript::OnAfterConfigLoad(bool)`(DataLoader.cpp:281) **忽略**了
//   reload 参数, 每次都跑 `LoadAll()`; 旧核心还有一条手工重载路径
//   `DataReloaderCommand`(DataLoader.cpp:314)也跑 `LoadAll()`。本实现同样**无条件**调用 ——
//   `Load()` 内部是"全量重查 + swap", 重复调用幂等, 与旧行为逐字一致。
//
// --------------------------------------------------------------------------------------------------
// 注 ②: 为什么经验共享要按 `xpSource` 收窄
// --------------------------------------------------------------------------------------------------
//   旧核心只在两处调 `RecruitXPReward`:
//       Player.cpp:592   KillRewarder 的击杀经验(XPSOURCE_KILL)
//       Player.cpp:8021  `Player::RewardHonor` 里"战场荣誉折算成经验"(XPSOURCE_BATTLEGROUND)
//   而新钩子 `OnPlayerGiveXP` 的触发点有 4 处: KILL(KillRewarder.cpp:184) /
//   QUEST·QUEST_DF(PlayerQuest.cpp:772) / EXPLORE(Player.cpp:5980) / BATTLEGROUND(Player.cpp:6387)。
//   不过滤 ⇒ 任务经验、探索经验也会被共享出去 —— **超出旧行为**(等于偷偷加了福利)。
//   故此处显式只放行 KILL 与 BATTLEGROUND 两种来源。
//
// --------------------------------------------------------------------------------------------------
// 注 ③: 金币共享为什么挂 `OnPlayerBeforeLootMoney` 而不是 `LootScript::OnLootMoney`
// --------------------------------------------------------------------------------------------------
//   新核心与金钱有关的三个钩子(实测调用点, 全仓**各只有一处**):
//       OnPlayerBeforeLootMoney(Player*, Loot*)   LootHandler.cpp:199 —— 拿到 `Loot*`;
//                                                 早于 `NotifyMoneyRemoved()` 与 `loot->gold = 0`,
//                                                 所以 `loot->gold` 还是本次**掉落总额**。
//                                                 ⚠️ **只触发一次**(排在组队分支**之前**), 不是每人一次。
//       OnPlayerAfterCreatureLootMoney(Player*)   LootHandler.cpp:257 —— 只在**非共享分支**触发,
//                                                 且**拿不到金额**。
//       LootScript::OnLootMoney(Player*, uint32)  LootHandler.cpp:273 —— 给**掉落总额**, 拿不到 `Loot*`。
//
//   旧核心是在拾取处理器**内部**调 `RecruitMoneyReward(player, goldPerPlayer / loot->gold)`,
//   所以拿得到"每人份额"。新核心没有任何钩子直接给出份额 ⇒ 选 `OnPlayerBeforeLootMoney`:
//   它是**唯一同时拿到 `Loot*` 和"尚未清零的总额"**的钩子, 模块据此自己还原份额
//   (还原算法与全部判据逐字对齐核心, 写在 .cpp 的 `RecruitLootMoney` 注释里)。
//   ⇒ 原 [已知差异 A] 已消除, 只剩 [A'] 一条受限账号的残差(见 .h 文件头)。
// ==================================================================================================

// --------------------------------------------------------------------------------------------------
// 数据加载
// --------------------------------------------------------------------------------------------------
class ZhCharsRecruit_WorldScript : public WorldScript
{
public:
    ZhCharsRecruit_WorldScript() : WorldScript("ZhCharsRecruit_WorldScript", {
        WORLDHOOK_ON_AFTER_CONFIG_LOAD      // 注 ①: 与旧 DataLoader 同钩子、同语义(无条件调用)
    }) { }

    // 对应旧 DataLoader.cpp:217(经 DataLoaderWorldScript::OnAfterConfigLoad 驱动)。
    // 旧核心忽略 reload 参数, 此处保持一致 —— 手工 `.reload config` 也能重载招募配置。
    void OnAfterConfigLoad(bool /*reload*/) override
    {
        sRecruit->Load();
    }
};

// --------------------------------------------------------------------------------------------------
// 登录 / 登出 / gossip 回执 / 经验共享 / 掉落物品共享
// --------------------------------------------------------------------------------------------------
class ZhCharsRecruit_PlayerScript : public PlayerScript
{
public:
    ZhCharsRecruit_PlayerScript() : PlayerScript("ZhCharsRecruit_PlayerScript", {
        PLAYERHOOK_ON_LOGIN,
        PLAYERHOOK_ON_LOGOUT,
        PLAYERHOOK_ON_GOSSIP_SELECT,        // 假面板重构后的回执入口(刻意偏离 (d))
        PLAYERHOOK_ON_GIVE_EXP,             // 击杀 / 战场经验共享
        PLAYERHOOK_ON_LOOT_ITEM,            // 掉落物品共享
        PLAYERHOOK_ON_BEFORE_LOOT_MONEY     // 金币共享(注 ③: 自行把"总额"还原成"每人份额")
    }) { }

    // 对应旧 `RecruitPlayerScript::OnLogin`(以及旧核心"登录时把角色库里的
    // recruiterGUIDLow 读回 Player 字段"的隐式行为)。
    // 新核心无该字段 ⇒ 由模块自管 `_pendingRecruiter`, 并在 OnLogin 里防御性地清一次
    // (避免上一会话残留的令牌被复用)。
    void OnPlayerLogin(Player* player) override
    {
        sRecruit->OnLogin(player);
    }

    // 对应旧核心登出时的状态清理。旧核心靠"Player 对象随登出销毁"隐式完成;
    // 新核心的 `_pendingRecruiter` 是模块级容器, 必须显式 erase(ObjectGuid 会被复用)。
    void OnPlayerLogout(Player* player) override
    {
        sRecruit->OnLogout(player);
    }

    // ★ 假面板重构后的回执入口。
    // 旧核心由 `MiscHandler.cpp:112` 的 menuId 早派发驱动(排在核心所有 gossip 校验之前);
    // 新核心没有这个早派发点 ⇒ 走真实 gossip 菜单 + 本钩子。
    // 核心 `HandleGossipSelectOptionOpcode` 的 `guid.IsPlayer()` 分支要求
    // `guid == _player->GetGUID() && menuId == GetGossipMenu().GetMenuId()`, 通过后落到
    // `sScriptMgr->OnPlayerGossipSelect(_player, menuId, sender, action)`
    // (src/server/game/Handlers/MiscHandler.cpp:215)。
    // 按 `menu_id == RECRUIT_MENU_ID` 收窄, 避免与其它模块的 gossip 互相干扰。
    void OnPlayerGossipSelect(Player* player, uint32 menu_id, uint32 /*sender*/, uint32 /*action*/) override
    {
        if (menu_id == RECRUIT_MENU_ID)
            sRecruit->RecruitAcceptOrCancel(player, menu_id);
    }

    // 击杀经验(旧 Player.cpp:592)与战场荣誉折算经验(旧 Player.cpp:8021)。
    // `xpSource` 过滤的判据见文件头"注 ②"; 不过滤会把任务/探索经验也共享出去。
    // `victim` 原样透传(旧核心也是把 `_victim` 传进去, 用于经验日志的击杀者显示);
    // `groupRate` / `group` 的偏差见 .h 的 [已知差异 C] / [已知差异 D]。
    void OnPlayerGiveXP(Player* player, uint32& amount, Unit* victim, uint8 xpSource) override
    {
        if (xpSource == PlayerXPSource::XPSOURCE_KILL || xpSource == PlayerXPSource::XPSOURCE_BATTLEGROUND)
            sRecruit->RecruitXPReward(player, amount, victim, 1.0f, player->GetGroup());
    }

    // 掉落物品共享。对应旧 `Player.cpp:26328` 的
    // `sRecruit->RecruitItemReward(this, newitem, uint32(item->count))`。
    // 新核心的调用点 `sScriptMgr->OnPlayerLootItem(this, newitem, item->count, this->GetLootGUID())`
    // (Player.cpp:13917)就在同一个 `StoreLootItem` 里、紧跟 `SendNewItem` 之后 ⇒ 语义等价。
    void OnPlayerLootItem(Player* player, Item* item, uint32 count, ObjectGuid /*lootguid*/) override
    {
        sRecruit->RecruitItemReward(player, item, count);
    }

    // 金币共享。对应旧 `LootHandler.cpp:188/204`(HandleLootMoneyOpcode)与
    // `LootHandler.cpp:384/400`(HandleLootMoneyFarOpcode, 新核心已并入同一个处理器)两处直调。
    // 旧核心传的是"每人份额", 本钩子拿到的是"掉落总额" + `Loot*`
    // ⇒ 份额的还原放在 `Recruit::RecruitLootMoney` 里做(判据见其实现注释)。
    void OnPlayerBeforeLootMoney(Player* player, Loot* loot) override
    {
        sRecruit->RecruitLootMoney(player, loot);
    }
};

void AddSC_zh_chars_recruit()
{
    new ZhCharsRecruit_WorldScript();
    new ZhCharsRecruit_PlayerScript();

    // 旧 MainFunc.cpp 的 7 个调用点(1 个主菜单 + 6 个 sender 子菜单 + 3 个输入框分支),
    // 改为向 framework 的 MainFunc 注册表注册。
    // ⚠️ 其中 `RegisterCodeSender` 是本序位**新增**的 framework 接口(输入框 code 注册表),
    //    见 modules/mod-zh-framework/src/MainFunc/MainFunc.h/.cpp。
    sRecruit->RegisterToMainFunc();
}
