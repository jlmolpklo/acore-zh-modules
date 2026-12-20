// ==================================================================================================
// mod-zh-instance / B5 · 序位 47b-1 FixedTimeBG(定时战场)—— 头文件
//
// 旧核心位置: xiaohuaiazcore/src/server/scripts/Custom/CustomEvent/FixedTimeBG/FixedTimeBG.{h(50),cpp(231)}
//             + DataLoader 里的 `sFTB->Load()`(旧 DataLoader.cpp, 与 sEvent / sDeadline 同批装载)
//
// 玩法: 给"配置了定时战场"的战场类型(BattlegroundTypeId)挂一组自定义参数, 由**核心**在若干处
//   按这些参数改写战场行为:
//     * 战场血量上限(`最低血量`) / 资源或旗帜上限(`资源或旗帜`) / 击杀数结束阈值(`结束击杀人数`);
//     * 跨阵营(`是否跨阵营`): 队列、组队、聊天频道都按跨阵营处理;
//     * 胜负奖励门槛(`获得奖励最小伤害值/治疗值/击杀数/被杀数`): 战场结束时按玩家战绩补发奖励;
//     * 随机光环(`随机光环间隔时间` + `随机光环ID1..5`): 每隔 N 秒给全场玩家换一个随机光环。
//
// --------------------------------------------------------------------------------------------------
// 旧核心侵入面(逐条 -> 新落点; 详见 FixedTimeBGHooks.cpp 文件头与 features.txt 序位 47b-1)
//
//   旧核心位置                                          | 新落点                        | 级别
//   ----------------------------------------------------|-------------------------------|------
//   Battleground.cpp:281   sFTB->AddRandomBuff(this,diff)| AllBattlegroundScript::        | (C)
//     (在 Battleground::Update 的 STATUS_IN_PROGRESS    |  OnBattlegroundUpdate          |
//      分支里, 紧跟竞技场计时判断)                       |   + 模块自管随机光环计时器      |
//   Battleground.cpp:1032-1040 胜方玩家达标发奖          | AllBattlegroundScript::        | (A)
//   Battleground.cpp:1049-1057 败方玩家达标发奖          |  OnBattlegroundEndReward       |
//   Player.cpp:23756  Player::LeaveBattleground 开头    | AllBattlegroundScript::        | (A)
//     sFTB->RemoveRandomBuff(bg, this)                  |  OnBattlegroundRemovePlayerAtLeave |
//   Battleground.cpp:1366  GetFreeSlotsForTeam 跨阵营    | ✗ 无钩子(见 [已知差异 1])      | ✗
//   BattlegroundQueue.cpp:395/481/608 队列跨阵营         | ✗ 无钩子                       | ✗
//   BattleGroundHandler.cpp:41/217 进战场设血量上限      | ✗ 无钩子                       | ✗
//   BattleGroundHandler.cpp:200/668/1141 跨阵营组队/邀请 | ✗ 无钩子                       | ✗
//   BattleGroundHandler.cpp:211 IsFixedTimeBgActive 限入 | ✗ 无钩子                       | ✗
//   ChatHandler.cpp:578/594 跨阵营聊天频道               | ✗ 无钩子                       | ✗
//   Battleground.cpp:1936-1965 击杀数达标结束战场        | ✗ 无钩子(见 [已知差异 2])      | ✗
//   BattlegroundAB.cpp:38/39 / WS.cpp:25/26 / IC.cpp:28  | ✗ 无钩子(见 [已知差异 3])      | ✗
//     用 GetEndKilss / GetMaxRes 覆盖各战场自己的常量     |                                |
//
//   (A) = 语义完全等价(钩子的参数/时机与旧调用点一一对应);
//   (C) = 语义等价, 但"旧值"(挂在 `Battleground` 上的自定义字段)需本模块自管, 见下 ★;
//   ✗   = **新核心没有对应钩子**, 无法在"零核心改动"下等价实现 ⇒ 只保留配置查询口, 不接消费点。
//
// --------------------------------------------------------------------------------------------------
// ★ 本序位的核心难点: 旧核心给 `Battleground` 加了一个自定义字段
//
//   旧核心 Battleground.h:345  `int32 RandomBuffInterval;`, 在 Battleground.cpp:122 的构造函数里
//   初始化为 **0**。它是"随机光环倒计时", 语义与"挂在 BattleGround 实例上的一个计时器"等价。
//   新核心的 Battleground 没有这个字段, 且本项目铁律是**核心零改动**(不给 Battleground 加字段)
//   ⇒ 本模块自管一份"按 Battleground 实例索引"的计时器表(与序位 44 Deadline 的逐地图状态表同款)。
//
//   * 一个 `Battleground*` = 一个战场实例 ⇒ 语义与"字段挂在 Battleground 上"逐字等价;
//   * 战场销毁时在 `AllBattlegroundScript::OnBattlegroundDestroy` 里 erase(析构时指针仍有效),
//     否则地址被后续新建的同址战场复用时, 会错误地继承上一场的倒计时残值;
//   * 初值 **0** 逐字保留 ⇒ 第一 tick 就是 `0 - diff < 0` ⇒ 立刻按配置重置间隔;
//     未配置的战场 `GetRandomBuffInterval()` 返回 0 ⇒ 直接 return(倒计时停在 0, 每 tick 判一次,
//     与旧核心"`RandomBuffInterval` 归 0 后每 tick 重算"的行为一致)。
//
//   ⚠️ 旧写法是 `bg->RandomBuffInterval -= diff;`(int32 -= uint32)。C++ 里这会先把 int32 转成
//      uint32 做减法再回转 int32(实现定义, 实际是二进制补码回绕) ⇒ 等价于"有符号减"。
//      本模块写 `timer -= static_cast<int32>(diff);`, 结果逐位相同但不再是 UB 边缘的隐式转换。
//
// --------------------------------------------------------------------------------------------------
// ★ 已知差异(无法在"核心零改动"下等价实现, 逐条注明)
//
//   [1] **跨阵营(`是否跨阵营`)整条链路不可表达**。旧核心在 6 处按它改写行为:
//         Battleground::GetFreeSlotsForTeam(1366) —— 自由补位;
//         BattlegroundQueue(395/481/608)        —— 队列分组;
//         BattleGroundHandler(200/668/1141)     —— 组队进战场 / 邀请;
//         ChatHandler(578/594)                  —— 把 `/bg` 频道换成跨阵营频道。
//       新核心的 AllBattlegroundScript 只覆盖"战场生命周期"与"队列更新", **没有任何**
//       "查询该战场是否跨阵营"的钩子 ⇒ `GetCFFlag()` 保留为**无消费点的查询口**。
//       影响面: 配置了跨阵营的战场退化成普通阵营战场(不崩、不报错, 只是玩法不同)。
//       ⚠️ 这一条与序位 45 InstanceDieTele 的"5 处核心侵入"、序位 47a 的
//       `IsFixedTimeBgActive` 属同一类: **只登记, 不硬凑**。
//   [2] **击杀数达标结束战场不可表达**。旧核心在 `Battleground::UpdatePlayerScore` 之后
//       (Battleground.cpp:1936-1965) 判断 `max(联盟击杀, 部落击杀) >= 结束击杀人数` 就
//       `EndBattleground`。理论上可以在 `OnBattlegroundUpdate` 里自己数一遍再调
//       `bg->EndBattleground(...)`, 但那会**改变播报时机与去重**(旧核心的播报是"每次击杀
//       都发一条进度", 挂在 tick 上会变成"每 tick 发一条") ⇒ 宁可不做, 见 features.txt 的
//       同款判据("不要为了接上而发明行为")。
//       ⇒ `GetEndKilss()` 保留为无消费点的查询口。
//   [3] **各战场自己的常量覆盖不可表达**。旧核心在 `BattlegroundAB/WS/IC` 的**构造函数**里
//       `BG_WS_MAX_KILLS = sFTB->GetEndKilss(BATTLEGROUND_WS)` 之类, 直接改战场子类的成员初值。
//       新核心的战场子类构造函数没有钩子, 且 `BG_*_MAX_KILLS` 是各子类的私有/保护成员
//       ⇒ `GetMaxRes()` 保留为无消费点的查询口。
//   [4] **进战场时按 `最低血量` 改写血量上限不可表达**(BattleGroundHandler.cpp:41/217)。
//       ⇒ `GetLimitHP()` 保留为无消费点的查询口。
//   [5] 旧核心 `AddRandomBuff` 的"每 2 秒最多给一个随机光环"里有一处**取巧**:
//         `uint32 spellId = buffVec[urand(0, buffVec.size() - 1)];`
//       先按 `sSpellMgr->GetSpellInfo(id) != nullptr` 过滤, 再在过滤后的表里随机 ⇒ 过滤保证
//       后面那次 `GetSpellInfo(spellId)` 必然成功。本模块**逐字保留**这个两段式(含第二次查询),
//       不做"顺手优化"。
//
// --------------------------------------------------------------------------------------------------
// 线程安全
//   1) 配置表 `_map`: `Load()` 在世界初始化(单线程)时写入, 之后只读; 读写都用 `_dataMutex` 保护
//      (house style 同序位 42/43/44)。查询口一律在锁内拷出**值**(不是引用)再返回。
//   2) 随机光环计时器 `_randomBuffTimers`: `OnBattlegroundUpdate` 跑在**该战场所在地图的更新
//      线程**上(MapUpdater 起 N 个 worker, 每个战场一张图一条线程 —— 见 MIGRATION_PROGRESS §6.2)
//      ⇒ 必须用 `_timerMutex` 保护; 临界区只做"读改写", 真正的遍历玩家 / 上光环 / 发通知
//      **放在锁外**(见 .cpp 的 AddRandomBuff)。
//   3) 两把锁**绝不嵌套**: AddRandomBuff 先取 `_timerMutex` 判是否需要刷新, 放锁后再取
//      `_dataMutex` 拷配置(见 .cpp 的注释)。
// ==================================================================================================

