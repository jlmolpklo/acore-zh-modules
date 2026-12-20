// ==================================================================================================
// mod-zh-economy / B6 · 序位 52 Gift(上线奖励与提示) —— 脚本层
//
// 业务层在 `Gift.{h,cpp}`; 本文件只负责"旧核心侵入点 -> 新核心钩子"的接线。
//
// 旧核心侵入面 -> 新核心落点(逐条)
// --------------------------------------------------------------------------------------------------
//   旧核心位置                                          | 新落点                              | 级别
//   ----------------------------------------------------|-------------------------------------|-----
//   `DataLoader.cpp:245 sGift->Load()`                   | WorldScript::                       | (A)
//                                                       |   OnLoadCustomDatabaseTable         |
//   `DataLoader.cpp:281 OnAfterConfigLoad`               | WorldScript::                       | (A)★
//                                                       |   OnAfterConfigLoad(reload)         |
//   `Player.cpp:838 构造函数置初值(loginTime/清空)`       | PlayerScript::OnPlayerLogin         | (A)
//   `Player.cpp:2289-2294 心跳(1 秒节流)`                | PlayerScript::OnPlayerUpdate        | (A)
//   (旧核心无登出清理 —— 字段随 Player 销毁)              | PlayerScript::OnPlayerLogout        | (C)★
//
//   (A) = 语义完全等价。
//   (A)★ = 同上, 但**只挂 `reload == true` 分支**(启动时 `OnAfterConfigLoad(false)`(World.cpp:297)
//          早于 `OnLoadCustomDatabaseTable`(:376), 不加守卫会白跑一次)。旧核心 `DataLoaderWorldScript`
//          挂 `OnAfterConfigLoad` ⇒ 手工 `.reload config` 会重读 `__上线奖励与提示`。
//   ✅ 本序位**已有锁**(`m_mutex`), 且 `Load()` 自己也加锁 ⇒ 补重载路径**不引入**新的竞态。
//   ✅ 重载**只**重读 `m_vec`(配置), 不动 `m_states`(在线玩家的登录起点/已领记录) ⇒ 手工重载
//      不会让在线玩家重新领一遍奖励。
//   (C) = 新架构**新增**的钩子: 旧核心那 3 个字段挂在 `Player` 上, 随对象销毁;
//         迁移后状态在本模块的 `unordered_map<ObjectGuid, GiftState>` 里, **必须**显式回收。
//         ⚠️ 本序位比序位 51 更依赖它: Gift 给**每个**在线玩家都建状态(见 Gift.cpp 的
//         `OnPlayerUpdate`), 不清就会随"累计上线过的人数"无限增长。
//
//   ★ 本序位**没有** GCAddon / MainFunc / Switch / Requirement 依赖 —— 旧核心
//     `Custom/Gift/` 只有 2 个文件、56 活行, 侵入面就是上表这 3 处。
//
// --------------------------------------------------------------------------------------------------
// 弹窗(menuId 1022)不需要一次性令牌 —— 逐条核对见 `Gift.h` 的"假面板三问"
// --------------------------------------------------------------------------------------------------
//   结论: 旧核心 `DoAciotnAfterAccept()`(CommonFunc.cpp:161-218)只有 994/995/996/997/999 五个
//   case, **没有 1022**; 另两个抢先分派点也不会命中(`RECRUIT_MENU_ID = 8000` /
//   `AcceptInvitation` 要求 `menuId >= 1000000`) ⇒ 点这个面板**什么都不发生**。
//   与序位 37 招募 / 幻化 999 不同: 那两处的回执**本来就有真动作**, 所以必须改造成真 gossip 菜单;
//   Gift 的面板本来就是**纯展示**, 直接沿用 `sCF->SendAcceptOrCancel` 即行为等价。
//
// --------------------------------------------------------------------------------------------------
// enabledHooks 说明(红线, 见 ScriptLoader.cpp 头部)
// --------------------------------------------------------------------------------------------------
//   下面两个脚本类都**显式列出**了用到的钩子 ⇒ 必须列全, 漏一个 = 该钩子静默失效(无编译期报错)。
//   ⚠️ 尤其别漏 `PLAYERHOOK_ON_LOGIN` —— 漏了它 `loginMs` 恒为 0, 后果是
//      `getMSTime() - 0` = **服务器开机以来的秒数** ⇒ 上线瞬间一次性把**所有**门槛全发一遍。
//      (这是一条真实的"静默失效"路径, 不是理论担忧。)
// ==================================================================================================

