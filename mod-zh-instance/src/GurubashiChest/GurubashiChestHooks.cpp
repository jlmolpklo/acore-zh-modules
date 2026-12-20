// ==================================================================================================
// mod-zh-instance / B5 · 序位 47b-3 GurubashiChest(古拉巴什宝箱) —— 脚本层
//
// 旧核心位置: xiaohuaiazcore/src/server/scripts/Custom/CustomEvent/GurubashiChest/GurubashiChest.cpp
//             (85 行, 实测活行 69)
// 旧核心注册: 旧 `ScriptLoader.cpp:117` 声明 / `:856` `AddSC_Gurubashi();`
//
// ⚠️ 本组件是 47b-3 里**最小**的一个: 只有 1 个 CreatureScript, 没有业务层、没有头文件、
//    没有接缝、没有数据库访问。旧核心也是**单个 .cpp** ⇒ 这里同样保持单文件
//    (不为了"凑三件套"造一个空头文件)。
//
// 旧核心文件头的两行注释是**运维信息**, 逐字保留在下面:
//     //eventid 112
//     //creature guid 213732
//   它们说明这个 NPC 属于游戏事件 112、线上 creature 的 guid 是 213732。
//
// 旧核心侵入面 → 新核心落点(逐条)
// --------------------------------------------------------------------------------------------------
//   旧核心位置                                  | 新落点                                | 级别
//   --------------------------------------------|---------------------------------------|-----
//   `CreatureScript("npc_gurubashi_chest")`     | CreatureScript("npc_gurubashi_chest") | (A)
//     → 旧 `npc_gurubashi_chestAI`              |   同名脚本(脚本名**逐字保留**)         |
//   (无其它侵入点)
//
//   (A) = 语义完全等价。
//
// --------------------------------------------------------------------------------------------------
// ★ 可达性判定(逐入口看守卫): **真在跑**, 而且**脚本内一个活动守卫都没有**
//
//   ① 绑定: 线上 `creature_template.ScriptName = 'npc_gurubashi_chest'`。
//   ② `InitializeAI()` —— **无任何守卫**, 直接排三个事件:
//         EVENT_Gurubashi_NPC_MOVE              @ 10 ms    → `SetWalk(true)` + `MovePoint(1, POS[1])`
//         EVENT_Gurubashi_NPC_SUMMON_GAMEOBJECT @ 40000 ms → `CastSpell(me, 37665)` + 召唤 50 个宝箱
//         EVENT_Gurubashi_NPC_MOVE_BACK         @ 45000 ms → `MovePoint(2, POS[0])`
//      ⚠️ 三个事件**都不重排**, 且 `UpdateAI` 里没有 `IsActiveEvent(112)` 之类的守卫
//         ⇒ 只要这个生物在场, 它就会**每 45 秒**走一趟并刷出 50 个宝箱, 与"活动是否开启"无关。
//   ③ 为什么这**不是**缺陷: 旧文件头写明 `//eventid 112`, 说明该 NPC 是由事件 112 的
//      `game_event_creature` 刷出来的 ⇒ "只在活动期间存在"由**核心的刷怪机制**保证,
//      脚本里再判一次是多余的。
//      ⇒ 登记为**上线依赖**(见文末), 不改成"加守卫" —— 那既与现状重复, 又是发明行为。
//
//   ⇒ 结论: 按"线上在跑"对待; 脚本名 / entry / 坐标 / 法术 id / 数量都必须逐字保留。
//
// --------------------------------------------------------------------------------------------------
// ★ 脚本名 "npc_gurubashi_chest" 必须**逐字**保留
//   它是线上 `creature_template.ScriptName` 的值, 改名 = 静默解绑(那个 NPC 变成普通 NPC,
//   既不走过去也不刷宝箱, **无任何报错**)。
//   类名按本模块惯例改为 `ZhInstanceGurubashiChest_CreatureScript`, 字符串不动。
//
// --------------------------------------------------------------------------------------------------
// 旧实现 → 新实现 的逐条差异(每一条都在代码里就地注明, 这里是索引)
//
//  | # | 旧核心写法 | 新写法 | 性质 |
//  |---|-----------|--------|------|
//  | 1 | RemoveFlag(GAMEOBJECT_FLAGS, GO_FLAG_NOT_SELECTABLE) | RemoveGameObjectFlag(GO_FLAG_NOT_SELECTABLE) | 类型化助手 |
//  | 2 | CreatureScript("npc_gurubashi_chest") | 同名(脚本名逐字保留) | 不变 |
//  | 3 | CreatureAI* GetAI(Creature*) const(无 override) | 加 override | 补标注 |
//
//   ★ #1 的理由: AGENTS.md 硬规则要求用类型化助手
//     (`SetGameObjectFlag` / `RemoveGameObjectFlag` / `HasGameObjectFlag` /
//      `ReplaceAllGameObjectFlags`)而不是裸 `*Flag(GAMEOBJECT_FLAGS, ...)`。
//     `GameObject::RemoveGameObjectFlag`(GameObject.h:219)的实现就是
//     `RemoveFlag(GAMEOBJECT_FLAGS, flags)` ⇒ **行为完全一致**, 只是多了一层类型检查。
//
// --------------------------------------------------------------------------------------------------
// [核对过但判定"不修"] 1 条
//
//   (a) `uint32 gobCount = urand(50, 50);` —— `urand(50, 50)` 的下界等于上界 ⇒ **恒定返回 50**,
//       等价于 `uint32 gobCount = 50;`。看起来像"本来想写 `urand(1, 50)` 之类"的笔误, 但:
//       ① 作者原本想要的区间**无从得知**(改错就是凭空改变线上刷宝箱数量);
//       ② 当前线上真实行为就是每轮恒定 50 个, 改任何值都是**行为变化**, 不是修缺陷;
//       ③ 后果仅限"宝箱多少", 不崩、不卡状态、不涉及经济漏洞(宝箱内容由 entry 1000000 的
//          `gameobject_loot_template` 决定, 与本脚本无关)。
//       ⇒ 按"意图不明确 + 危害仅限玩法数量"登记, 逐字保留。
//
// --------------------------------------------------------------------------------------------------
// [上线依赖] 1 条(代码之外, 运维须确认)
//
//   · `creature_template.ScriptName = 'npc_gurubashi_chest'` 必须绑在那个生物上(旧核心注释:
//     creature guid 213732), 并且该生物**只在**游戏事件 112 期间由 `game_event_creature` 刷出。
//     若运维把它改成常驻刷出, 就会出现"非活动期也在刷宝箱" —— 这是**脚本内无守卫**的必然结果,
//     不是迁移引入的差异(旧核心同样如此)。
//
// --------------------------------------------------------------------------------------------------
// [线程安全]
//
//   `CreatureAI::UpdateAI` 跑在**地图 worker 线程**, 且一个 AI 实例只属于一个生物
//   ⇒ 状态(`_events`)实例私有, **不需要加锁**; 本文件也没有任何共享可变状态。
// ==================================================================================================