#ifndef MODZH_INSTANCE_FIXEDTIMEBG_H__
#define MODZH_INSTANCE_FIXEDTIMEBG_H__

#include <cstdint>
#include <mutex>
#include <string>
#include <unordered_map>

#include "Common.h"      // IN_MILLISECONDS
#include "DBCEnums.h"    // BattlegroundTypeId
#include "Define.h"
#include "SharedDefines.h" // TeamId

class Battleground;
class Player;

// 旧核心 FixedTimeBG.h:3 的宏名与取值, 逐字保留(数组长度契约)。
#define MAX_BG_RANDOM_BUFFS 5

// --------------------------------------------------------------------------------------------------
// `__战场` 的一行(18 列)
// --------------------------------------------------------------------------------------------------
// ⚠️ 字段名与**旧核心源码**逐字一致(旧 FixedTimeBG.h:5-20 的 `FixedTimeBGTemplate`)。表是中文表,
//    但旧代码的结构体成员是英文 —— 照抄, 便于与旧核心对照。
// ⚠️ 全部成员都给了默认初值: 旧核心是"逐字段赋值后 push_back", 但本项目铁律要求
//    **显式初始化全部字段**(只赋部分字段就 push_back = 未初始化读 = UB)。
struct FixedTimeBGTemplate
{
    uint32 winRewardTemplateId{0};   // 胜利奖励模板ID
    uint32 loseRewardTemplateId{0};  // 失败奖励模板ID
    uint32 killsForEnd{0};           // 结束击杀人数
    uint32 healForReward{0};         // 获得奖励最小治疗值
    uint32 damageForReward{0};       // 获得奖励最小伤害值
    uint32 killsForReward{0};        // 获得奖励最小击杀数
    uint32 killedsForReward{0};      // 获得奖励最小被杀数
    uint32 resourcesMax{0};          // 资源或旗帜
    bool   crossFaction{false};      // 是否跨阵营(见 [已知差异 1])
    uint32 limitHP{0};               // 最低血量(见 [已知差异 4])
    uint32 RandomBuffInterval{0};    // 随机光环间隔时间(秒; 查询时 * IN_MILLISECONDS)
    uint32 randomBuffs[MAX_BG_RANDOM_BUFFS]{0, 0, 0, 0, 0}; // 随机光环ID1..5
    std::string bgName;              // 战场名称(播报用)
};

