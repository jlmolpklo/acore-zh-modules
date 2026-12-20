// ==================================================================================================
// mod-zh-instance / B5 · 序位 47b-3 SACity(僵尸围城) —— 脚本层
//
// 旧核心位置: xiaohuaiazcore/src/server/scripts/Custom/CustomEvent/SACity/SAScripts.cpp(226 行)
//             实测活行 197。常量在 SACity.h(旧 `SA.h`)。
// 旧核心注册: 旧 `ScriptLoader.cpp:144` 声明 / `:883` `AddSC_SATrigger();`
//             (注意: 旧函数名是 `AddSC_SATrigger`, 但它注册的是**两个**脚本)
//
// 本文件承载两个 CreatureScript:
//   - `SATrigger`(旧脚本名 "SATrigger")        —— 旧 :23-141
//   - `CorpseCreature`(旧脚本名 "CorpseCreature") —— 旧 :149-219
//   `AddSC_zh_instance_sacity()` 在文件末尾(旧 `AddSC_SATrigger()` 旧 :222-226)。
//
// 旧核心侵入面 → 新核心落点(逐条)
// --------------------------------------------------------------------------------------------------
//   旧核心位置                                  | 新落点                            | 级别
//   --------------------------------------------|-----------------------------------|-----
//   `CreatureScript("SATrigger")`               | CreatureScript("SATrigger")       | (A)
//     → 旧 `SATriggerAI`(Reset/UpdateAI/…)      |   同名脚本(脚本名**逐字保留**)     |
//   `CreatureScript("CorpseCreature")`          | CreatureScript("CorpseCreature")  | (A)
//     → 旧 `CorpseCreatureAI`(Reset/DoAction/…) |   同名脚本(脚本名**逐字保留**)     |
//   (无其它侵入点: 本组件**没有** PlayerScript / 钩子 / 接缝 / 数据表)
//
//   (A) = 语义完全等价。本组件是 47b-3 里**唯一**不需要任何接缝与数据库的子组件。
//
// --------------------------------------------------------------------------------------------------
// ★ 可达性判定(逐入口看守卫 —— 本组件的结论是"**真在跑**", 不是关闭态)
//
//   ① `SATrigger` 的绑定: 线上 `creature_template.ScriptName = 'SATrigger'`
//      ⇒ 有该生物就有 AI。
//   ② `SATriggerAI::Reset()` —— **无任何守卫**:
//         `Summons.DespawnAll(); events.Reset();`
//         然后无条件召唤 7 个物体(i < BG_SA_BOAT_ONE) + 5 个物体([PORTAL_DEFFENDER_BLUE, BOMB))
//         + 19 个生物(i < BG_SA_DEMOLISHER_5), 并排两个事件。
//      ⚠️ `Reset()` 由核心在 `Creature::Respawn()` 与 `UnitAI::InitializeAI()`
//         (实现 = `if (!me->isDead()) Reset();`) 里调用 ⇒ **每次刷新都真的执行**。
//      ⇒ 这是"真在跑"的第一个证据。
//   ③ `UpdateAI` 的 `EVENT_NOTICE` 分支 —— **无守卫**:
//         30 秒后无条件 `SendScreenMessage("[僵尸围城]僵尸两分钟后出现，请做好准备！")`(全服刷屏)。
//      ⇒ 第二个证据(而且它是**全服可见**的)。
//   ④ `EVENT_SUMMON` 分支里, `SummonCorpseCreature()` 被
//         `if (sGameEventMgr->IsActiveEvent(EVENT_ID_SA))` 守卫(`EVENT_ID_SA == 80`)
//      ⇒ 只有游戏事件 80 在跑时才真的召唤僵尸; 但**同一分支**的
//        `FindNearestCreature(CorpseCreature_ENTRY, 5.0f)` 判重与 `StopEvent(EVENT_ID_SA,...)`
//        **不在**这个守卫之内 ⇒ 它们每 1000 ms 都会跑一次。
//   ⑤ `CorpseCreature` 有两条到达路径: 被 `SATriggerAI` 召唤(entry 50008), 或线上
//      `creature_template.ScriptName = 'CorpseCreature'`。
//      ⚠️ 它的 `Reset()` → `ScheduleEvent(EVENT_CHECK_DISTANCE, 0ms)` **无守卫**, 而
//         `UpdateAI` 里一旦在 5 码内找到"可破坏建筑", 就 `CastSpell(gate, 5555, true)` +
//         `DoCast(64228)` + `setDeathState(JustDied, true)` ⇒ **该生物当场自毁**。
//         ⇒ 这是"真在跑"的第三个证据(自毁是**不可逆**的, 所以脚本名/坐标不能错)。
//
//   ⇒ 结论: 本组件与 47b-2 的 BattleIC/UnknownBG(关闭态)**完全不同**, 必须按"线上在跑"对待;
//      每一处常量、脚本名、坐标都要逐字保留。
//
// --------------------------------------------------------------------------------------------------
// ★ 两个脚本名必须**逐字**保留: "SATrigger" / "CorpseCreature"
//
//   它们都是线上 `creature_template.ScriptName` 的值, 改名 = 静默解绑(那两个生物变成普通生物,
//   **无任何报错**)。`CorpseCreature` 尤其危险: 它自毁后不再刷新, 一旦解绑就再也看不到僵尸。
//   新核心推荐的 `RegisterCreatureAI(X)`(脚本名 = `#X`)在这里**不适用** —— 那要求类名就叫
//   `SATrigger` / `CorpseCreature`, 而本模块的既有惯例是
//   `CreatureScript("<线上脚本名>") + GetAI()`(见 UnknownBGHooks.cpp ★ 2 / StageHooks.cpp ★ 1)。
//   ⇒ 类名按惯例改为 `ZhInstanceSATrigger_CreatureScript` / `ZhInstanceCorpseCreature_CreatureScript`,
//      传给 `CreatureScript(...)` 的字符串**不动**。
//
// --------------------------------------------------------------------------------------------------
// [已知差异] 1 条(来自**核心数据**, 不是模块代码, 零核心改动下不可对齐)
//
//   [1] `BG_SA_ObjSpawnlocs[6]`(索引 6 = `BG_SA_TITAN_RELIC`, entry 192834)的坐标:
//         旧核心 `{ 836.5f, -108.8f, 120.219f, 0.0f }`
//         新核心 `{ 837.0653076171875f, -107.536727905273437f, 127.0248489379882812f, 4.468043327331542968f }`
//       该行被 `Reset()` 的第一个循环(`i < BG_SA_BOAT_ONE == 7`)用到 ⇒ 该物体的落点与朝向
//       与旧核心不同(z 差约 7 码, 朝向从 0 变成 4.468)。
//       已逐项核对: `BG_SA_Objects` / `BG_SA_NPCs` 两个枚举的**成员与顺序完全一致**
//       (27 / 26 项), `BG_SA_ObjEntries`(93 项) / `BG_SA_NpcEntries`(25 项) /
//       `BG_SA_NpcSpawnlocs`(25 行) **逐项相同**, 只有这一行坐标不同。
//       ⇒ 判定: 这是**新核心上游修过的一行坐标**(旧值 `o = 0.0f` 明显是占位符), 属于
//         "核心数据升级", 不是缺陷; 模块侧**无法**也不应覆盖(零核心改动)。
//       影响面: 仅"泰坦圣物"这一个物体的位置/朝向, 不影响本组件的其它召唤物与全部逻辑。
//
// --------------------------------------------------------------------------------------------------
// 旧实现 → 新实现 的逐条差异(每一条都在代码里就地注明, 这里是索引)
//
//  | # | 旧核心写法 | 新写法 | 性质 |
//  |---|-----------|--------|------|
//  | 1 | sWorld->SendScreenMessage(oss.str().c_str()) | 本文件 BroadcastScreenMessage | 等价 |
//  | 2 | sGameEventMgr->StopEvent(id, false, false) | sGameEventMgr->StopEvent(uint16(id), false) | ★ 见下 |
//  | 3 | me->setDeathState(JUST_DIED, true) | me->setDeathState(DeathState::JustDied, true) | 枚举 class 化 |
//  | 4 | CreatureScript("SATrigger") / ("CorpseCreature") | 同名(脚本名逐字保留) | 不变 |
//
//   ★ 关于 #2: 旧 `StopEvent(uint16, bool overwrite = false, bool custom = false)` 的第三参
//     `custom` 在旧核心这里传的是 **false**(= 默认值), 所以新核心的两参
//     `StopEvent(uint16, bool overwrite = false)` **完全等价** —— 这与 ArenaDuel 的
//     `StopEvent(id, false, true)` 不同(那一处才是 [已知差异])。**本组件没有这条差异。**
//
// --------------------------------------------------------------------------------------------------
// [核对过但判定"不修"] 2 条(避免后人重复怀疑)
//
//   (a) `SATriggerAI::Reset()` 里 `Summons.DespawnAll()` **只清生物不清物体**:
//       `SummonList` 只在 `JustSummoned(Creature*)` 里被喂数据(`Summons.Summon(summon)`,
//       旧 :100), 而 `me->SummonGameObject(...)` 返回的 `GameObject*` **从不**进这张表
//       ⇒ 每次 `Reset()` 都会在原坐标**再叠一层**同样的物体(7 + 5 = 12 个),
//       而旧的那层不会被清掉。
//       判定**不修**的理由: ① 这些物体是"把 SA 战场的门/传送门搬到僵尸围城场地"的
//       一次性布景, 语义上就该**一直在场**, 把它们在 Reset 时清掉反而是行为改变;
//       ② 同一坐标重叠的物体在客户端视觉上无法区分, 不影响玩法;
//       ③ 唯一代价是服务端内存与碰撞体数量随"该 NPC 刷新次数"线性增长, 而它是个
//       固定布景 NPC(不参与战斗、不会被打死)⇒ `Reset()` 实际只在开服时跑一次。
//       ④ 真正的修法(把物体也纳入追踪)会引入"物体该不该在活动结束后消失"的新决策,
//       而旧核心没有这个决策 ⇒ 属于**发明行为**, 违反迁移原则。
//   (b) ~~`EVENT_NOTICE` 用 `30 * IN_MILLISECONDS`(= **30 毫秒**)排期, 文案却说"两分钟后出现"~~
//       ⇒ ★ **2026-09-19 勘误: 这条"已知差异"不成立, 是单位误读造成的假阳性。**
//       事实: **`IN_MILLISECONDS = 1000`(Common.h:53)** ⇒ `30 * IN_MILLISECONDS` = 30000 ms = **30 秒**
//       (不是 30 毫秒), `150 * IN_MILLISECONDS` = **150 秒**(不是 150 毫秒)。
//       按正确单位读, 整条时间线**自洽**: `Reset()` 后 30 s 播报"僵尸两分钟后出现",
//       150 s(2.5 min)开始放僵尸 —— 播报与正文只差 30 s, 属正常措辞, **没有任何笔误**。
//       ⇒ 结论从"登记为已知差异、逐字保留"改为: **本项撤销, 无需登记**。
//         代码值仍逐字沿用旧核心(150s / 30s), 只是注释与文档里的单位写错了。
//       ⚠️ 教训: 见到 `N * IN_MILLISECONDS` 先确认 `IN_MILLISECONDS` 是 **1000**(毫秒/秒),
//         再下"这里单位写错了"的判断 —— 否则会凭一个算错的数, 把**正确**的代码登记成缺陷。
//       (对照: `EVENT_SUMMON` 的 `150 * IN_MILLISECONDS` 是**启动 tick 循环**的延迟,
//        后面每 `1s` 重排一次 ⇒ 150 s 的启动延迟同样是刻意的。)
//
// --------------------------------------------------------------------------------------------------
// [线程安全]
//
//   两个 AI 都在**地图 worker 线程**上跑(`CreatureAI::UpdateAI` 由 `Creature::Update` 驱动),
//   且每个 AI 实例只属于**一个**生物 ⇒ 所有状态(`_events` / `_summons`)都是**实例私有**的,
//   **不需要加锁**。
//   ⚠️ 唯一跨线程的东西是 `sGameEventMgr->IsActiveEvent/StopEvent` 与
//      `BroadcastScreenMessage`(全局广播), 两者都是核心/框架自带的线程安全接口
//      ⇒ 本文件不引入任何共享可变状态(这是与 ArenaDuel 的关键区别: 那边有跨图共享的报名表)。
// ==================================================================================================

