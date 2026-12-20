// ==================================================================================================
// mod-zh-instance / B5 · 序位 46 Challenge(闯关模式)—— 头文件
//
// ⚠️ 本文件是**序位 46 的一半**: 旧核心把 `Challenge/` 目录下的两个小功能合起来算一个序位
//    (challenge.cpp 388 行 + stage.cpp 198 行 = 586 行, 加上两个 .h 共 653 行)。
//    挑战模式(选难度进本)在 Challenge.h / Challenge.cpp; 闯关模式(逐关召唤/通关)在本文件。
//
// 旧核心位置: xiaohuaiazcore/src/server/scripts/Custom/Challenge/stage.{h,cpp}
//             + DataLoader.cpp:226 `sStage->Load()`
//
// --------------------------------------------------------------------------------------------------
// 玩法(闯关模式)
//
//   一个对话 NPC(`creature_template.ScriptName = 'StageNPC'`)充当"关卡台":
//     * 对话时: 若 `Switch(ST_STAGE)` 的**第 1 个**字段配了事件 ID 且该事件当前未开启
//       ⇒ 提示"当前时间不允许挑战！"并结束; 否则当 `summonsClear && stage <= 配置条数` 时给出
//       两个条目 —— "挑战等级:N"(刷新用) 与 该关的菜单文本(点击=开始本关)。
//     * 点"开始本关": `creature->SummonCreatureGroup(该关的召唤生物组ID)`, 并把 summonsClear 置假。
//     * 召出来的生物随机游走(`MoveRandom(5.0f)`)并被 AI 记进 `SummonList`。
//     * 每死一只: 全屏喊一次"挑战等级：N"; 全部清空后 ⇒ 在**击杀者脚下**召唤该关的通关物体、
//       `stage++`、`summonsClear` 恢复为真(可以点下一关)。
//     * 玩家进"闯关地图"时(`Switch(ST_STAGE)` 第 2 个字段配的地图 ID):
//         人数 > 第 4 个字段 ⇒ 直接送回墓地(拒绝);
//         人数 == 1        ⇒ 把第 3 个字段配的 NPC(150 码内最近的一个)的 AI **重置**(回到第 1 关)。
//
// --------------------------------------------------------------------------------------------------
// 旧核心侵入面(逐条 -> 新落点; 详见 StageHooks 段与 features.txt 序位 46)
//
//   旧调用点                                                    | 新落点
//   ------------------------------------------------------------|----------------------------------
//   DataLoader.cpp:226  sStage->Load()                          | WorldScript::
//   stage.cpp:68  class StageNPC : CreatureScript("StageNPC")   |  OnLoadCustomDatabaseTable
//     :73  OnGossipHello / :97 OnGossipSelect                   | CreatureScript("StageNPC")
//     :110 StageNPCAI(SummonList / JustSummoned / Reset /       |  同名同钩子 + GetAI()
//          MoveInLineOfSight / SummonedCreatureDies)            |
//   stage.cpp:159 StagePlayerScript::OnMapChanged              | PlayerScript::OnPlayerMapChanged
//   Creature.h:459-460 uint32 stage / bool summonsClear         | 本模块自管 `_creatureState`
//                                                              |   (Creature* 索引 + 锁)
//
// --------------------------------------------------------------------------------------------------
// ★ 已知差异 / 需要说明的处
//
//   [1] 旧 `Creature::stage`(uint32) 与 `Creature::summonsClear`(bool) 是两个**挂在 Creature 上的
//       自定义字段**, 新核心没有 ⇒ 本模块用 `_creatureState`(Creature* 索引)代替。
//       旧核心这两个字段是**无初值的裸成员**(旧 Creature.h:459-460), 只靠 `AI()->Reset()` 在
//       `Creature::Respawn()` 里初始化 ⇒ 实际可观测的初值永远是 `{stage = 1, summonsClear = true}`。
//       本模块的 `GetCreatureState()` 对"查不到"的一律返回这个默认值(懒初始化),
//       所以**即使 `Reset()` 没被调到, 行为也与旧核心一致**。
//   [2] 旧 `me->MonsterSay(text, LANG_UNIVERSAL, 0)` 在新核心的等价物是
//       `Unit::Say(std::string_view, Language, WorldObject const* target = nullptr)`
//       (新核心把 `WorldObject::MonsterSay` 家族并进了 `Unit::Say`)。参数逐位对应。
//   [3] 旧 `killer->GetPositionX()` 在 `killer == nullptr` 时是**空指针解引用**。钩子签名
//       `SummonedCreatureDies(Creature* summon, Unit* killer)` 明确允许 killer 为空
//       (生物被脚本 despawn / 掉出世界时)。本模块换成"killer 为空则退回到**尸体自己**的位置" ——
//       正常路径(玩家/宠物打死)完全一致, 只把崩溃改成不崩。属"必然不工作"那一类, 该修。
//   [4] 旧 `creature->SummonCreatureGroup(...)` 取的是 `WorldObject::SummonCreatureGroup`
//       (不是 `Map::SummonCreatureGroup`), 新旧核心该函数的实现**逐字相同**
//       (都查 `sObjectMgr->GetSummonGroup(GetEntry(), SUMMONER_TYPE_CREATURE, group)`)
//       ⇒ 直接调用, 无差异。注意参数是 `uint8 group`(`GetSumId` 返回 uint32, 需显式收窄)。
//   [5] `Stage::GetSumId` 找不到时返回 **1**(不是 0) —— 旧核心原样, 逐字保留。
//       这意味着"配置里没有这个关卡"时会去召唤**第 1 组**, 而不是什么都不召唤。
//   [6] 旧 `StagePlayerScript::OnMapChanged` 里 `count > size` 用的 `size` 是 `atoi()` 的结果赋给
//       uint32 ⇒ 配置写成负数时会变成一个巨大的上限(等于放行)。逐字保留(收窄成 uint32)。
//   [7] 旧 `StageNPCAI::MoveInLineOfSight(Unit*)` 是**空 override** —— 有意让这个 NPC 不主动
//       进战(它站在旁边当关卡台)。逐字保留, 并写明它是"故意为空"而不是漏写。
//   [8] 旧 `StageNPC::OnGossipSelect` 里 `action == GOSSIP_ACTION_INFO_DEF + 1` 只是**重新弹一次
//       菜单**(等于"刷新"); 其余 action(含 `GOSSIP_ACTION_INFO_DEF`)都走"开始本关"。
//       注意旧核心**没有** `GOSSIP_SENDER` / `sender` 校验 ⇒ 逐字保留(同 Challenge.h [已知差异 7])。
//
// --------------------------------------------------------------------------------------------------
// ★ 线程安全
//
//   1) 配置 `_stageVec`: `Load()` 在世界初始化(单线程)写入, 之后只读; 读写都用 `_dataMutex`。
//   2) 逐生物状态 `_creatureState`: 由"生物自己的地图线程"读写(AI 回调 + `OnMapChanged` 里的
//      `AI()->Reset()`) —— 同一只生物只会在它所在的那张图的线程上被碰, 但**同一进程里有多张图
//      并行** ⇒ 仍然要用 `_stateMutex` 保护(house style 同序位 43/44 的 Map* 状态表)。
//   3) 锁的嵌套方向: 本模块固定"先 `_stateMutex` 后 `_dataMutex`", 且 `_dataMutex` 的临界区里
//      **不回调、不发包**。`GetSumId` / `GetGobId` / `GetDescription` 只取 `_dataMutex` 做一次
//      线性扫描 ⇒ 可以从别处直接调。
//   4) 所有会发包 / 遍历地图 / 召唤的操作(发 gossip、`SummonCreatureGroup`、`RepopAtGraveyard`、
//      `FindNearestCreature`)一律在锁外做。
//   5) 生物离开世界时(`AllCreatureScript::OnCreatureRemoveWorld`)清掉它的状态, 不留 Creature* 悬空键
//      (否则地址被新建的生物复用时, 新生物会"继承"上一只的关卡进度)。
// ==================================================================================================