class FixedTimeBG
{
public:
    static FixedTimeBG* instance()
    {
        static FixedTimeBG instance;
        return &instance;
    }

    // ---- 配置装载(旧 `sFTB->Load()`)----
    //   由 FixedTimeBGHooks.cpp 的 `WorldScript::OnLoadCustomDatabaseTable` 调用。
    void Load();

    // ---- 配置查询口(旧同名)----
    //   ⚠️ 带 [已知差异] 标记的四个**当前没有消费点** —— 它们对应的旧核心侵入点在新核心
    //   没有钩子(见文件头对照表的 ✗ 行)。保留它们是为了: (a) 与旧核心源码逐条对照;
    //   (b) 将来核心补上钩子时可以直接接线, 不必重新推导 SQL。
    uint32 GetLimitHP(BattlegroundTypeId bgTypeId) const;      // [已知差异 4] 无消费点
    uint32 GetMaxRes(BattlegroundTypeId bgTypeId) const;       // [已知差异 3] 无消费点
    bool   GetCFFlag(BattlegroundTypeId bgTypeId) const;       // [已知差异 1] 无消费点
    uint32 GetWinRewId(BattlegroundTypeId bgTypeId) const;
    uint32 GetLosRewId(BattlegroundTypeId bgTypeId) const;
    uint32 GetEndKilss(BattlegroundTypeId bgTypeId) const;     // [已知差异 2] 无消费点
    uint32 GetRewHeal(BattlegroundTypeId bgTypeId) const;
    uint32 GetRewDmg(BattlegroundTypeId bgTypeId) const;
    uint32 GetRewKills(BattlegroundTypeId bgTypeId) const;
    uint32 GetRewKilleds(BattlegroundTypeId bgTypeId) const;

