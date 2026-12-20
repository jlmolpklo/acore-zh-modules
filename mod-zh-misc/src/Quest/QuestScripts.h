#ifndef MODZH_MISC_QUESTSCRIPTS_H__
#define MODZH_MISC_QUESTSCRIPTS_H__

// 序位 72 Quest(任务增强) —— **内容层**的两个 creature 脚本。
// 旧核心: `xiaohuaiazcore/src/server/scripts/Custom/Quest/QuestScripts.cpp`(278 行, **GBK**)。
//
// ★ 两个脚本名与线上 `creature_template.ScriptName` **逐字一致**, 不可改:
//     "NPC_Quest"     —— 翡翠四龙(任务 100001)的接/交钩子
//     "npc_remulus"   —— 守护者雷姆洛斯, 净化灰烬使者剧情演出(20 步 EventMap)
//
// ⚠️⚠️ **不要**用 `RegisterCreatureAI(类名)` 注册这两个脚本:
//     `CreatureScript.h:71` `#define RegisterCreatureAI(ai_name) new GenericCreatureScript<ai_name>(#ai_name)`
//     —— 它把**类名字符串化**当脚本名, 而 AI 类名(`NPC_QuestAI`)与线上脚本名(`NPC_Quest`)
//     **差一个后缀** ⇒ `creature_template.ScriptName` 的绑定会**静默失效**(生物拿到默认 AI,
//     钩子一个都不触发, 且编译期无任何提示)。
//     本模块一律用**显式** `CreatureScript("脚本名")` + `GetAI()` 覆写(与
//     `mod-zh-instance/src/GurubashiChest/GurubashiChestHooks.cpp:211` 同款)。
//
// 迁移映射表 / 已修复的旧核心缺陷 / 并发模型 / 逐字保留的可疑点: 见 QuestScripts.cpp 文件头。

#include "EventMap.h"
#include "ScriptedCreature.h"

// ⚠️ 必须有: 新核心把 `CreatureScript` 从 `Creature.h` 搬到了
//    `src/server/game/Scripting/ScriptDefines/CreatureScript.h`, 而 `ScriptedCreature.h`
//    只 include `Creature.h` / `CreatureAI.h` / `EventMap.h` / `InstanceScript.h` / `TaskScheduler.h`
//    —— **不会**把 `CreatureScript` 带进来。少了这一行就是 MSVC C2504("未定义基类")
//    + 一串 C3668("没有重写任何基类方法") + C2614("非法的成员初始化")。
//    旧核心 `CreatureScript` 就定义在 `Creature.h` 里, 所以旧代码不写这行也能编过。
//    与其它已迁模块同款: 凡在**头文件**里继承 `CreatureScript` 就必须自带 `ScriptMgr.h`
//    (`ScriptMgr.h` → `AllScriptsObjects.h` → 各 `ScriptDefines/*.h`)。
#include "ScriptMgr.h"

#include "Define.h"

class Creature;
class Player;
class Quest;

// --------------------------------------------------------------------------------------------------
// 旧 `NPC_Quest` 的内嵌 AI(旧 :10-19)
//
// 翡翠四龙的"相位复位"逻辑**不在 AI 里**, 而在 `NPC_Quest::OnQuestAccept` / `OnQuestReward`
// (旧 :25-54), 见本文件末尾的 `ZhMiscQuestNpc_CreatureScript`。
//
// ⚠️ 这个 AI 是**空实现**, 但**必须保留** —— 旧核心覆写了 `UpdateAI` 且写空, 等于**关掉了**
//    `ScriptedAI::UpdateAI` 默认的 `UpdateVictim()` + `DoMeleeAttackIfReady()`
//    (`ScriptedCreature.cpp`)。删掉这个类 ⇒ 生物退回核心默认 AI ⇒ 会开始近战还手 = **行为漂移**。
//    (同款判据见 `mod-zh-instance/src/GurubashiChest/GurubashiChestHooks.cpp:128-131`。)
// --------------------------------------------------------------------------------------------------
class NPC_QuestAI : public ScriptedAI
{
public:
    explicit NPC_QuestAI(Creature* creature) : ScriptedAI(creature) { }

    void Reset() override { }
    void UpdateAI(uint32 diff) override { }
};

