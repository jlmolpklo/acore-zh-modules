// ==================================================================================================
// mod-zh-misc / B8 · 序位 72 Quest(任务增强) —— 内容层
//
// 旧核心位置: xiaohuaiazcore/src/server/scripts/Custom/Quest/QuestScripts.cpp
//              (278 行, **GBK + CRLF**, `AddSC_Quest_Scripts()` 真注册两个脚本)
// 新落点:     本文件 = 两个 AI + 两个 CreatureScript 包装; QuestHooks.cpp = 装载/重载 + MainFunc
//             + 交任务随机奖励(PlayerScript); QuestMod.cpp = 表驱动的三个子功能。
//
// ==================================================================================================
// (1) 旧核心侵入面 -> 新落点对照
// ==================================================================================================
//
//   本文件**不碰核心**, 也没有任何跨域接缝 —— 两个脚本都是纯 `CreatureScript` + `CreatureAI`,
//   核心自己在 `ScriptMgr` 里按 `creature_template.ScriptName` 查表实例化。
//   旧核心 `ScriptLoader.cpp:109` 声明 + `:848` 调用 `AddSC_Quest_Scripts()` 是**真注册**
//   (函数体 `new NPC_Quest(); new npc_remulus();`) —— 判据 11 的**第六次正面印证**。
//
//   唯一需要"外部世界"配合的是 `creature_template.ScriptName` 的两条绑定值:
//     "NPC_Quest" / "npc_remulus"。⚠️ 这两条绑定在本仓 SQL 里**零命中**
//     (旧核心 `data/sql` 是上游 AC base 快照, 不带 `creature_template` 数据)
//     ⇒ 证据强度**弱**(同序位 70/71), 属"该问就问"的清单, 已写进 features.txt 的运营待确认项。
//     若线上绑定名不同, 改的应是 `creature_template.ScriptName`(**数据**), 不是这里的脚本名
//     —— 脚本名一旦改动就会与其它模块的注册名撞车/失配。
//
// ==================================================================================================
// (2) 迁移映射(旧 API -> 新 API), 逐条
// ==================================================================================================
//
//   | 旧核心                                                        | 新核心                                        |
//   |---------------------------------------------------------------|-----------------------------------------------|
//   | `player->ADD_GOSSIP_ITEM(icon, text, sender, action)`          | `AddGossipItemFor(player, icon, text, ...)`   |
//   | `player->SEND_GOSSIP_MENU(textId, guid)`                       | `SendGossipMenuFor(player, textId, creature)` |
//   | `player->CLOSE_GOSSIP_MENU()`                                  | `CloseGossipMenuFor(player)`                  |
//   | `player->PlayerTalkClass->ClearMenus()`                        | `ClearGossipMenuFor(player)`                  |
//   | `unit->MonsterSay(t, LANG_UNIVERSAL, NULL)`                    | `unit->Say(t, LANG_UNIVERSAL)`                |
//   | `unit->MonsterYell(t, LANG_UNIVERSAL, NULL)`                   | `unit->Yell(t, LANG_UNIVERSAL)`               |
//   | `unit->setDeathState(JUST_DIED)`                               | `unit->setDeathState(DeathState::JustDied)`   |
//   | `sWorld->SendGlobalText(t, NULL)`                              | `ChatHandler(nullptr).SendWorldText(t)` (见 (5))|
//   | `_events.ScheduleEvent(id, 2000)`  (旧第二参是 uint32 毫秒)     | `_events.ScheduleEvent(id, 2000ms)`           |
//   | `MovePoint(0, x, y, z, false)`  (旧第 5 参是 generatePath)      | 见下方 ★ 陷阱, **不能**照抄 `false`            |
//   | `Creature* k, *n, *s, *r, *y;` 成员跨 tick 持有                 | 全部改局部变量(见缺陷 (e))                     |
//   | 枚举 `JUST_DIED` / 类名 `NPC_Quest`                             | `DeathState::JustDied` / 脚本名不变, 见头文件  |
//
//   ★ **陷阱(会静默改变行为)**: 旧 `MotionMaster::MovePoint` 的第 5 参是 `bool generatePath`
//     (旧 `MotionMaster.h:174`), 而新核心第 5 参换成了 `ForcedMovement forcedMovement`
//     (新 `MotionMaster.h:242`), `generatePath` 被挤到第 8 位。
//     `enum ForcedMovement { FORCED_MOVEMENT_NONE = 0, ... }` 是**非 scoped 枚举**
//     ⇒ 照抄 `MovePoint(0, x, y, z, false)` 会**编译通过**, 但 `false` 被解释成
//     `FORCED_MOVEMENT_NONE`, 而 `generatePath` 落回默认 `true` = **语义漂移**。
//     正确写法: `MovePoint(0, x, y, z, FORCED_MOVEMENT_NONE, 0.0f, 0.0f, /*generatePath=*/false)`。
//
// ==================================================================================================
// (3) 已修复的旧核心缺陷 (a)-(e)
// ==================================================================================================
//   本项目规则: "零核心改动" != "行为等价" ⇒ 旧核心缺陷**直接修**, 留痕三段式写 features.txt。
//
//   (a) 文件级全局 `bool PureSwordStartFlag`(旧 :88) —— **无锁 + 跨玩家/跨副本串台**。
//       任一玩家的点击会让**所有** remulus 实例同时开演。⇒ 改为 `npc_remulusAI` 的成员
//       `_startRequested`(AI 实例与生物同生命周期, 天然隔离, 也不需要锁)。
//
//   (b) 演出**跑起来之后**可被重复触发。旧核心的占用判据只有那个瞬时标志位, 它在下一个 AI tick
//       就被清零 ⇒ 演出进行中再点一次, `_events` 里会多排一个 `EVENT_CALL_Y`, 于是第二只
//       960016 + 第二组四骑士一起刷出来, 台词交错。⇒ 新增 `npc_remulusAI::IsBusy()`
//       (`_startRequested || !_events.Empty()`), 演出中点击给一条提示并拒绝。
//
//   (c) `OnGossipHello` **不清菜单**。核心侧 `NPCHandler.cpp:189`
//       `if (!sScriptMgr->OnGossipHello(...))` —— 脚本返回 `true` 时核心**不会**调
//       `PrepareGossipMenu`(那里才有 `ClearMenus()`), 而旧核心的 `OnGossipHello` 返回 `true`
//       且直接 `ADD_GOSSIP_ITEM` ⇒ 反复开关对话会**累积**"让我们开始"条目。
//       ⇒ 两处 `OnGossipHello` 首行补 `ClearGossipMenuFor(player)`(与 mod-zh-instance 同款)。
//
//   (d) `if (y = me->FindNearestCreature(...))` 把**赋值当条件**(旧 :144/162/197/202/207/212/
//       217/222/227/232/247 共 11 处)。语义正确但极易误读成 `==`, 且赋值给的是**跨 tick 存活
//       的成员**。⇒ 一律改成 `if (Creature* y = me->FindNearestCreature(...))`(C++17 初始化语句)。
//
//   (e) 裸指针成员 `Creature *k, *n, *s, *r, *y;`(旧 :114)**跨 tick 持有**生物指针。
//       AGENTS.md 明令禁止("don't store a raw Player*/Creature*/Unit* past the current tick")。
//       旧代码其实每次用前都重新 `FindNearestCreature` 覆盖一次(成员纯属冗余), 但"冗余 + 危险"
//       两者都在 ⇒ **直接删掉 5 个成员**, 全部改局部变量。
//
// ==================================================================================================
// (4) 逐字保留的可疑点(**不修**, 见 features.txt 序位 72 节 (4))
// ==================================================================================================
//   - `EVENT_CLEAN_SWORD` 两次 `SummonCreature(960019, ...)` 的坐标**完全相同**(旧 :172-173)
//     —— 看不出是笔误还是有意叠放, 逐字保留(本文件用 `for (uint32 i = 0; i < 2; ++i)` 表达)。
//   - 每步台词都用 `FindNearestCreature(960016, 200.0f)` **重新找**目标。若目标被玩家拉出
//     200 码或被击杀, 那一步台词会**静默跳过**(事件链继续, 不会卡住)。逐字保留。
//   - `EVENT_KILL_4_DK` 只对 960021 额外施放 `74768` / `67043`, 另三个只 `setDeathState`。
//   - 光环 `63771` 在 `EVENT_Y_SAY1` 施加、`EVENT_DONE` 摘除 —— 期间雷姆洛斯一直带着它。
//   - `EVENT_DONE` 之后 `_events` 变空, 此时**可以**再次触发整套演出(与旧核心一致)。
//
// ==================================================================================================
// (5) 并发模型
// ==================================================================================================
//   `CreatureAI::UpdateAI` 与 gossip 回调(`OnGossipHello` / `OnGossipSelect`)都由**同一个地图
//   worker 线程**驱动, 且一个 AI 实例只属于一个生物 ⇒ 本文件的全部状态(`_startRequested` /
//   `_events`)是**实例私有且同线程**的, **不需要加锁**。
//   跨线程状态只在 QuestMod.cpp(表快照)与 QuestHooks.cpp(WorldScript 装载)里, 见那两处说明。
//
//   ⚠️ 全服广播必须走 `ChatHandler(nullptr).SendWorldText(...)` 的**模板重载**
//   (`Chat.h:100` 的 `SendWorldText(char const* fmt, Args&&...)`, 内部 `DoForAllValidSessions`
//   遍历所有会话并在 lambda 里把 `m_session` 换成真实会话)。**不能**落到
//   `Chat.h:88` 的 `SendWorldText(std::string_view)` —— 那个只对 `m_session` 发, 而这里
//   `m_session == nullptr` ⇒ 空指针解引用。
//   传 `char const*` 字面量时模板是精确匹配, 重载解析会正确选中模板; 但为了不让后来者
//   顺手改成 `std::string_view`, 这里统一走下面的 `SendGlobalText()` 小包装(形参是 `char const*`)。
// ==================================================================================================

