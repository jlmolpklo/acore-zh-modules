#include "ZhFrameworkScriptLoader.h"

#include "Command.h"
#include "GCAddon.h"
#include "MainFunc.h"
#include "Requirement.h"
#include "Reward.h"
#include "ScriptMgr.h"
#include "Scripts.h"

// ==================================================================================================
// ★★ 装载时机总览 —— 为什么 Req / Reward 不能挂 OnLoadCustomDatabaseTable
// --------------------------------------------------------------------------------------------------
//   World::SetInitialWorldSettings 的时序(行号 = src/server/game/World/World.cpp):
//       :297   sScriptMgr->OnAfterConfigLoad(reload)         ← 配置加载
//       :376   sScriptMgr->OnLoadCustomDatabaseTable()       ← 本文件另三个装载体挂这里
//       :380   LoadDBCStores()                               ← sAchievementStore 就绪
//       :402   sSpellMgr->LoadSpellInfoStore()               ← GetSpellInfo() 就绪
//       :525   sObjectMgr->LoadItemTemplates()               ← GetItemTemplate() 就绪
//       :609   sObjectMgr->LoadQuests()                      ← GetQuestTemplate() 就绪
//       :1018  sScriptMgr->OnBeforeWorldInitialized()        ← ★ Req / Reward 改挂这里
//       :1020  (可选) PRELOAD_ALL_NON_INSTANCED_MAP_GRIDS    ← 会触发 GetCreatureAI
//
//   而 `Req::Load()` / `Reward::Load()` 的**装载循环内**就有依赖过滤:
//       Requirement.cpp:113  if (sSpellMgr->GetSpellInfo(...))       → SpellDataVec
//       Requirement.cpp:121  if (sObjectMgr->GetQuestTemplate(...))  → QuestDataVec
//       Requirement.cpp:129  if (sAchievementStore.LookupEntry(...)) → AchieveDataVec
//       Reward.cpp:66        if (sSpellMgr->GetSpellInfo(...))       → SpellDataVec
//       Reward.cpp:89        if (sObjectMgr->GetItemTemplate(...))   → ItemDataVec
//   ⇒ 挂在 :376 时上述 API **全部返回 nullptr** ⇒ 五个 vector 恒为空。
//
//   后果(静默失效, 不崩服):
//     1) 技能/任务/成就三类前置条件**完全失效** —— CheckSpell/CheckQuest/CheckAchieve 开头
//        都是 `if (vec.empty()) return true;`(Requirement.cpp:805/848/889) ⇒ **空 = 恒"满足"**;
//     2) 奖励**不发物品、不学技能** —— Reward::Rew() 遍历 ItemDataVec/SpellDataVec
//        (Reward.cpp:197/201) ⇒ 空则静默跳过; 而 Reward 是**全部玩法模块的发奖中枢**。
//
//   ⇒ 与序位 36 Talisman 是**同一个 bug 的另外两处**(见 TalismanHooks.cpp「刻意偏离 (a)」),
//     只是当年迁移时未察觉 —— 它挂在 :376, 比 Talisman 的 :297 晚, 但仍早于全部依赖。
//
//   ⚠️ 只移 Req / Reward 两个。Command / Scripts / MainFunc 的 Load() 只读各自表的配置列,
//      无任何核心依赖过滤 ⇒ 保持 :376 的常规落点(与各域"只有需要的才偏离"的惯例一致)。
//   ⚠️ **不能两个钩子都实现**(会双跑): 装载体是**移动**, 不是新增。
//   ★ 2026-09-28(序 6 完成后同步): 此处**已补** `OnAfterConfigLoad(reload)` 分支。序 0 时"刻意
//      不加"的理由(`ReqMap` / `RewMap` 是文件级裸全局, 读者含**地图线程** —— CreatureMod /
//      AntiFarm / Gift / SpellMod / CharMod ⇒ 补 reload = 把只读容器变成并发读写容器 = UB)
//      已由**双缓冲**解决: 两张表收为 `Requirement.cpp` / `Reward.cpp` 匿名命名空间内的
//      "原子换指针 + 旧表永不释放", 读者在函数开头取一次表引用(局部名遮蔽), 全程零阻塞。
// ==================================================================================================

// 序位 9: Requirement 需求模板(数据驱动, 依赖注入)
// ★ 装载时机刻意偏离: 见上方总览 —— 挂在 :376 会让 SpellDataVec/QuestDataVec/AchieveDataVec
//   恒为空, 使技能/任务/成就三类前置条件静默失效。
class ZhFrameworkRequirement_WorldScript : public WorldScript
{
public:
    ZhFrameworkRequirement_WorldScript() : WorldScript("ZhFrameworkRequirement_WorldScript", {
        WORLDHOOK_ON_BEFORE_WORLD_INITIALIZED,   // 主路径(晚于全部依赖)
        WORLDHOOK_ON_AFTER_CONFIG_LOAD           // 手工 `.reload config`
    }) { }

    void OnBeforeWorldInitialized() override
    {
        sReq->Load();
    }

    // 手工 `.reload config`。运行期所有依赖(SpellInfo / QuestTemplate / sAchievementStore)
    // 早已就绪 ⇒ 与主路径得到同样的过滤结果, 不会空载。
    // ⚠️ `if (reload)` 守卫**必需**: 启动时本钩子(`World.cpp:297`) 早于主路径, 不加守卫会空读一遍。
    void OnAfterConfigLoad(bool reload) override
    {
        if (reload)
            sReq->Load();
    }
};

