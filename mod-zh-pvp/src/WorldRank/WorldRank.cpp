// ==================================================================================================
// mod-zh-pvp / B7 · 序位 66 `Other(拆分)` —— pvp 部分之 WorldRank(`WorldRank_NPC`)
//
// 玩法一句话: **没有玩法** —— 旧核心这个文件是**没写完的半成品**, 只留下一个"挂上去但什么都不做"
//   的生物 AI。本序位**逐字复刻这个空实现**, 不替作者把它补完(补完是运营/策划决策, 不是迁移)。
//
// --------------------------------------------------------------------------------------------------
// ★ 旧核心形态(逐项考古结论)
// --------------------------------------------------------------------------------------------------
//   源文件: `xiaohuaiazcore/src/server/scripts/Custom/Other/WorldRank.cpp`(40 行, 活行 33)。
//   启用性: **在跑**(三层全活) ——
//     * 编译: `Custom/CMakeLists.txt` 的 `file(GLOB_RECURSE Custom/*.cpp)` 自动收;
//     * 注册: 旧 `ScriptLoader.cpp:111` `void AddSC_WorldRank_NPC();` + `:850` `AddSC_WorldRank_NPC();`;
//     * 触发: `CreatureScript("WorldRank_NPC")` ⇒ 只要世界库某只生物的
//             `creature_template.ScriptName = 'WorldRank_NPC'` 就会拿到这个 AI。
//
//   ⚠️ 但它的"逻辑"是空的: AI 每累计 >1000ms 调一次 `SetPlayerGossipFlag()`, 而那个函数体
//      **一行都没有**(旧核心源码里只有一个空行)。⇒ 属"函数可达、函数体空转"
//      (与 B5 47b-3 ArenaDuel 的 `EndGamble()` 同类形态: 判"在不在跑"要看**数据 + 控制流**两头)。
//
// --------------------------------------------------------------------------------------------------
// ★ 为什么"空实现"也值得单独落地 —— 这不是可有可无的死代码
// --------------------------------------------------------------------------------------------------
//   **注册与否会改变这只 NPC 的战斗行为**:
//     * 注册了(旧核心 + 本序位): 它的 AI 是 `ScriptedAI`, 且 `UpdateAI` **覆盖后没有调基类**
//       ⇒ 生物**不做普攻**、也不跑 `ScriptedAI::UpdateAI` 里那套"有目标就砍一刀"的默认逻辑
//       (`ScriptedCreature.cpp:236-244`);
//     * 不注册: 核心退回按 `creature_template.AIModuleType` 造默认 `CreatureAI` ⇒ 行为完全不同。
//   ⇒ 若把它当"死代码"删掉, 线上配了 `ScriptName = 'WorldRank_NPC'` 的生物会**静默**换一套 AI。
//     这正是"死代码一律原样保留"的判据(见 MIGRATION_PROGRESS.md §7 的迁移原则)。
//
// --------------------------------------------------------------------------------------------------
// ★ 旧核心侵入面 vs 新核心落点(逐条)
// --------------------------------------------------------------------------------------------------
//   | 旧核心写法                                   | 新核心落点                        | 级别 |
//   |----------------------------------------------|-----------------------------------|------|
//   | `class WorldRank_NPC : CreatureScript`        | 同名 `CreatureScript`             | (A) |
//   | `CreatureAI* GetAI(Creature*) const override` | 同签名(`CreatureScript.h:59`)     | (A) |
//   | `struct ...AI : ScriptedAI`                   | `ScriptedAI`(`ScriptedCreature.h:190`) | (A) |
//   | `#include "../PrecompiledHeaders/ScriptPCH.h"` | 按需 include(新架构无 PCH 聚合头) | (A) |
//   | `ScriptLoader.cpp:111/850` `AddSC_WorldRank_NPC` | `AddSC_zh_pvp_worldrank`       | (A) |
//
//   ⇒ **零核心侵入**, 也**零运行期依赖**(不读表、不读配置、不发包、不注册任何注册表键)。
//
// --------------------------------------------------------------------------------------------------
// ★ 等价简化(不是缺陷, 不计入修复数)
// --------------------------------------------------------------------------------------------------
//   (a) 旧 AI 里有一个 `SummonList Summons;` 成员(还专门在构造函数里 `SummonList Summons(me)`
//       初始化), 但**全文件从未读写过它** ⇒ 不迁移。删掉它不影响任何可观测行为,
//       还省掉了 `ScriptedCreature.h` 之外对 `SummonList` 的依赖。
//   (b) 旧核心的 `uint32 Timer = 0;` 是裸成员声明; 这里改成 `_timer{0}` 的 NSDMI 写法
//       —— 语义相同(旧核心的初值本来就是 0), 但"字段永远有初值"这条纪律落在声明处。
//
// --------------------------------------------------------------------------------------------------
// ★ 运行期依赖(上线前确认)
// --------------------------------------------------------------------------------------------------
//   `creature_template.ScriptName = 'WorldRank_NPC'` —— **大小写必须逐字一致**:
//   新核心用 `ObjectMgr::GetScriptId()`(`ObjectMgr.cpp:10633`)对
//   `_scriptNamesStore` 做**二分精确匹配**, 名字不一致 ⇒ 解析到 id 0 ⇒ 该生物没有脚本,
//   而且**不报错、日志干净**(菜单/AI 直接不出现)。
//   ⚠️ 迁移后请运营确认: 线上到底有没有配 `WorldRank_NPC` 的生物?
//      * 有 ⇒ 本文件就是它现在唯一的 AI(空转), 与旧核心一致;
//      * 没有 ⇒ 本文件是纯保险(不影响任何人), 也**不要**因此删掉它 —— 一删就等于
//        "哪天运营配上这个名字, 行为与旧核心不同"。
// ==================================================================================================

