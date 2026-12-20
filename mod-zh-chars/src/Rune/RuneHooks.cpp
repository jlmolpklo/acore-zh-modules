#include "Rune.h"

#include "GCAddon.h"
#include "ScriptMgr.h"

// ==================================================================================================
// 序位 33 Rune(UI) —— 核心钩子接入
//
// 旧调用点 -> 新钩子 对照表
// --------------------------------------------------------------------------------------------------
//   旧核心位置                                      | 新核心落点                             | 级别
//   ------------------------------------------------|----------------------------------------|------
//   DataLoader.cpp:267     sRune->Load()             | WorldScript::OnLoadCustomDatabaseTable | (A)
//   GCAddon.cpp:170-176    GC_C_BUY_RUNE 上行处理    | sGCAddon->RegisterHandler(...)         | (A)
//   GCAddon.cpp:714        SendAllData 里 SendData   | sGCAddon->RegisterDataSender("RUNE")   | (A)
//   CustomCommand.cpp:1029 sRune->Add(target, ...)   | (GM 命令, 属命令批次; 本序位只提供 API) | —
//
// 三处 (A) 级 —— 上行 handler 与下行数据段都是 framework 注册表的直接对应物;
// Load 的时机与旧 DataLoader 一致(启动期一次性加载)。
//
// ★ 本序位**没有** PlayerScript: 旧核心的符文数据不是登录钩子下发的, 而是走
//   GCAddon::SendAllData(客户端 GC_C_RELOAD 或登录补发时统一调用), 因此只需要
//   向 GCAddon 注册数据段即可 —— 不要"顺手"加一个 OnPlayerLogin 去调 SendData,
//   那会让登录时重复下发一遍。
//
// 无 [已知差异]。
// ==================================================================================================

class ZhCharsRune_WorldScript : public WorldScript
{
public:
    ZhCharsRune_WorldScript() : WorldScript("ZhCharsRune_WorldScript", {
        WORLDHOOK_ON_LOAD_CUSTOM_DATABASE_TABLE,
        WORLDHOOK_ON_AFTER_CONFIG_LOAD
    }) { }

    void OnLoadCustomDatabaseTable() override
    {
        sRune->Load();
    }

    // 旧 `DataLoader.cpp:281 DataLoaderWorldScript::OnAfterConfigLoad(bool)` —— 手工 `.reload config`。
    // ⚠️ `if (reload)` 守卫**必需**: 启动时本钩子(`World.cpp:297`, 实参 `false`)**早于**
    //    `OnLoadCustomDatabaseTable`(`:376`), 不加守卫会在启动时把表白读一遍。
    void OnAfterConfigLoad(bool reload) override
    {
        if (reload)
            sRune->Load();
    }
};

void AddSC_zh_chars_rune()
{
    new ZhCharsRune_WorldScript();

    // 旧 GCAddon 里硬编码的两处(RECV 分支 + SendAllData 调用), 改为向注册表注册。
    // 注册点只执行一次, 与 Reincarnation / AntiFarm 的写法一致。
    sRune->RegisterToGCAddon();
}
