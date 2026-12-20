#include "AntiCheat.h"

#include <cmath>
#include <ctime>
#include <mutex>
#include <sstream>
#include <string>

#include "Common.h"
#include "CommonFunc.h"
#include "Creature.h"
#include "DatabaseEnv.h"
#include "Log.h"
#include "Map.h"
#include "MotionMaster.h"
#include "Object.h"
#include "Player.h"
#include "Random.h"
#include "SharedDefines.h"
#include "StringFormat.h"
#include "Switch.h"
#include "Unit.h"
#include "UnitAI.h"
#include "WorldPacket.h"
#include "WorldSession.h"
#include "WorldSessionMgr.h"

// ==================================================================================================
// 反作弊 (AntiCheat) —— 序位 24, 数据层 + 业务层
//
// 旧核心: xiaohuaiazcore/src/server/scripts/Custom/AntiCheat/ (AntiCheat.h 55 + AntiCheat.cpp 357)
//
// 本文件与旧实现逐行对应, 差异集中在三处(都是"核心零改动"下必须的等价替代):
//   1) 玩家/生物/Unit 上的 8 个自定义字段 -> 模块自管的三个容器(见 AntiCheat.h);
//   2) 写检测日志用的 `CHAR_INS_AC` 预编译语句在新核心无法注册(会给核心加枚举),
//      改为一次性 `CharacterDatabase.Execute` 直接写同一张表 `chatacters_anticheat`
//      (表名沿用旧核心, 含其历史拼写; 建表脚本见 sql/base/mod_zh_combat_characters.sql);
//   3) `sWorld->SendGlobalGMMessage` -> `sWorldSessionMgr->SendGlobalGMMessage`(新核心改名)。
//
// ⚠️ 旧核心源码里 `pl->GetLastMoveClientTimestamp()` **只有调用、没有定义**
//    (全仓库检索只在一个 commit 补丁文件里出现过定义), 本模块按其补丁语义自行维护:
//    "上一次移动包的客户端时间戳", 在每个移动包处理末尾更新。
//
// --------------------------------------------------------------------------------------------------
// ★ 线程安全(2026-09-20 跨批清账补 —— 原文完全没有同步)
//
//   完整论证见 `AntiCheat.h` 的"★ 线程安全"。落到本文件的形态是**两段式**:
//
//     ① 锁内 = **纯判定**。`EvaluateMovementLocked()` / `CheckFlyLocked()` 只读写状态、
//        算出结论, **不产生任何副作用**。
//     ② 锁外 = **副作用**。`SaveAndNotice()`(全服 GM 公告 / 改朝向 / 传送 / 踢线 / 同步 DB 落库)
//        一律在**出锁之后**调用。
//
//   ⚠️ 为什么必须拆: `CheckMovementInfo` 是**每个移动包一次**的热路径(`MSG_MOVE_*` 是
//      `PROCESS_THREADSAFE`, 由地图线程处理), 而 `SaveAndNotice` 里有**同步 DB 写入**。
//      若把副作用留在锁内, 一次判定就会把**全部地图线程**的移动包与施法(`CanPrepare` ->
//      `DisableCombat`)一起堵住 —— 而飞天检测的落库概率是 1/4, 触发频率并不低。
//
//   ★ 2026-09-20 跨批清账后: `SaveAndNotice` **完全不取锁** —— 它原本只为读 `_actionType` 取一次锁,
//   而 `_actionType` 已改为在该函数内**现读** `sSwitch`(不再是成员, 与旧核心 `AntiCheat.cpp:82` 一致;
//   原因见 `AntiCheat.h` 的成员注释与 `AntiCheatHooks.cpp` 注 ②)。
//   ⇒ 它更加不是"持锁方法", "加锁方法 -> 加锁方法"的边数为 **0**, 用 `std::mutex` 即可。
// ==================================================================================================

namespace
{
    // 旧核心写死在 AntiCheat.cpp 里的常量
    constexpr uint32 SPEEDHACK_COOLDOWN_SEC    = 1;      // 同一单位 1 秒内只判一次
    constexpr uint32 ACK_MOUNT_DURATION        = 3 * IN_MILLISECONDS;
    constexpr float  TELEPORT_DIFFDIST_LIMIT   = 70.0f;  // 超出该值判"传送", 否则判"加速"
    constexpr float  MIN_CHECK_DISTANCE        = 5.6f;   // 位移小于该值不判
    constexpr float  MIN_PING                  = 60.0f;

