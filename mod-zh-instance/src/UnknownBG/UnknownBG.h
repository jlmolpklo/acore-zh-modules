// ==================================================================================================
// mod-zh-instance / B5 · 序位 47b-2 UnknownBG(死亡寻宝 / 大逃杀) —— 头文件
//
// 旧核心位置: xiaohuaiazcore/src/server/scripts/Custom/CustomEvent/UnknownBG/UnknownBG.h(38 行)
//             + UnknownBG.cpp(400 行), 实测活行 31 + 294 = 325。
//
// ★★ 本组件在旧核心里**从未被启用过** —— 这是**旧核心自身**的事实, 不是迁移简化:
//   唯一的开关是 `sUkBG->Start()`(它把 `Active` 置 true), 而全核心搜下来它的**唯一**调用点
//   位于 `CustomEvent.cpp:648` —— 那一行本身是注释(`//  sUkBG->Start();`), 而 `CustomEvent.cpp`
//   是**整文件被注释掉的废弃版本**(实测活行 0, 见 47a 的判据 1)。
//   `Active` 是 `bool Active;` 无初值, 但它所在的单例是函数内 `static`(静态存储期) ⇒ **零初始化**
//   ⇒ `Active` 恒为 false, 于是:
//     ① `UkBG::AddPlayer()` 第一句 `if (!sUkBG->Active)` 就 return("已经结束");
//     ② `UkBGTriggerAI::UpdateAI()` 第一句 `if (!sUkBG->Active) return;` ⇒ 逐图 tick 全空转;
//     ③ `UkBGVec` 恒空 ⇒ `InUkBG()` 恒 false ⇒ `UkBGPlayer` 的 4 个钩子全部第一句就 return,
//        核心 `Player::RepopAtGraveyard` 里那段"死亡寻宝专用复活"也永不触发。
//   ⚠️ 本组件**唯一**有副作用的地方是 `UkBGTriggerAI` 的**构造函数**与 `Reset()`(它们不看 `Active`):
//      构造时改 `m_SightDistance = 1000` 与地图 `SetVisibilityRange(420)`;
//      `Reset()` 会无条件 `Summon()` + `Spawn()` 各一批游戏物体 —— 只要线上有 creature 的
//      `ScriptName = 'UkBGTrigger'`, 这些就会执行。迁移必须逐字保留这一点。
//
// ★ 旧核心 3 个侵入面 → 本模块落点:
//   [可用钩子表达] `Player.cpp:6214` `if (sUkBG->InUkBG(this) && GetZoneId() == 400) {...return;}` —
//                  在 `Player::RepopAtGraveyard` 里 ⇒ 落 `PLAYERHOOK_CAN_REPOP_AT_GRAVEYARD`
//                  (★ 布尔否决型, 返回值语义见 .cpp 的 `HandleRepopAtGraveyard`)。
//   [接缝, 47a 已留标记, 47b-2 填] `Event.cpp:879` `sUkBG->AddPlayer(player)` → CustomEvent::AcceptInvitation()
//   [已失效] 旧 `Event.cpp` 里对 `sUkBG->Start()` 的转发 —— 旧核心就没有(见上), 本模块也不加。
//
// ★ 旧核心的**文件级全局量**全部收进单例成员(它们是这个组件唯一的状态, 却暴露成了全局符号):
//     `std::vector<UkBGTemplate> UkBGVec`(旧 .h 里 `extern`) → `_vec`
//     `uint32 UKBG_KILLEDSEQUENCE`                          → `_killedSequence`
//     `float  UKBG_R`                                       → `_r`
//   三者的全部引用点都在 `UnknownBG.cpp` 与 `UnknownBG.h` 内(已 grep 确认), 收进成员不会漏改。
// ==================================================================================================

#ifndef MODZH_INSTANCE_UNKNOWNBG_H__
#define MODZH_INSTANCE_UNKNOWNBG_H__

#include <mutex>
#include <vector>

#include "Define.h"
#include "ObjectGuid.h"

class Player;
class Unit;

// 旧 `UnknownBG.h:1-6`(逐字保留字段名与顺序; `uint64 guid` 按新核心改成 `ObjectGuid`)
struct UkBGTemplate
{
    ObjectGuid guid;
    uint32     killCount{0};
    uint32     killedSequence{0};
};

// 旧 `UnknownBG.h:10-37`
class UkBG
{
public:
    static UkBG* instance()
    {
        static UkBG instance;
        return &instance;
    }

public:
    // 旧 `Start()` / `Stop()`。⚠️ 两者在旧核心**都没有调用点**(见文件头) ⇒ 保留只为对照,
    // 且 `_active` 会一直是 false。
    void Start();
    void Stop();
    bool IsActive() const;

    void SetKilledSequence(Unit* killer, Player* killed);
    void SetKillCount(Player* player);

    void AddPlayer(Player* player);
    void RemovePlayer(Player* player);
    bool InUkBG(Player* player) const;

    void CheckDone();

    void RandPos(float& x1, float& y1, float x, float y, float r);

    // 旧文件级全局 `UKBG_R`(由 `UkBGTriggerAI` 读写) —— 收进成员后对外暴露这两个口。
    float GetR() const;
    void  SetR(float r);

    // 新架构新增: 旧 `Player::RepopAtGraveyard` 里那段"死亡寻宝专用复活"的落点。
    // 返回 true = "本组件已处理/不处理, 允许常规流程继续", false = "已接管, 阻断常规流程"
    // (钩子是布尔否决型, 语义见 .cpp)。
    bool HandleRepopAtGraveyard(Player* player);

private:
    UkBG() = default;
    ~UkBG() = default;
    UkBG(UkBG const&) = delete;
    UkBG& operator=(UkBG const&) = delete;

    // 旧 `UnknownBG.h:21` 的 `bool Active;`(public) ⇒ 收成私有 `_active`。
    bool                      _active{false};
    std::vector<UkBGTemplate> _vec;
    uint32                    _killedSequence{0};
    float                     _r{0.0f};

    // 旧 `UnknownBG.h:34-36`
    uint32 _map{1};
    float  _x{-6116.08f};
    float  _y{-3900.58f};

    // 旧核心无锁(单线程假设)。新核心的调用方分布在不同线程:
    //   `CreatureAI::UpdateAI`(逐图 worker 线程, 会调 `IsActive` / `GetR` / `InUkBG` /
    //   `SetKilledSequence` / `RandPos`)、`PLAYERHOOK_ON_PVP_KILL` /
    //   `ON_PLAYER_KILLED_BY_CREATURE`(战斗线程)、`ON_LOGOUT` / `ON_UPDATE_ZONE` /
    //   `CAN_REPOP_AT_GRAVEYARD`(世界会话线程)、gossip 的 AcceptInvitation(世界会话线程)。
    // 且本类方法互相调用(`RemovePlayer` → `CheckDone`; `SetKilledSequence` → `CheckDone`)
    // ⇒ 按"加锁选型数边"的判据(≥1 条边)用 `std::recursive_mutex`, 与 47a / 47b-1 一致。
    mutable std::recursive_mutex _stateMutex;
};

#define sUkBG UkBG::instance()

#endif // MODZH_INSTANCE_UNKNOWNBG_H__
