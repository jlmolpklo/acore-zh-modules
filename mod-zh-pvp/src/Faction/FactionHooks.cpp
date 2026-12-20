// ==================================================================================================
// mod-zh-pvp / B7 · 序位 61 Faction(自定义阵营) —— 核心钩子接入
//
// 旧调用点 -> 新钩子 对照表
// --------------------------------------------------------------------------------------------------
//   旧核心位置                                        | 新核心落点                       | 级别
//   --------------------------------------------------|----------------------------------|------
//   `DataLoader.cpp:250 sFaction->Load()`             | WorldScript::                    | (A)
//                                                     |   OnLoadCustomDatabaseTable      |
//   `DataLoader.cpp:281/283` `OnAfterConfigLoad(bool)` | WorldScript::OnAfterConfigLoad   | (A)★
//     -> `sDataLoader->LoadAll()` -> `sFaction->Load()`|   (只走 reload 分支, 见注 ①)      |
//   `Faction.cpp:201 FactionScript::OnLogin`          | PlayerScript::OnPlayerLogin      | (A)
//     (`SELECT faction FROM characters WHERE guid`)   |  (装载; 落库口改模块自管表,     |
//                                                     |   见 Faction::OnLogin 内注)      |
//   `Player.h:1411 uint32 faction`(核心字段)          | 类内 m_factions(按 ObjectGuid,   | (A)
//                                                     |   登出丢弃)                      |
//   `MainFunc.cpp:538 case MF_FACTION`                | sFaction->RegisterToMainFunc()   | (A)
//   `MainFunc.cpp:351 case SENDER_FACTION`            | sFaction->RegisterToMainFunc()   | (A)
//   `Requirement.cpp:560 player->faction != meetFaction`| sFaction->RegisterToRequirement()| (A)
//     + `:270/?/:825/:962 sFaction->GetName(...)`     |  (一份注册值供三处消费, 见 Faction.h)|
//   `Faction.cpp:96 player->InEvent()`                | `sEvent->InEvent(player)`        | (A)
//     (**跨模块**: Player::InEvent 属 mod-zh-instance) |  (本模块唯一的领域模块间依赖)     |
//   `Faction.cpp:107/:110 sReq->Check / Des`          | framework `sReq`                 | (A)
//   `Faction.cpp:116 sRew->Rew`                       | framework `sRew`                 | (A)
//   `Faction.cpp:119 CharacterDatabase.PExecute`      | `_阵营`(模块自管表) + REPLACE    | (A)
//   `Faction.cpp:121 sCharNameMod->UpdateSuffix`      | ❌ 已定案不迁移(序位 73, 不可表达) | —
//
//   (A) = 语义等价, 仅落点从"核心字段 / 核心硬编码"改为"模块自管状态 / 钩子 / 注册表"。
//
// --------------------------------------------------------------------------------------------------
// ★ 注 ①: 为什么不逐字复刻"启动时 Load 两遍"
// --------------------------------------------------------------------------------------------------
//   旧核心的 `DataLoaderWorldScript::OnAfterConfigLoad(bool)` **忽略**了形参, 无条件调 `LoadAll()`,
//   于是启动时会先走一次、`OnLoadCustomDatabaseTable` 那侧再走一次 = 同一份配置读两遍(幂等, 纯浪费)。
//   新架构沿用序位 40 Rank / 60 PlayerLoot 的写法: `if (reload)` 守卫 ——
//   启动时 `OnAfterConfigLoad(false)`(`World.cpp:297`)**早于** `OnLoadCustomDatabaseTable`(`:376`),
//   不加守卫就会把表白读一趟。手工 `.reload config` 时 `reload == true`, 行为与旧核心一致。
//
// --------------------------------------------------------------------------------------------------
// ★ 钩子枚举(enabledHooks)与线程
// --------------------------------------------------------------------------------------------------
//   * WorldScript  : {ON_LOAD_CUSTOM_DATABASE_TABLE, ON_AFTER_CONFIG_LOAD} —— 列全, 见钩子红线;
//   * PlayerScript : {ON_LOGIN, ON_LOGOUT} —— ⚠️ 旧 `FactionScript` 的构造函数**没有**列
//     enabledHooks(旧基类也不需要), 新基类**必须**列, 否则钩子静默失效(无编译错误、无运行时报错、
//     行为全无) —— 这正是 MIGRATION_PROGRESS.md §5.1.1 与 apps/verify_module.py 第 [4] 项抓的那类。
//   * 线程: `OnPlayerLogin` / `OnPlayerLogout` 跑在**世界会话线程**上;
//     gossip 分发(`AddGossip` / `Action`)也在世界线程(CMSG_GOSSIP_SELECT_OPTION 包分发);
//     `sReq` 的需求校验跑在**玩家所在地图的更新线程**上(MapUpdater 并行)⇒ 业务层容器统一用
//     `std::mutex` 保护(并发红线), 本层不做额外同步。
// ==================================================================================================

#include "Faction.h"

#include "Player.h"
#include "ScriptMgr.h"

namespace
{

class ZhPvpFaction_WorldScript : public WorldScript
{
public:
    ZhPvpFaction_WorldScript() : WorldScript("ZhPvpFaction_WorldScript", {
        WORLDHOOK_ON_LOAD_CUSTOM_DATABASE_TABLE,
        WORLDHOOK_ON_AFTER_CONFIG_LOAD
    }) { }

    void OnLoadCustomDatabaseTable() override
    {
        sFaction->Load();
    }

    // 旧 `DataLoader.cpp:281 DataLoaderWorldScript::OnAfterConfigLoad(bool)` —— 手工 `.reload config`。
    // (⚠️ `if (reload)` 守卫的理由见文件头注 ① —— 旧核心没有这个守卫, 那是旧核心的重复读。)
    void OnAfterConfigLoad(bool reload) override
    {
        if (reload)
            sFaction->Load();
    }
};

class ZhPvpFaction_PlayerScript : public PlayerScript
{
public:
    ZhPvpFaction_PlayerScript() : PlayerScript("ZhPvpFaction_PlayerScript", {
        PLAYERHOOK_ON_LOGIN,
        PLAYERHOOK_ON_LOGOUT
    }) { }

    // 旧 `FactionScript::OnLogin`(`Faction.cpp:201-205`)。
    void OnPlayerLogin(Player* player) override
    {
        sFaction->OnLogin(player);
    }

    // 旧核心**没有**登出钩子(归属只在加入/退出时落库)。本项是纯内存清理, 见 Faction::OnLogout。
    void OnPlayerLogout(Player* player) override
    {
        sFaction->OnLogout(player);
    }
};

} // namespace

void AddSC_zh_pvp_faction()
{
    new ZhPvpFaction_WorldScript();
    new ZhPvpFaction_PlayerScript();

    // 旧 `MainFunc.cpp` 里的两个硬编码 case: MF_FACTION(进子菜单) + SENDER_FACTION(条目点击)。
    sFaction->RegisterToMainFunc();

    // 旧 `Requirement.cpp` 对 `player->faction` 的需求校验与三处门排名文案。**一份注册值三处生效**
    // (Requirement 校验 / 序位 41 VIP 的 GC_S_CHAR 第 3 段 / B5 序位 47 事件的 C_ET_FACTION),
    // 详见 Faction.h "★ 跨模块出口"。
    sFaction->RegisterToRequirement();
}