#include "SACity.h"

#include <string>

#include "BattlegroundSA.h"
#include "Chat.h"
#include "Creature.h"
#include "CreatureAI.h"
#include "EventMap.h"
#include "GameEventMgr.h"
#include "GameObject.h"
#include "Log.h"
#include "MotionMaster.h"
#include "Object.h"
#include "Random.h"
#include "ScriptMgr.h"
#include "ScriptedCreature.h"
#include "SharedDefines.h"
#include "Unit.h"
#include "WorldPacket.h"
#include "WorldSessionMgr.h"

namespace
{
    // ----------------------------------------------------------------------------------------------
    // 旧 `World::SendScreenMessage(std::string)`(旧核心自加方法) —— 全服中央刷屏
    //
    // 等价复刻: 组一个 `CHAT_MSG_RAID_BOSS_EMOTE / LANG_UNIVERSAL` 的聊天包, 空发送者, 全服广播。
    // (与 47a `CustomEvent::BroadcastScreenMessage`、47b-2 `UnknownBG::BroadcastScreenMessage`、
    //  本序位 `ArenaDuel::BroadcastScreenMessage` 逐字同款 —— 这是"旧核心全局工具的等价物",
    //  **不是**跨模块业务接缝, 故各处各留一份。)
    // ----------------------------------------------------------------------------------------------
    void BroadcastScreenMessage(std::string const& text)
    {
        if (text.empty())
            return;

        WorldPacket data;
        ChatHandler::BuildChatPacket(data, CHAT_MSG_RAID_BOSS_EMOTE, LANG_UNIVERSAL,
                                     static_cast<WorldObject const*>(nullptr),
                                     static_cast<WorldObject const*>(nullptr), text);
        sWorldSessionMgr->SendGlobalMessage(&data);
    }
}

