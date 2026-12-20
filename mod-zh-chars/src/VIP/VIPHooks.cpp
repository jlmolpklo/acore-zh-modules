#include "VIP.h"

#include "Player.h"
#include "ScriptMgr.h"

// ==================================================================================================
// 序位 41 VIP —— 核心钩子接入(B4 收官)
//
// 旧调用点 -> 新钩子 对照表
// --------------------------------------------------------------------------------------------------
//   旧核心位置                                        | 新核心落点                        | 级别
//   --------------------------------------------------|----------------------------------|------
//   DataLoader.cpp:223  sVIP->Load()                  | WorldScript::                     | (A)
//                                                     |  OnLoadCustomDatabaseTable        |
//   VIP.cpp:250-265     VIPLogin::OnLogin(会员等级)    | PlayerScript::OnPlayerLogin       | (A)
//   DataLoader.cpp:365  onlineRewardedCount 装载       |  (三段登录逻辑合并进            | (A)
//   Other/TimeReward.cpp:8  player->timeRewId          |   VIP::OnLogin, 见 VIP.h         | (A)
//                       (Player 字段, 无独立登出脚本)   |  "★ 泡点")                      | —
//   Player.cpp:2222-2232 泡点计时器(自动发放)          | PlayerScript::OnPlayerUpdate     | (A)
//                       ⚠️ 核心调用点 PlayerUpdates.cpp:310, 即旧核心 Player::Update 的同一位置
//   GCAddon.cpp:677-680 OnUpdateZone -> SendCharData  | PlayerScript::                     | (A)
//                                                     |  OnPlayerUpdateZone(换区补发)     |
//   Player.h 自定义字段 vipLevel/onlineRewardedCount/  | 类内 _states(按 ObjectGuid,      | (A)
//                       timeRewId/onlineRewTimer       |  登出丢弃)                        |
//   MainFunc.cpp:523    case MF_UPGRADE_VIP           | sVIP->RegisterToMainFunc()        | (A)
//   MainFunc.cpp:474-503 case MF_ABTAIN_TIME_REWARD   |  (泡点菜单, 含旧核心结尾的         | (A)
//                       (泡点)                          |   CloseMenu)                      |
//   MainFunc.cpp:321    case SENDER_VIP_CURR(=8000)   | sVIP->RegisterToMainFunc()        | (A)
//   MainFunc.cpp:324    case SENDER_VIP_UP(=8001)     | sVIP->RegisterToMainFunc()        | (A)
//   GCAddon.cpp:691     SendAllData -> SendCharData   | sVIP->RegisterToGCAddon()         | (A)
//   Requirement.cpp:432/441/435/444/242/829/944        | sVIP->RegisterToRequirement()     | (A)
//                       会员等级校验 + 名称文案         |                                  |
//   Requirement.cpp:322-329 加成展示                   | sVIP->RegisterToRequirement()     | (B)
//   CommonFunc.cpp:874-875 掉落倍率                    | sVIP->RegisterToCommonFunc()      | (A)
//   CommonFunc.cpp:965-967 GetPlayerTotalName 称号     | sVIP->RegisterToCommonFunc()      | (A)
//   ItemMod.cpp:1124/1132/1221/1226/1408 成功率加成     | sVIP->RegisterToItemMod()         | (A)
//   CommonFunc.cpp:102-106 SetOnlineRewardedCount      | sVIP->SetOnlineRewardedCount()    | (A)
//   account.vipLevel 列                                | 登录库自管表 `_会员_账号`          | (A)
//   characters.onlineRewardedCount 列                  | 角色库自管表 `_泡点`               | (A)
//   CustomCommand.cpp:1876 / :2016-2043               | (随 GM 命令批次欠账, 见 VIP.h)     | —
//
//   (A) = 语义等价, 仅落点从"核心字段 / 内核表列 / 核心硬编码"改为"钩子 / 模块自管表 / 注册表"。
//   (B) = 数值等价但**丢了一层类型**, 见 VIP.h 的 [已知差异] (a)。
//
// --------------------------------------------------------------------------------------------------
// ★ Load() 的钩子选型: OnLoadCustomDatabaseTable(与 38/39/40 同)
// --------------------------------------------------------------------------------------------------
//   旧核心把 `sVIP->Load()` 放在 DataLoader(DataLoader.cpp:223)里, 只查世界库、不碰物品模板
//   ⇒ 不需要序位 36 Talisman 那个 `OnBeforeWorldInitialized` 的偏离。
//   ⚠️ 泡点开关(ST_TIME_REW)的两个派生值由 **mod-zh-base 的 Switch** 在同一个钩子里算好并
//      `extern` 导出(`PlayerTimeRewType` / `PlayerTimeRewIntervals`)⇒ 本模块**不重新解析**
//      开关串, 直接读那两个全局量(与旧核心 Switch.cpp:29-30 的分工一致)。
//      ⚠️ 两者都在 `OnLoadCustomDatabaseTable` 里赋值, 而钩子之间**没有跨模块的顺序保证** ⇒
//      本模块只在**运行时**(OnPlayerUpdate / 菜单领取 / OnLogin 兜底)读它们, 不在 Load() 里读,
//      因此不受顺序影响。
//
// --------------------------------------------------------------------------------------------------
// ★ PlayerScript 的 enabledHooks
// --------------------------------------------------------------------------------------------------
//   四个钩子逐条列出 —— 钩子红线: override 了钩子却不列进构造函数第二参数会**静默失效**
//   (无编译错误、无运行时报错)。
//
// --------------------------------------------------------------------------------------------------
// ★ 跨模块依赖(本序位新增 1 处)
// --------------------------------------------------------------------------------------------------
//   1) `RegisterToItemMod()` 让 mod-zh-chars 依赖 mod-zh-items(`sItemMod`)—— 序位 39 已建立
//      该依赖, 本序位复用(两个模块编进同一个 `modules` 静态库)。
//   2) 本序位**没有**新增对 mod-zh-pvp(B7 Faction)的依赖: `GC_S_CHAR` 的第 3 段走 framework 的
//      `Req::GetFaction()`(读的是 B7 落地后注册进 Requirement 的那份值)⇒ 依赖方向仍是
//      chars -> framework, 不产生"上层批次依赖下层批次"的反向耦合。
// ==================================================================================================

