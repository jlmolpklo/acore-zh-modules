// ==================================================================================================
// mod-zh-instance / B5 · 序位 44 Deadline(限时模式)—— 头文件
//
// 旧核心位置: xiaohuaiazcore/src/server/scripts/Custom/Deadline/Deadline.{h(30),cpp(169)}
//             + DataLoader.cpp:236 一行 `sDeadline->Load()`
//
// 玩法: 给"配置了限时"的副本挂一个倒计时。
//   * 玩家**首次**进入某张图时, 若该 地图+难度(+挑战等级) 在 `_副本_限时模式` 里有行,
//     就把表里的 `时间`(分钟) 转成毫秒开始倒计时, 并广播"限时开始" + 把剩余分钟数写进
//     世界状态(事件状态ID);
//   * 每张地图的每次 Update 扣减; 跨过整分钟时刷新世界状态 + 广播"剩余 N 分钟"(受
//     `ST_DEADLINE_TIME_NOTICE` 开关控制);
//   * 倒计时 < 0 ⇒ 标记失败, 广播"限时失败" + 世界状态清零;
//   * 击杀 `通关需击杀生物ID` ⇒ 给击杀者(或其队伍)发 `通关奖励模板ID`, 在尸体位置召唤
//     `通关召唤物体ID`, 广播"通关成功"。
//
// --------------------------------------------------------------------------------------------------
// 旧核心侵入面(逐条 -> 新落点; 详见 DeadlineHooks.cpp 文件头与 features.txt 序位 44)
//
//   旧调用点                                            | 新落点
//   ----------------------------------------------------|---------------------------------------------
//   DataLoader.cpp:236      sDeadline->Load()            | WorldScript::OnLoadCustomDatabaseTable
//   Map.cpp:519             sDeadline->SetActive(this)   | PlayerScript::OnPlayerMapChanged 末尾
//     (在 Map::AddPlayerToMap 里,                    |   ⚠️ 顺序敏感, 见下 "★ 为什么 SetActive 挂在
//      sScriptMgr->OnPlayerEnterMap 之后)             |      OnPlayerMapChanged 的末尾"
//   Map.cpp:856-878 倒计时 tick(在 Map::Update 里,   | AllMapScript::OnMapUpdate + 模块自管状态
//      `sScriptMgr->OnMapUpdate` 之后)                |
//   Deadline.cpp:128 DeadlineKill::OnCreatureKill     | PlayerScript::OnPlayerCreatureKill
//                                                        + OnPlayerCreatureKilledByPet(见下 ★)
//   Deadline.cpp:143 DeadlineKill::OnMapChanged       | PlayerScript::OnPlayerMapChanged
//
// --------------------------------------------------------------------------------------------------
// ★ 本序位的核心难点: 旧核心的"限时状态"是挂在 `Map` 上的 4 个自定义字段
//
//   旧核心给 Map 加了(旧 Map.h:282-285):
//       int32 countDown = 0;                              // 剩余毫秒(可为负 = 已失败)
//       bool  deadlineActive = false;
//       bool  deadlineFailed = false;
//       int32 minuteCountDown = 60 * IN_MILLISECONDS;     // 距下次"整分钟播报"还剩多少毫秒
//   新核心的 Map 没有这些字段, 且本项目的铁律是**核心零改动**(不给 Map 加字段)
//   ⇒ 本模块自管一份"按 Map 实例索引"的状态表(与序位 21 ZoneAura 的计时器表同款手法)。
//
//   * 一个 `Map*` = 一个副本实例 ⇒ 语义与"字段挂在 Map 上"逐字等价(玩家人人不同的队伍
//     进的是不同的实例, 倒计时互不影响);
//   * Map 销毁时在 `AllMapScript::OnDestroyMap` 里 erase(析构时 `Map*` 仍有效);
//   * 极端情况(进程直接退出)可能残留若干条目, 只是几个 POD, 无实际影响。
//
//   ⚠️ `minuteCountDown` 的初值是 `60 * IN_MILLISECONDS` —— 不是 0。旧核心的语义是
//      "激活后的第一个整分钟到达时才播报", 而不是"进图立刻播报一次"。逐字保留。
//      另注: 旧核心的 `SetActive` **不重置** `minuteCountDown`(只在整分钟播报后重置)
//      ⇒ 同一张图先失败、后来被清空状态再激活时, 第一次播报的时机由残留值决定。逐字保留。
//
// --------------------------------------------------------------------------------------------------
// ★ 为什么 `SetActive` 挂在 `OnPlayerMapChanged` 的**末尾**(而不是 AllMapScript::OnPlayerEnterAll)
//
//   旧核心 `Map::AddPlayerToMap`(旧 Map.cpp:519) 的调用顺序是:
//       sScriptMgr->OnPlayerEnterMap(this, player);   // ① 里面先 AllMapScript::OnPlayerEnterAll,
//                                                     //    再 PlayerScript::OnMapChanged
//       sDeadline->SetActive(this);                   // ②
//   新核心 `ScriptMgr::OnPlayerEnterMap`(AllMapScript.cpp:184-193) 的顺序与旧核心**完全一致**
//   (先 `CALL_ENABLED_HOOKS(AllMapScript, ALLMAPHOOK_ON_PLAYER_ENTER_ALL)` 再
//     `ExecuteScript<PlayerScript>(OnPlayerMapChanged)`), 但 Map::AddPlayerToMap 里那行
//   `SetActive` 在新核心没有对应位置。
//
//   若把 `SetActive` 放进 `AllMapScript::OnPlayerEnterAll`, 它就**跑到了** `OnPlayerMapChanged`
//   的前面 ⇒ 玩家进图时会多出一次"剩余 N 分钟"播报(旧 OnMapChanged 在 `countDown == 0` 时
//   直接 return, 而现在 countDown 已经被激活成非 0 了)。
//   把它挂在 `OnPlayerMapChanged` 的**末尾**, 则本模块内部顺序与旧核心逐字一致:
//       ① [旧 OnMapChanged 体] —— 此时还没激活, `countDown == 0` ⇒ 直接 return(与旧核心相同)
//       ② [SetActive]         —— 激活 + 播报"限时开始"
//   而 `OnPlayerMapChanged` 的产生点与旧 `OnMapChanged` 完全一致(`ScriptMgr::OnPlayerEnterMap`),
//   且该分发在核心全仓**只有这一处**(AllMapScript.cpp:193) ⇒ 一一对应, 没有漏调/多调。
//
// --------------------------------------------------------------------------------------------------
// ★ 旧核心只有一条击杀路径, 新核心拆成了两条(必须两条都接)
//
//   旧核心 `Unit::Kill`(旧 Unit.cpp:16894 与 :16915)在**宠物/图腾击杀**与**玩家直接击杀**
//   两种情况下都会调 `sScriptMgr->OnCreatureKill(ownerOrKiller, killedCre)`
//   ⇒ 旧 DeadlineKill::OnCreatureKill 在"宠物打死目标怪"时同样发奖。
//   新核心把这两条路拆成了两个钩子:
//       Unit.cpp:14242  直接击杀  -> PlayerScript::OnPlayerCreatureKill
//       Unit.cpp:14046  宠物/图腾 -> PlayerScript::OnPlayerCreatureKilledByPet
//   ⇒ 本模块**两个钩子都接, 都转发到同一个 `OnCreatureKill`**, 才能保住旧行为。
//   (只接前者会造成"用宠物打死 BOSS 拿不到通关奖励"—— 静默的功能缺失。)
//
// --------------------------------------------------------------------------------------------------
// ★ 已知差异(无法在"核心零改动"下等价实现, 逐条注明)
//
//   [1] ~~`副本挑战等级`(旧 `Map::challengeLv`, 在旧 `InstanceMap::AddPlayerToMap` 里由
//       **第一个进本的玩家**的 `player->ChallengeLv` 赋值)是新核心没有的概念
//       ⇒ 本模块对它一律按 **0** 参与匹配(与 combat 序位 26 CreatureMod / instance 序位 43
//       MapMod 的处置完全一致): 表里 `副本挑战等级 != 0` 的行**不会命中**。
//       序位 46 Challenge 落地后应由它提供"当前挑战等级"的取值口。~~
//       → ✅ **2026-09-19 已闭环**: 新核心仍然没有这个字段, 但值已由 **mod-zh-base 的中立注册表**
//       接回来 —— `sCF->GetMapChallengeLevel(Map*)`(序位 46 Challenge 注册, 未注册时返回 0)。
//       本模块的 4 个消费点(SetActive / Reward / SetWorldState 的匹配 + OnCreatureKill 的匹配)
//       已全部改读它 ⇒ 表里 `副本挑战等级 != 0` 的行现在会正常命中。
//       ⚠️ 关掉 Challenge 模块(`-DDISABLED_AC_MODULES`)⇒ 提供器未注册 ⇒ 恒返回 0 ⇒
//          行为与迁移前完全一致(回到"只命中 `副本挑战等级 == 0` 的行")。
//       ⚠️ 取值一律在**任何模块锁之外**(`FindTemplate` 改成收参数, 见其声明处的注释)。
//   [2] 失败那一刻的"提前 return": 旧核心 tick 在 `countDown < 0` 分支里 `return` 掉
//       `Map::Update` 的**剩余语句**(同一次 Update 里的 `sEvent->Update` / 竞技场 / 区域光环
//       计时器都不再执行)。新架构的 tick 跑在 `AllMapScript::OnMapUpdate` 钩子里, 钩子返回后
//       核心必然继续执行其后的语句 ⇒ **这一次多跑的更新无法阻止**。
//       影响面: 只在"倒计时失败的那一 tick"多跑一次事件/竞技场/区域光环更新, 可忽略。
//   [3] `SetActive` 里那两行被注释掉的难度检查
//         //if (map->GetDifficulty() != DUNGEON_DIFFICULTY_HEROIC)
//             //return;
//       旧核心是注释状态(限时对所有难度都生效) ⇒ 本模块**不实现难度门控**, 逐字保留该状态。
//   [4] `Reward()` 与 `OnCreatureKill()` 的两处匹配条件不对称(旧核心原样):
//         Reward()        判 地图ID + 挑战等级 + 难度;
//         OnCreatureKill() 只判 生物ID + 挑战等级(既不看地图也不看难度)。
//       ⇒ 在"多张图共用一个 killedEntry"的配置下, 击杀会触发发奖; 这是旧核心的行为,
//          **不要"顺手修正"**(改了等于改玩法)。
//       ⚠️ 更要紧的是 `OnCreatureKill` **完全不检查本图是否处于限时中** —— 只要图里死了
//          该 entry 的怪就发奖(旧核心如此)。逐字保留, 见 .cpp 里的注释。
//
// --------------------------------------------------------------------------------------------------
// 线程安全
//   1) 配置表 `_deadlineVec`: Load() 在世界初始化(单线程)时写入, 之后只读; 读写都用
//      `_dataMutex` 保护(house style 同序位 42/43)。
//   2) 逐地图状态 `_states`: `AllMapScript::OnMapUpdate` 是**多线程并行**的
//      (MapUpdater 起 N 个 worker, 每张图跑在自己的线程上 —— 见 MIGRATION_PROGRESS §6.2 的红线)
//      ⇒ 必须用 `_stateMutex` 保护; 临界区只做"读改写 + 拷出决策", 真正的
//      Announce / SetWorldState(会遍历玩家并发包)**放在锁外**。
//   3) 两把锁**绝不嵌套**: 需要两者时先取一个、拷出数据、放锁, 再取另一个(见 .cpp 的注释)。
// ==================================================================================================

