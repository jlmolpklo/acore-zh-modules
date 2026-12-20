// ==================================================================================================
// mod-zh-pvp / B7 · 序位 62 GvgSys(公会战) —— 核心钩子接入
//
// 旧调用点 -> 新钩子 对照表
// --------------------------------------------------------------------------------------------------
//   旧核心位置                                          | 新核心落点                        | 级别
//   ----------------------------------------------------|-----------------------------------|------
//   `DataLoader.cpp:273 sGvgSys->LoadgvgSys()`           | WorldScript::                     | (A)
//                                                        |   OnLoadCustomDatabaseTable       |
//   `DataLoader.cpp:281/283 OnAfterConfigLoad(bool)`     | WorldScript::OnAfterConfigLoad    | (A)★
//     -> `sDataLoader->LoadAll()` -> `LoadgvgSys()`      |   (只走 reload 分支, 见注 ①)       |
//   `World.cpp:2208 sGvgSys->UpdateGvGevent()`(1s 节拍)  | WorldScript::OnUpdate             | (A)
//                                                        |   + 本模块 1s 累加器              |
//   `GameEventMgr.cpp:150 sGvgSys->StartEventSys(id)`    | GameEventScript::OnStart          | (A)
//   `GameEventMgr.cpp:208 sGvgSys->StopEventSys(id)`     | GameEventScript::OnStop           | (A)
//   `Player.cpp:2400-2419`(在 `Player::Update` 内)       | PlayerScript::OnPlayerUpdate      | (A)
//   `Player.cpp:8281-8308`(在 `Player::UpdateArea` 内)   | PlayerScript::OnPlayerUpdateArea  | (A)②
//   `Unit.cpp:866-872`(在 `Unit::DealDamage` 内)         | UnitScript::OnDamage              | (A)③
//   `Player.cpp:18758` 读 `_xlchar` 的 2 列              | PlayerScript::OnPlayerLogin       | (A)
//   `ScriptLoader.cpp:920 AddSC_GvgSys()` ->             | `AddSC_zh_pvp_gvgsys()` ->        | (A)
//     `new GCnpcsay()`(CreatureScript `gvg_npc`)         |   `new ZhPvpGvgNpc()`             |
//
//   核心类扩展 -> 模块自管(零核心改动):
//     旧核心把 4 个成员函数 + 6 个字段直接加在 `Player` 上 —— 全部搬到 `GvgSys` 的普通函数 /
//     `m_players`(按 ObjectGuid, 登出清理)。对照表见 GvgSys.h 文件头。
//
//   (A) = 语义等价, 仅落点从"核心硬编码直调"改为"钩子"。
//
// --------------------------------------------------------------------------------------------------
// ★ 注 ①: 为什么不逐字复刻"启动时 Load 两遍"
// --------------------------------------------------------------------------------------------------
//   旧 `DataLoaderWorldScript::OnAfterConfigLoad(bool)` 忽略形参、无条件调 `LoadAll()`,
//   于是启动时 `OnAfterConfigLoad` 与 `OnLoadCustomDatabaseTable` 各读一遍同一份配置(幂等, 纯浪费)。
//   本模块沿用序位 40 Rank / 60 PlayerLoot / 61 Faction 的写法: `if (reload)` 守卫 ——
//   启动时 `OnAfterConfigLoad(false)`(`World.cpp:297`)**早于** `OnLoadCustomDatabaseTable`(`:376`),
//   不加守卫会把表白读一趟; 手工 `.reload config` 时 `reload == true`, 与旧核心行为一致。
//
// --------------------------------------------------------------------------------------------------
// ★ 注 ②: `OnPlayerUpdateArea` 的**参数顺序**(极易踩)
// --------------------------------------------------------------------------------------------------
//   新核心 `PlayerUpdates.cpp:1221` 的调用是
//       `sScriptMgr->OnPlayerUpdateArea(this, m_areaUpdateId, newArea)`
//   即钩子签名的 `(player, oldArea, newArea)` —— **旧区在前、新区在后**;
//   而旧核心 `Player::UpdateArea(uint32 newArea)` 函数体里用的是 `newArea` 与成员 `lastareaid`。
//   本钩子把二者对齐成业务层的 `OnPlayerAreaChange(player, newArea, oldArea)`(新区在前,
//   与业务层函数名读起来一致), 因此这里传入顺序是 `(player, newArea, oldArea)`。
//   ⚠️ 写反会把"进入战场"判成"离开战场", 且不会崩、不会报错 —— 只表现为"进了战场没变身"。
//
// --------------------------------------------------------------------------------------------------
// ★ 注 ③: `OnDamage` 钩子位置与旧核心不同(必补两条守卫)
// --------------------------------------------------------------------------------------------------
//   旧核心的伤害累计在 `Unit::DealDamage` **中段**(决斗钳位与 `if (!damage) return 0;` 之后);
//   新核心唯一的钩子 `UNITHOOK_ON_DAMAGE` 在 `DealDamage` **最顶部**(`Unit.cpp:998`, 紧跟
//   `sScriptMgr->DealDamage`)。因此业务层 `AddDamage` 自己补了 `attacker != victim` 与
//   `damage == 0` 两条守卫; 剩下"决斗钳位后 vs 钳位前"的窄差分登记为 [已知差异]。
//   详见 GvgSys.cpp:`AddDamage()` 内注与 features.txt 序位 62 节。
//
// --------------------------------------------------------------------------------------------------
// ★ 钩子枚举(enabledHooks)与线程
// --------------------------------------------------------------------------------------------------
//   * WorldScript     : {ON_LOAD_CUSTOM_DATABASE_TABLE, ON_AFTER_CONFIG_LOAD, ON_UPDATE} —— 列全;
//   * PlayerScript    : {ON_LOGIN, ON_LOGOUT, ON_UPDATE, ON_UPDATE_AREA} —— 列全;
//   * UnitScript      : {ON_DAMAGE} —— ⚠️ 该基类第 2 参是 `addToScripts`、第 3 参才是 enabledHooks,
//                       必须显式 `true, { ... }`(见 UnitScript.h:57);
//   * GameEventScript : {ON_START, ON_STOP} —— ⚠️ 该基类**需要**列 enabledHooks(见钩子红线);
//   * CreatureScript  : 只吃脚本名 `"gvg_npc"`, 无 enabledHooks。
//
//   漏列 enabledHooks 的后果: **静默失效** —— 无编译错误、无运行时报错、钩子体永不执行。
//   这正是 MIGRATION_PROGRESS.md §5.1.1 与 apps/verify_module.py 第 [4] 项抓的那一类。
//
//   线程: `OnLoadCustomDatabaseTable` / `OnAfterConfigLoad` / `OnUpdate` / `OnStart` / `OnStop`
//   跑在**世界线程**; `OnPlayerLogin` / `OnPlayerLogout` / gossip 分发跑在**世界会话线程**;
//   `OnPlayerUpdate` / `OnPlayerUpdateArea` / `OnDamage` 跑在**地图更新线程**(MapUpdater 并行)。
//   ⇒ 业务层统一用 `m_mutex` 保护全部可变状态(见 GvgSys.h "★ 线程安全"), 本层不做额外同步。
// ==================================================================================================