    // 旧 Player.cpp:2307-2315 的 m_otherhackTimer: 每 0.5 秒做一次飞天检测
    constexpr uint32 FLY_CHECK_INTERVAL = IN_MILLISECONDS / 2;
    constexpr uint32 PRISION_MAP_ID = 1;
    constexpr float  PRISION_X      = 16230.157227f;
    constexpr float  PRISION_Y      = 16406.478516f;
    constexpr float  PRISION_Z      = -64.37920f;

    // 飞天检测里取地形高度时抬高的量(旧核心: m_positionZ + 1.8f)
    constexpr float  HEIGHT_PROBE_OFFSET = 1.8f;
}

void AntiCheat::SetParams()
{
    // 旧核心: 全局 `AntiCheatType`(由 Switch::Load 从 ST_ANTICHEAT 填入) + 配置项 "Frozen.FG"
    // ⚠️ 本函数挂在 `OnAfterConfigLoad` 上 ⇒ **`.reload config` 时会在地图线程运行期间重写
    //    `_enabled`** ⇒ 必须与地图线程的读互斥(故加锁; 对比 AntiFarm 的同类标量是启动期一次写入)。
    //
    // ★ 2026-09-20 跨批清账 —— 修掉一处**静默错误**: 这里原本还快照 `_actionType = sSwitch->GetValue(...)`。
    //   但 `Switch::Load()` 挂在 base 的 `OnLoadCustomDatabaseTable`(`World.cpp:376`), **晚于**本钩子
    //   (`OnAfterConfigLoad`, `:297`) ⇒ 启动时 `SwitchVec` 还是空的、`GetValue` 恒返回 0
    //   ⇒ `_actionType` 被写成 `AC_ACTION_FALL`, 与运维在 `__通用配置` 里配的处置方式无关。
    //   而旧核心是**在 `SaveAndNotice()` 里现读**全局(`旧 AntiCheat.cpp:82`) ⇒ 正确做法是照抄"现读",
    //   而不是快照。已改为在 `SaveAndNotice()` 内直接 `sSwitch->GetValue(ST_ANTICHEAT)`,
    //   顺带也去掉了对"base 必须先注册"这一顺序假设的依赖。
    {
        std::lock_guard<std::mutex> guard(_mutex);
        _enabled = sConfigMgr->GetOption<bool>("Frozen.FG", false);
    }

    LOG_INFO("modules.mod-zh-combat",
             "AntiCheat: 已装载参数 —— 开关={} (处置方式在每次判定时现读 `__通用配置`)",
             _enabled ? "开" : "关");
}

// ⚠️ 以下两个访问器**假定调用方已持 `_mutex`**(不再自行加锁) —— 见 `AntiCheat.h` 的"★ 线程安全"。
AntiCheat::PlayerState& AntiCheat::GetPlayerStateLocked(ObjectGuid const& guid)
{
    return _playerStates[guid];
}

AntiCheat::CreatureState& AntiCheat::GetCreatureStateLocked(ObjectGuid const& guid)
{
    return _creatureStates[guid];
}

std::string AntiCheat::GetTimeString() const
{
    // 旧 AntiCheat::GetTimeString: ACE_OS::localtime_r -> 拼 "20xx年x月x日星期x x时x分"
    // 新核心不再依赖 ACE, 直接用标准库。
    // ⚠️ 纯函数, 不碰成员状态 ⇒ 不需要锁。
    std::time_t const now = std::time(nullptr);
    std::tm localTime{};

#ifdef _WIN32
    localtime_s(&localTime, &now);
#else
    localtime_r(&now, &localTime);
#endif

    constexpr char const* WEEK_DAYS[] = { "日", "一", "二", "三", "四", "五", "六" };

    std::ostringstream oss;
    oss << (localTime.tm_year + 1900) << "年"
        << (localTime.tm_mon + 1) << "月"
        << localTime.tm_mday << "日"
        << "星期" << WEEK_DAYS[localTime.tm_wday % 7]
        << " " << localTime.tm_hour << "时" << localTime.tm_min << "分";

    return oss.str();
}