// ==================================================================================================
// 旧 `SAScripts.cpp:6-15` 的 5 个门/物体 id 常量(逐字保留)
// ==================================================================================================
#define GATE_1_R    450011
#define GATE_1_L    450013
#define GATE_2_R    450012
#define GATE_2_L    450014
#define GATE_3      450015
#define MAIN_GATE   192549

// 旧 `SAScripts.cpp:13-15` 的三个召唤点(逐字保留)
// ⚠️ 旧核心写的是 `const Position SummonPos1 = {...}`(非 static)。新核心的 `Position`
//    有 4 参构造函数 ⇒ 花括号初始化走构造函数, 语义一致。这里加 `constexpr` **不行**
//    (`Position` 的构造函数不是 constexpr), 故保持 `const`。
Position const SummonPos1 = { 1509.24f, -35.67f, 4.51f, 3.25f };
Position const SummonPos2 = { 1297.13f, -63.91f, 34.05f, 3.25f };
Position const SummonPos3 = { 1210.07f, -70.68f, 70.09f, 3.25f };

// 旧 `SAScripts.cpp:17-21`
enum EventsSummon
{
    EVENT_SUMMON = 1,
    EVENT_NOTICE,
};

// --------------------------------------------------------------------------------------------------
// 旧 `SATrigger::SATriggerAI`(旧 `SAScripts.cpp:27-135`)
// --------------------------------------------------------------------------------------------------
class SATriggerAI : public CreatureAI
{
public:
    explicit SATriggerAI(Creature* creature) : CreatureAI(creature), _summons(me) { }

