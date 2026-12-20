// ==================================================================================================
// mod-zh-pvp / B7 · 序位 64 PvP(区域 PVP) —— 核心钩子接入
//
// 本序位是 B7 里"核心调用点最多"的一个(旧核心在核心文件里直接调 `sPvP->*` 共 7 处),
// 因此本文件也是"落点差"最多的一处。逐条对照:
//
//   旧核心位置                                          | 新核心落点                            | 级别
//   ----------------------------------------------------|---------------------------------------|------
//   `DataLoader.cpp:255 sPvP->Load()`                    | WorldScript::OnLoadCustomDatabaseTable | (A)
//   `DataLoader.cpp:281/283 OnAfterConfigLoad(bool)`     | WorldScript::OnAfterConfigLoad        | (A)★
//     -> `sDataLoader->LoadAll()` -> `Load()`            |   (只走 reload 分支, 见注 ①)           |
//   `MiscHandler.cpp:475`(自定义安全区 ⇒ 即时登出)       | **无钩子 ⇒ 不可表达**                  | (C)④
//   `GroupHandler.cpp:149 EnableGroup(被邀请方)`         | PlayerScript::OnPlayerCanGroupInvite  | (A)②
//   `GroupHandler.cpp:155 EnableGroup(邀请方)`           |   (同一个钩子内判两侧)                 |
//   `StatSystem.cpp:320-327`(minHp/maxHp 夹取)            | PlayerScript::OnPlayerAfterUpdateMaxHealth| (A)③
//   `Player.cpp:8192 GetType`(在 `UpdateArea` 内)         | PlayerScript::OnPlayerUpdateArea      | (B)⑤
//     -> 自定义 FFA / 圣域状态                           |   -> 只打脏标, 由 OnPlayerUpdate 补写  |
//   `Player.cpp:8365 PvP::Update`(在 `UpdateZone` 内)     | PlayerScript::OnPlayerUpdate          | (B)⑥
//   `killstreak.cpp:182 RewOnKill`                       | 业务层公开出口 `sPvP->RewOnKill`      | (A)⑦
//   `ScriptLoader.cpp:193/932 AddSC_FFAPvP()` → 空函数   | **不迁移**(死代码, 见 PvP.cpp 文件头)  | —
//
//   (A) = 语义等价, 仅落点从"核心硬编码直调"改为"钩子"。
//   (B) = 落点位置/时序与旧核心不同, 已在业务层补偿(理由见 PvP.h 注 ①)。
//   (C) = 不可表达(钩子缺失), 登记为已知差异。
//
// --------------------------------------------------------------------------------------------------
// ★ 注 ①: 为什么不逐字复刻"启动时 Load 两遍"
// --------------------------------------------------------------------------------------------------
//   旧 `DataLoaderWorldScript::OnAfterConfigLoad(bool)` 忽略形参、无条件调 `LoadAll()`,
//   于是启动时 `OnAfterConfigLoad` 与 `OnLoadCustomDatabaseTable` 各读一遍同一份配置(幂等, 纯浪费)。
//   本模块沿用序位 40 Rank / 60 PlayerLoot / 61 Faction / 62 GvgSys / 63 CharPvpTop 的写法:
//   `if (reload)` 守卫 —— 启动时 `OnAfterConfigLoad(false)`(`World.cpp:297`)**早于**
//   `OnLoadCustomDatabaseTable`(`:376`), 不加守卫会把表白读一趟; 手工 `.reload config` 时
//   `reload == true`, 与旧核心行为一致。
//
// --------------------------------------------------------------------------------------------------
// ★ 注 ②: `OnPlayerCanGroupInvite` 是新核心**新增**的钩子(旧核心没有可拦的钩子)
// --------------------------------------------------------------------------------------------------
//   旧核心把这段判据**硬写在** `HandleGroupInviteOpcode` 里(`GroupHandler.cpp:148-158`),
//   连"发什么提示"都写在核心。新核心把同一位置开成了钩子:
//       `GroupHandler.cpp:89: if (!sScriptMgr->OnPlayerCanGroupInvite(invitingPlayer, membername)) return;`
//   ⚠️ 返回 false 时核心**直接 return**, **不**替我们发包(`SendPartyResult` 也不会发)
//      ⇒ 旧核心那两句 `SendNotification("对方处在特殊区域中，无法被邀请！" / "你处在特殊区域中，
//      无法邀请玩家！")` 必须由**钩子自己**补发, 否则玩家点了邀请什么都不发生(静默失败)。
//      业务层 `CanGroupInvite()` 已补发这两句原文。
//   ⚠️ 钩子只给"邀请方 + 被邀请者**名字**"(不给 `Player*`)⇒ 业务层按名反查一次
//      (`ObjectAccessor::FindPlayerByName`)。
//   ⚠️ 旧核心**没有**"接受邀请"那一侧的判据 ⇒ 本实现**不注册** `OnPlayerCanGroupAccept`
//      (补上会变成新行为, 见 PvP.h "刻意不修的旧行为")。
//
// --------------------------------------------------------------------------------------------------
// ★ 注 ③: HP 夹取与 `p_hpLimit` 抢同一个钩子(顺序不可控 ⇒ 登记为已知差异)
// --------------------------------------------------------------------------------------------------
//   旧 `Player::UpdateMaxHealth` 的顺序是:
//       sPvP 夹取(`:320-327`) → `p_hpLimit` 夹取(`:329-330`) → `OnAfterUpdateMaxHealth`(`:331`)。
//   新核心把这个钩子开在"算完最大值、`SetMaxHealth` 之前"(`StatSystem.cpp:322`), 而
//   **mod-zh-combat CharMod 已经把 `p_hpLimit` 夹取搬进了同一个钩子**(见 mod-zh-combat
//   features.txt:133 与 `CharModHooks.cpp:154`)⇒ 两段夹取的**先后 = 模块注册顺序**, 本模块
//   无法控制。差异仅在 `0 < p_hpLimit < minHp` 且 value < minHp 时可观测 ⇒ 见
//   PvP.h [已知差异 5](登记不修, 不在本层做任何"抢顺序"的工程)。
//
// --------------------------------------------------------------------------------------------------
// ★ 注 ④: 自定义安全区的"即时登出"无处落(C —— 不可表达)
// --------------------------------------------------------------------------------------------------
//   旧 `MiscHandler.cpp:475` 的 `instantLogout` 判据里有一条
//   `sPvP->GetType(GetPlayer()->GetZoneId(), GetPlayer()->GetAreaId()) == PVP_TYPE_SANCTUARY`。
//   新核心 `HandleLogoutRequestOpcode`(`MiscHandler.cpp:423`)的同一判据只剩
//   `HasPermission(INSTANT_LOGOUT) || (PLAYER_FLAGS_RESTING && !IsInCombat()) || IsInFlight()`,
//   且**没有**任何登出相关钩子可拦/可改。唯一杠杆 `PLAYER_FLAGS_RESTING` 会连带改动
//   "战斗中也可登出"(`MiscHandler.cpp:433`)与客户端休息图标, 且该标志由核心的
//   `SetRestFlag/RemoveRestFlag`(`Player.cpp:1142/1149`)统一维护 ⇒ **不采用**(不发明机制)。
//
// --------------------------------------------------------------------------------------------------
// ★ 注 ⑤: `OnPlayerUpdateArea` 的**两个**坑(参数顺序 + 会被核心覆盖)
// --------------------------------------------------------------------------------------------------
//   a) **参数顺序是旧区在前**: `PlayerUpdates.cpp:1221` 的调用是
//      `sScriptMgr->OnPlayerUpdateArea(this, m_areaUpdateId, newArea)` ⇒ 签名 `(player, oldArea, newArea)`。
//      本序位的业务层用不到这两个值(只需要"被触发过"这件事), 故直接把两个形参
//      原样透传进 `OnAreaUpdate(player, newArea, oldArea)` 的**同名形参**并只用于日志 ——
//      ⚠️ 注意本文件里**没有**像序位 62/63 那样把二者倒过来: `OnAreaUpdate` 的形参名就是
//      钩子的顺序写法(新区在前只是命名, 与值无关, 因为不使用值)。
//   b) **写入会被核心紧接着覆盖**: 钩子在 `UpdateArea` 的**最开头**, 之后核心无条件覆盖
//      `pvpInfo.IsInFFAPvPArea`(`:1228`)与圣域字节(`:1234-1242`)⇒ 自定义状态必须**推迟**
//      到紧随其后的 `OnPlayerUpdate`(`:309`, 同帧同线程)里写。详见 PvP.h 注 ①-①。
//
// --------------------------------------------------------------------------------------------------
// ★ 注 ⑥: `OnPlayerUpdate` 为什么能同时承担"半 1"和"半 2"
// --------------------------------------------------------------------------------------------------
//   新核心 `Player::Update` 的区域块(`PlayerUpdates.cpp:272-308`)有三种走法:
//     i)   换 zone  ⇒ `UpdateZone` ⇒ `UpdateArea` ⇒ `OnPlayerUpdateArea` ⇒ ... ⇒ `OnPlayerUpdate`
//     ii)  同 zone 换 area ⇒ `UpdateArea` ⇒ `OnPlayerUpdateArea`               ⇒ ... ⇒ `OnPlayerUpdate`
//     iii) 世界会话线程驱动的传送(`MovementHandler:276/336` → `UpdateZone`) ⇒ 同上, 但
//          `OnPlayerUpdate` 要等**地图线程**的下一拍(≤1 个地图 tick, 见 PvP.h [已知差异 4])
//   三种走法都会经过 `OnPlayerUpdate` 之后才可能发生下一次区域变化 ⇒ 用它做"收敛点"是安全的:
//     * 影子游标 `lastZone` / `lastArea` 在每次 `OnPlayerUpdate` 里推进, 与核心成员
//       `m_zoneUpdateId`(`:1283`)/ `m_areaUpdateId`(`:1225`)的赋值点一一对应;
//     * 脏标 `areaDirty` 由 `OnPlayerUpdateArea` 置、在这里清。
//   ⚠️ `Player::UpdateArea` 另有**两个**调用点(`PlayerUpdates.cpp:301` 走法 ii、
//      `Player.cpp:2298` 在 `SetGameMaster` 里传"当前 area"的冗余调用) —— 它们**不**经过
//      `UpdateZone`, 但**都**经过 `OnPlayerUpdateArea`, 所以 iii 之外的走法全覆盖 ✔。
//
// --------------------------------------------------------------------------------------------------
// ★ 注 ⑦: 本序位不注册任何注册表键
// --------------------------------------------------------------------------------------------------
//   旧核心的 `PvP` 没有 MainFunc / GCAddon / codeSender / Requirement / Reward 的注册行为
//   (它对 Requirement 的用法是**消费**方: `sReq->GetFaction`, 见 PvP.cpp)。
//   ⇒ 与 B7 其余序位之间**没有注册顺序依赖**, 不占任何键。
//
// --------------------------------------------------------------------------------------------------
// ★ 钩子枚举(enabledHooks)与线程
// --------------------------------------------------------------------------------------------------
//   * WorldScript  : {ON_LOAD_CUSTOM_DATABASE_TABLE, ON_AFTER_CONFIG_LOAD} —— 列全;
//   * PlayerScript : {ON_LOGIN, ON_LOGOUT, ON_UPDATE, ON_UPDATE_AREA,
//                     ON_AFTER_UPDATE_MAX_HEALTH, CAN_GROUP_INVITE} —— 列全(6 个);
//                    ⚠️ `CAN_GROUP_INVITE` 是**布尔**钩子(`[[nodiscard]] bool`), 必须列出,
//                       否则拦邀静默失效(见 MIGRATION_PROGRESS.md §5.1.1)。
//   * 无 UnitScript / GameEventScript / CreatureScript(本序位没有对应侵入面)。
//
//   漏列 enabledHooks 的后果: **静默失效** —— 无编译错误、无运行时报错、钩子体永不执行。
//
//   线程: `OnLoadCustomDatabaseTable` / `OnAfterConfigLoad` 跑在**世界线程**;
//   `OnPlayerLogin` / `OnPlayerLogout` / `OnPlayerCanGroupInvite` 跑在**世界会话线程**;
//   `OnPlayerUpdate` / `OnPlayerUpdateArea` / `OnPlayerAfterUpdateMaxHealth` 跑在
//   **地图更新线程**(MapUpdater 并行)。
//   ⇒ 业务层统一用 `m_mutex` 保护全部可变状态(见 PvP.h "★ 线程安全"), 本层不做额外同步。
//   ⚠️ `OnPlayerAfterUpdateMaxHealth` 还会从**非地图线程**被间接调用(任何触发 `UpdateMaxHealth`
//      的路径, 如会话线程上的装备/天赋变更)⇒ 它的锁必须是"极短临界区"(业务层已做到:
//      只拷两个 `uint32` 出锁)。
// ==================================================================================================