#ifndef MODZH_INSTANCE_DEADLINE_H__
#define MODZH_INSTANCE_DEADLINE_H__

#include <mutex>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "Common.h" // MINUTE / IN_MILLISECONDS
#include "Define.h"

class Creature;
class Map;
class Player;

// 旧核心的毫秒/分钟(`MINUTE * IN_MILLISECONDS`); 旧代码在 3 处各写了一遍, 这里收敛成一个常量。
constexpr int32 DEADLINE_ONE_MINUTE_MS = MINUTE * IN_MILLISECONDS;

// --------------------------------------------------------------------------------------------------
// `_副本_限时模式` 的一行(8 列)
// --------------------------------------------------------------------------------------------------
// ⚠️ 字段名与**旧核心源码**逐字一致(旧 Deadline.h:1-11 的 `DeadlineTemplate`)。表是中文表,
//    但旧代码的结构体成员是英文 —— 照抄, 便于与旧核心对照。
struct DeadlineTemplate
{
    uint32 mapId{0};        // 地图ID
    int32  countDown{0};    // 时间(分钟 -> 毫秒; Load 时 `* MINUTE * IN_MILLISECONDS`)
    uint32 rewId{0};        // 通关奖励模板ID
    uint32 killedEntry{0};  // 通关需击杀生物ID
    uint32 challengeLv{0};  // 副本挑战等级(见文件头 [已知差异 1])
    uint32 worldStat{0};    // 事件状态ID(世界状态字段, 0 = 不发世界状态)
    uint32 gobEntry{0};     // 通关召唤物体ID
    uint8  diff{0};         // 副本难度
};

