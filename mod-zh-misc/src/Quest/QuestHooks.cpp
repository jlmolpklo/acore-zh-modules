// ==================================================================================================
// mod-zh-misc / B8 · 序位 72 Quest(任务增强) —— 钩子层
//
// 旧核心的**八个** `sQuestMod->` 调用点 -> 新核心落点逐条对照(详细留证见 QuestMod.cpp 文件头):
//
//   旧核心出处                                     新核心落点                            状态
//   -------------------------------------------------------------------------------------------------
//   DataLoader.cpp:218  `sQuestMod->Load()`         WorldScript::OnLoadCustomDatabaseTable  已迁移
//   DataLoader.cpp:283  `LoadAll()`                 WorldScript::OnAfterConfigLoad(reload)  已迁移
//     (经 DataLoaderWorldScript::OnAfterConfigLoad)   ⚠️ 旧核心**本来就**支持手工 `.reload config`
//                                                     重载本表(DataLoader.cpp:281-283 会调 LoadAll,
//                                                     而 `sQuestMod->Load()` 就在 LoadAll 里)
//   QuestHandler.cpp:298 `sQuestMod->RandomReward()`  PlayerScript::OnPlayerCompleteQuest     已迁移
//     (紧跟在 `_player->RewardQuest(...)` 之后)        ⚠️ **触发面变宽**, 见下方 ★
//   MainFunc.cpp:519-521  `case MF_QUEST_TELE`        sMF->RegisterHandler(MF_QUEST_TELE)     已迁移
//   MainFunc.cpp:327-330  `case SENDER_QUEST_TELE`    sMF->RegisterSender(QUEST_TELE_SENDER)  已迁移
//   MainFunc.cpp:560-563  `case MF_RANDOM_QUEST`      sMF->RegisterHandler(MF_RANDOM_QUEST)   已迁移
//   Player.cpp:16335      `Player::CanAddQuest` 门槛  —— 无等价钩子 ——                      不迁移
//   GossipDef.cpp:376     `SendQuestGiverQuestDetails` —— 无等价钩子 ——                    不迁移
//
//   ★ `OnPlayerCompleteQuest` 的触发面**比旧核心宽**: 旧核心的调用点在
//     `WorldSession::HandleQuestgiverChooseRewardOpcode` 里(只有"客户端点交任务"这一条路),
//     而新核心的钩子挂在 `Player::RewardQuest` **函数末尾**(核心 `PlayerQuest.cpp:903`)
//     ⇒ 自动完成的任务(`IsAutoComplete()`)、GM 的 `.quest complete` 也会触发。
//     这是**有意接受**的差异: 语义上"交任务时发随机奖励"本就该覆盖这些路径, 且不会漏发。
//     ⚠️ 附带效应: `QuestMod::AddRandomQuest()` 内部调 `AddQuestAndCheckCompletion()`, 若抽到的
//        随机任务**本身是自动完成**的, 会在同一调用栈里再触发一次 `RandomReward` —— 与旧核心
//        行为一致(旧核心同样会在自动完成时进 `RewardQuest`), 不构成死循环(不会无限递归: 第二
//        次只是按几率掷骰发奖, 不再抽随机任务)。
//
// ⚠️ 本文件里的两个脚本类都**显式列出**了 `enabledHooks`, 因此必须把用到的钩子枚举**列全** ——
//    显式列了却漏掉某个 = 那个钩子静默失效(无编译期报错、运行时行为全无)。
//    详见 MIGRATION_PROGRESS.md §5.1.1 与 apps/verify_module.py 第 [4] 项。
//
// ⚠️ 两个 `CreatureScript`(定义在 QuestScripts.cpp)**不列** `enabledHooks` ——
//    `CreatureScript(char const* name)`(`CreatureScript.h:27`)是**单参数**构造, 没有
//    `enabledHooks`; `CreatureScript` / `GameObjectScript` 不走 `CALL_ENABLED_HOOKS` 宏。
//    它们的钩子面由 `verify_module.py` 第 [4] 项之外的方式覆盖。
//
// 注册表键分配(改本文件前先读 features.txt 的"B8 总纲"):
//   MF_QUEST_TELE   —— framework `MFTypes` 里**已存在**的枚举值(`MainFunc.h:44`), 旧核心有 case,
//                      本序位之前**全仓零 handler 注册** ⇒ 落地前是死的(判据 12 第四种形态)。
//   MF_RANDOM_QUEST —— 同上(`MainFunc.h:56`)。
//   sender 7000     —— 旧 `FunctionCollection.h:5 #define SENDER_QUEST_TELE 7000`, **值不可改**。
//                      全仓 sender 键占用情况: 1 / 4001 / 7777 / 7991-7992 / 8000-8001 / 8888 /
//                      9001 / 9008-9009 / 9980-9982 / 9991 / 106000+ ⇒ **7000 空闲, 无撞键**。
// ==================================================================================================

