#include "SpiritPower.h"

#include "GCAddon.h"
#include "Player.h"
#include "ScriptMgr.h"

// ==================================================================================================
// 序位 28 SpiritPower —— 核心钩子接入
//
// 旧调用点 -> 新钩子 对照表
// --------------------------------------------------------------------------------------------------
//   旧核心位置                                    | 新核心落点                              | 级别
//   ----------------------------------------------|-----------------------------------------|------
//   SpiritPower.cpp:92  OnLogin -> Init()          | PlayerScript::OnPlayerLogin             | (A)
//   SpiritPower.cpp:97  OnLogout -> SaveToDB()     | PlayerScript::OnPlayerLogout            | (A)
//   Player.cpp:2258-2263  SpiritPowerTimer(2000ms) | PlayerScript::OnPlayerUpdate            | (A)
//                        -> sSpiritPower->Update() |  (核心调用点 PlayerUpdates.cpp:310,    |
//                                                  |   即旧核心 Player::Update 的同一位置)   |
//   GCAddon.cpp:695     SendAllData 里下发灵力      | sGCAddon->RegisterDataSender            | (A)
//   Requirement.cpp:713 扣灵力 / 读灵力             | sReq->RegisterSpiritPowerReader         | (A)
//
// 三处 (A) 级: 钩子位置与旧核心的插入点语义等价, 数值与时机均一致。
// 无 [已知差异]。
// ==================================================================================================

class ZhCharsSpiritPower_PlayerScript : public PlayerScript
{
public:
    ZhCharsSpiritPower_PlayerScript() : PlayerScript("ZhCharsSpiritPower_PlayerScript", {
        PLAYERHOOK_ON_LOGIN, PLAYERHOOK_ON_LOGOUT, PLAYERHOOK_ON_UPDATE
    }) { }

    void OnPlayerLogin(Player* player) override
    {
        sSpiritPower->OnLogin(player);
    }

    void OnPlayerLogout(Player* player) override
    {
        sSpiritPower->OnLogout(player);
    }

    void OnPlayerUpdate(Player* player, uint32 p_time) override
    {
        sSpiritPower->UpdateTimer(player, p_time);
    }
};

void AddSC_zh_chars_spiritpower()
{
    new ZhCharsSpiritPower_PlayerScript();

    // 旧 GCAddon::SendAllData(GCAddon.cpp:695) 里的 `sSpiritPower->SendPacket(player)` ——
    // 客户端点 GC_C_RELOAD(或登录补发)时随其它数据段一起下发。
    // 与 AntiFarm 的写法一致: 直接在注册点挂到 framework 的 GCAddon 注册表(只执行一次)。
    sGCAddon->RegisterDataSender("SPIRITPOWER", [](Player* player)
    {
        sSpiritPower->SendPacket(player);
    });

    // 旧核心 Requirement.cpp 直接读 player->SpiritPower / 直调 sSpiritPower->Update,
    // 新核心改为依赖注入(Requirement 侧未注册时按"不满足/不展示"降级)。
    sSpiritPower->RegisterToRequirement();
}
