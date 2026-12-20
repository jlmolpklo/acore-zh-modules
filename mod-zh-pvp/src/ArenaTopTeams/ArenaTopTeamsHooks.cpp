// ==================================================================================================
// mod-zh-pvp / B7 · 序位 66 `Other(拆分)` —— pvp 部分之 ArenaTopTeams(竞技场天梯榜) 脚本接入
//
// 旧核心只有一个类(`JJC.cpp` 的 `arena_top_teams : CreatureScript`), 它同时干"菜单渲染 +
// 查库 + 文案拼装"三件事。本序位把它拆成两层:
//
//   | 层                 | 文件                    | 职责                                   |
//   |--------------------|-------------------------|----------------------------------------|
//   | 脚本层(本文件)     | `ArenaTopTeamsHooks.cpp`| 只把两个 gossip 虚函数转发给业务层     |
//   | 业务层             | `ArenaTopTeams.cpp`     | 查库 / 渲染 / 映射表                   |
//
// --------------------------------------------------------------------------------------------------
// ★ 脚本名必须逐字等于旧核心的 `arena_top_teams`
// --------------------------------------------------------------------------------------------------
//   新核心把 `creature_template.ScriptName` 的值收进 `ObjectMgr::_scriptNamesStore`
//   (`LoadScriptNames()`, `ObjectMgr.cpp:10571`), 再用**二分精确匹配**解析成脚本 id
//   (`GetScriptId`, `:10633`) ⇒ 脚本名是"运营在库里配的字符串"与"代码里注册的名字"之间的
//   唯一契约。**大小写不同 = 解析到 id 0 = 这只 NPC 没有脚本**, 而且**不报错**(菜单直接不出现)。
//   ⇒ 本文件刻意用裸字面量 `"arena_top_teams"`(与旧核心逐字一致), 不做任何"规范化命名"。
//
//   ⚠️ 与序位 65 `npc_1v1arena` 的区别: 那个脚本名是旧核心自己起的(`npc_` 前缀), 本序位的
//      `arena_top_teams` 没有前缀 —— 两者都以**旧核心的原字符串**为准, 不要"统一风格"。
//
// --------------------------------------------------------------------------------------------------
// ★ 为什么不需要 enabledHooks 名单(铁律 10 的适用边界)
// --------------------------------------------------------------------------------------------------
//   `CreatureScript` 属于**没有钩子枚举名单**的那类基类(与 `ItemScript` / `AllCreatureScript` /
//   `GameObjectScript` / `CommandScript` 同类): 它的构造第二参数不是钩子集合, `OnGossipHello` /
//   `OnGossipSelect` 是普通虚函数, override 了就生效。
//   ⇒ 本文件**不会**踩"漏列钩子 ⇒ 静默失效"的坑, 也不需要跑第 [4] 项检查(脚本会把它统计出来)。
// ==================================================================================================

#include "ArenaTopTeams.h"

#include "Creature.h"
#include "Player.h"
#include "ScriptMgr.h"

class ZhPvpArenaTopTeams_CreatureScript : public CreatureScript
{
public:
    ZhPvpArenaTopTeams_CreatureScript() : CreatureScript("arena_top_teams") { }

    bool OnGossipHello(Player* player, Creature* creature) override
    {
        // 核心 `ScriptMgr::OnGossipHello` 已经 `ASSERT` 过两个实参, 且在派发前清过菜单
        // (见 ArenaTopTeams.h 的入口注) ⇒ 这里不判空、不清菜单。
        sArenaTopTeams->OnGossipHello(player, creature);
        return true;
    }

    bool OnGossipSelect(Player* player, Creature* creature, uint32 /*sender*/, uint32 action) override
    {
        // 旧核心的 `OnGossipSelect` 也是"完全忽略 `uiSender`"(菜单项全部用 `GOSSIP_SENDER_MAIN`
        // 发出) ⇒ 这里同样不透传 sender, 由业务层自己清菜单。
        sArenaTopTeams->OnGossipSelect(player, creature, action);
        return true;
    }
};

void AddSC_zh_pvp_arenatopteams()
{
    new ZhPvpArenaTopTeams_CreatureScript();
}