#include "QuestMod.h"
#include "QuestScripts.h"

#include "MainFunc.h"
#include "Object.h"
#include "Player.h"
#include "QuestDef.h"
#include "ScriptMgr.h"

namespace
{
// 旧 `DataLoader.cpp:218 sQuestMod->Load()` + `DataLoader.cpp:281-283`
// (旧 `DataLoaderWorldScript::OnAfterConfigLoad(bool)` 会调 `sDataLoader->LoadAll()`,
//  而 `sQuestMod->Load()` 就在 `LoadAll()` 里 ⇒ 手工 `.reload config` 也会重载)。
//
// ⚠️ 两个钩子都**只**做装载: 启动走 `OnLoadCustomDatabaseTable`, 手工重载走
//    `OnAfterConfigLoad` 且加 `if (reload)` 守卫(启动时那个钩子也会跑一遍, 不加守卫就查两遍库)。
//    与 mod-zh-misc 序位 67/69 及 mod-zh-economy 序位 49-53 的装载范式一致。
class ZhMiscQuest_WorldScript : public WorldScript
{
public:
    ZhMiscQuest_WorldScript() : WorldScript("ZhMiscQuest_WorldScript", {
        WORLDHOOK_ON_LOAD_CUSTOM_DATABASE_TABLE,
        WORLDHOOK_ON_AFTER_CONFIG_LOAD
    }) { }

    // 启动装载(世界库 `_任务` + `_任务_随机配置`)。
    void OnLoadCustomDatabaseTable() override
    {
        sQuestMod->Load();
    }

    // 手工 `.reload config` 重载。`reload == false` 时是启动路径, 已由上一个钩子装载过 ⇒ 跳过。
    void OnAfterConfigLoad(bool reload) override
    {
        if (reload)
            sQuestMod->Load();
    }
};

// 旧 `QuestHandler.cpp:295-298`:
//     `_player->RewardQuest(quest, reward, object);`
//     `//交任务时发随机奖励`
//     `sQuestMod->RandomReward(_player, questId);`
// 新落点: `Player::RewardQuest` 的**最后一条语句**是 `sScriptMgr->OnPlayerCompleteQuest(this, quest)`
// (核心 `PlayerQuest.cpp:903`) ⇒ 位置与旧核心"紧跟 RewardQuest 之后"**逐字等价**。
// ⚠️ 触发面差异见文件头 ★。
class ZhMiscQuest_PlayerScript : public PlayerScript
{
public:
    ZhMiscQuest_PlayerScript() : PlayerScript("ZhMiscQuest_PlayerScript", {
        PLAYERHOOK_ON_PLAYER_COMPLETE_QUEST
    }) { }