// ⚠️ 副作用出口: **必须在锁外调用**(见文件头"★ 线程安全")。
//    ★ 2026-09-20 跨批清账后本函数**完全不加锁** —— 处置方式改为**现读** `sSwitch`(见下)。
bool AntiCheat::SaveAndNotice(Player* player, ACTypes type, float z)
{
    if (!player)
        return false;

    // 旧核心 `AntiCheat.cpp:82`: `AC_ACTION_TYPES actionType = AC_ACTION_TYPES(AntiCheatType);`
    // —— 就是**在本函数里现读**那个全局(全局由 `Switch::Load` 从 ST_ANTICHEAT 填入)。
    // 这里照抄"现读"而不是在 `SetParams()` 里快照: 好处见 `AntiCheat.h` 的成员注释
    // (去掉钩子注册顺序依赖 + 避免启动时读到还没装载的 `Switch`)。
    // ⚠️ 无需加锁(2026-09-28 更新): 原依据"`SwitchVec` 启动装载后只读、其热重载已被刻意
    //    放弃"**已失效** —— base 现已恢复 `Switch` 热重载。新依据是 `Switch` 内部的"原子换
    //    指针 + 旧表永不释放"双缓冲(见 `Switch.cpp`)⇒ 本处单次 `GetValue` 永不读到半成品。
    uint32 actionType = uint32(sSwitch->GetValue(ST_ANTICHEAT));

    std::string text;
    bool save = false;

    switch (type)
    {
        case AC_FLY:
            // 旧核心: 1/4 概率落库
            save = (urand(0, 3) == 1);
            text = "飞天";
            actionType = AC_ACTION_FALL;
            break;
        case AC_OTHER:
            text = "其他";
            save = false;
            actionType = AC_ACTION_FALL;
            break;
        case AC_SPEED:
            if (actionType == AC_ACTION_IGNORE_SPEED)
                return false;

            save = (urand(0, 3) == 1);
            text = "加速";
            actionType = AC_ACTION_PULL;
            break;
        case AC_TELE:
            text = "传送";
            save = true;
            break;
        default:
            return false;
    }

    // 旧核心: "|cFFFFFC00<外挂检测>|r |cFF60FF00" << sCF->GetNameLink(player) << "|r |cFFFFFC00使用|r<" << text << ">"
    std::string const notice = Acore::StringFormat("|cFFFFFC00<外挂检测>|r |cFF60FF00{}|r |cFFFFFC00使用|r<{}>",
                                                   sCF->GetNameLink(player), text);

    WorldPacket data(SMSG_NOTIFICATION, notice.size() + 1);
    data << notice;
    sWorldSessionMgr->SendGlobalGMMessage(&data);

    player->SetOrientation(frand(-3.0f, 3.0f));

    switch (actionType)
    {
        case AC_ACTION_PULL:
            player->TeleportTo(player->GetMapId(), player->GetPositionX(), player->GetPositionY(),
                               player->GetPositionZ(), player->GetOrientation());
            break;
        case AC_ACTION_TELE_HOME:
            player->TeleportTo(player->m_homebindMapId, player->m_homebindX, player->m_homebindY,
                               player->m_homebindZ, player->GetOrientation());
            break;
        case AC_ACTION_PRISION:
            player->TeleportTo(PRISION_MAP_ID, PRISION_X, PRISION_Y, PRISION_Z, player->GetOrientation());
            break;
        case AC_ACTION_KICK:
            player->GetSession()->KickPlayer(true);
            break;
        case AC_ACTION_BAN_CHAR:
        case AC_ACTION_BAN_ACC:
            // 旧核心这里就是空分支, 未实现
            break;
        case AC_ACTION_FALL:
            player->TeleportTo(player->GetMapId(), player->GetPositionX(), player->GetPositionY(), z,
                               player->GetOrientation());
            break;
        default:
            break;
    }

    if (save)
    {
        // 旧核心: CHAR_INS_AC("INSERT INTO chatacters_anticheat (name,account,type,time) VALUES (?,?,?,?)")
        // 新核心不给核心加预编译语句枚举, 改为直接执行同一条写入(表与列名完全沿用旧核心)。
        CharacterDatabase.Execute("INSERT INTO `chatacters_anticheat` (`name`, `account`, `type`, `time`) "
                                  "VALUES ('{}', {}, '{}', '{}')",
                                  player->GetName(), player->GetSession()->GetAccountId(), text, GetTimeString());
    }

    return true;
}

