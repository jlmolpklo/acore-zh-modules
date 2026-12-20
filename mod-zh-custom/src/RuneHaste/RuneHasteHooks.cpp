#include "RuneHaste.h"

#include "ScriptMgr.h"

// ==================================================================================================
// DK符文急速 —— 核心钩子接入 (mod-zh-custom 功能 2)
//
//   钩子                       核心调用点
//   -------------------------  ------------------------------------------------------------
//   PLAYERHOOK_ON_UPDATE       Player::Update (PlayerUpdates.cpp:310)
//                              —— 先于 RegenerateAll(315行 -> Player.cpp:1811 符文恢复块),
//                                 本钩子的额外递减与核心 tick 天然叠加
//   PLAYERHOOK_ON_LOGOUT       Player::~Player / 登出清理 —— 回收每玩家累加器
//
//   ⚠️ 钩子红线: 两个钩子都已在构造函数 enabledHooks 里逐条登记, 漏登记 = 静默失效。
// ==================================================================================================

class RuneHaste_PlayerScript : public PlayerScript
{
public:
    RuneHaste_PlayerScript() : PlayerScript("RuneHaste_PlayerScript", {
        PLAYERHOOK_ON_UPDATE,
        PLAYERHOOK_ON_LOGOUT
    }) { }

    void OnPlayerUpdate(Player* player, uint32 pTime) override
    {
        sRuneHaste->OnPlayerUpdate(player, pTime);
    }

    void OnPlayerLogout(Player* player) override
    {
        sRuneHaste->OnPlayerLogout(player);
    }
};

// 参数装载 + 热重载。本功能无自管数据表(纯内存运算), Load 只读 sSwitch。
// ⚠️ `if (reload)` 守卫**必需**: 启动时 OnAfterConfigLoad(World.cpp:297, 实参 false) 早于
//    OnLoadCustomDatabaseTable(World.cpp:376), 不加守卫会在开服时 sSwitch 未装载前空读参数。
// ⚠️ 依赖: 参数读自 mod-zh-base 的 sSwitch(__通用配置) ⇒ 依赖 base 先装载(模块按字母序注册成立)。
class RuneHaste_WorldScript : public WorldScript
{
public:
    RuneHaste_WorldScript() : WorldScript("RuneHaste_WorldScript", {
        WORLDHOOK_ON_LOAD_CUSTOM_DATABASE_TABLE,
        WORLDHOOK_ON_AFTER_CONFIG_LOAD
    }) { }

    void OnLoadCustomDatabaseTable() override
    {
        sRuneHaste->Load();
    }

    void OnAfterConfigLoad(bool reload) override
    {
        if (reload)
            sRuneHaste->Load();
    }
};

void AddSC_zh_custom_runehaste()
{
    new RuneHaste_PlayerScript();
    new RuneHaste_WorldScript();
}