#include "Creature.h"
#include "ScriptedCreature.h"   // ScriptedAI
#include "ScriptMgr.h"          // CreatureScript

namespace
{
// 旧 `if (Timer > 1000)` —— 毫秒节拍。值未改。
constexpr uint32 WORLDRANK_FLAG_INTERVAL_MS = 1000;

// --------------------------------------------------------------------------------------------------
// 旧 `WorldRank_NPC::WorldRank_NPCAI` —— 一个"只空转"的 AI
// --------------------------------------------------------------------------------------------------
class WorldRankNpcAI : public ScriptedAI
{
public:
    explicit WorldRankNpcAI(Creature* creature) : ScriptedAI(creature) { }

    // ⚠️ **刻意不调 `ScriptedAI::UpdateAI(diff)`**: 旧核心也没调, 这正是"这只 NPC 不做普攻"的来源。
    //    将来若有人想"顺手补上基类调用", 那是**行为变更**(会给 NPC 加回普攻), 不是清理。
    void UpdateAI(uint32 diff) override
    {
        _timer += diff;
        if (_timer > WORLDRANK_FLAG_INTERVAL_MS)
        {
            _timer = 0;
            SetPlayerGossipFlag();
        }
    }

private:
    // 旧 `WorldRank_NPCAI::SetPlayerGossipFlag()` —— **旧核心就是空的**(作者没写完)。
    // 保留这个名字 + 空函数体, 让"这里原本打算做点什么"在代码里看得见;
    // 补全它属于**运营决策**(要显示什么榜单? 用哪张表?), 不属于迁移职责。
    void SetPlayerGossipFlag() { }

    // 旧 `Timer`(毫秒累加器; 见文件头"等价简化 (b)")。
    uint32 _timer{0};
};
}  // namespace

class ZhPvpWorldRank_CreatureScript : public CreatureScript
{
public:
    // ⚠️ 脚本名 = 旧核心原字符串(含大写与下划线), 不得"规范化" —— 见文件头"运行期依赖"。
    ZhPvpWorldRank_CreatureScript() : CreatureScript("WorldRank_NPC") { }

    CreatureAI* GetAI(Creature* creature) const override
    {
        return new WorldRankNpcAI(creature);
    }
};

void AddSC_zh_pvp_worldrank()
{
    new ZhPvpWorldRank_CreatureScript();
}