#include "QuestScripts.h"

#include <list>

#include "Chat.h"
#include "Creature.h"
#include "GossipDef.h"
#include "MotionMaster.h"
#include "Object.h"
#include "Player.h"
#include "QuestDef.h"
#include "ScriptMgr.h"
#include "ScriptedGossip.h"
#include "SharedDefines.h"
#include "Unit.h"

namespace
{
    // 旧 `sWorld->SendGlobalText(text, NULL)`(旧 :127 / :257) —— 全服系统频道广播。
    // 见文件头 (5): 形参必须是 `char const*` 才能选中模板重载(遍历所有会话)。
    void SendGlobalText(char const* text)
    {
        ChatHandler(nullptr).SendWorldText(text);
    }

    // 旧核心的两个"特殊生物 ID"(旧 :73 / :188 注释里逐字写着)。
    // 命名化, 避免 20 个 case 里散落裸数字。
    constexpr uint32 NPC_ERANIKUS          = 960016;  // 伊兰尼库斯(梦魇暴君)
    constexpr uint32 NPC_TRIGGER_CLEANSE   = 960019;  // 净化触发物(只负责对伊兰尼库斯施法)
    constexpr uint32 NPC_DK_KORTHAZZ       = 960020;  // 库尔塔兹公爵
    constexpr uint32 NPC_DK_BLAUMEUX       = 960021;  // 女伯爵布劳缪克斯
    constexpr uint32 NPC_DK_ZELIEK         = 960022;  // 瑟里耶克爵士
    constexpr uint32 NPC_DK_RIVENDARE      = 960023;  // 瑞文戴尔男爵

