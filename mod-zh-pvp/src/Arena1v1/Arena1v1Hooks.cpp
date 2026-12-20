// ==================================================================================================
// mod-zh-pvp / B7 · 序位 65 1v1arena(1V1 竞技场) —— 核心钩子接入
//
// 旧 `npc_arena1v1.cpp` 在一个文件里 `new` 了三个互不相干的脚本类:
//   ① `configloader_1v1arena` (WorldScript)      —— 读 Arena.1v1.ForbiddenTalentsIDs
//   ② `npc_1v1arena`          (CreatureScript)   —— gossip 菜单 + 入队/建队/删队/统计
//   ③ `eventstop`             (GameEventScript)  —— 活动结束时结算竞技场点数
// 本文件把它们重新拆成 4 个**(职责单一)**的脚本类, 每个类都只做"把事件转发给业务层"这一件事:
//
//   | 脚本类                        | 基类               | 覆盖旧核心的哪一段                     |
//   |-------------------------------|--------------------|----------------------------------------|
//   | `ZhPvpArena1v1_WorldScript`   | WorldScript        | `configloader_1v1arena` (+ 类型注册)   |
//   | `ZhPvpArena1v1_CreatureScript`| CreatureScript     | `npc_1v1arena` 的三个 gossip 入口       |
//   | `ZhPvpArena1v1_GameEvent`     | GameEventScript    | `eventstop::OnStop`                     |
//   | `ZhPvpArena1v1_ArenaTeam`     | ArenaTeamScript    | `ArenaTeam.cpp:627` + `BattlegroundMgr` |
//                                                          (`818/819` `851/852` 两处 switch)  |
//
// ★ enabledHooks 红线: 下面每个类都**显式列出**了它需要的钩子枚举 —— 显式列出却漏写 = 那个钩子
//   静默失效(无编译错误、无运行时报错、行为全无)。这是全项目级的事故点, 详见
//   MIGRATION_PROGRESS.md §5.1.1 与 apps/verify_module.py 第 [4] 项。
// ==================================================================================================

#include "Arena1v1.h"

#include <string>

#include "ArenaTeam.h"          // ArenaTeam
#include "Battleground.h"       // BattlegroundTypeId / BattlegroundQueueTypeId
#include "Creature.h"
#include "GameEventMgr.h"
#include "Log.h"
#include "Player.h"
#include "ScriptMgr.h"

// --------------------------------------------------------------------------------------------------
// ① 配置装载 + 类型注册
// --------------------------------------------------------------------------------------------------
// ⚠️ 为什么要在这里多做一步 `RegisterArenaTypesOnce()`: 新核心不认识 1v1, 而本模块又不许改核心。
//    注册动作必须**早于任何玩家交互** ⇒ 挂在启动阶段的 `OnAfterConfigLoad` 上最合适
//    (`World.cpp` 在装载自定义数据库表之前就会跑到这里)。
class ZhPvpArena1v1_WorldScript : public WorldScript
{
public:
    ZhPvpArena1v1_WorldScript() : WorldScript("ZhPvpArena1v1_WorldScript",
    {
        WORLDHOOK_ON_AFTER_CONFIG_LOAD
    }) { }

    void OnAfterConfigLoad(bool reload) override
    {
        // 顺序很重要: 先补表(核心类型系统), 再读配置(业务开关)。
        sArena1v1->RegisterArenaTypesOnce();
        sArena1v1->LoadConfig(reload);
    }
};

// --------------------------------------------------------------------------------------------------
// ② gossip NPC(`ScriptName = npc_1v1arena`, 由运营在世界库 `creature_template.ScriptName` 配)
// --------------------------------------------------------------------------------------------------
// ⚠️ `CreatureScript` 是**没有 enabledHooks 名单**的那类脚本(三个 gossip 入口都是普通虚函数,
//    override 了就生效)⇒ 这一个不会踩"漏列钩子"的坑; 但下面 ①③④ 三类都带名单, 见本文件头。
// ⚠️ 新核心里 `npctext 68` 与这里无关 —— 菜单正文由 `SendGossipMenuFor` 的 npcTextId 决定。
class ZhPvpArena1v1_CreatureScript : public CreatureScript
{
public:
    ZhPvpArena1v1_CreatureScript() : CreatureScript("npc_1v1arena") { }