#include "PvP.h"

#include <string>

#include "Player.h"
#include "ScriptMgr.h"

namespace
{

// --------------------------------------------------------------------------------------------------
// 装载(旧 `DataLoader.cpp:255` + `:281/283`)
// --------------------------------------------------------------------------------------------------
class ZhPvpPvP_WorldScript : public WorldScript
{
public:
    ZhPvpPvP_WorldScript() : WorldScript("ZhPvpPvP_WorldScript", {
        WORLDHOOK_ON_LOAD_CUSTOM_DATABASE_TABLE,
        WORLDHOOK_ON_AFTER_CONFIG_LOAD
    }) { }

    // 旧 `DataLoader.cpp:255` —— 在 `LoadAll()` 内调 `sPvP->Load()`。
    void OnLoadCustomDatabaseTable() override
    {
        sPvP->Load();
    }

    // 旧 `DataLoader.cpp:281 DataLoaderWorldScript::OnAfterConfigLoad(bool)`。
    // (⚠️ `if (reload)` 守卫的理由见文件头注 ① —— 旧核心没有这个守卫, 那是旧核心的重复读。)
    void OnAfterConfigLoad(bool reload) override
    {
        if (reload)
            sPvP->Load();
    }
};

// --------------------------------------------------------------------------------------------------
// 玩家生命周期 / 每帧收敛 / 区域脏标 / HP 夹取 / 拦组队邀请
// --------------------------------------------------------------------------------------------------
class ZhPvpPvP_PlayerScript : public PlayerScript
{
public:
    ZhPvpPvP_PlayerScript() : PlayerScript("ZhPvpPvP_PlayerScript", {
        PLAYERHOOK_ON_LOGIN,
        PLAYERHOOK_ON_LOGOUT,
        PLAYERHOOK_ON_UPDATE,
        PLAYERHOOK_ON_UPDATE_AREA,
        PLAYERHOOK_ON_AFTER_UPDATE_MAX_HEALTH,
        PLAYERHOOK_CAN_GROUP_INVITE
    }) { }