    // 旧 `GetRandomBuffInterval` 返回的是 **毫秒**(内部 `RandomBuffInterval * IN_MILLISECONDS`)。
    // ⚠️ 名字里的 "Interval" 在表里是"秒", 在这里是"毫秒" —— 旧核心如此, 逐字保留。
    uint32 GetRandomBuffInterval(BattlegroundTypeId bgTypeId) const;

    // 旧 `RewardPlayer`: 胜方发 `winRewardTemplateId`, 败方发 `loseRewardTemplateId`。
    // 走 framework 的奖励注册表 `sRew->Rew(...)`(与旧核心同名同义, 不是领域直调)。
    void RewardPlayer(Player* player, BattlegroundTypeId bgTypeId, bool win);

    // ---- 随机光环(旧 `AddRandomBuff` / `RemoveRandomBuff`)----
    //   旧签名 `(Battleground*, uint32 diff)` / `(Battleground*, Player*)`, 逐字保留。
    void AddRandomBuff(Battleground* bg, uint32 diff);
    void RemoveRandomBuff(Battleground* bg, Player* player);

    // ---- 新架构新增 ----
    //   旧核心的"这个战场类型有没有配置"判断是裸的 `FixedTimeBGMap.find(...) != end()`
    //   (旧 Battleground.cpp:1032/1049 两处)。收敛成这一个口, 避免在钩子里直接摸 `_map`。
    bool HasConfig(BattlegroundTypeId bgTypeId) const;

    //   战场结束时按战绩门槛补发奖励(旧 Battleground.cpp:1032-1040 / 1049-1057)。
    //   `winnerTeamId` 是 `AllBattlegroundScript::OnBattlegroundEndReward` 给的**胜方 TeamId**;
    //   旧核心同一处的胜负判据是 `bgTeamId == GetTeamId(winnerTeamId)`(旧 :892),
    //   这里用等价的 `player->GetBgTeamId() == winnerTeamId`。
    void OnEndReward(Battleground* bg, Player* player, TeamId winnerTeamId);

    //   战场销毁时丢弃它的随机光环计时器(旧核心随 Battleground 对象一起消失)。
    void OnDestroyBattleground(Battleground* bg);

private:
    FixedTimeBG() = default;

    // 按战场类型找一行, 命中则把整行**拷进 `out`**(含 std::string)。
    // ⚠️ 内部**自己加锁**(`_dataMutex`), 调用方不要持锁 —— 这是刻意的: 所有查询口与钩子体都只走
    //    这一个入口, 就不会出现"持 `_timerMutex` 时又进来取 `_dataMutex`"的嵌套死锁
    //    (见本文件"线程安全"第 3 条)。
    bool FindTemplate(BattlegroundTypeId bgTypeId, FixedTimeBGTemplate& out) const;

    std::unordered_map<BattlegroundTypeId, FixedTimeBGTemplate> _map;  // `__战场`
    mutable std::mutex                                          _dataMutex;

    // 旧 `Battleground::RandomBuffInterval`(int32, 初值 0), 按战场实例索引, 见文件头 ★
    std::unordered_map<Battleground*, int32> _randomBuffTimers;
    mutable std::mutex                       _timerMutex;
};

#define sFTB FixedTimeBG::instance()

#endif // MODZH_INSTANCE_FIXEDTIMEBG_H__