// 序位 10: Reward 奖励分发(数据驱动, 依赖注入)
// 拉取 `_模板_奖励` 供各玩法模块 sRew->Rew / MailRew 调用。
// ★ 装载时机刻意偏离: 见上方总览 —— 挂在 :376 会让 ItemDataVec/SpellDataVec 恒为空,
//   使全服发奖"不发物品、不学技能"。
class ZhFrameworkReward_WorldScript : public WorldScript
{
public:
    ZhFrameworkReward_WorldScript() : WorldScript("ZhFrameworkReward_WorldScript", {
        WORLDHOOK_ON_BEFORE_WORLD_INITIALIZED,   // 主路径(晚于全部依赖)
        WORLDHOOK_ON_AFTER_CONFIG_LOAD           // 手工 `.reload config`
    }) { }

    void OnBeforeWorldInitialized() override
    {
        sRew->Load();
    }

    // 手工 `.reload config`。运行期 `GetSpellInfo` / `GetItemTemplate` 早已就绪
    // ⇒ 与主路径得到同样的过滤结果, 不会空载。
    // ⚠️ `if (reload)` 守卫**必需**: 启动时本钩子(`World.cpp:297`) 早于主路径, 不加守卫会空读一遍。
    void OnAfterConfigLoad(bool reload) override
    {
        if (reload)
            sRew->Load();
    }
};

// 序位 11: Command 表驱动命令引擎
// 拉取 `__命令` (id + 命令文本), 供菜单/事件回调触发 DoCommandByID/DoCommand。
void AddSC_zh_framework_commandscript();

class ZhFrameworkCommand_WorldScript : public WorldScript
{
public:
    ZhFrameworkCommand_WorldScript() : WorldScript("ZhFrameworkCommand_WorldScript", {
        WORLDHOOK_ON_LOAD_CUSTOM_DATABASE_TABLE,
        WORLDHOOK_ON_AFTER_CONFIG_LOAD
    }) { }

    void OnLoadCustomDatabaseTable() override
    {
        sCustomCommand->Load();
    }

    // 旧核心 `DataLoader.cpp:281 DataLoaderWorldScript::OnAfterConfigLoad(bool)` —— 手工 `.reload config`。
    // ⚠️ `if (reload)` 守卫**必需**: 启动时本钩子(`World.cpp:297`) **早于**
    //    `OnLoadCustomDatabaseTable`(`:376`), 不加守卫会在开服时把表白读一遍。
    void OnAfterConfigLoad(bool reload) override
    {
        if (reload)
            sCustomCommand->Load();
    }
};

// 序位 12: Scripts 表驱动事件脚本引擎
// 拉取 `_自定义AI_物体` / `_自定义AI_生物` / `_模板_坐标`,
// 通过 AllGameObjectScript / AllCreatureScript 全局子类挂载物体点击事件与生物战斗事件。
void AddSC_zh_framework_script();

class ZhFrameworkScripts_WorldScript : public WorldScript
{
public:
    ZhFrameworkScripts_WorldScript() : WorldScript("ZhFrameworkScripts_WorldScript", {
        WORLDHOOK_ON_LOAD_CUSTOM_DATABASE_TABLE,
        WORLDHOOK_ON_AFTER_CONFIG_LOAD
    }) { }

    void OnLoadCustomDatabaseTable() override
    {
        sCustomScript->Load();
    }

    // 手工 `.reload config` —— 一次重载三张表(`_自定义AI_物体` / `_自定义AI_生物` / `_模板_坐标`)。
    // ⚠️ `if (reload)` 守卫**必需**: 启动时本钩子(`World.cpp:297`) 早于 `:376`, 不加守卫会白读一遍。
    // ⚠️ 时机: 本表必须早于 `World.cpp:1020` 的网格预加载(它会经 `GetCreatureAI` 读
    //    `_自定义AI_生物`); 主路径挂在 `:376` ✅, reload 分支在运行期 ✅。
    void OnAfterConfigLoad(bool reload) override
    {
        if (reload)
            sCustomScript->Load();
    }
};

// 序位 13: MainFunc 菜单枢纽
// 拉取 `__主功能配置` 菜单配置, All* 全局钩子自动接管有菜单配置的物品/NPC/物体。
void AddSC_zh_framework_mainfunc();

class ZhFrameworkMainFunc_WorldScript : public WorldScript
{
public:
    ZhFrameworkMainFunc_WorldScript() : WorldScript("ZhFrameworkMainFunc_WorldScript", {
        WORLDHOOK_ON_LOAD_CUSTOM_DATABASE_TABLE,
        WORLDHOOK_ON_AFTER_CONFIG_LOAD
    }) { }

    void OnLoadCustomDatabaseTable() override
    {
        sMF->Load();
    }

    // 手工 `.reload config`。⚠️ `if (reload)` 守卫**必需**: 启动时本钩子(`World.cpp:297`)
    // 早于 `OnLoadCustomDatabaseTable`(`:376`), 不加守卫会在开服时把表白读一遍。
    void OnAfterConfigLoad(bool reload) override
    {
        if (reload)
            sMF->Load();
    }
};

// 序位 14: GCAddon 协议枢纽
// LANG_ADDON 聊天上行经 PlayerScript 钩子进入 sGCAddon->OnRecv 分发, 无核心改动。
void AddSC_zh_framework_gcaddon();

void Addmod_zh_frameworkScripts()
{
    new ZhFrameworkRequirement_WorldScript();
    new ZhFrameworkReward_WorldScript();
    new ZhFrameworkCommand_WorldScript();
    new ZhFrameworkScripts_WorldScript();
    new ZhFrameworkMainFunc_WorldScript();
    AddSC_zh_framework_commandscript();
    AddSC_zh_framework_script();
    AddSC_zh_framework_mainfunc();
    AddSC_zh_framework_gcaddon();
}