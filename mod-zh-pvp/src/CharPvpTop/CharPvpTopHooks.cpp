// ==================================================================================================
// mod-zh-pvp / B7 · 序位 63 CharPvpTop(比武大会 / PVP 排行榜) —— 核心钩子接入
//
// 旧调用点 -> 新钩子 对照表
// --------------------------------------------------------------------------------------------------
//   旧核心位置                                              | 新核心落点                        | 级别
//   --------------------------------------------------------|-----------------------------------|------
//   `DataLoader.cpp:272 sCharPvpTop->LoadTopSys()`          | WorldScript::                     | (A)
//                                                           |   OnLoadCustomDatabaseTable       |
//   `DataLoader.cpp:281/283 OnAfterConfigLoad(bool)`        | WorldScript::OnAfterConfigLoad    | (A)★
//     -> `sDataLoader->LoadAll()` -> `LoadTopSys()`         |   (只走 reload 分支, 见注 ①)       |
//   `World.cpp:3311-3320`(扫 `_xlchar` 建排行榜)            | 同一个装载口(`CharPvpTop::Load`)  | (A)
//   `World.cpp:2207 sCharPvpTop->PVPupdate()`(1s 节拍)      | WorldScript::OnUpdate             | (A)
//                                                           |   + 本模块 1s 累加器              |
//   `GameEventMgr.cpp:138-146`(开战)                        | GameEventScript::OnStart          | (A)
//   `GameEventMgr.cpp:200-203`(收工)                        | GameEventScript::OnStop           | (A)
//   `Player.cpp:18758-18780`(登录读 `_xlchar` 5 列)         | PlayerScript::OnPlayerLogin       | (A)②
//   `Player.cpp:8194-8198`(离场判负)                        | PlayerScript::OnPlayerUpdateArea  | (A)③
//   `Player.cpp:21685-21696`(开局刷可见性)                  | PlayerScript::OnPlayerDuelStart   | (A)
//   `Player.cpp:8589-8616`(决斗结算 + 冠军判定)             | PlayerScript::OnPlayerDuelEnd     | (A)④
//   `Player.cpp:21669-21684`(场内 10 秒倒计时)              | **不需要钩子** —— 比赛决斗由本模块    | (B)
//                                                           |   自己创建 ⇒ 直接设 `StartTime`     |
//   `ScriptLoader.cpp:918 AddSC_CharPvpTop()` ->             | `AddSC_zh_pvp_charpvptop()` ->    | (A)
//     `new custom_top_group()`(CreatureScript `npc_top`)     |   `new ZhPvpCharPvpTopNpc()`      |
//   `Object.cpp:1603-1645`(非同队互相隐身)                  | ❌ **无钩子**                      | (C)⑤
//
//   核心类扩展 -> 模块自管(零核心改动):
//     旧核心给核心类 `Player` 加了 7 个字段、给核心结构 `DuelInfo` 加了 `istop`
//     ⇒ 合并成 `TopPlayerState` 放进 `CharPvpTop::m_players`(按 ObjectGuid, 登出清理)。
//     对照表见 CharPvpTop.h 文件头。
//
//   (A) = 语义等价, 仅落点从"核心硬编码直调"改为"钩子"。
//   (B) = 旧核心靠**改核心函数**实现, 新架构靠**模块自己创建对象时设定状态**实现 —— 见注 ⑥。
//   (C) = 新版核心**无法表达**, 登记为 [已知差异 1], 详见 CharPvpTop.h 文件头。
//
// --------------------------------------------------------------------------------------------------
// ★ 注 ①: 为什么不逐字复刻"启动时 Load 两遍"
// --------------------------------------------------------------------------------------------------
//   旧 `DataLoaderWorldScript::OnAfterConfigLoad(bool)` 忽略形参、无条件调 `LoadAll()`,
//   于是启动时 `OnAfterConfigLoad` 与 `OnLoadCustomDatabaseTable` 各读一遍同一份配置(幂等, 纯浪费)。
//   本模块沿用序位 40 / 60 / 61 / 62 的写法: `if (reload)` 守卫 ——
//   启动时 `OnAfterConfigLoad(false)`(`World.cpp:297`)**早于** `OnLoadCustomDatabaseTable`(`:376`),
//   不加守卫会把两库各白读一趟; 手工 `.reload config` 时 `reload == true`, 与旧核心行为一致。
//
// --------------------------------------------------------------------------------------------------
// ★ 注 ②: 登录读表的**时机差**
// --------------------------------------------------------------------------------------------------
//   旧核心在 `Player::LoadFromDB` **内部**(玩家还没进世界)读 `_xlchar`; 本钩子
//   `OnPlayerLogin` 在其后。差别只在"`IsEventActive()` 那一下的时序":
//   旧核心的 `if (m_topmc == 999 && topevent) m_topmc = 0;` 用的是读表那一刻的活动状态,
//   本模块用的是 `OnPlayerLogin` 那一刻的。极端情况下(登录过程中活动刚好开/停)结果可能不同 ——
//   窗口是"一次登录的耗时", 且这条判断只决定"上届遗留的报名标记要不要清", 登记在
//   features.txt 序位 63 节 (6) 的窄差分里。
//   ⚠️ 也**不要**改用 `OnPlayerLoadFromDB`: 那个钩子在 `Player::LoadFromDB` 里、早于
//      `sCharacterCache` 更新, 且本模块要读的 `player->GetGUID()` 已可用但
//      "推给 GvgSys" 那一步(GvgSys 的状态条目)可能还没建 —— 用登录钩子最稳。
//
// --------------------------------------------------------------------------------------------------
// ★ 注 ③: `OnPlayerUpdateArea` 的**参数顺序**(极易踩, 同序位 62)
// --------------------------------------------------------------------------------------------------
//   新核心 `PlayerUpdates.cpp:1221` 的调用是
//       `sScriptMgr->OnPlayerUpdateArea(this, m_areaUpdateId, newArea)`
//   即钩子签名的 `(player, oldArea, newArea)` —— **旧区在前、新区在后**。
//   而旧核心 `Player::UpdateArea` 里判的是 `m_areaUpdateId`(**旧**区) —— 两者正好对上,
//   所以业务层 `OnAreaChange(player, newArea, oldArea)` 收的第二个参数才是"要判的那个区"。
//   ⚠️ 写反的后果: "离开比武场"不判负, 决斗永远不结束(不崩、不报错、只是卡住)。
//
// --------------------------------------------------------------------------------------------------
// ★ 注 ④: `OnPlayerDuelEnd` 的**落点更早**(且绝不能碰 `duel`)
// --------------------------------------------------------------------------------------------------
//   旧核心那段在 `Player::DuelComplete` **尾部**(`PLAYER_DUEL_TEAM` 已清零、`duel` 即将 delete);
//   新钩子在 `Player.cpp:6619`, 位于 `switch (type)` 清理**之前** ⇒ 结算时两名玩家的
//   `PLAYER_DUEL_TEAM` 尚未清零(登记为 [已知差异 3])。
//   ⚠️⚠️ 其后 6671-6710 仍在解引用 `duel` 与 `duel->Opponent` ⇒ 业务层**绝不能**动
//      `winner->duel` / `loser->duel`(同型血泪注释见 `mod-zh-instance/src/ArenaDuel/ArenaDuel.cpp:592`)。
//   另: 钩子分发的实参是 `(opponent, this, type)` ⇒ `winner` = 胜方, `loser` = 调用方(败方,
//   被击杀者调 `DuelComplete(DUEL_WON)`, 见 `Unit.cpp:1341`)—— 与旧核心的语义逐位一致。
//
// --------------------------------------------------------------------------------------------------
// ★ 注 ⑤: 为什么"非同队互相隐身"只能登记差异, 不能"想办法"
// --------------------------------------------------------------------------------------------------
//   旧核心那段的落点是核心函数 `WorldObject::CanSeeOrDetect` 内部, 判据是**成对**的
//   (`A` 对 `B` 是否可见, 取决于两人的 `m_topteam` 是否相同、各自有没有潜行)。
//   新核心可用的三个"可见性相关"钩子都不是它:
//     * `OnPlayerNotVisibleGloballyFor` —— 只在 `Player::IsVisibleGloballyFor`(Who/频道/好友)
//       里被调, 与"能不能看见对方这个单位"完全无关;
//     * `OnPlayerSetServerSideVisibility[Detect]` —— 描述的是"我对外隐身"的**单向**标志
//       (GM 隐身/幽灵), 无法表达"对甲可见、对乙不可见";
//     * `WorldObjectScript` 只有 Create/Destroy/SetMap/ResetMap/Update 五个钩子, 没有可见性。
//   而"改用相位/隐身光环硬凑"属于**发明机制**(会连带改变潜行、宠物、AOE 选中、仇恨等一大票
//   依赖 `CanSeeOrDetect` 的系统), 项目纪律不允许 ⇒ 登记差异, 不硬接。
//
// --------------------------------------------------------------------------------------------------
// ★ 注 ⑥: 场内 10 秒倒计时为什么"不需要钩子"(旧核心是改核心函数)
// --------------------------------------------------------------------------------------------------
//   旧核心改的是核心 `Player::UpdateDuelFlag` 的等待秒数(场内 +10, 场外 +3), 对**任何人发起的
//   任何决斗**都生效; 新核心该函数(PlayerMisc.cpp:416-427)的判据是
//       `duel && duel->State == DUEL_STATE_COUNTDOWN && duel->StartTime <= currTime`
//   而"比赛决斗"是本模块**自己 new 出来的** ⇒ 建它的时候把 `State` 设成 `DUEL_STATE_COUNTDOWN`、
//   `StartTime` 设成 `now + 10` 就得到了同样效果, **零核心改动**。
//   代价: 亲手 `/duel` 的普通决斗在场内不再被拉长(登记为 [已知差异 4])。
//
// --------------------------------------------------------------------------------------------------
// ★ 钩子枚举(enabledHooks)与线程
// --------------------------------------------------------------------------------------------------
//   * WorldScript      : {ON_LOAD_CUSTOM_DATABASE_TABLE, ON_AFTER_CONFIG_LOAD, ON_UPDATE} —— 列全;
//   * PlayerScript     : {ON_LOGIN, ON_LOGOUT, ON_UPDATE_AREA, ON_DUEL_START, ON_DUEL_END} —— 列全;
//   * GameEventScript  : {ON_START, ON_STOP} —— ⚠️ 该基类**需要**列 enabledHooks(见钩子红线);
//   * CreatureScript   : 只吃脚本名 `"npc_top"`, 无 enabledHooks。
//
//   漏列 enabledHooks 的后果: **静默失效** —— 无编译错误、无运行时报错、钩子体永不执行。
//   这正是 `MIGRATION_PROGRESS.md` §5.1.1 与 `apps/verify_module.py` 第 [4] 项抓的那一类。
//
//   线程: `OnLoadCustomDatabaseTable` / `OnAfterConfigLoad` / `OnUpdate` / `OnStart` / `OnStop`
//   跑在**世界线程**; `OnPlayerLogin` / `OnPlayerLogout` / gossip 分发跑在**世界会话线程**;
//   `OnPlayerUpdateArea` / `OnPlayerDuelStart` / `OnPlayerDuelEnd` 跑在**地图更新线程**
//   (MapUpdater 并行)。⇒ 业务层统一用 `m_mutex` 保护全部可变状态
//   (见 CharPvpTop.h "★ 线程安全"), 本层不做额外同步。
// ==================================================================================================