class Deadline
{
public:
    static Deadline* instance()
    {
        static Deadline instance;
        return &instance;
    }

    // ---- 配置装载(旧 DataLoader.cpp:236 sDeadline->Load())----
    void Load();

    // ---- 激活(旧 Map.cpp:519 sDeadline->SetActive)----
    //   由 DeadlineHooks.cpp 的 OnPlayerMapChanged **末尾**调用(顺序敏感, 见文件头 ★)。
    void SetActive(Map* map);

    // ---- 发奖(旧 Deadline::Reward)----
    void Reward(Player* killer);

    // ---- 广播(旧 Deadline::Announce)----
    //   旧签名收 `const char*`; 这里收 `std::string_view` —— 调用点先用 `sString->Format(...)`
    //   取到 `const char*`(它返回的是**静态缓冲区**, 见 MyString.cpp), 立刻拷成 string 再传进来,
    //   把"多张图并行时共用同一块静态缓冲区"的竞争窗口压到最小(旧核心同样有这个竞争, 只是
    //   窗口更大; 影响面仅限偶发的一条播报文字错乱)。
    void Announce(Map* map, std::string_view text);

    // ---- 世界状态(旧 Deadline::SetWorldState)----
    //   自己再按 地图+挑战等级+难度 查一次 `事件状态ID`; 查不到(0)则什么都不发(旧核心原样)。
    void SetWorldState(Map* map, uint32 value);

