#include "SqlBootstrap.h"

#include "ScriptMgr.h"

// ==================================================================================================
// SQL 自检自建 —— 核心钩子接入 (mod-zh-custom 基础设施)
//
//   钩子                                    核心调用点
//   --------------------------------------  ------------------------------------------------------
//   WORLDHOOK_ON_LOAD_CUSTOM_DATABASE_TABLE 自管表装载窗口(早于世界加载完成)
//                                           —— 本模块**第一个注册**的 WorldScript,
//                                              先于 CombatBalance::Load / RuneHaste::Load 执行
//
//   ⚠️ 钩子红线: 已在构造函数 enabledHooks 里登记, 漏登记 = 静默失效。
//   ⚠️ 注册顺序红线: 必须在 ScriptLoader.cpp 的 Addmod_zh_customScripts() 里**最先**调用本注册函数
//      (CALL_ENABLED_HOOKS 按注册顺序遍历), 否则功能 Load 先跑、读不到 Bootstrap 补的开关行。
// ==================================================================================================

class SqlBootstrap_WorldScript : public WorldScript
{
public:
    SqlBootstrap_WorldScript() : WorldScript("SqlBootstrap_WorldScript", {
        WORLDHOOK_ON_LOAD_CUSTOM_DATABASE_TABLE
    }) { }

    void OnLoadCustomDatabaseTable() override
    {
        sSqlBootstrap->Bootstrap();
    }
};

void AddSC_zh_custom_sqlbootstrap()
{
    new SqlBootstrap_WorldScript();
}