#include "Creature.h"
#include "CreatureAI.h"
#include "EventMap.h"
#include "GameObject.h"
#include "Object.h"
#include "Random.h"
#include "ScriptMgr.h"
#include "ScriptedCreature.h"
#include "SharedDefines.h"

// 旧 `GurubashiChest.cpp:5`(逐字保留)
#define CHEST_ID 1000000

// 旧 `GurubashiChest.cpp:7-13`
enum GurubashiEvents
{
    EVENT_Gurubashi_NPC_MOVE = 1,
    EVENT_Gurubashi_NPC_SUMMON_GAMEOBJECT = 2,
    EVENT_Gurubashi_NPC_MOVE_BACK = 3,
    EVENT_Gurubashi_DONE = 4,               // ⚠️ 旧核心声明了但**从未使用**(逐字保留枚举值, 无引用)
};

// 旧 `GurubashiChest.cpp:15-19`(逐字保留, 含两行注释)
Position const POS_Gurubashi_NPC[2] =
{
    { -13219.6f, 221.663f, 33.243f, 1.54758f },     //初始位置
    { -13207.1f, 280.8f, 21.9f, 4.2f },             //宝箱刷新位置
};

// --------------------------------------------------------------------------------------------------
// 旧 `npc_gurubashi_chest::npc_gurubashi_chestAI`(旧 `GurubashiChest.cpp:26-73`)
// --------------------------------------------------------------------------------------------------
class npc_gurubashi_chestAI : public ScriptedAI
{
public:
    explicit npc_gurubashi_chestAI(Creature* creature) : ScriptedAI(creature) { }

    // 旧 `npc_gurubashi_chestAI::Reset()`(旧 :30)
    // ⚠️ 空实现, 但**必须保留** —— 基类是虚函数, 删掉就等于继承基类的行为;
    //    这里留着是为了让"旧核心这里是空的"这件事**一眼可见**(不然读者会以为漏迁)。
    void Reset() override { }