    // 锁语义: `RewardQuest` 跑在玩家所在地图的 worker 线程, 与 `QuestMod::RandomReward()` 的
    // 注释一致(容器读改写由 QuestMod 内部加锁, 这里只调用, 不碰容器)。
    void OnPlayerCompleteQuest(Player* player, Quest const* quest) override
    {
        if (!player || !quest)
            return;

        sQuestMod->RandomReward(player, quest->GetQuestId());
    }
};

// 旧 `MainFunc.cpp` 的三个 case(逐条等价)。
void RegisterQuestToMainFunc()
{
    // 旧 `MainFunc.cpp:519-521`
    //   `case MF_QUEST_TELE: sQuestMod->AddTeleGossip(pl, obj); break;`
    //   —— 旧核心**没有** CloseMenu: 子菜单要留着让玩家选。
    //   ⚠️ framework 在分发到本 handler **之前**已经做过 `ClearMenu(pl)` + `AddGossip(pl, obj, curMenu)`
    //      (MainFunc.cpp:432 / :477), 因此这里**不需要**再补一次清菜单; `AddTeleGossip` 自己会
    //      下发 `SendGossipMenu`, 把"下一级菜单 + 任务传送条目"一起呈现给玩家。
    sMF->RegisterHandler(MF_QUEST_TELE, [](Player* pl, Object* obj, uint32 /*sender*/, uint32 /*action*/)
    {
        sQuestMod->AddTeleGossip(pl, obj);
    }, "任务传送");

    // 旧 `MainFunc.cpp:327-330`
    //   `case SENDER_QUEST_TELE: sQuestMod->Tele(pl, action); CloseMenu(pl); return;`
    //   ⚠️ 旧 `MainFunc::DoAction` 开头就 `ClearMenu(pl)`, 而新架构把"已注册的 sender"提到
    //      **最前面**分发(MainFunc.cpp:426-430, 还没清菜单) ⇒ 这里补一次 `ClearMenu`,
    //      否则上一级的菜单项会残留在面板上(与序位 39/40/41/42 同款处理)。
    //   ⚠️ `action` 就是任务 ID: 条目由 `AddTeleGossip` 用 `AddGossipItemFor(..., QUEST_TELE_SENDER, questId)`
    //      发出, 核心 `MiscHandler.cpp` 原样带回 ⇒ 客户端无法自选其它任务(服务端权威)。
    sMF->RegisterSender(QUEST_TELE_SENDER, [](Player* pl, Object* /*obj*/, uint32 /*sender*/, uint32 action)
    {
        sMF->ClearMenu(pl);
        sQuestMod->Tele(pl, action);
        sMF->CloseMenu(pl);
    }, "任务传送");

    // 旧 `MainFunc.cpp:560-563`
    //   `case MF_RANDOM_QUEST: sQuestMod->AddAllRandomQuest(pl); CloseMenu(pl); break;`
    sMF->RegisterHandler(MF_RANDOM_QUEST, [](Player* pl, Object* /*obj*/, uint32 /*sender*/, uint32 /*action*/)
    {
        sQuestMod->AddAllRandomQuest(pl);
        sMF->CloseMenu(pl);
    }, "随机任务");
}
} // namespace

// 旧 `AddSC_Quest_Scripts()`(旧 `QuestScripts.cpp:274-278`)只注册了两个 creature 脚本:
//     `void AddSC_Quest_Scripts() { new NPC_Quest(); new npc_remulus(); }`
// 新架构下本序位的注册函数多担了两件事(装载/重载 + MainFunc 键), 因此改名并挪到"最后一个 .cpp"。
void AddSC_zh_misc_quest()
{
    // 内容层(QuestScripts.cpp)—— 旧 `AddSC_Quest_Scripts()` 的两个脚本, 脚本名逐字保留。
    new ZhMiscQuestNpc_CreatureScript();
    new ZhMiscQuestRemulus_CreatureScript();

    // 装载 / 重载 + 交任务随机奖励。
    new ZhMiscQuest_WorldScript();
    new ZhMiscQuest_PlayerScript();

    // 旧 MainFunc 的三个 case。
    RegisterQuestToMainFunc();
}