    // 旧核心**没有**这一步(状态挂在 `Player` 对象的 2 个核心成员上, 随对象构造/析构)。
    // 新架构状态在模块容器里 ⇒ 必须显式建槽/清槽(见 PvP.cpp:`OnLogin` / `OnLogout`)。
    void OnPlayerLogin(Player* player) override
    {
        sPvP->OnLogin(player);
    }

    // 同上, 登出清理(防容器随在线人数无限增长)。
    void OnPlayerLogout(Player* player) override
    {
        sPvP->OnLogout(player);
    }

    // 旧 `Player.cpp:8365`(**半 1**)+ `Player.cpp:8192`(**半 2**)的统一收敛点, 见注 ⑥。
    // `p_time` 本模块用不到(旧核心也不用)。
    void OnPlayerUpdate(Player* player, uint32 /*p_time*/) override
    {
        sPvP->OnPlayerTick(player, 0);
    }

    // 旧 `Player.cpp:8192` 所在函数(`Player::UpdateArea`)被调用的**唯一**信号 —— 只打脏标。
    // ⚠️ 参数顺序是 `(oldArea, newArea)`; 本层不使用这两个值(只用"被触发"), 见注 ⑤-a。
    void OnPlayerUpdateArea(Player* player, uint32 oldArea, uint32 newArea) override
    {
        sPvP->OnAreaUpdate(player, newArea, oldArea);
    }

    // 旧 `StatSystem.cpp:320-327`(`Player::UpdateMaxHealth` 里的 sPvP 夹取)。
    // ⚠️ 与 mod-zh-combat CharMod 的 `p_hpLimit` 夹取共用本钩子, 顺序不可控 ⇒ 注 ③。
    void OnPlayerAfterUpdateMaxHealth(Player* player, float& value) override
    {
        sPvP->ClampMaxHealth(player, value);
    }

    // 旧 `GroupHandler.cpp:148-158`(拦"禁止组队"区域的邀请)。返回 false ⇒ 核心直接 return,
    // **不**替我们发包 ⇒ 提示由业务层补发, 见注 ②。
    [[nodiscard]] bool OnPlayerCanGroupInvite(Player* player, std::string& membername) override
    {
        return sPvP->CanGroupInvite(player, membername);
    }
};

} // namespace

void AddSC_zh_pvp_pvp()
{
    new ZhPvpPvP_WorldScript();
    new ZhPvpPvP_PlayerScript();
}
