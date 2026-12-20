#ifndef MODZH_COMBAT_ANTICHEAT_H__
#define MODZH_COMBAT_ANTICHEAT_H__

#include <ctime>
#include <mutex>
#include <string>
#include <unordered_map>

#include "Define.h"
#include "ObjectGuid.h"

class Creature;
class Player;
class Unit;

struct MovementInfo;

// ==================================================================================================
// 反作弊 (AntiCheat) —— 序位 24
//
// 旧核心位置: xiaohuaiazcore/src/server/scripts/Custom/AntiCheat/ (AntiCheat.h 55 + AntiCheat.cpp 357)
//
// 三部分功能:
//   1) 移动作弊检测(加速/传送): 比对"客户端上报的位移"与"按当前速度算出的理论位移",
//      超出阈值即判定; 由 `Frozen.FG` 配置项总开关控制。
//   2) 飞天检测: 身上没有飞行类光环却有飞行类移动标志 => 判定。
//   3) 生物脱战距离(CreatureReset): 生物在战斗中离家超过 `C_ResetDistance` 就拉回并重置。
//      ⚠️ `C_ResetDistance` 由**同模块的 UnitMod/CreatureMod(序位 26)** 写入, 本模块只提供
//      存取接口; 序位 26 落地前该值恒为 0, CreatureReset 直接跳过(与旧核心"未配置"行为一致)。
//
// 判定后的处置(AC_ACTION_TYPES)来自 `__通用配置` 的 `ST_ANTICHEAT`(55):
//   拉回 / 传送回炉石点 / 关进监狱(地图 1 的固定坐标) / 踢下线 / 封角色 / 封账号
//
// --------------------------------------------------------------------------------------------------
// 玩家与生物的自定义字段自管
//
//   旧核心给 Player 加了 `m_ACKmounted` / `m_mountTimer` / `m_skipOnePacket` / `GMFlyON`,
//   给 Unit 加了 `_speedhackCooldown`, 给 Creature 加了 `C_ResetDistance` / `reset_timer`,
//   以及 `lastMoveClientTimestamp`(该字段在旧核心源码里只有调用、没有定义, 见 .cpp 注释)。
//   本模块一律改为 `ObjectGuid -> 状态` 的自管容器, 不存裸指针。
//
// --------------------------------------------------------------------------------------------------
// ★ 线程安全(2026-09-20 跨批清账补 —— 原文完全没有同步)
//
//   ⚠️ 本模块的状态**真的跨线程**:
//     * **地图线程**(`Map::Update` -> `MapUpdater` 多线程):
//       - `MovementHandlerScript::OnPlayerMove` -> `CheckMovementInfo`
//         (`MSG_MOVE_*` 是 `PROCESS_THREADSAFE`(`Opcodes.cpp:312/369`) ⇒ 由地图线程处理);
//       - `PlayerScript::OnPlayerUpdate` -> `UpdateTimers` -> `CheckFly`;
//       - `PlayerScript::AnticheatSetUnderACKmount` -> `SetUnderACKmount`;
//       - `AllCreatureScript::OnAllCreatureUpdate` -> `CreatureReset`;
//       - `CreatureMod::ApplyTo`(序位 26) -> `SetResetDistance`;
//       - `AllCreatureScript::OnCreatureRemoveWorld` -> `ResetCreatureState`。
//     * **世界更新线程**(`World::Update` 里的 `UpdateSessions`):
//       - `PlayerScript::OnPlayerLogout` -> `ResetPlayerState`;
//       - `WorldScript::OnAfterConfigLoad` -> `SetParams`(只写 `_enabled`)。
//   旧核心把状态挂在 Player/Unit/Creature 上, 天然按对象隔离; 迁成"模块自管的按 GUID 容器"后,
//   同一张 `unordered_map` 会被多线程同时读写 ⇒ **扩容期读取 = 崩溃**。故必须加锁。
//
//   选 `std::mutex`(不是 `recursive_mutex`)的依据 —— **0 条边**:
//   公开入口各自加锁, 内部一律只调用 `*Locked` 私有助手(它们**假定调用方已持锁**, 不自行加锁)。
//
//   ⚠️ 关键约束: `SaveAndNotice()` 里有**同步 DB 写入 + 传送 + 踢线**, 它**必须在锁外调用**
//   —— 否则一次判定就会把全部地图线程的移动包与施法一起堵住(移动包是每包一次的热路径)。
//   因此"判定"与"处置"两段是刻意分开的:
//     锁内 = 纯判定(`EvaluateMovementLocked` / `CheckFlyLocked`, 不产生任何副作用);
//     锁外 = 副作用(`SaveAndNotice`)。
//   ★ 2026-09-20 追加: `SaveAndNotice()` 现已**完全不加锁** —— 它要的处置方式(`AntiCheatType`)
//   改为**现读** `sSwitch->GetValue(ST_ANTICHEAT)`(与旧核心 `SaveAndNotice` 里现读全局一致),
//   不再是成员 ⇒ 上述"必须在锁外"的约束升级为"根本不进锁", 更彻底。
//
// --------------------------------------------------------------------------------------------------
// 与旧核心的差异 (核心零改动下的等价替代, 逐条见 AntiCheatHooks.cpp 文件头)
// ==================================================================================================

