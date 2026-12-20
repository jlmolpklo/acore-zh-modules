#include "ResetInstance.h"

#include "Creature.h"
#include "MainFunc.h"
#include "Player.h"
#include "ScriptMgr.h"
#include "ScriptedGossip.h"

// ==================================================================================================
// 序位 42 ResetInstance —— 核心钩子接入(B5 首个序位)
//
// 旧调用点 -> 新钩子 对照表
// --------------------------------------------------------------------------------------------------
//   旧核心位置                                        | 新核心落点                        | 级别
//   --------------------------------------------------|----------------------------------|------
//   DataLoader.cpp 内 sResetIns->Load()               | WorldScript::                     | (A)
//     (查 `_副本_重置需求`, 只查世界库)                 |  OnLoadCustomDatabaseTable        |
//   ResetInstance.cpp:167 ResetInsNPC(对话 NPC)        | CreatureScript("ResetInsNPC")     | (A)
//     :172 OnGossipHello -> ClearMenus + AddGossip     |  OnGossipHello / OnGossipSelect   |
//     :179 OnGossipSelect -> ClearMenus + Action       |  (ClearMenus -> ClearGossipMenuFor)|
//   MainFunc.cpp:528   case MF_RESET_INSTANCE         | sResetIns->RegisterToMainFunc()   | (A)
//   MainFunc.cpp:331   case SENDER_RESET_INS(=8888)   | sResetIns->RegisterToMainFunc()   | (A)
//   MainFunc.cpp:564   case MF_RESET_INSTANCE_ALL     | **不接手** —— B1 已在框架内落地     |  —
//                                                      (MainFunc.cpp:503 走 GM 命令)      |
//
//   (A) = 语义等价, 仅落点从"核心硬编码 / 核心字段"改为"钩子 / 注册表"。
//
// --------------------------------------------------------------------------------------------------
// ★ Load() 的钩子选型: OnLoadCustomDatabaseTable
// --------------------------------------------------------------------------------------------------
//   旧核心把 `sResetIns->Load()` 放在 DataLoader 里, 只查世界库、**不碰物品模板**
//   ⇒ 用本域的常规落点即可, 不需要序位 36 Talisman 那个 `OnBeforeWorldInitialized` 偏离
//   (判据见 MIGRATION_PROGRESS.md §8.7 第 3 条: 偏离针对"这个 Load 的具体内容", 不是针对域)。
//
// --------------------------------------------------------------------------------------------------
// ★ 脚本名必须逐字保留
// --------------------------------------------------------------------------------------------------
//   `CreatureScript("ResetInsNPC")` 的字符串 = 线上 `creature_template.ScriptName` 填的名字。
//   改名会让已配置的 NPC **静默失去入口**(无报错、点上去没反应), 属红线 2 那一类。
//
// --------------------------------------------------------------------------------------------------
// ★ 与 framework 的两条路由不冲突(实测核对过 ScriptMgr 的调用顺序)
// --------------------------------------------------------------------------------------------------
//   1) 该 NPC 若**没有**主功能菜单配置 ⇒ 走本 CreatureScript:
//      ScriptDefines/CreatureScript.cpp:44 先问 AllCreatureScript(MainFunc 的
//      CanCreatureGossipSelect 因 `HasGossipData()` 为假而返回 false) ⇒ 再落到
//      `CreatureScript::OnGossipSelect`(= 本类)。**只执行一次**。
//   2) 该 NPC 若**有**主功能菜单配置 ⇒ hello 被 MainFunc 接管(本类 OnGossipHello 不会被调),
//      点条目时由 MainFunc 按 sender 分发到上面注册的 8888 处理器。同样只执行一次。
//   ⇒ 两条路互斥, 与旧核心"NPC 脚本 + MainFunc case"并存的形态一致。
// ==================================================================================================

class ZhInstanceResetIns_WorldScript : public WorldScript
{
public:
    ZhInstanceResetIns_WorldScript() : WorldScript("ZhInstanceResetIns_WorldScript", {
        WORLDHOOK_ON_LOAD_CUSTOM_DATABASE_TABLE,
        WORLDHOOK_ON_AFTER_CONFIG_LOAD
    }) { }

    void OnLoadCustomDatabaseTable() override
    {
        sResetIns->Load();
    }

    // 旧 `DataLoader.cpp:281 DataLoaderWorldScript::OnAfterConfigLoad(bool)` —— 手工 `.reload config`。
    // ⚠️ `if (reload)` 守卫**必需**: 启动时本钩子(`World.cpp:297`, 实参 `false`)**早于**
    //    `OnLoadCustomDatabaseTable`(`:376`), 不加守卫会在启动时把表白读一遍。
    void OnAfterConfigLoad(bool reload) override
    {
        if (reload)
            sResetIns->Load();
    }
};

// 旧 ResetInstance.cpp:167 `class ResetInsNPC : public CreatureScript`(脚本名 "ResetInsNPC")。
class ZhInstanceResetInsNpc : public CreatureScript
{
public:
    ZhInstanceResetInsNpc() : CreatureScript("ResetInsNPC") { }

    // 旧 ResetInstance.cpp:172-177
    //   `player->PlayerTalkClass->ClearMenus(); sResetIns->AddGossip(player, creature); return true;`
    // 新核心: ClearMenus -> `ClearGossipMenuFor(player)`; 菜单由 AddGossip 内自行下发。
    bool OnGossipHello(Player* player, Creature* creature) override
    {
        ClearGossipMenuFor(player);
        sResetIns->AddGossip(player, creature);
        return true;
    }

    // 旧 ResetInstance.cpp:179-184
    //   `player->PlayerTalkClass->ClearMenus(); sResetIns->Action(player, action); return true;`
    bool OnGossipSelect(Player* player, Creature* creature, uint32 /*sender*/, uint32 action) override
    {
        ClearGossipMenuFor(player);
        sResetIns->Action(player, action);
        return true;
    }
};

void AddSC_zh_instance_resetinstance()
{
    new ZhInstanceResetIns_WorldScript();
    new ZhInstanceResetInsNpc();

    // 旧 MainFunc.cpp 里硬编码的两个 case(MF_RESET_INSTANCE 开子菜单 / SENDER_RESET_INS 执行重置)。
    sResetIns->RegisterToMainFunc();
}
