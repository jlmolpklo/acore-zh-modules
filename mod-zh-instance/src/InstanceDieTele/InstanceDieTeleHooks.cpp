#include "InstanceDieTele.h"

#include "Player.h"
#include "ScriptMgr.h"

// ==================================================================================================
// 序位 45 InstanceDieTele(副本死亡传送) —— 核心钩子接入
//
// 旧调用点 -> 新钩子 对照表(完整版见 InstanceDieTele.h 文件头)
// --------------------------------------------------------------------------------------------------
//   旧核心位置                                        | 新核心落点                            | 级别
//   --------------------------------------------------|--------------------------------------|------
//   DataLoader.cpp:241  sInstanceDieTele->Load()       | WorldScript::                         | (A)
//                                                      |  OnLoadCustomDatabaseTable            |
//   Player.cpp:6211     sInstanceDieTele->Tele(this)   | PlayerScript::                        | (B)
//     (Player::RepopAtGraveyard 内,                    |  OnPlayerCanRepopAtGraveyard          |
//      紧跟 sEvent->DiedTele(this) 之后)                |   ⚠️ 返回值要**取反**, 见下 ★ 1        |
//   MapManager.cpp:111/Map.cpp:2663/2674/2699/2705    | ✗ 不可表达(`是否唯一`, 见 .h           | (X)
//     sInstanceDieTele->Unique(GetId())               |   [已知差异 1])                        |
//
//   (A) = 语义完全等价(钩子的时机与旧调用点一一对应);
//   (B) = 语义等价, 但钩子粒度不同(最顶部 + 否决语义)⇒ 已逐句核对被跳过的语句, 见下 ★ 1;
//   (X) = 新核心无可用钩子, 只能记录为已知差异。
//
// --------------------------------------------------------------------------------------------------
// ★ 1) `OnPlayerCanRepopAtGraveyard` 是**布尔否决**钩子, 返回值必须取反
//
//   旧核心是在 `Player::RepopAtGraveyard` **中段**插入一句 `if (sInstanceDieTele->Tele(this)) return;`
//   新核心只在函数**最顶部**给了这一个钩子, 而且语义相反:
//       Player.cpp:5001   if (!sScriptMgr->OnPlayerCanRepopAtGraveyard(this)) return;
//   ⇒ 钩子返回 `true` = "允许继续走核心的默认流程(找墓地 + 送墓地)";
//      钩子返回 `false` = "整条路都不走了"。
//   本模块要的是"Tele 成功 ⇒ 别再送墓地" ⇒ 写成 `return !sInstanceDieTele->Tele(player);`。
//   ⚠️ **Tele 失败时必须返回 true**: 否则没配死亡传送的副本里, 玩家释放尸体就什么都不发生
//      (既不复活也不送墓地), 玩家会卡在尸体状态 —— 这是最容易写错的一处。
//   被跳过的语句逐句核对(以及为什么等价)见 InstanceDieTele.h 文件头 ★ 1, 结论: 完全等价。
//
// --------------------------------------------------------------------------------------------------
// ★ 2) 与序位 47 CustomEvent 的**注册顺序**(落地 47 时必须遵守)
//
//   旧核心顺序固定: `sEvent->DiedTele(this)` 先, 本序位后(命中即 return, 后者不再执行)。
//   新架构两个钩子都挂在 `PLAYERHOOK_CAN_REPOP_AT_GRAVEYARD` 上, 而
//   `CALL_ENABLED_BOOLEAN_HOOKS`(ScriptMgrMacros.h:76-80)是**按 EnabledHooks 顺序遍历, 遇到
//   返回 false 的脚本立刻 `return false`** ⇒ 注册在先的跑完并拦下, 注册在后的根本不会被执行。
//   而 `EnabledHooks[v].emplace_back(script)`(ScriptMgr.h:791)按 `new XxxScript()` 的顺序追加
//   ⇒ **顺序 = ScriptLoader.cpp 里 `AddSC_zh_instance_*()` 的调用顺序**, 完全可控。
//   ⇒ 序位 47 落地后, `Addmod_zh_instanceScripts()` 里 **CustomEvent 必须排在 InstanceDieTele
//     之前**(ScriptLoader.cpp 已写好注释与 TODO, features.txt 也留了上线回归点)。
// ==================================================================================================

// --------------------------------------------------------------------------------------------------
// 配置装载(旧 DataLoader.cpp:241)
// --------------------------------------------------------------------------------------------------
class ZhInstanceDieTele_WorldScript : public WorldScript
{
public:
    ZhInstanceDieTele_WorldScript() : WorldScript("ZhInstanceDieTele_WorldScript", {
        WORLDHOOK_ON_LOAD_CUSTOM_DATABASE_TABLE,
        WORLDHOOK_ON_AFTER_CONFIG_LOAD
    }) { }

    void OnLoadCustomDatabaseTable() override
    {
        sInstanceDieTele->Load();
    }

    // 旧 `DataLoader.cpp:281 DataLoaderWorldScript::OnAfterConfigLoad(bool)` —— 手工 `.reload config`。
    // ⚠️ `if (reload)` 守卫**必需**: 启动时本钩子(`World.cpp:297`, 实参 `false`)**早于**
    //    `OnLoadCustomDatabaseTable`(`:376`), 不加守卫会在启动时把表白读一遍。
    void OnAfterConfigLoad(bool reload) override
    {
        if (reload)
            sInstanceDieTele->Load();
    }
};

// --------------------------------------------------------------------------------------------------
// 副本内死亡重定位(旧 Player.cpp:6211)
// --------------------------------------------------------------------------------------------------
class ZhInstanceDieTele_PlayerScript : public PlayerScript
{
public:
    // 本钩子由核心 `CALL_ENABLED_BOOLEAN_HOOKS` 分发(PlayerScript.cpp:565-567)⇒ 必须显式列出,
    // 漏列就是"释放尸体时本功能静默失效"(无编译错误、无运行时报错)。
    ZhInstanceDieTele_PlayerScript() : PlayerScript("ZhInstanceDieTele_PlayerScript", {
        PLAYERHOOK_CAN_REPOP_AT_GRAVEYARD
    }) { }

    // ★ 1) 返回值取反: Tele 成功(已处理) ⇒ false(拦下核心的默认送墓地流程)。
    [[nodiscard]] bool OnPlayerCanRepopAtGraveyard(Player* player) override
    {
        return !sInstanceDieTele->Tele(player);
    }
};

void AddSC_zh_instance_instancedietele()
{
    new ZhInstanceDieTele_WorldScript();
    new ZhInstanceDieTele_PlayerScript();
}