    // 旧核心散落的三个"魔术数字"法术 ID(旧 :150 / :181 / :237 / :238), 命名化。
    constexpr uint32 SPELL_REMULUS_AURA    = 63771;   // 雷姆洛斯自身光环(演出期间覆盖)
    constexpr uint32 SPELL_CLEANSE_HIT     = 43151;   // 触发物 -> 伊兰尼库斯
    constexpr uint32 SPELL_DK_EXTRA_1      = 74768;   // 伊兰尼库斯 -> 布劳缪克斯
    constexpr uint32 SPELL_DK_EXTRA_2      = 67043;   // 布劳缪克斯 -> 自身

    // 旧核心每步台词都用 `200.0f` 当搜索半径(旧 :144 起), 命名化。
    constexpr float  REMULUS_SEARCH_RANGE  = 200.0f;

    // 旧 `NPC_Quest::OnQuestAccept` / `OnQuestReward` 里唯一的那个 case(旧 :31 / :46)。
    constexpr uint32 QUEST_EMERALD_DRAGONS = 100001;  // 翡翠四龙
    constexpr uint32 SPELL_SLEEP_AURA      = 35838;   // 旧 `player->RemoveAura(35838)`
    constexpr uint32 PHASE_MASK_NORMAL     = 1;       // 旧 `player->SetPhaseMask(1, true)`