    // 旧 `SATriggerAI::Reset()`(旧 :36-65)
    // ★ 无任何守卫 —— 每次刷新都会真的召唤 31 个对象(见文件头"可达性判定"②)。
    void Reset() override
    {
        _summons.DespawnAll();
        _events.Reset();

        for (uint8 i = 0; i < BG_SA_BOAT_ONE; i++)
        {
            // 纯写法改写(无行为差异): 旧核心每行都重复写 `BG_SA_ObjSpawnlocs[i][0..3]`,
            // 单行超过 120 列(本仓 CI 的硬规则) ⇒ 取一次行指针, 四个坐标值不变。
            float const* loc = BG_SA_ObjSpawnlocs[i];

            if (BG_SA_ObjEntries[i] == 190722)
                me->SummonGameObject(GATE_1_R, loc[0], loc[1], loc[2], loc[3], 0, 0, 0, 0, 0);
            else if (BG_SA_ObjEntries[i] == 190723)
                me->SummonGameObject(GATE_2_R, loc[0], loc[1], loc[2], loc[3], 0, 0, 0, 0, 0);
            else if (BG_SA_ObjEntries[i] == 190724)
                me->SummonGameObject(GATE_1_L, loc[0], loc[1], loc[2], loc[3], 0, 0, 0, 0, 0);
            else if (BG_SA_ObjEntries[i] == 190726)
                me->SummonGameObject(GATE_2_L, loc[0], loc[1], loc[2], loc[3], 0, 0, 0, 0, 0);
            else if (BG_SA_ObjEntries[i] == 190727)
                me->SummonGameObject(GATE_3, loc[0], loc[1], loc[2], loc[3], 0, 0, 0, 0, 0);
            else
                me->SummonGameObject(BG_SA_ObjEntries[i], loc[0], loc[1], loc[2], loc[3], 0, 0, 0, 0, 0);
        }

        for (uint8 i = BG_SA_PORTAL_DEFFENDER_BLUE; i < BG_SA_BOMB; i++)
        {
            float const* loc = BG_SA_ObjSpawnlocs[i];
            me->SummonGameObject(BG_SA_ObjEntries[i], loc[0], loc[1], loc[2], loc[3], 0, 0, 0, 0, 0);
        }

        for (uint8 i = 0; i < BG_SA_DEMOLISHER_5; i++)
        {
            float const* loc = BG_SA_NpcSpawnlocs[i];
            me->SummonCreature(BG_SA_NpcEntries[i], loc[0], loc[1], loc[2], loc[3],
                               TEMPSUMMON_TIMED_DESPAWN, 30 * MINUTE * IN_MILLISECONDS);
        }

        // ★ 已修复(2026-09-19 编译反馈 C2665): 新核心 `EventMap::ScheduleEvent` 的第二参是
        //   `Milliseconds`(`std::chrono::milliseconds`), 其从整数的转换构造是 **explicit**
        //   ⇒ 旧核心那种"传裸整数毫秒"的写法不再隐式成立。核心自己的惯用写法是 chrono 字面量
        //   (`ScheduleEvent(EVENT_X, 5s)` / `0ms`, 见 pet_shaman.cpp / boss_hakkar.cpp;
        //   `Duration.h` 里 `using namespace std::chrono_literals;` 是全局的)。
        //   ⚠️ 换算:**`IN_MILLISECONDS = 1000`(Common.h:53)** ⇒
        //      旧 `150 * IN_MILLISECONDS` = 150000 ms = **150 秒**; 旧 `30 * IN_MILLISECONDS` = **30 秒**。
        //      (原先文件头 (b) 把它们读成 150 ms / 30 ms, 是**误读** —— 见下方 (b) 的勘误。)
        _events.ScheduleEvent(EVENT_SUMMON, 150s);
        _events.ScheduleEvent(EVENT_NOTICE, 30s);
    }