#ifndef MODZH_INSTANCE_STAGE_H__
#define MODZH_INSTANCE_STAGE_H__

#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "Define.h"

class Creature;
class Player;

// --------------------------------------------------------------------------------------------------
// `_副本_闯关模式` 的一行(4 列)
// --------------------------------------------------------------------------------------------------
// ⚠️ 字段名与**旧核心源码**逐字一致(旧 stage.h:1-7 的 `StageTemplate`)。
struct StageTemplate
{
    uint32      stageRank{0};          // 关卡ID        (旧成员名 `stageRank`)
    uint32      summonsGroupId{0};     // 召唤生物组ID  (旧成员名 `summonsGroupId`)
    uint32      rewardGameobjectId{0}; // 通关召唤物体ID(旧成员名 `rewardGameobjectId`)
    std::string description;           // 菜单文本      (旧成员名 `description`)
};

class Stage
{
public:
    static Stage* instance()
    {
        static Stage instance;
        return &instance;
    }

    // ---- 配置装载(旧 DataLoader.cpp:226 sStage->Load())----
    void Load();

    // ---- 配置查询(旧 GetSumId / GetGobId / GetDescription)----
    //   ⚠️ `GetSumId` 查不到返回 1 / `GetGobId` 查不到返回 0 / `GetDescription` 查不到返回 ""
    //      —— 三个默认值都与旧核心逐字一致(见文件头 [已知差异 5])。
    uint32      GetSumId(uint32 stage) const;
    uint32      GetGobId(uint32 stage) const;
    std::string GetDescription(uint32 stage) const;