    // 旧 `npc_remulus::OnGossipSelect` 里 gossip 条目的固定 action(旧 :99)。
    constexpr uint32 REMULUS_ACTION_START  = GOSSIP_ACTION_INFO_DEF;  // = 1000

    // 旧 :144 起, 11 处 `FindNearestCreature` 的统一封装 —— 把"按 entry 在半径内找最近"这件事
    // 收敛成一处, 顺便消掉缺陷 (d) 的赋值当条件。
    [[nodiscard]] Creature* FindNearby(Creature* searcher, uint32 entry)
    {
        return searcher ? searcher->FindNearestCreature(entry, REMULUS_SEARCH_RANGE) : nullptr;
    }

    // `OnGossipSelect` 侧拿到 AI 实例的唯一通道(RTTI 已确认可用: `src/cmake` 没有 `-fno-rtti`,
    // 核心自己在 `Map.cpp` 等处用 `dynamic_cast`; 惯用宏是 `UnitAI.h:26 CAST_AI(a, b)`)。
    [[nodiscard]] npc_remulusAI* GetRemulusAI(Creature* creature)
    {
        return creature ? dynamic_cast<npc_remulusAI*>(creature->AI()) : nullptr;
    }
}

// 旧 `enum Events`(旧 :59-86) —— 改名 `RemulusEvents` 以免与同模块其它文件的 `Events` 撞名。
// ⚠️ 旧核心有两个**声明后从未被引用**的死值(既无 `ScheduleEvent` 也无 `case`):
//      `EVENT_HOLD_SWORD = 7`、`EVENT_R_SAY3 = 16` ⇒ 已删除, 留着会让人以为漏迁了分支。
//    其余数值**逐字保留**(便于与线上排查脚本/日志对号入座); 枚举值是显式赋值, 删值不影响其余。
enum RemulusEvents
{
    EVENT_CALL_Y        = 1,    // 召唤伊兰尼库斯
    EVENT_Y_SAY1        = 2,    // 伊兰尼库斯 Yell + Say(开场)
    EVENT_REMULUS_SAY1  = 3,    // 雷姆洛斯:"你曾用梦魇之力折磨了无数无辜的受害者…"
    EVENT_REMULUS_SAY2  = 4,    // 雷姆洛斯:"你必须从这把剑中完全抽取出残存的梦魇印记…"
    EVENT_Y_SAY2        = 5,    // 伊兰尼库斯:"我…答应你的要求…"
    EVENT_REMULUS_SAY3  = 6,    // 雷姆洛斯:"我同意, 我会在这一直等着你。那么, 开始吧。"
    EVENT_CLEAN_SWORD   = 8,    // 召唤净化触发物 -> 对伊兰尼库斯施法(旧名 `EVENT_CLEAN_SOWRD`, 拼写笔误)
    EVENT_CALL_4_DK     = 9,    // 召唤天启四骑士
    EVENT_K_SAY         = 10,   // 库尔塔兹公爵
    EVENT_N_SAY         = 11,   // 女伯爵布劳缪克斯
    EVENT_S_SAY         = 12,   // 瑟里耶克爵士
    EVENT_R_SAY1        = 13,   // 瑞文戴尔男爵(1)
    EVENT_Y_SAY3        = 14,   // 伊兰尼库斯(3)
    EVENT_R_SAY2        = 15,   // 瑞文戴尔男爵(2)
    EVENT_Y_SAY4        = 17,   // 伊兰尼库斯(4)
    EVENT_KILL_4_DK     = 18,   // 处决四骑士
    EVENT_Y_LEAVE       = 19,   // 伊兰尼库斯退场
    EVENT_DONE          = 20    // 雷姆洛斯收尾 + 全服广播"事件结束"
};