#include "GvgSys.h"

#include "Creature.h"
#include "Player.h"
#include "ScriptMgr.h"

namespace
{

// --------------------------------------------------------------------------------------------------
// 装载 / 心跳(旧 `DataLoader.cpp:273` + `World.cpp:2208`)
// --------------------------------------------------------------------------------------------------
class ZhPvpGvgSys_WorldScript : public WorldScript
{
public:
    ZhPvpGvgSys_WorldScript() : WorldScript("ZhPvpGvgSys_WorldScript", {
        WORLDHOOK_ON_LOAD_CUSTOM_DATABASE_TABLE,
        WORLDHOOK_ON_AFTER_CONFIG_LOAD,
        WORLDHOOK_ON_UPDATE
    }) { }

    // 旧 `DataLoader.cpp:273` —— 在 `LoadAll()` 内调 `sGvgSys->LoadgvgSys()`(世界库 + 角色库)。
    void OnLoadCustomDatabaseTable() override
    {
        sGvgSys->Load();
    }

    // 旧 `DataLoader.cpp:281 DataLoaderWorldScript::OnAfterConfigLoad(bool)`。
    // (⚠️ `if (reload)` 守卫的理由见文件头注 ① —— 旧核心没有这个守卫, 那是旧核心的重复读。)
    void OnAfterConfigLoad(bool reload) override
    {
        if (reload)
            sGvgSys->Load();
    }

    // 旧 `World.cpp:2208`(在 `World::Update` 的 1 秒节拍里调 `sGvgSys->UpdateGvGevent()`)。
    // `diff` 的 1s 累加在业务层内部完成(`m_updateAccumulator`), 与旧核心的 `m_timers` 等价。
    void OnUpdate(uint32 diff) override
    {
        sGvgSys->Update(diff);
    }
};

// --------------------------------------------------------------------------------------------------
// 玩家生命周期 / tick / 区域切换(旧登录读表 + `Player.cpp:2400` + `Player.cpp:8281`)
// --------------------------------------------------------------------------------------------------
class ZhPvpGvgSys_PlayerScript : public PlayerScript
{
public:
    ZhPvpGvgSys_PlayerScript() : PlayerScript("ZhPvpGvgSys_PlayerScript", {
        PLAYERHOOK_ON_LOGIN,
        PLAYERHOOK_ON_LOGOUT,
        PLAYERHOOK_ON_UPDATE,
        PLAYERHOOK_ON_UPDATE_AREA
    }) { }

    // 旧 `Player.cpp:18758`(登录时读 `_xlchar` 的 `inguildtime` / `lqguildtime` 两列)。
    // ⚠️ 这两列在旧核心**恒为 0**(全仓无写入方, 见 GvgSys.h "★ 已知死路径 1");
    //    本实现照读而不写死 0, 且其归属表 `_xlchar` 属**序位 63 CharPvpTop** —— 待合并。
    void OnPlayerLogin(Player* player) override
    {
        sGvgSys->OnLogin(player);
    }