#include "CharPvpTop.h"

#include "Creature.h"
#include "Player.h"
#include "ScriptMgr.h"

namespace
{

// --------------------------------------------------------------------------------------------------
// 装载 / 心跳(旧 `DataLoader.cpp:272` + `World.cpp:3314` + `World.cpp:2207`)
// --------------------------------------------------------------------------------------------------
class ZhPvpCharPvpTop_WorldScript : public WorldScript
{
public:
    ZhPvpCharPvpTop_WorldScript() : WorldScript("ZhPvpCharPvpTop_WorldScript", {
        WORLDHOOK_ON_LOAD_CUSTOM_DATABASE_TABLE,
        WORLDHOOK_ON_AFTER_CONFIG_LOAD,
        WORLDHOOK_ON_UPDATE
    }) { }

    // 旧 `DataLoader.cpp:272`(世界库配置) + `World.cpp:3311-3320`(角色库排行榜全表) —— 合成一口。
    void OnLoadCustomDatabaseTable() override
    {
        sCharPvpTop->Load();
    }

    // 旧 `DataLoader.cpp:281 DataLoaderWorldScript::OnAfterConfigLoad(bool)`。
    // (⚠️ `if (reload)` 守卫的理由见文件头注 ① —— 旧核心没有这个守卫, 那是旧核心的重复读。)
    void OnAfterConfigLoad(bool reload) override
    {
        if (reload)
            sCharPvpTop->Load();
    }