    // 旧 `SATriggerAI::SummonCorpseCreature()`(旧 :67-95)
    //
    // ⚠️ `MAIN_GATE`(192549)在旧文件里被 `#define` 了但**从未使用**(逐字保留宏, 不迁引用)。
    //    同理 `GATE_2_R`/`GATE_2_L`/`GATE_3` 只用在这里, `GATE_1_R`/`GATE_1_L` 在两处用。
    void SummonCorpseCreature()
    {
        GameObject* gate_1_r = me->FindNearestGameObject(GATE_1_R, 1000.0f);
        GameObject* gate_1_l = me->FindNearestGameObject(GATE_1_L, 1000.0f);
        GameObject* gate_2_r = me->FindNearestGameObject(GATE_2_R, 1000.0f);
        GameObject* gate_2_l = me->FindNearestGameObject(GATE_2_L, 1000.0f);
        GameObject* gate_3 = me->FindNearestGameObject(GATE_3, 1000.0f);

        if (!gate_1_r || !gate_1_l || !gate_2_r || !gate_2_l || !gate_3)
            return;

        // 逐字保留旧核心的判据: "任一扇没被打掉" ⇒ 在该段的召唤点放僵尸。
        // (旧核心用 `!= GO_DESTRUCTIBLE_DESTROYED || ...`, 语义 = "不是两扇都倒了")
        //
        // 纯写法改写(无行为差异): 旧核心把两个 `GetDestructibleState()` 比较写在**同一行**,
        // 单行超过 120 列(本仓 CI 的硬规则) ⇒ 先取两个 bool 再 `||`, 求值顺序与短路语义不变。
        bool const gate1Standing =
            gate_1_r->GetDestructibleState() != GO_DESTRUCTIBLE_DESTROYED ||
            gate_1_l->GetDestructibleState() != GO_DESTRUCTIBLE_DESTROYED;
        bool const gate2Standing =
            gate_2_r->GetDestructibleState() != GO_DESTRUCTIBLE_DESTROYED ||
            gate_2_l->GetDestructibleState() != GO_DESTRUCTIBLE_DESTROYED;

        if (gate1Standing)
        {
            if (Creature* summon = me->SummonCreature(CorpseCreature_ENTRY, SummonPos1,
                                                      TEMPSUMMON_TIMED_DESPAWN,
                                                      10 * MINUTE * IN_MILLISECONDS))
                summon->AI()->DoAction(1);
        }
        else if (gate2Standing)
        {
            if (Creature* summon = me->SummonCreature(CorpseCreature_ENTRY, SummonPos2,
                                                      TEMPSUMMON_TIMED_DESPAWN,
                                                      10 * MINUTE * IN_MILLISECONDS))
                summon->AI()->DoAction(2);
        }
        else if (gate_3->GetDestructibleState() != GO_DESTRUCTIBLE_DESTROYED)
        {
            if (Creature* summon = me->SummonCreature(CorpseCreature_ENTRY, SummonPos3,
                                                      TEMPSUMMON_TIMED_DESPAWN,
                                                      10 * MINUTE * IN_MILLISECONDS))
                summon->AI()->DoAction(3);
        }
    }