    // ---- 倒计时 tick(旧 Map.cpp:856-878 从 Map::Update 里搬出来)----
    void Update(Map* map, uint32 diff);

    // ---- 旧 DeadlineKill 的两个钩子体 ----
    //   直接击杀与宠物击杀都走这一个(见文件头 ★)。
    void OnCreatureKill(Player* killer, Creature* killed);
    //   含"末尾调 SetActive", 见文件头 ★。
    void OnPlayerMapChanged(Player* player);

    // ---- 新架构新增: Map 销毁时丢弃它的状态(旧核心状态随 Map 对象一起消失)----
    void OnDestroyMap(Map* map);

private:
    Deadline() = default;

    // 按"地图 + 挑战等级 + 难度"找一行; **调用方需持 `_dataMutex`**, 内部不加锁
    // (便于一次锁内完成"判守卫 + 找行", 见 .cpp 的 SetActive)。
    // ★ `challengeLv` 由**调用方**在**加锁之前**算好传进来 —— 本函数总在 `_dataMutex` 内被调,
    //   而取值口 `sCF->GetMapChallengeLevel` 内部要取 Challenge 的 `_stateMutex`
    //   ⇒ 在这里现取就是"两把锁嵌套"(house style: 绝不嵌套)。
    bool FindTemplate(Map* map, uint32 challengeLv, DeadlineTemplate& out) const;

    std::vector<DeadlineTemplate> _deadlineVec;      // `_副本_限时模式`
    mutable std::mutex            _dataMutex;

    // 逐地图状态(旧 Map 的 4 个自定义字段, 见文件头 ★)
    struct MapState
    {
        int32 countDownMs{0};                                    // 旧 `Map::countDown`
        int32 minuteCountDownMs{DEADLINE_ONE_MINUTE_MS};         // 旧 `Map::minuteCountDown`(初值!)
        bool  active{false};                                     // 旧 `Map::deadlineActive`
        bool  failed{false};                                     // 旧 `Map::deadlineFailed`
    };

    std::unordered_map<Map*, MapState> _states;
    mutable std::mutex                 _stateMutex;
};

#define sDeadline Deadline::instance()

#endif // MODZH_INSTANCE_DEADLINE_H__