// --------------------------------------------------------------------------------------------------
// 旧 `npc_remulusAI::UpdateAI(uint32)`(旧 :121-263)
//
// ⚠️ 与 `ScriptedAI` 基类的差异(**刻意保留**): 基类 `UpdateAI` 是
//    `if (!UpdateVictim()) return; DoMeleeAttackIfReady();`(`ScriptedCreature.cpp`),
//    旧核心把它整个覆写成"只跑 EventMap" ⇒ 雷姆洛斯**不会还手**。逐字保留(不调基类)。
// --------------------------------------------------------------------------------------------------
void npc_remulusAI::UpdateAI(uint32 diff)
{
    // 旧 :123-128 —— gossip 侧投递的"开始"请求, 在**下一个 AI tick** 才生效(旧核心同款:
    // 点击与 tick 之间有一帧延迟, 演出不会立刻起)。修复 (a)(b) 后这里改读实例成员。
    if (_startRequested)
    {
        _startRequested = false;
        _events.ScheduleEvent(EVENT_CALL_Y, 2000ms);
        SendGlobalText("事件开始");
    }

    _events.Update(diff);

    // 旧核心用 `while`(不是 `if`)—— 同一 tick 里可能连续取出多个到期事件。逐字保留。
    while (uint32 eventId = _events.ExecuteEvent())
    {
        switch (eventId)
        {
            // 旧 :135-142
            case EVENT_CALL_Y:
            {
                Creature* y = me->SummonCreature(NPC_ERANIKUS,
                    me->GetPositionX(), me->GetPositionY() + 100.0f, me->GetPositionZ() + 70.0f,
                    0.0f, TEMPSUMMON_TIMED_DESPAWN, 180000);

                if (y)
                {
                    // ★ 陷阱(见文件头 (2)): 旧第 5 参 `false` 是 `generatePath`, 新第 5 参是
                    //   `forcedMovement` ⇒ 必须把 `generatePath` 显式写到第 8 位。
                    //   其余参数(forceDestination = true / slot = MOTION_SLOT_ACTIVE /
                    //   orientation = 0.0f)与旧核心的默认值一致, 走新默认即可。
                    y->GetMotionMaster()->MovePoint(0,
                        me->GetPositionX(), me->GetPositionY() + 40.0f, me->GetPositionZ() + 15.0f,
                        FORCED_MOVEMENT_NONE, 0.0f, 0.0f, /*generatePath=*/false);
                }

                _events.ScheduleEvent(EVENT_Y_SAY1, 16000ms);
                break;
            }

            // 旧 :143-152
            case EVENT_Y_SAY1:
                if (Creature* y = FindNearby(me, NPC_ERANIKUS))
                {
                    y->Yell("是谁在召唤我？", LANG_UNIVERSAL);
                    y->Say("狡猾的精灵，你们设下可恶的圈套封印了我，现在又要来取笑我的么？梦魇暴君绝不会对你们卑躬屈膝！", LANG_UNIVERSAL);
                }

                me->AddAura(SPELL_REMULUS_AURA, me);
                _events.ScheduleEvent(EVENT_REMULUS_SAY1, 5000ms);
                break;

            // 旧 :153-156
            case EVENT_REMULUS_SAY1:
                me->Say("伊兰尼库斯，你曾用梦魇之力折磨了无数无辜的受害者，这是对你应有的惩罚，现在，你有一个自我救赎的机会。", LANG_UNIVERSAL);
                _events.ScheduleEvent(EVENT_REMULUS_SAY2, 5000ms);
                break;

            // 旧 :157-160
            case EVENT_REMULUS_SAY2:
                me->Say("你必须从这把剑中完全抽取出残存的梦魇印记，并发誓不再残害艾泽拉斯的无辜生命，否则我将让你陷入永久的沉睡。", LANG_UNIVERSAL);
                _events.ScheduleEvent(EVENT_Y_SAY2, 5000ms);
                break;

            // 旧 :161-165
            case EVENT_Y_SAY2:
                if (Creature* y = FindNearby(me, NPC_ERANIKUS))
                    y->Say("我…答应你的要求，但这个誓言中不包括对你的仇恨，我一定会让你付出代价的！", LANG_UNIVERSAL);

                _events.ScheduleEvent(EVENT_REMULUS_SAY3, 5000ms);
                break;

            // 旧 :166-169
            case EVENT_REMULUS_SAY3:
                me->Say("我同意，我会在这一直等着你。那么，开始吧。", LANG_UNIVERSAL);
                _events.ScheduleEvent(EVENT_CLEAN_SWORD, 5000ms);
                break;

            // 旧 :170-185
            case EVENT_CLEAN_SWORD:
            {
                // 旧核心是两行**完全相同**的调用(旧 :172-173, 坐标一模一样)。
                // 见文件头 (4): 看不出是笔误还是有意叠放 ⇒ 逐字保留两次召唤, 这里用循环表达。
                for (uint32 i = 0; i < 2; ++i)
                {
                    me->SummonCreature(NPC_TRIGGER_CLEANSE,
                        me->GetPositionX() + 1.5f, me->GetPositionY() + 1.0f, me->GetPositionZ(),
                        0.0f, TEMPSUMMON_TIMED_DESPAWN, 15000);
                }

                // 旧核心靠"回头按 entry 找"来拿刚召唤出来的触发物(而不是用返回值),
                // 这样同格子里**已经存在**的其它触发物也会被一起驱动 —— 逐字保留这个语义。
                std::list<Creature*> triggerList;
                me->GetCreatureListWithEntryInGrid(triggerList, NPC_TRIGGER_CLEANSE, REMULUS_SEARCH_RANGE);

                for (Creature* trigger : triggerList)
                {
                    if (Creature* target = FindNearby(trigger, NPC_ERANIKUS))
                        trigger->CastSpell(target, SPELL_CLEANSE_HIT);
                }

                _events.ScheduleEvent(EVENT_CALL_4_DK, 18000ms);
                break;
            }

            // 旧 :186-195
            case EVENT_CALL_4_DK:
                me->SummonCreature(NPC_DK_KORTHAZZ,
                    me->GetPositionX() + 3.0f, me->GetPositionY() + 15.0f, me->GetPositionZ(),
                    me->GetOrientation(), TEMPSUMMON_TIMED_DESPAWN, 120000);
                me->SummonCreature(NPC_DK_BLAUMEUX,
                    me->GetPositionX() + 1.0f, me->GetPositionY() + 15.0f, me->GetPositionZ(),
                    me->GetOrientation(), TEMPSUMMON_TIMED_DESPAWN, 120000);
                me->SummonCreature(NPC_DK_ZELIEK,
                    me->GetPositionX() - 1.0f, me->GetPositionY() + 15.0f, me->GetPositionZ(),
                    me->GetOrientation(), TEMPSUMMON_TIMED_DESPAWN, 120000);
                me->SummonCreature(NPC_DK_RIVENDARE,
                    me->GetPositionX() - 3.0f, me->GetPositionY() + 16.0f, me->GetPositionZ(),
                    me->GetOrientation(), TEMPSUMMON_TIMED_DESPAWN, 120000);
                _events.ScheduleEvent(EVENT_K_SAY, 5000ms);
                break;

            // 旧 :196-200
            case EVENT_K_SAY:
                if (Creature* k = FindNearby(me, NPC_DK_KORTHAZZ))
                    k->Say("终于出来了，我都被圣光之力压迫的受不了了。", LANG_UNIVERSAL);

                _events.ScheduleEvent(EVENT_N_SAY, 5000ms);
                break;

            // 旧 :201-205
            case EVENT_N_SAY:
                if (Creature* n = FindNearby(me, NPC_DK_BLAUMEUX))
                    n->Say("该死的，是谁净化了灰烬使者！", LANG_UNIVERSAL);

                _events.ScheduleEvent(EVENT_S_SAY, 5000ms);
                break;

            // 旧 :206-210
            case EVENT_S_SAY:
                if (Creature* s = FindNearby(me, NPC_DK_ZELIEK))
                    s->Say("我要扒了那家伙的皮用来装饰我的马鞍！", LANG_UNIVERSAL);

                _events.ScheduleEvent(EVENT_R_SAY1, 5000ms);
                break;

            // 旧 :211-215
            case EVENT_R_SAY1:
                if (Creature* r = FindNearby(me, NPC_DK_RIVENDARE))
                    r->Say("都别说了，看看眼前的是谁，梦魇暴君—伊兰尼库斯，为什么我们会在这里，你又是来干什么的。", LANG_UNIVERSAL);

                _events.ScheduleEvent(EVENT_Y_SAY3, 5000ms);
                break;

            // 旧 :216-220
            case EVENT_Y_SAY3:
                if (Creature* y = FindNearby(me, NPC_ERANIKUS))
                    y->Say("真是愚蠢透顶，你们只不过是那四个废物残存的意识罢了，是时候了结这件事了。", LANG_UNIVERSAL);

                _events.ScheduleEvent(EVENT_R_SAY2, 5000ms);
                break;

            // 旧 :221-225
            case EVENT_R_SAY2:
                if (Creature* r = FindNearby(me, NPC_DK_RIVENDARE))
                    r->Say("你已经背叛了天灾军团么？巫妖王不会放过你的。", LANG_UNIVERSAL);

                _events.ScheduleEvent(EVENT_Y_SAY4, 5000ms);
                break;

            // 旧 :226-230
            case EVENT_Y_SAY4:
                if (Creature* y = FindNearby(me, NPC_ERANIKUS))
                    y->Say("你们只不过是当初我赐予你们主子的一丝梦魇之力罢了，这根本算不上背叛，我只不过是把力量收回而已。天启四骑士的力量会进一步被削弱。", LANG_UNIVERSAL);

                _events.ScheduleEvent(EVENT_KILL_4_DK, 5000ms);
                break;

            // 旧 :231-245
            case EVENT_KILL_4_DK:
                // 旧核心先确认伊兰尼库斯在场, 再一次性处决四骑士(不在场就一个都不杀)。
                if (Creature* y = FindNearby(me, NPC_ERANIKUS))
                {
                    if (Creature* k = FindNearby(me, NPC_DK_KORTHAZZ))
                        k->setDeathState(DeathState::JustDied);

                    // 只有布劳缪克斯额外吃两个法术(见文件头 (4))。
                    if (Creature* n = FindNearby(me, NPC_DK_BLAUMEUX))
                    {
                        y->CastSpell(n, SPELL_DK_EXTRA_1);
                        n->CastSpell(n, SPELL_DK_EXTRA_2);
                        n->setDeathState(DeathState::JustDied);
                    }

                    if (Creature* s = FindNearby(me, NPC_DK_ZELIEK))
                        s->setDeathState(DeathState::JustDied);

                    if (Creature* r = FindNearby(me, NPC_DK_RIVENDARE))
                        r->setDeathState(DeathState::JustDied);
                }

                _events.ScheduleEvent(EVENT_Y_LEAVE, 2000ms);
                break;

            // 旧 :246-253
            case EVENT_Y_LEAVE:
                if (Creature* y = FindNearby(me, NPC_ERANIKUS))
                {
                    y->Yell("噩梦永不终结...", LANG_UNIVERSAL);
                    y->RemoveFromWorld();
                }

                _events.ScheduleEvent(EVENT_DONE, 5000ms);
                break;

            // 旧 :254-258
            case EVENT_DONE:
                me->Yell("带着你的自负永远离开这个世界！", LANG_UNIVERSAL);
                me->RemoveAura(SPELL_REMULUS_AURA);
                SendGlobalText("事件结束");
                break;

            default:
                break;
        }
    }
}