    // 旧 `SATriggerAI::JustSummoned(Creature*)`(旧 :97-101)
    void JustSummoned(Creature* summon) override
    {
        summon->SetReactState(REACT_PASSIVE);
        _summons.Summon(summon);
    }

    // 旧 `SATriggerAI::SummonedCreatureDies(Creature*, Unit*)`(旧 :103-106)
    void SummonedCreatureDies(Creature* summon, Unit* /*killer*/) override
    {
        _summons.Despawn(summon);
    }

    // 旧 `SATriggerAI::UpdateAI(uint32)`(旧 :108-134)
    void UpdateAI(uint32 diff) override
    {
        _events.Update(diff);

        switch (_events.ExecuteEvent())
        {
            case EVENT_SUMMON:
                // ★ 判重 + 停活动: **不在** `IsActiveEvent` 守卫内(见文件头"可达性判定"④)。
                //   语义 = "我身边 5 码内已经有僵尸 ⇒ 这一轮围城结束了, 清场并停掉事件 80"。
                if (Creature* corpse = me->FindNearestCreature(CorpseCreature_ENTRY, 5.0f))
                {
                    _summons.DespawnAll();
                    // 旧 `StopEvent(EVENT_ID_SA, false, false)` 的第三参是默认值 ⇒ 两参等价(见文件头 #2)。
                    sGameEventMgr->StopEvent(uint16(EVENT_ID_SA), false);
                    break;      // ⚠️ 注意: 这一支**不重排** EVENT_SUMMON ⇒ tick 循环就此停止
                }

                if (sGameEventMgr->IsActiveEvent(EVENT_ID_SA))
                    SummonCorpseCreature();

                _events.ScheduleEvent(EVENT_SUMMON, 1s);
                break;
            case EVENT_NOTICE:
                // `30 * IN_MILLISECONDS` = 30 秒(不是 30 毫秒 —— `IN_MILLISECONDS = 1000`)。
                // ★ 文件头 (b) 那条"已知差异"已于 2026-09-19 勘误撤销: 按正确单位读, 本句文案与
                //   时间线自洽(30 s 播报"两分钟后出现", 150 s 开始放僵尸), 不存在笔误。
                BroadcastScreenMessage("[僵尸围城]僵尸两分钟后出现，请做好准备！");
                break;
            default:
                break;
        }
    }

private:
    // 旧 `SummonList Summons;` + `EventMap events;`(旧 :29-30)。
    // 加 `_` 前缀 + 私有化, 与 47a/47b-1/47b-2 的成员命名惯例一致(纯改名, 无行为差异)。
    SummonList _summons;
    EventMap   _events;
};

