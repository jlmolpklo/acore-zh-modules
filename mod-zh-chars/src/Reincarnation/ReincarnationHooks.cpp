#include "Reincarnation.h"

#include "Player.h"
#include "ScriptMgr.h"

// ==================================================================================================
// 序位 29 Reincarnation —— 核心钩子接入
//
// 旧调用点 -> 新钩子 对照表
// --------------------------------------------------------------------------------------------------
//   旧核心位置                                        | 新核心落点                          | 级别
//   --------------------------------------------------|-------------------------------------|------
//   DataLoader.cpp:262  sReincarnation->Load()         | WorldScript::OnLoadCustomDatabaseTable | (A)
//   Reincarnation.cpp:133 OnLogin -> Load(player)      | PlayerScript::OnPlayerLogin         | (A)
//   MainFunc.cpp:526  case MF_REINCARNATION            | sMF->RegisterHandler(MF_REINCARNATION) | (A)
//   MainFunc.cpp:335  case SENDER_REINCARNATION        | sMF->RegisterSender(4001)           | (A)
//   Requirement.cpp:538-551 读 player->reincarnationLv | sReq->RegisterReincarnationReader   | (A)
//
// 四处 (A) 级: 新 MainFunc::DoAction 先查 sender 注册表、再按 FuncType 兜底分发, 与旧核心
// 两个 switch 的先后顺序一致; gossip 条目(含弹窗文本/金币)按旧核心原样重建。
// 无 [已知差异]。
//
// ✅ 已落地(2026-09-18): 旧 GCAddon::SendCharData(GCAddon.cpp:1063) 的 `GC_S_CHAR` 数据段
//    (里面带 reincarnationLv / vipLevel / 军衔 / 自定义阵营 / 自定义等级, 跨 5 个序位)已由
//    **序位 41 VIP 统一注册**为 "CHAR" 数据段; 第 5 段取本模块的 `GetLevel(player)`, 换区补发
//    走 PlayerScript::OnPlayerUpdateZone。原安排与理由: 等 B4 的 VIP(序位 41)落地后由最后落地的
//    那个序位统一注册(GCAddon 同名段是后注册覆盖先注册)。
// ==================================================================================================

class ZhCharsReincarnation_WorldScript : public WorldScript
{
public:
    ZhCharsReincarnation_WorldScript() : WorldScript("ZhCharsReincarnation_WorldScript", {
        WORLDHOOK_ON_LOAD_CUSTOM_DATABASE_TABLE,
        WORLDHOOK_ON_AFTER_CONFIG_LOAD
    }) { }

    void OnLoadCustomDatabaseTable() override
    {
        sReincarnation->Load();
    }

    // 旧 `DataLoader.cpp:281 DataLoaderWorldScript::OnAfterConfigLoad(bool)` —— 手工 `.reload config`。
    // ⚠️ `if (reload)` 守卫**必需**: 启动时本钩子(`World.cpp:297`, 实参 `false`)**早于**
    //    `OnLoadCustomDatabaseTable`(`:376`), 不加守卫会在启动时把表白读一遍。
    void OnAfterConfigLoad(bool reload) override
    {
        if (reload)
            sReincarnation->Load();
    }
};

class ZhCharsReincarnation_PlayerScript : public PlayerScript
{
public:
    ZhCharsReincarnation_PlayerScript() : PlayerScript("ZhCharsReincarnation_PlayerScript", {
        PLAYERHOOK_ON_LOGIN, PLAYERHOOK_ON_LOGOUT
    }) { }

    void OnPlayerLogin(Player* player) override
    {
        sReincarnation->OnLogin(player);
    }

    void OnPlayerLogout(Player* player) override
    {
        sReincarnation->OnLogout(player);
    }
};

void AddSC_zh_chars_reincarnation()
{
    new ZhCharsReincarnation_WorldScript();
    new ZhCharsReincarnation_PlayerScript();

    // 旧 MainFunc 里硬编码的两个 case, 改为向 framework 的 MainFunc 注册表注册
    // (注册点只执行一次, 与 AntiFarm 挂 GCAddon 的写法一致)。
    sReincarnation->RegisterToMainFunc();

    // 旧核心 Requirement 直接读 player->reincarnationLv, 新核心改为依赖注入。
    sReincarnation->RegisterToRequirement();
}