// --------------------------------------------------------------------------------------------------
// 旧 `NPC_Quest`(旧 :6-55) —— 翡翠四龙
// --------------------------------------------------------------------------------------------------
CreatureAI* ZhMiscQuestNpc_CreatureScript::GetAI(Creature* creature) const
{
    return new NPC_QuestAI(creature);
}

// 旧 `NPC_Quest::OnQuestAccept`(旧 :25-39)
// ⚠️ 旧核心 `switch` 的第一条是**空的** `case`(旧 :29 直接跟一个 `break;`), 那是写残的死代码
//    (没有标签), 不迁移。
bool ZhMiscQuestNpc_CreatureScript::OnQuestAccept(Player* player, Creature* /*creature*/, Quest const* quest)
{
    switch (quest->GetQuestId())
    {
        // 翡翠四龙: 复位到常规相位并摘掉"睡眠"光环(旧 :32-33)
        case QUEST_EMERALD_DRAGONS:
            player->SetPhaseMask(PHASE_MASK_NORMAL, true);
            player->RemoveAura(SPELL_SLEEP_AURA);
            break;
        default:
            break;
    }

    return false;
}

// 旧 `NPC_Quest::OnQuestReward`(旧 :41-54) —— 与上面**同一份 switch**, 逐字保留重复。
// ⚠️ 返回值与 `OnQuestAccept` 相反(旧 :38 `return false;` / 旧 :53 `return true;`), 逐字保留。
bool ZhMiscQuestNpc_CreatureScript::OnQuestReward(Player* player, Creature* /*creature*/,
    Quest const* quest, uint32 /*opt*/)
{
    switch (quest->GetQuestId())
    {
        case QUEST_EMERALD_DRAGONS:
            player->SetPhaseMask(PHASE_MASK_NORMAL, true);
            player->RemoveAura(SPELL_SLEEP_AURA);
            break;
        default:
            break;
    }

    return true;
}