    // 旧 `npc_gurubashi_chestAI::InitializeAI()`(旧 :32-37)
    // ⚠️ **不调用** `ScriptedAI`/`UnitAI` 的基类实现: 基类是
    //    `if (!me->isDead()) Reset();`(UnitAI.h:209), 而旧核心**没有**调它。
    //    由于上面的 `Reset()` 是空的, 调与不调**行为相同**; 逐字保留旧写法(不调), 避免引入
    //    "多一次 Reset 调用"这种看似无害、实则在将来 `Reset()` 被填上内容时会变味的差异。
    void InitializeAI() override
    {
        // ★ 已修复(2026-09-19 编译反馈, 与 SACityHooks 同款 C2665): 新核心
        //   `EventMap::ScheduleEvent` 的第二参是 `Milliseconds`(`std::chrono::milliseconds`),
        //   从整数的转换构造是 **explicit** ⇒ 旧核心"传裸整数毫秒"的写法不再隐式成立。
        //   旧核心签名是 `ScheduleEvent(uint32 eventId, uint32 time, ...)`(旧 Util.h:692),
        //   `time` 单位 = **毫秒** ⇒ 旧值 `10` / `40000` / `45000` 逐一换算为 `10ms` / `40s` / `45s`,
        //   **数值不变**。核心惯用 chrono 字面量(`Duration.h` 全局 `using namespace std::chrono_literals;`)。
        _events.ScheduleEvent(EVENT_Gurubashi_NPC_MOVE, 10ms);
        _events.ScheduleEvent(EVENT_Gurubashi_NPC_SUMMON_GAMEOBJECT, 40s);
        _events.ScheduleEvent(EVENT_Gurubashi_NPC_MOVE_BACK, 45s);
    }

    // 旧 `npc_gurubashi_chestAI::UpdateAI(uint32)`(旧 :39-70)
    void UpdateAI(uint32 diff) override
    {
        _events.Update(diff);

        // 旧核心用 `while`(不是 `if`)—— 同一 tick 里可能连续取出多个到期事件。逐字保留。
        while (uint32 eventId = _events.ExecuteEvent())
        {
            switch (eventId)
            {
                case EVENT_Gurubashi_NPC_MOVE:
                    me->SetWalk(true);
                    me->GetMotionMaster()->MovePoint(1, POS_Gurubashi_NPC[1]);
                    break;
                case EVENT_Gurubashi_NPC_SUMMON_GAMEOBJECT:
                {
                    // 旧 :53 —— 对自己施放 37665(视觉/声音效果), 逐字保留。
                    me->CastSpell(me, 37665);

                    // ⚠️ `urand(50, 50)` 恒为 50 —— 逐字保留, 见文件头 [核对过但判定"不修"] (a)。
                    uint32 gobCount = urand(50, 50);

                    for (uint32 i = 0; i < gobCount; i++)
                    {
                        // 在自身周围 ±20 码的方框内随机撒点(高度用自身 Z)。
                        // ⚠️ 旧核心先判 `if (GameObject* chest = ...)` 再 `RemoveFlag`, 等价于
                        //    对 `SummonGameObject` 的返回值判空; 新核心 `SummonGameObject` 同样
                        //    可能返回 nullptr ⇒ 判空必须保留(否则空指针崩服)。
                        if (GameObject* chest = me->SummonGameObject(CHEST_ID,
                                                                    me->GetPositionX() + frand(-20, 20),
                                                                    me->GetPositionY() + frand(-20, 20),
                                                                    me->GetPositionZ(),
                                                                    0, 0, 0, 0, 0,
                                                                    10 * 60 * 1000))
                        {
                            // 旧 `chest->RemoveFlag(GAMEOBJECT_FLAGS, GO_FLAG_NOT_SELECTABLE)`
                            //  → 类型化助手(AGENTS.md 硬规则), 实现完全相同, 见文件头 #1。
                            chest->RemoveGameObjectFlag(GO_FLAG_NOT_SELECTABLE);
                        }
                    }
                }
                break;
                case EVENT_Gurubashi_NPC_MOVE_BACK:
                    me->GetMotionMaster()->MovePoint(2, POS_Gurubashi_NPC[0]);
                    break;
                default:
                    break;
            }
        }
    }

private:
    // 旧 `EventMap events;`(旧 :72) —— 私有化 + `_` 前缀(纯改名, 无行为差异)。
    EventMap _events;
};

// --------------------------------------------------------------------------------------------------
// 旧 `npc_gurubashi_chest`(旧 `GurubashiChest.cpp:21-79`)
// ★ 脚本名 "npc_gurubashi_chest" 逐字保留(线上 `creature_template.ScriptName`), 见文件头。
// --------------------------------------------------------------------------------------------------
class ZhInstanceGurubashiChest_CreatureScript : public CreatureScript
{
public:
    ZhInstanceGurubashiChest_CreatureScript() : CreatureScript("npc_gurubashi_chest") { }

    // 旧 :75-78 的 `GetAI` 漏了 `override`(基类里它是虚函数) ⇒ 这里补上。
    CreatureAI* GetAI(Creature* creature) const override
    {
        return new npc_gurubashi_chestAI(creature);
    }
};

// --------------------------------------------------------------------------------------------------
// 旧 `AddSC_Gurubashi()`(旧 `GurubashiChest.cpp:81-84`)
// --------------------------------------------------------------------------------------------------
void AddSC_zh_instance_gurubashi()
{
    new ZhInstanceGurubashiChest_CreatureScript();
}