    // 旧核心**没有**对应的 Player 字段清理(状态挂在 `Player` 对象上随对象析构)。
    // 新架构状态在模块容器里 ⇒ 必须显式登出清理(见 GvgSys.cpp:`OnLogout`)。
    void OnPlayerLogout(Player* player) override
    {
        sGvgSys->OnLogout(player);
    }

    // 旧 `Player.cpp:2400-2419`(在 `Player::Update` 内: `if (GCevent) { IsInDistGCNPC(); IsInDistTELENPC(); }`)。
    // 新钩子 `PlayerUpdates.cpp:310` 传 `(this, p_time)`; `p_time` 本模块用不到(旧核心也不用)。
    void OnPlayerUpdate(Player* player, uint32 /*p_time*/) override
    {
        sGvgSys->OnPlayerTick(player);
    }

    // 旧 `Player.cpp:8281-8308`(在 `Player::UpdateArea(newArea)` 内, 用 `newArea` 与成员 `lastareaid`)。
    // ⚠️ 钩子参数顺序是 `(oldArea, newArea)` —— 见文件头注 ②, 这里显式倒成 `(newArea, oldArea)`。
    void OnPlayerUpdateArea(Player* player, uint32 oldArea, uint32 newArea) override
    {
        sGvgSys->OnPlayerAreaChange(player, newArea, oldArea);
    }
};

// --------------------------------------------------------------------------------------------------
// 伤害累计(旧 `Unit.cpp:866-872`, 在 `Unit::DealDamage` 中段)
// --------------------------------------------------------------------------------------------------
class ZhPvpGvgSys_UnitScript : public UnitScript
{
public:
    // ⚠️ UnitScript 第 2 参是 `addToScripts`, 第 3 参才是 enabledHooks(见 UnitScript.h:57)。
    ZhPvpGvgSys_UnitScript() : UnitScript("ZhPvpGvgSys_UnitScript", true, {
        UNITHOOK_ON_DAMAGE
    }) { }

    // 新钩子在 `DealDamage` 最顶部(`Unit.cpp:998`)⇒ 与旧核心的中段调用点有位置差,
    // 业务层已补 `attacker != victim` 与 `damage == 0` 两条守卫(见文件头注 ③)。
    void OnDamage(Unit* attacker, Unit* victim, uint32& damage) override
    {
        sGvgSys->AddDamage(attacker, victim, damage);
    }
};

// --------------------------------------------------------------------------------------------------
// 活动的开始 / 结束(旧 `GameEventMgr.cpp:150` / `:208` 的两处直调)
// --------------------------------------------------------------------------------------------------
class ZhPvpGvgSys_GameEventScript : public GameEventScript
{
public:
    // ⚠️ GameEventScript **需要**列 enabledHooks(见文件头"钩子枚举"段)。
    ZhPvpGvgSys_GameEventScript() : GameEventScript("ZhPvpGvgSys_GameEventScript", {
        GAMEEVENTHOOK_ON_START,
        GAMEEVENTHOOK_ON_STOP
    }) { }

    // 旧 `GameEventMgr.cpp:150 sGvgSys->StartEventSys(eventId)`。
    void OnStart(uint16 eventId) override
    {
        sGvgSys->StartEvent(eventId);
    }

    // 旧 `GameEventMgr.cpp:208 sGvgSys->StopEventSys(eventId)`。
    void OnStop(uint16 eventId) override
    {
        sGvgSys->StopEvent(eventId);
    }
};

// --------------------------------------------------------------------------------------------------
// 接引 NPC(旧 `ScriptLoader.cpp:920 new GCnpcsay()`, CreatureScript 脚本名 `gvg_npc`)
//
// ⚠️ 脚本名 `"gvg_npc"` 必须与线上 `creature_template.ScriptName` 逐字一致 ——
//    这是"哪一只 NPC 走这套对话"的唯一契约(与 zh-instance 的 "StageNPC" 同一判据)。
// --------------------------------------------------------------------------------------------------
class ZhPvpGvgNpc : public CreatureScript
{
public:
    ZhPvpGvgNpc() : CreatureScript("gvg_npc") { }

    // 旧 `GCnpcsay::OnGossipHello`。
    bool OnGossipHello(Player* player, Creature* creature) override
    {
        return sGvgSys->NpcGossipHello(player, creature);
    }

    // 旧 `GCnpcsay::OnGossipSelect`(⚠️ sender / action 的分派把戏见 GvgSys.h 的 gossip 常量段)。
    bool OnGossipSelect(Player* player, Creature* creature, uint32 sender, uint32 action) override
    {
        return sGvgSys->NpcGossipSelect(player, creature, sender, action);
    }
};

} // namespace

void AddSC_zh_pvp_gvgsys()
{
    new ZhPvpGvgSys_WorldScript();
    new ZhPvpGvgSys_PlayerScript();
    new ZhPvpGvgSys_UnitScript();
    new ZhPvpGvgSys_GameEventScript();
    new ZhPvpGvgNpc();
}