// 旧 `SATrigger`(旧 `SAScripts.cpp:23-141`)
// ★ 脚本名 "SATrigger" 逐字保留(线上 `creature_template.ScriptName`), 见文件头。
class ZhInstanceSATrigger_CreatureScript : public CreatureScript
{
public:
    ZhInstanceSATrigger_CreatureScript() : CreatureScript("SATrigger") { }

    CreatureAI* GetAI(Creature* creature) const override
    {
        return new SATriggerAI(creature);
    }
};

// 旧 `SAScripts.cpp:144-147`
enum EventsCorpseCreature
{
    EVENT_CHECK_DISTANCE = 1,
};

// --------------------------------------------------------------------------------------------------
// 旧 `CorpseCreature::CorpseCreatureAI`(旧 `SAScripts.cpp:153-213`)
//
// ⚠️ 旧核心这里声明了 `SummonList Summons;` + 构造初始化 `Summons(me)`, 但**全文件从未使用**
//    (既没有 `Summons.Summon` 也没有 `Despawn*`) ⇒ 不迁移, 理由同 47b-2 对 `UkBGTriggerAI`
//    那个同名成员的处理: 保留一个"看起来有共享状态"的空容器只会误导后人。
// --------------------------------------------------------------------------------------------------
class CorpseCreatureAI : public CreatureAI
{
public:
    explicit CorpseCreatureAI(Creature* creature) : CreatureAI(creature) { }