    bool OnGossipHello(Player* player, Creature* creature) override
    {
        sArena1v1->OnGossipHello(player, creature);
        return true;
    }

    bool OnGossipSelect(Player* player, Creature* creature, uint32 /*sender*/, uint32 action) override
    {
        sArena1v1->OnGossipSelect(player, creature, action);
        return true;
    }

    bool OnGossipSelectCode(Player* player, Creature* creature, uint32 /*sender*/, uint32 action,
        char const* code) override
    {
        // `code` 是客户端"兑换验证码"输入框里的内容, 协议上不保证非空 ⇒ 空指针转空串。
        sArena1v1->OnGossipSelectCode(player, creature, action, code ? std::string(code) : std::string());
        return true;
    }
};

// --------------------------------------------------------------------------------------------------
// ③ 活动结束 ⇒ 结算竞技场点数
// --------------------------------------------------------------------------------------------------
// ⚠️ 旧 `eventstop` 所在的那些老模块没有钩子名单的说法, 本模块按现有红线必须显式列出 —— `GAMEEVENTHOOK_ON_STOP` 漏写就是"活动结束了却不结算"。
class ZhPvpArena1v1_GameEventScript : public GameEventScript
{
public:
    ZhPvpArena1v1_GameEventScript() : GameEventScript("ZhPvpArena1v1_GameEventScript",
    {
        GAMEEVENTHOOK_ON_STOP
    }) { }

    void OnStop(uint16 eventId) override
    {
        sArena1v1->OnGameEventStop(eventId);
    }
};

// --------------------------------------------------------------------------------------------------
// ④ ArenaTeam 钩子: 点数结算倍率 + 两处 type ⇄ queue 映射
// --------------------------------------------------------------------------------------------------
// 这四条钩子替代的是旧核心直接写死在 `ArenaTeam.cpp` / `BattlegroundMgr.cpp` 里的分支。
// ⚠️ `ARENATEAMHOOK_ON_SET_ARENA_MAX_PLAYERS_PER_TEAM` **不注册**: 那条要的效果(每队 1 人)已经由
//    `ArenaTeam::ArenaReqPlayersForType[1] = 2` 自然得出(核心算 `2 / 2 = 1`), 重复注册只会让
//    同一件事有两个落点 —— 将来改一处漏一处。
class ZhPvpArena1v1_ArenaTeamScript : public ArenaTeamScript
{
public:
    ZhPvpArena1v1_ArenaTeamScript() : ArenaTeamScript("ZhPvpArena1v1_ArenaTeamScript",
    {
        ARENATEAMHOOK_ON_GET_ARENA_POINTS,
        ARENATEAMHOOK_ON_TYPEID_TO_QUEUEID,
        ARENATEAMHOOK_ON_QUEUEID_TO_ARENA_TYPE
    }) { }

    void OnGetArenaPoints(ArenaTeam* team, float& points) override
    {
        sArena1v1->OnGetArenaPoints(team, points);
    }

    void OnTypeIDToQueueID(BattlegroundTypeId /*bgTypeId*/, uint8 arenaType, uint32& queueTypeID) override
    {
        sArena1v1->OnTypeIDToQueueID(arenaType, queueTypeID);
    }

    void OnQueueIdToArenaType(BattlegroundQueueTypeId bgQueueTypeId, uint8& arenaType) override
    {
        sArena1v1->OnQueueIdToArenaType(bgQueueTypeId, arenaType);
    }
};

void AddSC_zh_pvp_arena1v1()
{
    new ZhPvpArena1v1_WorldScript();
    new ZhPvpArena1v1_CreatureScript();
    new ZhPvpArena1v1_GameEventScript();
    new ZhPvpArena1v1_ArenaTeamScript();
}