// --------------------------------------------------------------------------------------------------
// 旧 `npc_remulus`(旧 :90-271) —— 守护者雷姆洛斯
// --------------------------------------------------------------------------------------------------
CreatureAI* ZhMiscQuestRemulus_CreatureScript::GetAI(Creature* creature) const
{
    return new npc_remulusAI(creature);
}

// 旧 `npc_remulus::OnGossipHello`(旧 :96-102)
bool ZhMiscQuestRemulus_CreatureScript::OnGossipHello(Player* player, Creature* creature)
{
    // 缺陷 (c): 补清菜单, 否则条目会累积(见文件头 (3))。
    ClearGossipMenuFor(player);

    npc_remulusAI* ai = GetRemulusAI(creature);

    // AI 没挂上(`creature_template.ScriptName` 与 "npc_remulus" 对不上)⇒ 演出**永远起不来**,
    // 此时发条目等于骗玩家, 直接静默返回。
    if (!ai)
        return true;

    // 旧 :98 `if (PureSwordStartFlag) return true;`
    // ★ 缺陷 (a)(b) 修复后这里读的是**本生物 AI 实例**的状态, 并且把"演出进行中"也纳入判据。
    //   旧核心在这个分支里什么都不做就返回 ⇒ 玩家点下去毫无反馈, 这里补一条提示。
    if (ai->IsBusy())
    {
        if (player && player->GetSession())
            ChatHandler(player->GetSession()).SendNotification("{}", "守护者雷姆洛斯正在净化灰烬使者，请稍候。");

        return true;
    }

    AddGossipItemFor(player, GOSSIP_ICON_CHAT, "让我们开始", GOSSIP_SENDER_MAIN, REMULUS_ACTION_START);
    SendGossipMenuFor(player, player->GetGossipTextId(creature), creature);
    return true;
}

// 旧 `npc_remulus::OnGossipSelect`(旧 :103-109)
bool ZhMiscQuestRemulus_CreatureScript::OnGossipSelect(Player* player, Creature* creature,
    uint32 /*sender*/, uint32 /*action*/)
{
    ClearGossipMenuFor(player);

    // 旧 :106 `PureSwordStartFlag = true;` —— 见缺陷 (a)(b): 投递给**本生物 AI 实例**。
    if (npc_remulusAI* ai = GetRemulusAI(creature))
        ai->RequestStart();

    CloseGossipMenuFor(player);
    return true;
}