// --------------------------------------------------------------------------------------------------
// 旧 `npc_remulus::npc_remulusAI`(旧 :110-266) —— 净化灰烬使者剧情演出。
//
// 时间轴(全部硬编码, 总时长约 61 秒, 逐字保留):
//   0.0s 点击"让我们开始" → 下一个 AI tick 排入 EVENT_CALL_Y
//   2.0s 召唤 960016 伊兰尼库斯(+100/+70 处, 然后 MovePoint 走到 +40/+15)
//  18.0s 伊兰尼库斯 Yell + Say; 给雷姆洛斯挂光环 63771
//  23.0s 雷姆洛斯 Say1
//  28.0s 雷姆洛斯 Say2
//  33.0s 伊兰尼库斯 Say2
//  38.0s 雷姆洛斯 Say3
//  43.0s 召唤 2×960019 触发物 → 对 960016 施放 43151
//  61.0s 召唤 960020/960021/960022/960023 天启四骑士
//  66.0s 库尔塔兹公爵 Say
//  71.0s 女伯爵布劳缪克斯 Say
//  76.0s 瑟里耶克爵士 Say
//  81.0s 瑞文戴尔男爵 Say
//  86.0s 伊兰尼库斯 Say3
//  91.0s 瑞文戴尔男爵 Say2
//  96.0s 伊兰尼库斯 Say4
// 101.0s 处决四骑士(仅 960021 额外吃 74768 / 67043 两个法术)
// 103.0s 伊兰尼库斯 Yell + 移出世界
// 108.0s 雷姆洛斯 Yell; 摘掉光环 63771; 全服广播"事件结束"
// --------------------------------------------------------------------------------------------------
class npc_remulusAI : public ScriptedAI
{
public:
    explicit npc_remulusAI(Creature* creature) : ScriptedAI(creature) { }

    void Reset() override { }
    void UpdateAI(uint32 diff) override;

    // 旧核心用**文件级全局** `bool PureSwordStartFlag`(旧 :88)在"gossip 处理器"与"AI 更新"
    // 之间传信。★ 已修复的旧核心缺陷 (a): 那个全局**无锁 + 跨玩家串台** —— 任何一副本/任一玩家
    // 点击都会让**所有** remulus 实例同时开演。这里改为**本 AI 实例的成员**:
    // 一个 AI 实例只属于一个生物(`Creature::DeleteFromWorld` 时随生物销毁), 生命周期天然绑定,
    // 也**不需要加锁**(`UpdateAI` 与 gossip 回调都跑在同一个地图 worker 线程上)。
    void RequestStart() { _startRequested = true; }

    // ★ 已修复的旧核心缺陷 (b): 旧核心唯一的"占用中"判据就是这个瞬时标志位, 它在下一个 AI tick
    // 就被清掉 ⇒ 演出跑起来之后**拦不住重复触发**(再点一次会在 `_events` 里多排一个
    // `EVENT_CALL_Y`, 于是第二只伊兰尼库斯 + 第二组四骑士一起刷出来, 台词互相打架)。
    // 这里把"标志位待处理"与"事件队列非空"合起来当占用判据。
    [[nodiscard]] bool IsBusy() const { return _startRequested || !_events.Empty(); }

private:
    bool     _startRequested{false};   // 旧文件级全局 `PureSwordStartFlag`
    EventMap _events;                  // 旧私有成员 `EventMap _events`(旧 :265)
};

// --------------------------------------------------------------------------------------------------
// 旧 `NPC_Quest : CreatureScript`(旧 :6-55) —— 脚本名 "NPC_Quest"
// --------------------------------------------------------------------------------------------------
class ZhMiscQuestNpc_CreatureScript : public CreatureScript
{
public:
    ZhMiscQuestNpc_CreatureScript() : CreatureScript("NPC_Quest") { }

    CreatureAI* GetAI(Creature* creature) const override;

    // 旧 `NPC_Quest::OnQuestAccept`(旧 :25-39) —— 翡翠四龙接任务时复位相位。
    bool OnQuestAccept(Player* player, Creature* creature, Quest const* quest) override;

    // 旧 `NPC_Quest::OnQuestReward`(旧 :41-54) —— 与 OnQuestAccept **同一份 switch**。
    bool OnQuestReward(Player* player, Creature* creature, Quest const* quest, uint32 opt) override;
};

// --------------------------------------------------------------------------------------------------
// 旧 `npc_remulus : CreatureScript`(旧 :90-271) —— 脚本名 "npc_remulus"
// --------------------------------------------------------------------------------------------------
class ZhMiscQuestRemulus_CreatureScript : public CreatureScript
{
public:
    ZhMiscQuestRemulus_CreatureScript() : CreatureScript("npc_remulus") { }

    CreatureAI* GetAI(Creature* creature) const override;

    // 旧 `npc_remulus::OnGossipHello`(旧 :96-102)
    bool OnGossipHello(Player* player, Creature* creature) override;

    // 旧 `npc_remulus::OnGossipSelect`(旧 :103-109)
    bool OnGossipSelect(Player* player, Creature* creature, uint32 sender, uint32 action) override;
};

#endif // MODZH_MISC_QUESTSCRIPTS_H__