    // 旧 `World.cpp:2207`(在 `World::Update` 的 1 秒节拍里调 `sCharPvpTop->PVPupdate()`)。
    // `diff` 的 1s 累加在业务层内部完成(`m_updateAccumulator`), 与旧核心的 `m_timers` 等价。
    void OnUpdate(uint32 diff) override
    {
        sCharPvpTop->Update(diff);
    }
};

// --------------------------------------------------------------------------------------------------
// 玩家生命周期 / 区域切换 / 决斗
// (旧 `Player.cpp:18758` + `Player.cpp:8194` + `Player.cpp:21685` + `Player.cpp:8589`)
// --------------------------------------------------------------------------------------------------
class ZhPvpCharPvpTop_PlayerScript : public PlayerScript
{
public:
    ZhPvpCharPvpTop_PlayerScript() : PlayerScript("ZhPvpCharPvpTop_PlayerScript", {
        PLAYERHOOK_ON_LOGIN,
        PLAYERHOOK_ON_LOGOUT,
        PLAYERHOOK_ON_UPDATE_AREA,
        PLAYERHOOK_ON_DUEL_START,
        PLAYERHOOK_ON_DUEL_END
    }) { }

    // 旧 `Player.cpp:18758-18780`(在 `Player::LoadFromDB` 内读 `_xlchar` 5 列)。
    // ★ 本序位是 `_xlchar` 的唯一读写方 ⇒ 这里同时把 `inguildtime` / `lqguildtime` 推给序位 62。
    // ⚠️ 与旧核心的时机差见文件头注 ②。
    void OnPlayerLogin(Player* player) override
    {
        sCharPvpTop->OnLogin(player);
    }