enum ACTypes
{
    AC_FLY,       // 飞天
    AC_OTHER,     // 其它(旧核心此分支只在被注释掉的代码里用到)
    AC_SPEED,     // 加速
    AC_TELE       // 传送
};

// 旧 AntiCheat.h 的 AC_ACTION_TYPES; 取值来自 `__通用配置` ST_ANTICHEAT
enum ACActionTypes
{
    AC_ACTION_FALL          = 0,  // 拉回地面(z 用地图高度)
    AC_ACTION_PULL          = 1,  // 原地拉回
    AC_ACTION_TELE_HOME     = 2,  // 传送回炉石点
    AC_ACTION_PRISION       = 3,  // 关进监狱
    AC_ACTION_KICK          = 4,  // 踢下线
    AC_ACTION_BAN_CHAR      = 5,  // 封角色(旧核心为空实现)
    AC_ACTION_BAN_ACC       = 6,  // 封账号(旧核心为空实现)
    AC_ACTION_IGNORE_SPEED  = 7   // 忽略"加速"这一类判定
};

class AntiCheat
{
public:
    static AntiCheat* instance()
    {
        static AntiCheat instance;
        return &instance;
    }

    // ---- 参数(旧 AntiCheat 直接读全局 AntiCheatType, 这里显式从 Switch 取) ----
    void SetParams();

    // ---- 通用: "2026年9月17日星期四 10时30分" 形式的中文时间串 ----
    // 旧核心的 Chat.cpp:334 / CommonFunc.cpp:89 也调用它记录 GM 命令与积分流水。
    // ⚠️ 纯函数, 不碰任何成员状态 ⇒ 无需加锁。
    std::string GetTimeString() const;

    // ---- 1) 移动作弊: 每个移动包到达时调用, 返回 true 表示判定为作弊 ----
    // 旧 MovementHandler.cpp:429 `if (sAntiCheat->CheckMovementInfo(mover, movementInfo))`
    // ⚠️ 热路径(每个移动包一次)。内部"锁内判定 -> 锁外处置", 不会在持锁期间做 DB / 传送。
    bool CheckMovementInfo(Unit* unit, MovementInfo const& movementInfo);

    // ---- 2) 飞天检测: 每 0.5 秒一次(旧 Player.cpp:2311) ----
    void CheckFly(Player* player);

    // ---- 3) 生物脱战距离(旧 Creature.cpp:707) ----
    void CreatureReset(Creature* creature, uint32 diff);

    // 供同模块的 UnitMod/CreatureMod(序位 26)写入每只生物的"脱战距离"配置
    void SetResetDistance(Creature* creature, float distance);

    // ---- 状态维护(由 Hooks 调用) ----
    // 挂载后的 ACK 坐骑: 由 PlayerScript::AnticheatSetUnderACKmount 触发, 3 秒后自动失效
    void SetUnderACKmount(Player* player);
    // 玩家每帧更新: 推进坐骑计时器(旧 Player.cpp:2296-2306)与飞天检测计时器(旧 m_otherhackTimer)
    void UpdateTimers(Player* player, uint32 diff);
    // 每个移动包处理完后记下本次的客户端时间戳(旧 Unit::SetLastMoveClientTimestamp)
    void UpdateLastMoveClientTimestamp(Player* player, uint32 timestamp);

    void ResetPlayerState(Player* player);
    void ResetCreatureState(Creature* creature);

private:
    AntiCheat() = default;
    ~AntiCheat() = default;
    AntiCheat(AntiCheat const&) = delete;
    AntiCheat& operator=(AntiCheat const&) = delete;