#include "Gift.h"
#include "Player.h"
#include "ScriptMgr.h"

namespace
{
// 旧 `DataLoader.cpp:245 sGift->Load()`(在 `LoadAll()` 里, 位于 `sLottery->Load()` 之后、
// `sLuckDraw->Load()` 之前)。
//
// ⚠️ **启动**必须挂 `OnLoadCustomDatabaseTable` 而不是更早的 `OnAfterConfigLoad`: 本函数读世界库
//    `__上线奖励与提示`。`OnLoadCustomDatabaseTable` 的时机见 MIGRATION_PROGRESS.md 的
//    "前置钩子时机表"(World.cpp:376, 晚于 `OnAfterConfigLoad`:297、早于 `LoadItemTemplates`:525)。
//    与序位 49 Recovery / 50 Lottery / 51 LuckDraw 同款。
// ⚠️ 手工 `.reload config` 由下面 `OnAfterConfigLoad(reload)` 的 `if (reload)` 分支接管。
class ZhEconomyGift_WorldScript : public WorldScript
{
public:
    ZhEconomyGift_WorldScript() : WorldScript("ZhEconomyGift_WorldScript", {
        WORLDHOOK_ON_LOAD_CUSTOM_DATABASE_TABLE,
        WORLDHOOK_ON_AFTER_CONFIG_LOAD
    }) { }

    void OnLoadCustomDatabaseTable() override
    {
        sGift->Load();
    }

    // 旧 `DataLoader.cpp:281 DataLoaderWorldScript::OnAfterConfigLoad(bool)` —— 手工 `.reload config`。
    // ⚠️ `if (reload)` 守卫**必需**: 启动时本钩子(`World.cpp:297`, 实参 `false`)**早于**
    //    `OnLoadCustomDatabaseTable`(`:376`), 不加守卫会把整表白读一遍。
    void OnAfterConfigLoad(bool reload) override
    {
        if (reload)
            sGift->Load();
    }
};

// 旧 `Player.cpp:838`(构造函数置初值) + `Player.cpp:2289-2294`(心跳)。
// 心跳挂在 `PlayerScript::OnPlayerUpdate`(**地图线程**, 见 Gift.h 的"锁的选型");
// `OnPlayerLogin` / `OnPlayerLogout` 在**世界会话线程** ⇒ 两者并发, 故业务层加锁。
class ZhEconomyGift_PlayerScript : public PlayerScript
{
public:
    ZhEconomyGift_PlayerScript() : PlayerScript("ZhEconomyGift_PlayerScript", {
        PLAYERHOOK_ON_LOGIN,
        PLAYERHOOK_ON_UPDATE,
        PLAYERHOOK_ON_LOGOUT
    }) { }

    void OnPlayerLogin(Player* player) override
    {
        sGift->OnPlayerLogin(player);
    }

    void OnPlayerUpdate(Player* player, uint32 p_time) override
    {
        sGift->OnPlayerUpdate(player, p_time);
    }

    void OnPlayerLogout(Player* player) override
    {
        sGift->ClearPlayer(player->GetGUID());
    }
};
} // namespace

void AddSC_zh_economy_gift()
{
    new ZhEconomyGift_WorldScript();
    new ZhEconomyGift_PlayerScript();
}