    // ---- 逐生物状态(旧 `Creature::stage` / `Creature::summonsClear`)----
    struct CreatureState
    {
        uint32 stage{1};             // 旧 `Creature::stage`(Reset 后为 1)
        bool   summonsClear{true};   // 旧 `Creature::summonsClear`(Reset 后为 true)
    };

    // 查不到时返回 {1, true}(与旧核心"Respawn 时 AI()->Reset() 之后的取值"一致, 见文件头 [1])
    CreatureState GetCreatureState(Creature* creature) const;
    void          SetCreatureStage(Creature* creature, uint32 stage);
    void          SetCreatureSummonsClear(Creature* creature, bool clear);
    // 旧 `StageNPCAI::Reset()`: `summonsClear = true; stage = 1; Summons.DespawnAll();`
    //   本方法只负责前两项(状态), `Summons.DespawnAll()` 由 AI 自己做。
    void          ResetCreatureState(Creature* creature);
    // 新架构新增: 生物离开世界时丢弃它的状态键(见文件头 ★ 线程安全第 5 条)。
    void          OnCreatureRemoveWorld(Creature* creature);

    // ---- 对话 NPC(旧 StageNPC::OnGossipHello / OnGossipSelect)----
    bool OnGossipHello(Player* player, Creature* creature);
    bool OnGossipSelect(Player* player, Creature* creature, uint32 sender, uint32 action);

    // ---- 进图(旧 StagePlayerScript::OnMapChanged)----
    void OnPlayerMapChanged(Player* player);

private:
    Stage() = default;

    // **调用方需持 `_dataMutex`**
    StageTemplate const* FindTemplate(uint32 stage) const;
    // **调用方需持 `_stateMutex`**
    CreatureState& GetOrCreateState(Creature* creature);

    std::vector<StageTemplate> _stageVec;   // `_副本_闯关模式`
    mutable std::mutex         _dataMutex;

    std::unordered_map<Creature*, CreatureState> _creatureState;
    mutable std::mutex                           _stateMutex;
};

#define sStage Stage::instance()

#endif // MODZH_INSTANCE_STAGE_H__
