#ifndef MODZH_CHARS_SPIRITPOWER_H__
#define MODZH_CHARS_SPIRITPOWER_H__

#include <mutex>
#include <unordered_map>

#include "Define.h"
#include "ObjectGuid.h"

class Player;

// ==================================================================================================
// 序位 28 SpiritPower —— 灵力
//
// 旧核心的实现方式(全靠改核心, 共 3 处):
//   1) 给 Player 加了 4 个字段(旧 Player.h:1401-1404):
//        int32  SpiritPower          int32  MaxSpiritPower
//        uint32 SpiritPowerTimer     uint32 SpiritPowerInterval
//      构造函数置 0 / 100 / 0 / 2000(旧 Player.cpp:797-800)。
//   2) 给角色库 characters 表加了 2 列 SpiritPower / MaxSpiritPower, 登录读、登出写。
//   3) 在 Player::Update 里插了一段 2 秒计时器(旧 Player.cpp:2258-2263):
//        SpiritPowerTimer += p_time;
//        当 SpiritPowerTimer > SpiritPowerInterval 时, 计时器归零并调用
//        sSpiritPower->Update(this, 1, true, false);
//
// 新核心(零核心改动)的替代:
//   - 4 个字段            -> 本模块自管 _states(GUID -> SpiritPowerState), 登出 erase;
//   - characters 的两列   -> 模块自管角色库表 `_灵力`(见 sql/base/mod_zh_chars_characters.sql);
//   - Player::Update 计时 -> PlayerScript::OnPlayerUpdate, 核心调用点是 PlayerUpdates.cpp:310,
//                            即旧核心 Player::Update 内的同一位置 —— (A) 级精确等价。
//
// 对外接口(Update / UpdateMax / GetValue / GetMaxValue / SendPacket)与旧核心逐字对应,
// 其它序位(Requirement / 命令 / GCAddon)按旧核心的调用方式复用。
// ==================================================================================================

// 旧核心 4 个 Player 字段的等价物; 默认值刻意与旧 Player 构造函数一致
struct SpiritPowerState
{
    int32  value    = 0;    // 旧 Player::SpiritPower         (Player.cpp:797)
    uint32 maxValue = 100;  // 旧 Player::MaxSpiritPower      (Player.cpp:798)
    uint32 timer    = 0;    // 旧 Player::SpiritPowerTimer    (Player.cpp:799)
};

class SpiritPower
{
public:
    static SpiritPower* instance()
    {
        static SpiritPower instance;
        return &instance;
    }

    // 旧 Player::SpiritPowerInterval 的初值(Player.cpp:800); 本模块保留该常量以便将来可配
    static constexpr uint32 INTERVAL = 2000;

    // ---- 状态生命周期(旧核心靠 Player 字段的自然生命周期, 新核心必须显式管理) ----
    void OnLogin(Player* player);   // 旧 SpiritPowerPlayerScript::OnLogin
    void OnLogout(Player* player);  // 旧 SpiritPowerPlayerScript::OnLogout

    // ---- 旧核心接口逐字对应 ----
    void Init(Player* player);
    void SendPacket(Player* player);
    void Update(Player* player, uint32 value, bool ins = true, bool notice = true);
    void UpdateMax(Player* player, uint32 maxValue);
    void GetDBValue(Player* player);
    void SaveToDB(Player* player);

    // 旧 Player::Update 里的 2 秒计时器段落
    void UpdateTimer(Player* player, uint32 diff);

    // ---- 只读访问器(供 Requirement / GCAddon / 命令 / 后续序位复用) ----
    int32  GetValue(Player* player) const;
    uint32 GetMaxValue(Player* player) const;

    // 把"灵力读取器 + 灵力扣除器"注册给 framework 的 Requirement(替代旧核心
    // Requirement.cpp 里对 player->SpiritPower 的直接读取与 sSpiritPower->Update 直调)。
    // 由本序位的注册函数在启动期调用一次。
    void RegisterToRequirement();

private:
    SpiritPower() = default;
    ~SpiritPower() = default;
    SpiritPower(SpiritPower const&) = delete;
    SpiritPower& operator=(SpiritPower const&) = delete;

    // 下面两个必须在已持有 _mutex 的前提下调用
    SpiritPowerState&       Ensure(Player* player);
    SpiritPowerState const* Find(Player* player) const;

    // 玩家登录/登出与 PlayerScript 钩子可能跑在不同地图线程上(MapUpdater 多线程),
    // 共用一张表就是数据竞争 —— 与 MIGRATION_PROGRESS.md §6.2 同级, 必须加锁。
    mutable std::mutex                                _mutex;
    std::unordered_map<ObjectGuid, SpiritPowerState>  _states;
};

#define sSpiritPower SpiritPower::instance()

#endif // MODZH_CHARS_SPIRITPOWER_H__