    // 旧核心**没有**对应的清理(状态挂在 `Player` 对象上, 随对象析构)⇒ 模块自管容器必须自己回收。
    void OnPlayerLogout(Player* player) override
    {
        sCharPvpTop->OnLogout(player);
    }

    // 旧 `Player.cpp:8191-8197`(在 `Player::UpdateArea` 最前面: 离开比武场 ⇒ 判负)。
    // ⚠️ 钩子参数顺序是 `(oldArea, newArea)`; 旧核心判的是**旧**区 ⇒ 见文件头注 ③。
    void OnPlayerUpdateArea(Player* player, uint32 oldArea, uint32 newArea) override
    {
        sCharPvpTop->OnAreaChange(player, newArea, oldArea);
    }

    // 旧 `Player.cpp:21685-21696`(在 `Player::UpdateDuelFlag` 内, 紧跟核心那次
    // `sScriptMgr->OnPlayerDuelStart(this, duel->opponent)`)。落点与旧核心**完全相同**。
    void OnPlayerDuelStart(Player* player1, Player* player2) override
    {
        sCharPvpTop->OnDuelStart(player1, player2);
    }

    // 旧 `Player.cpp:8589-8616`(在 `Player::DuelComplete` 内)。落点差见文件头注 ④。
    void OnPlayerDuelEnd(Player* winner, Player* loser, DuelCompleteType type) override
    {
        sCharPvpTop->OnDuelEnd(winner, loser, type);
    }
};

// --------------------------------------------------------------------------------------------------
// 活动的开始 / 结束(旧 `GameEventMgr.cpp:138` / `:200` 的两处直调)
// --------------------------------------------------------------------------------------------------
class ZhPvpCharPvpTop_GameEventScript : public GameEventScript
{
public:
    // ⚠️ GameEventScript **需要**列 enabledHooks(见文件头"钩子枚举"段)。
    ZhPvpCharPvpTop_GameEventScript() : GameEventScript("ZhPvpCharPvpTop_GameEventScript", {
        GAMEEVENTHOOK_ON_START,
        GAMEEVENTHOOK_ON_STOP
    }) { }

    void OnStart(uint16 eventId) override
    {
        sCharPvpTop->StartEvent(eventId);
    }

    void OnStop(uint16 eventId) override
    {
        sCharPvpTop->StopEvent(eventId);
    }
};

// --------------------------------------------------------------------------------------------------
// 接引 NPC(旧 `ScriptLoader.cpp:918 new custom_top_group()`, CreatureScript 脚本名 `npc_top`)
//
// ⚠️ 脚本名 `"npc_top"` 必须与线上 `creature_template.ScriptName` 逐字一致 ——
//    这是"哪一只 NPC 走这套对话"的唯一契约(与 `gvg_npc` / `StageNPC` 同一判据)。
// --------------------------------------------------------------------------------------------------
class ZhPvpCharPvpTopNpc : public CreatureScript
{
public:
    ZhPvpCharPvpTopNpc() : CreatureScript("npc_top") { }

    bool OnGossipHello(Player* player, Creature* creature) override
    {
        return sCharPvpTop->NpcGossipHello(player, creature);
    }

    bool OnGossipSelect(Player* player, Creature* creature, uint32 sender, uint32 action) override
    {
        return sCharPvpTop->NpcGossipSelect(player, creature, sender, action);
    }
};

} // namespace

void AddSC_zh_pvp_charpvptop()
{
    new ZhPvpCharPvpTop_WorldScript();
    new ZhPvpCharPvpTop_PlayerScript();
    new ZhPvpCharPvpTop_GameEventScript();
    new ZhPvpCharPvpTopNpc();
}