    struct PlayerState
    {
        uint32 lastMoveClientTimestamp = 0;  // 上一次移动包的客户端时间戳(毫秒)
        bool   skipOnePacket           = false;
        bool   underACKmount           = false;
        uint32 mountTimer              = 0;  // 剩余毫秒数, 归零即解除 underACKmount
        uint32 flyCheckTimer           = 0;  // 旧 Player::m_otherhackTimer(飞天检测节流)
    };

    struct CreatureState
    {
        float  resetDistance = 0.0f;  // 旧 Creature::C_ResetDistance(由 CreatureMod 写入)
        uint32 resetTimer    = 0;     // 旧 Creature::reset_timer
    };

    // ---- 以下 `*Locked` 系列都**假定调用方已持 `_mutex`**(不再自行加锁) ----
    // 这是"加锁方法 -> 另一个加锁方法"边数为 0 的前提, 也是能用普通 `std::mutex` 的原因。
    PlayerState&   GetPlayerStateLocked(ObjectGuid const& guid);
    CreatureState& GetCreatureStateLocked(ObjectGuid const& guid);

    // 一个移动包的**纯判定**(不产生任何副作用): 返回 true 时 `outType` 给出应执行的处置类型。
    bool EvaluateMovementLocked(Player* player, MovementInfo const& movementInfo, ACTypes& outType);

    // 飞天的**纯判定**(不产生任何副作用): 返回 true 时 `outZ` 给出"拉回地面"用的高度。
    bool CheckFlyLocked(Player* player, float& outZ);

    // ⚠️ 副作用出口: 发全服 GM 公告 / 改朝向 / 按处置类型传送或踢线 / 落库。
    //    **必须在锁外调用** —— 里面有同步 DB 写入, 持锁调用会长时间阻塞其它地图线程。
    bool SaveAndNotice(Player* player, ACTypes type, float z = 0.0f);

    // GUID -> 速度检测冷却(旧 Unit::_speedhackCooldown)。生物与玩家都可能被调用, 故按 GUID 存。
    std::unordered_map<ObjectGuid, time_t>        _speedHackCooldowns;
    std::unordered_map<ObjectGuid, PlayerState>   _playerStates;
    std::unordered_map<ObjectGuid, CreatureState> _creatureStates;

    bool _enabled = false;   // 旧 sConfigMgr->GetBoolDefault("Frozen.FG", false)

    // ★ 旧核心的全局 `AntiCheatType`(处置方式) **刻意不做成员快照** —— 见 `SaveAndNotice()`:
    //   旧核心就是在 `SaveAndNotice()` 里**现读**那个全局(`旧 AntiCheat.cpp:82`
    //   `AC_ACTION_TYPES actionType = AC_ACTION_TYPES(AntiCheatType);`), 本模块照抄"使用时读"
    //   (`sSwitch->GetValue(ST_ANTICHEAT)`)。这样做换来两个好处:
    //     ① **不依赖钩子注册顺序** —— 不需要假设 mod-zh-base 的 `Switch::Load()` 一定排在本模块
    //        之前跑(`ScriptRegistry::EnabledHooks` 按**注册顺序**遍历);
    //     ② **不会读到还没装载的 `Switch`** —— 快照式写法若挂在 `OnAfterConfigLoad`
    //        (`World.cpp:297`) 就会踩到"`Switch` 表还是空的"⇒ `_actionType` 恒 0(静默错误)。
    //   ⚠️ 无锁安全的前提(2026-09-28 更新): 原前提"`SwitchVec` 启动装载后只读, 其热重载已被
    //      刻意放弃"**已失效** —— base 现已恢复 `Switch` 热重载。新的安全依据是 `Switch` 内部的
    //      "原子换指针 + 旧表永不释放"双缓冲(见 `Switch.cpp`) + 三个派生全局改 `std::atomic`
    //      ⇒ `sSwitch->GetValue()` 全程无需持锁、永不读到半成品。本模块"使用时读"的写法因此
    //      **依然安全**, 且比原来更强(开关改了即刻生效, 无需重启)。

    // 保护上面三个容器 + `_enabled`。见文件头"★ 线程安全"。
    mutable std::mutex _mutex;
};

#define sAntiCheat AntiCheat::instance()

#endif // MODZH_COMBAT_ANTICHEAT_H__