class ZhCharsVIP_WorldScript : public WorldScript
{
public:
    ZhCharsVIP_WorldScript() : WorldScript("ZhCharsVIP_WorldScript", {
        WORLDHOOK_ON_LOAD_CUSTOM_DATABASE_TABLE,
        WORLDHOOK_ON_AFTER_CONFIG_LOAD
    }) { }

    void OnLoadCustomDatabaseTable() override
    {
        sVIP->Load();
    }

    // 旧 `DataLoader.cpp:281 DataLoaderWorldScript::OnAfterConfigLoad(bool)` —— 手工 `.reload config`。
    // ⚠️ `if (reload)` 守卫**必需**: 启动时本钩子(`World.cpp:297`, 实参 `false`)**早于**
    //    `OnLoadCustomDatabaseTable`(`:376`), 不加守卫会在启动时把表白读一遍。
    void OnAfterConfigLoad(bool reload) override
    {
        if (reload)
            sVIP->Load();
    }
};

class ZhCharsVIP_PlayerScript : public PlayerScript
{
public:
    ZhCharsVIP_PlayerScript() : PlayerScript("ZhCharsVIP_PlayerScript", {
        PLAYERHOOK_ON_LOGIN,
        PLAYERHOOK_ON_LOGOUT,
        PLAYERHOOK_ON_UPDATE,
        PLAYERHOOK_ON_UPDATE_ZONE
    }) { }

    // 旧三个独立的 OnLogin 脚本(会员等级 / 泡点计数 / 泡点奖励模板ID)合并到 VIP::OnLogin。
    void OnPlayerLogin(Player* player) override
    {
        sVIP->OnLogin(player);
    }

    // 旧核心把这些值挂在 Player 对象上(随对象销毁)—— 新架构显式丢弃内存状态。
    void OnPlayerLogout(Player* player) override
    {
        sVIP->OnLogout(player);
    }

    // 旧 Player.cpp:2222-2232 的泡点计时器。核心调用点 PlayerUpdates.cpp:310 = 旧核心
    // Player::Update 内的同一位置, 属 (A) 级精确等价(与序位 28 灵力计时器同款落点)。
    void OnPlayerUpdate(Player* player, uint32 p_time) override
    {
        sVIP->UpdateTimeRew(player, p_time);
    }

    // 旧 GCAddonPlayerScript::OnUpdateZone(GCAddon.cpp:677-680): 换区后 `GC_S_CHAR` 的第 7/8 段
    // (ZoneId/AreaId)变了, 需要补发一次(旧核心是在**每次**换区都发)。
    void OnPlayerUpdateZone(Player* player, uint32 /*newZone*/, uint32 /*newArea*/) override
    {
        sVIP->SendCharData(player);
    }
};

void AddSC_zh_chars_vip()
{
    new ZhCharsVIP_WorldScript();
    new ZhCharsVIP_PlayerScript();

    // 旧 MainFunc.cpp 里硬编码的 4 个 case(会员菜单 / 升级 / 刷新 / 泡点)。
    sVIP->RegisterToMainFunc();

    // 旧 GCAddon::SendAllData 里硬编码的 `SendCharData()`, 改为注册 "CHAR" 数据段
    // (跨 5 个序位的那一段, 由本序位统一注册 —— 见 VIP.h "★ GC_S_CHAR 段")。
    sVIP->RegisterToGCAddon();

    // 旧 Requirement.cpp 里对 player->vipLevel / sVIP->GetVIPName / sVIP->GetRate 的直调。
    sVIP->RegisterToRequirement();

    // 旧 CommonFunc 的掉落倍率与 GetPlayerTotalName 里的会员称号。
    sVIP->RegisterToCommonFunc();

    // 旧 ItemMod.cpp 里 5 处 `sVIP->GetRate(player, VIP_RATE_*)`(成功率加成)。
    sVIP->RegisterToItemMod();
}