    // 旧 `CorpseCreatureAI::Reset()`(旧 :161-165)
    // 由 `UnitAI::InitializeAI()`(`if (!me->isDead()) Reset();`)与 `Creature::Respawn()` 驱动。
    void Reset() override
    {
        _events.Reset();
        _events.ScheduleEvent(EVENT_CHECK_DISTANCE, 0ms);
    }

    // 旧 `CorpseCreatureAI::LoadPath(uint32)`(旧 :167-172)
    // 三个调用的顺序不能换: 先设 `m_path_id`, 再设默认移动类型, 最后才 `Initialize()`
    // (`Initialize()` 会按 `m_defaultMovementType` 创建移动生成器 ⇒ 顺序反了就装上错误的生成器)。
    void LoadPath(uint32 pathId)
    {
        me->LoadPath(pathId);
        me->SetDefaultMovementType(WAYPOINT_MOTION_TYPE);
        me->GetMotionMaster()->Initialize();
    }

    // 旧 `CorpseCreatureAI::DoAction(int32)`(旧 :174-190)
    // 三条分支分别对应"第 1/2/3 道门未破"时该走哪一段巡逻路线(由 `SATriggerAI` 传入 1/2/3)。
    void DoAction(int32 param) override
    {
        switch (param)
        {
            case 1:
                LoadPath(urand(1, 6));
                break;
            case 2:
                LoadPath(urand(7, 8));
                break;
            case 3:
                LoadPath(9);
                break;
            default:
                break;
        }
    }

    // 旧 `CorpseCreatureAI::UpdateAI(uint32)`(旧 :192-212)
    // ★ 无守卫: 5 码内有"可破坏建筑"且它还没倒 ⇒ 撞上去(5555) + 自爆(64228) + 自毁。
    void UpdateAI(uint32 diff) override
    {
        _events.Update(diff);

        switch (_events.ExecuteEvent())
        {
            case EVENT_CHECK_DISTANCE:
                if (GameObject* gate = me->FindNearestGameObjectOfType(GAMEOBJECT_TYPE_DESTRUCTIBLE_BUILDING, 5.0f))
                {
                    if (gate->GetDestructibleState() != GO_DESTRUCTIBLE_DESTROYED)
                    {
                        me->CastSpell(gate, 5555, true);
                        DoCast(64228);
                        // 旧 `me->setDeathState(JUST_DIED, true)` —— 新核心的 `DeathState` 是
                        // `enum class`(Unit.h:202-209), 枚举值改名为 `JustDied`(首字母大写)。
                        me->setDeathState(DeathState::JustDied, true);
                    }
                }

                _events.ScheduleEvent(EVENT_CHECK_DISTANCE, 1s);
                break;
            default:
                break;
        }
    }

private:
    // 旧 `EventMap events;`(旧 :156) —— 私有化 + `_` 前缀(纯改名)。
    EventMap _events;
};

// 旧 `CorpseCreature`(旧 `SAScripts.cpp:149-219`)
// ★ 脚本名 "CorpseCreature" 逐字保留(线上 `creature_template.ScriptName`), 见文件头。
class ZhInstanceCorpseCreature_CreatureScript : public CreatureScript
{
public:
    ZhInstanceCorpseCreature_CreatureScript() : CreatureScript("CorpseCreature") { }

    CreatureAI* GetAI(Creature* creature) const override
    {
        return new CorpseCreatureAI(creature);
    }
};

// --------------------------------------------------------------------------------------------------
// 旧 `AddSC_SATrigger()`(旧 `SAScripts.cpp:222-226`)
//
// ⚠️ 旧函数名 `AddSC_SATrigger` 只提到一个脚本, 但它 `new` 了**两个** ⇒ 本模块按内容命名
//    (`AddSC_zh_instance_sacity`), 与 ScriptLoader.cpp 的注释一一对应。
// --------------------------------------------------------------------------------------------------
void AddSC_zh_instance_sacity()
{
    new ZhInstanceSATrigger_CreatureScript();
    new ZhInstanceCorpseCreature_CreatureScript();
}