// --------------------------------------------------------------------------------------------------
// ① 锁内: 一个移动包的**纯判定** —— 不产生任何副作用, 只读写状态并给出结论。
//    ⚠️ 假定调用方已持 `_mutex`。旧 AntiCheat.cpp:161-229 的判定部分逐行对应。
// --------------------------------------------------------------------------------------------------
bool AntiCheat::EvaluateMovementLocked(Player* player, MovementInfo const& movementInfo, ACTypes& outType)
{
    std::time_t const now = std::time(nullptr);
    time_t& cooldown = _speedHackCooldowns[player->GetGUID()];

    // 旧核心: `if (t - unit->GetSpeedHackCooldown() < 1) return false;`
    if (now - cooldown < SPEEDHACK_COOLDOWN_SEC)
        return false;

    cooldown = now;

    PlayerState& state = GetPlayerStateLocked(player->GetGUID());

    if (state.lastMoveClientTimestamp == 0)
        return false;

    if (player->IsFalling() || player->IsInFlight() || player->GetTransport() ||
        player->HasUnitMovementFlag(MOVEMENTFLAG_ONTRANSPORT) ||
        player->HasUnitState(UNIT_STATE_IGNORE_ANTISPEEDHACK) ||
        player->IsGameMaster())
    {
        return false;
    }

    if (state.skipOnePacket)
    {
        state.skipOnePacket = false;
        return false;
    }

    float const realPing = float(player->GetSession()->GetLatency());
    float const ping     = realPing < MIN_PING ? MIN_PING : realPing;
    float const speed    = (player->IsFlying() || player->CanFly()) ? player->GetSpeed(MOVE_FLIGHT)
                                                                    : player->GetSpeed(MOVE_RUN);

    // 旧 AntiCheat.cpp:194 —— `difftime` 的第二项 `(getMSTime() - movementInfo.time) / 10000000000`
    // 量纲不成立(毫秒差除以 1e10), 实际恒为 ~0。逐字保留以免改变判定阈值。
    float const diffTime = (float(movementInfo.time) - float(state.lastMoveClientTimestamp)) * 0.001f
                         + (float(getMSTime()) - float(movementInfo.time)) / 10000000000.0f
                         + (ping * 0.001f);

    float const normalDistance = speed * diffTime + 0.1f;
    float const distance = player->GetExactDist2d(movementInfo.pos.GetPositionX(),
                                                  movementInfo.pos.GetPositionY());
    float const diffDistance = distance - normalDistance;

    if (diffDistance < 0 || distance < MIN_CHECK_DISTANCE)
        return false;

    if (state.underACKmount)
    {
        // 骑 ACK 坐骑时只判"传送", 不判"加速"(旧核心同款宽容处理)
        if (diffDistance <= TELEPORT_DIFFDIST_LIMIT)
            return false;

        outType = AC_TELE;
        return true;
    }

    outType = (diffDistance > TELEPORT_DIFFDIST_LIMIT ? AC_TELE : AC_SPEED);
    return true;
}

bool AntiCheat::CheckMovementInfo(Unit* unit, MovementInfo const& movementInfo)
{
    if (!unit)
        return false;

    Player* player = unit->ToPlayer();

    if (!player)
        return false;

    // ① 锁内: 纯判定(含 `_enabled` 的读取 —— 它会被 `.reload config` 改写, 故也在锁内读)。
    ACTypes verdict = AC_OTHER;

    {
        std::lock_guard<std::mutex> guard(_mutex);

        if (!_enabled || !EvaluateMovementLocked(player, movementInfo, verdict))
            return false;
    }

    // ② 锁外: 处置(公告 / 传送 / 踢线 / 落库)。
    SaveAndNotice(player, verdict);
    return true;
}

