#include "HonorRank.h"

#include "Player.h"
#include "ScriptMgr.h"

// ==================================================================================================
// 序位 39 HonorRank —— 核心钩子接入
//
// 旧调用点 -> 新钩子 对照表
// --------------------------------------------------------------------------------------------------
//   旧核心位置                                      | 新核心落点                           | 级别
//   ------------------------------------------------|--------------------------------------|------
//   DataLoader.cpp:216  sHR->Load()                 | WorldScript::OnLoadCustomDatabaseTable| (A)
//   OnLogin.cpp:20-21   账号绑定军衔同步             | PlayerScript::OnPlayerLogin           | (A)
//   MainFunc.cpp:513    case MF_UPGRADE_HR          | sHR->RegisterToMainFunc()             | (A)
//   MainFunc.cpp:313    case SENDER_HR_MENU         | sHR->RegisterToMainFunc()             | (A)
//   MainFunc.cpp:316    case SENDER_HR_UP           | sHR->RegisterToMainFunc()             | (A)
//   GCAddon.cpp:935     SendHRData (GC_S_HR)        | sHR->RegisterToGCAddon()              | (A)
//   Requirement.cpp:452 sHR->GetHRRank              | sHR->RegisterToRequirement()          | (A)
//   Requirement.cpp:323 sHR->GetRate(加成展示)       | sHR->RegisterToRequirement()          | (B)
//   CommonFunc.cpp:871  军衔掉落倍率                 | sHR->RegisterToCommonFunc()           | (A)
//   ItemMod.cpp:1124/1132/1222/1227/1408 成功率加成  | sHR->RegisterToItemMod()              | (A)
//   account.hrLevel 列                              | 登录库自管表 `_军衔_账号`              | (A)
//   OnLogin.cpp:24 / HonorRank.cpp:421 SetLootRate  | (新核心是空实现, 不调用)               | —
//
//   (A) = 语义等价, 仅落点从"核心硬编码 / 内核表列"改为"钩子 / 注册表 / 模块自管表"。
//   (B) = 数值等价但**丢了一层类型**, 见 HonorRank.h 的 [已知差异 B]。
//
// --------------------------------------------------------------------------------------------------
// ★ Load() 的钩子选型: OnLoadCustomDatabaseTable(与序位 38 StatPoints 同)
// --------------------------------------------------------------------------------------------------
//   旧核心把 `sHR->Load()` 放在 DataLoader(DataLoader.cpp:216)里。本模块的 Load() 只查世界库,
//   不碰物品模板 ⇒ 不需要序位 36 Talisman 那个 `OnBeforeWorldInitialized` 的偏离。
//
// --------------------------------------------------------------------------------------------------
// ★ 刻意**不注册**的两个钩子
// --------------------------------------------------------------------------------------------------
//   1) 没有 CreatureScript —— 旧核心的军衔菜单**只**通过 MainFunc 的 `__主功能配置`
//      (`功能选择 = MF_UPGRADE_HR`)进入, 没有任何 NPC 绑定 `ScriptName` ⇒ 不发明一个。
//   2) 没有 `GC_S_CHAR` 数据段 —— 按 features.txt 的分工, `GC_S_CHAR`(里面带
//      `sHR->GetHRTiteId(player)`)由**序位 41 VIP 统一注册**, 本序位只提供公开 API。
//
// --------------------------------------------------------------------------------------------------
// ★ 跨模块依赖(本序位新增, 需在部署时确认)
// --------------------------------------------------------------------------------------------------
//   `RegisterToItemMod()` 让 **mod-zh-chars 直接依赖 mod-zh-items**(`sItemMod`)。
//   这是本仓第一处"chars -> items"的依赖(此前只有 items/framework/chars -> base 的单向依赖);
//   两个模块编译进同一个 `modules` 静态库, 只要 mod-zh-items 没被
//   `-DDISABLED_AC_MODULES` 关掉就能正常链接。已在 features.txt 登记。
// ==================================================================================================

class ZhCharsHonorRank_WorldScript : public WorldScript
{
public:
    ZhCharsHonorRank_WorldScript() : WorldScript("ZhCharsHonorRank_WorldScript", {
        WORLDHOOK_ON_LOAD_CUSTOM_DATABASE_TABLE,
        WORLDHOOK_ON_AFTER_CONFIG_LOAD
    }) { }

    void OnLoadCustomDatabaseTable() override
    {
        sHR->Load();
    }

    // 旧 `DataLoader.cpp:281 DataLoaderWorldScript::OnAfterConfigLoad(bool)` —— 手工 `.reload config`。
    // ⚠️ `if (reload)` 守卫**必需**: 启动时本钩子(`World.cpp:297`, 实参 `false`)**早于**
    //    `OnLoadCustomDatabaseTable`(`:376`), 不加守卫会在启动时把表白读一遍。
    void OnAfterConfigLoad(bool reload) override
    {
        if (reload)
            sHR->Load();
    }
};

class ZhCharsHonorRank_PlayerScript : public PlayerScript
{
public:
    ZhCharsHonorRank_PlayerScript() : PlayerScript("ZhCharsHonorRank_PlayerScript", {
        PLAYERHOOK_ON_LOGIN
    }) { }

    // 旧 OnLogin.cpp:19-21: 账号绑定开关打开时, 把账号上的军衔等级补发给本角色。
    // (旧核心这里还调了 `sCF->SetLootRate(player)`, 新核心是空实现 ⇒ 不调用,
    //  掉率改由 RegisterToCommonFunc() 常驻提供。)
    void OnPlayerLogin(Player* player) override
    {
        sHR->OnLogin(player);
    }
};

void AddSC_zh_chars_honorrank()
{
    new ZhCharsHonorRank_WorldScript();
    new ZhCharsHonorRank_PlayerScript();

    // 旧 GCAddon.cpp 里硬编码的 SendHRData, 改为向 framework 注册一个下行数据段。
    sHR->RegisterToGCAddon();

    // 旧 MainFunc.cpp 里硬编码的 3 个 case, 改为向 framework 的 MainFunc 注册表注册。
    sHR->RegisterToMainFunc();

    // 旧 Requirement.cpp 的两处直调, 改为向 framework 的 Requirement 注册读取器。
    sHR->RegisterToRequirement();

    // 旧 CommonFunc::SetLootRate 里的军衔掉落倍率。
    sHR->RegisterToCommonFunc();

    // 旧 ItemMod.cpp 里 5 处 `sHR->GetRate(player, HR_RATE_*)`(成功率加成)。
    sHR->RegisterToItemMod();
}