// --------------------------------------------------------------------------------------------------
// ① 锁内: 飞天的**纯判定**。旧 AntiCheat::CheckMovementInfo(Player*) 的判定部分逐行对应。
//    ⚠️ 假定调用方已持 `_mutex`。
// --------------------------------------------------------------------------------------------------
bool AntiCheat::CheckFlyLocked(Player* player, float& outZ)
{
    if (!_enabled)
        return false;

    if (player->IsFalling() || player->IsInFlight() || player->GetTransport() ||
        player->HasUnitMovementFlag(MOVEMENTFLAG_ONTRANSPORT) ||
        player->HasUnitState(UNIT_STATE_IGNORE_ANTISPEEDHACK) ||
        GetPlayerStateLocked(player->GetGUID()).underACKmount ||
        player->IsGameMaster() || player->IsInWater())
    {
        return false;
    }

    bool const noFlyAuras = !(player->HasAuraType(SPELL_AURA_FLY) ||
                              player->HasAuraType(SPELL_AURA_MOD_FLIGHT_SPEED_ALWAYS) ||
                              player->HasAuraType(SPELL_AURA_MOD_INCREASE_MOUNTED_FLIGHT_SPEED) ||
                              player->HasAuraType(SPELL_AURA_MOD_INCREASE_FLIGHT_SPEED) ||
                              player->HasAuraType(SPELL_AURA_MOD_MOUNTED_FLIGHT_SPEED_ALWAYS) ||
                              player->HasAuraType(SPELL_AURA_MOD_FLIGHT_SPEED_NOT_STACKING));

    bool const noFlyFlags = (player->GetUnitMovementFlags() &
                             (MOVEMENTFLAG_DESCENDING | MOVEMENTFLAG_ASCENDING |
                              MOVEMENTFLAG_CAN_FLY | MOVEMENTFLAG_FLYING)) == 0;

    outZ = player->GetMap()->GetHeight(player->GetPhaseMask(), player->GetPositionX(),
                                       player->GetPositionY(), player->GetPositionZ() + HEIGHT_PROBE_OFFSET, true);

    // 旧核心: `if (no_fly_auras && !no_fly_flags && !pl->GMFlyON)`
    // GMFlyON 在旧核心里是 Player 的自定义字段, 全仓库没有赋值点(恒为 false),
    // 本模块同样保留"默认 false、暂无人赋值"的状态, 故该条件等价于 `noFlyAuras && !noFlyFlags`。
    return noFlyAuras && !noFlyFlags;
}

void AntiCheat::CheckFly(Player* player)
{
    if (!player)
        return;

    float z = 0.0f;
    bool detected = false;

    // ① 锁内: 纯判定
    {
        std::lock_guard<std::mutex> guard(_mutex);
        detected = CheckFlyLocked(player, z);
    }

    // ② 锁外: 处置
    if (detected)
        SaveAndNotice(player, AC_FLY, z);
}

void AntiCheat::CreatureReset(Creature* creature, uint32 diff)
{
    if (!creature)
        return;

    // ① 锁内: 只推进计时器并判断"该不该重置"(含 `GetCreatureStateLocked` 的按需建条目)。
    {
        std::lock_guard<std::mutex> guard(_mutex);

        CreatureState& state = GetCreatureStateLocked(creature->GetGUID());

        // 旧核心: `if (creature->C_ResetDistance <= 0 || !creature->IsInCombat()) return;`
        // C_ResetDistance 由同模块 UnitMod/CreatureMod(序位 26)写入; 未配置时恒为 0 => 直接跳过
        if (state.resetDistance <= 0.0f || !creature->IsInCombat())
            return;

        state.resetTimer += diff;

        if (state.resetTimer <= 3000)
            return;

        state.resetTimer = 0;

        // 旧核心: GetHomePosition().GetExactDist2d(creature) > C_ResetDistance
        if (creature->GetHomePosition().GetExactDist2d(creature) <= state.resetDistance)
            return;
    }

    // ② 锁外: 生物侧的副作用。放锁外是因为 `GetAI()->Reset()` 会跑脚本回调 ——
    //    若持锁调用, 回调里任何回到 AntiCheat 的路径(例如 AI 里再触发一次更新)都会自锁。
    creature->CombatStop(true);
    creature->GetThreatMgr().ClearAllThreat();
    creature->GetMotionMaster()->MoveTargetedHome();
    creature->GetAI()->Reset();
}

void AntiCheat::SetResetDistance(Creature* creature, float distance)
{
    if (!creature)
        return;

    std::lock_guard<std::mutex> guard(_mutex);
    GetCreatureStateLocked(creature->GetGUID()).resetDistance = distance;
}

void AntiCheat::SetUnderACKmount(Player* player)
{
    if (!player)
        return;

    std::lock_guard<std::mutex> guard(_mutex);

    PlayerState& state = GetPlayerStateLocked(player->GetGUID());

    // 旧 Player::SetUnderACKmount(): m_mountTimer = 3 * IN_MILLISECONDS; m_ACKmounted = true;
    state.mountTimer    = ACK_MOUNT_DURATION;
    state.underACKmount = true;
}

void AntiCheat::UpdateTimers(Player* player, uint32 diff)
{
    if (!player)
        return;

    bool flyDetected = false;
    float z = 0.0f;

    // ① 锁内: 推进两个计时器; 到点则做一次飞天**判定**(不处置)。
    {
        std::lock_guard<std::mutex> guard(_mutex);

        PlayerState& state = GetPlayerStateLocked(player->GetGUID());

        // ---- 旧 Player.cpp:2296-2306 的 m_ACKmounted / m_mountTimer ----
        if (state.underACKmount && state.mountTimer > 0)
        {
            if (diff >= state.mountTimer)
            {
                state.mountTimer    = 0;
                state.underACKmount = false;
            }
            else
                state.mountTimer -= diff;
        }

        // ---- 旧 Player.cpp:2307-2315 的 m_otherhackTimer: 每 0.5 秒做一次飞天检测 ----
        state.flyCheckTimer += diff;

        if (state.flyCheckTimer >= FLY_CHECK_INTERVAL)
        {
            state.flyCheckTimer = 0;
            flyDetected = CheckFlyLocked(player, z);
        }
    }

    // ② 锁外: 处置
    if (flyDetected)
        SaveAndNotice(player, AC_FLY, z);
}

void AntiCheat::UpdateLastMoveClientTimestamp(Player* player, uint32 timestamp)
{
    if (!player)
        return;

    std::lock_guard<std::mutex> guard(_mutex);
    GetPlayerStateLocked(player->GetGUID()).lastMoveClientTimestamp = timestamp;
}

void AntiCheat::ResetPlayerState(Player* player)
{
    if (!player)
        return;

    std::lock_guard<std::mutex> guard(_mutex);

    _playerStates.erase(player->GetGUID());
    _speedHackCooldowns.erase(player->GetGUID());
}

void AntiCheat::ResetCreatureState(Creature* creature)
{
    if (!creature)
        return;

    std::lock_guard<std::mutex> guard(_mutex);
    _creatureStates.erase(creature->GetGUID());
}

// --------------------------------------------------------------------------------------------------
// 以下 FixtimeBG 在旧核心是**纯死代码**, 按"保留但注释标注"的约定原样搬过来:
//   * `FixtimeBG::Load()` 第一行就是 `return;`, 查询永远不会执行, FixtimeBGMap 恒为空;
//   * `FixtimeBG::IsActive()` 在全仓库**没有任何调用点**。
// 启用方式: 删掉 Load() 里的 `return;`(并确保世界库有 `xy_battleground_reward` 表),
// 再在战场排队入口调用 IsActive() 做开关判断。
// 注: 该能力语义上属于"定时战场", 若 B7(mod-zh-pvp)要正式启用, 建议迁到 pvp 模块并改中文表名。
// --------------------------------------------------------------------------------------------------

void FixtimeBG_Load_Placeholder()
{
    // 占位: 旧核心的 FixtimeBG::Load / IsActive 未接线, 新核心同样不挂任何钩子。
    // 保留此注释块以免后人误以为"功能漏迁移"。
}
