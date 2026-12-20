#include "AntiFarm.h"

#include <mutex>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "Chat.h"
#include "GCAddon.h"
#include "Log.h"
#include "Player.h"
#include "Random.h"
#include "Reward.h"
#include "SharedDefines.h"
#include "Switch.h"
#include "UnitDefines.h"
#include "WorldSession.h"

// ==================================================================================================
// 人机验证 / 防挂机 (AntiFarm) —— 序位 23, 数据层 + 业务层
//
// 旧核心: xiaohuaiazcore/src/server/scripts/Custom/AntiFarm/ (AntiFarm.h 39 + AntiFarm.cpp 157)
//
// 本文件与旧实现逐行对应, 差异只有三处:
//   1) 玩家的 4 个自定义字段换成模块自管的 `_states`(见 AntiFarm.h);
//   2) `atoi(sSwitch->GetFlagByIndex(...).c_str())` 换成等价的 `sSwitch->GetValueByIndex(...)`;
//   3) SendCheck 里"去重随机抽 1~9"的拒绝采样换成一次 Fisher-Yates 洗牌(结果同为 1~9 的随机
//      排列, 但循环次数确定, 不会再因运气差而空转)。
//
// ★ 线程安全(2026-09-20 跨批清账补): 见 `AntiFarm.h` 的"★ 线程安全"。要点:
//   * `_states` 会被**地图线程**(`OnPlayerUpdate` / `CanPrepare`)与**世界更新线程**
//     (登录 / 登出 / GC 协议回调 / GM 命令)并发访问 ⇒ 必须加锁;
//   * ★ 2026-09-28: 4 个**参数标量**(`_interval` / `_timeout` / `_rewId` / `_onOff`)**同样纳入
//     `_mutex`** —— 因为本序位补回了 `OnAfterConfigLoad` 钩子, `SetParams()` 现在可在地图线程
//     运行期重跑(原"只在启动期写"的无锁前提失效)。详见 `AntiFarm.h` 私有段的成员注释。
//   * 分两段: **锁内只取快照与改状态**, 副作用(发奖励 / 发提示 / 改玩家控制状态)一律放锁外。
// ==================================================================================================

namespace
{
    // 旧 AntiFarm.h 顶部的两个宏: 配置未填或填 0 时的兜底值(单位: 秒)
    constexpr uint32 DEFAULT_INTERVAL_SEC = 1800;
    constexpr uint32 DEFAULT_TIMEOUT_SEC  = 30;

    // 旧 AntiFarm::DoCheck —— 允许答错的次数上限; 达到即 Ban
    constexpr uint32 MAX_RETRY_COUNT = 3;

    // 客户端 9 宫格: 数字范围 1~9
    constexpr uint32 CHECK_NUM_MIN = 1;
    constexpr uint32 CHECK_NUM_MAX = 9;

    constexpr char const* GC_SEND_OPCODE = "GC_S_ANTIFARM";
}

// ★★ 2026-09-28: 本函数现已**可在运行期重跑**(补回了 `OnAfterConfigLoad(bool reload)` 钩子,
//    见 `AntiFarmHooks.cpp`)⇒ 4 个参数标量从"启动后不变"变成"运行期可变", 故**持 `_mutex` 写**
//    (地图线程会在 `UpdateTimer` 里读它们)。⚠️ 读 `sSwitch` 仍在锁外 —— 避免与 Switch 内部同步
//    产生嵌套锁序; 先把 4 个新值算进局部变量, 再一次性进锁提交(保证读者看到的是**一致的一组**)。
//    (2026-09-20 的"刻意不补"与 2026-09-28 的"前提已变更、但仍不能直接补"两版注释均已被本节取代。)
void AntiFarm::SetParams()
{
    // 旧 AntiFarm::SetParams: atoi(GetFlagByIndex(ST_ANTFARM, n)) * IN_MILLISECONDS
    int32 const intervalSec = sSwitch->GetValueByIndex(ST_ANTFARM, 1);
    int32 const timeoutSec  = sSwitch->GetValueByIndex(ST_ANTFARM, 2);

    uint32 const interval = (intervalSec > 0 ? uint32(intervalSec) : DEFAULT_INTERVAL_SEC) * IN_MILLISECONDS;
    uint32 const timeout  = (timeoutSec > 0 ? uint32(timeoutSec) : DEFAULT_TIMEOUT_SEC) * IN_MILLISECONDS;
    uint32 const rewId    = uint32(sSwitch->GetValueByIndex(ST_ANTFARM, 3));
    bool   const onOff    = sSwitch->GetOnOff(ST_ANTFARM);

    {
        std::lock_guard<std::mutex> guard(_mutex);

        _interval = interval;
        _timeout  = timeout;
        _rewId    = rewId;
        _onOff    = onOff;
    }

    // 日志用局部值(不在锁内做 I/O, 也不在解锁后重读成员 —— 那样值可能已被下一次 SetParams 覆盖)。
    LOG_INFO("modules.mod-zh-combat",
             "AntiFarm: 已装载参数 —— 开关={} 检查间隔={} 秒 应答超时={} 秒 奖励模板ID={}",
             onOff ? "开" : "关", interval / IN_MILLISECONDS, timeout / IN_MILLISECONDS, rewId);
}

// ⚠️ 假定调用方已持 `_mutex`。
AntiFarm::AntiFarmState& AntiFarm::GetStateLocked(ObjectGuid const& guid)
{
    return _states[guid];
}

void AntiFarm::SendCheck(Player* player)
{
    if (!player)
        return;

    std::vector<uint32> nums;
    uint32 targetNum = 0;

    {
        std::lock_guard<std::mutex> guard(_mutex);

        AntiFarmState& state = GetStateLocked(player->GetGUID());

        ++state.count;
        state.num = urand(CHECK_NUM_MIN, CHECK_NUM_MAX);
        targetNum = state.num;

        // 9 宫格的数字排列: 旧核心用"随机抽 + 去重"凑满 9 个(拒绝采样, 循环次数不定),
        // 这里改为先填 1~9 再做一次 Fisher-Yates 洗牌, 结果同样是 1~9 的一个随机排列。
        for (uint32 i = CHECK_NUM_MIN; i <= CHECK_NUM_MAX; ++i)
            nums.push_back(i);

        for (std::size_t i = nums.size() - 1; i > 0; --i)
            std::swap(nums[i], nums[urand(0, uint32(i))]);
    }

    // 协议串: "目标数字#排列1:排列2:...:排列9:" —— 拼串与发包都在锁外。
    std::ostringstream oss;
    oss << targetNum << "#";

    for (uint32 num : nums)
        oss << num << ":";

    sGCAddon->SendPacketTo(player, GC_SEND_OPCODE, oss.str());
}

void AntiFarm::DoCheck(Player* player, uint32 num)
{
    if (!player)
        return;

    // 锁内只取"答对了吗 / 还有机会吗"这两个布尔快照, 处置放锁外。
    bool correct = false;
    bool retryable = false;

    {
        std::lock_guard<std::mutex> guard(_mutex);

        AntiFarmState const& state = GetStateLocked(player->GetGUID());

        correct   = (state.num == num);
        retryable = (state.count < MAX_RETRY_COUNT);
    }

    if (correct)
        Action(player, AF_CHECK_SUCCESS);
    else if (retryable)
        Action(player, AF_CHECK_REPEAT);
    else
        Action(player, AF_CHECK_FAIL);
}

// ⚠️ 本方法**自身不持锁** —— 见 `AntiFarm.h` 的"★ 线程安全":
//    它只在锁内取一次快照(`count` + `_rewId`), 之后把副作用交给 `Ban` / `UnBan` / `SendCheck`
//    (这三个各自加锁)。这样既不会嵌套取锁, 也让 `sRew->Rew` 这类慢操作落在锁外。
// ★ 2026-09-28: 快照**必须**含 `_rewId` —— 它是本方法里唯一的"参数标量"读者, 且在**锁外**使用
//    (`sRew->Rew(player, rewId)`)。该标量现已可被 `.reload config` 重写 ⇒ 漏掉它就是数据竞争。
void AntiFarm::Action(Player* player, AntiFarmActions action)
{
    if (!player)
        return;

    WorldSession* session = player->GetSession();

    uint32 count = 0;
    uint32 rewId = 0;

    {
        std::lock_guard<std::mutex> guard(_mutex);

        AntiFarmState const& state = GetStateLocked(player->GetGUID());

        count = state.count;
        rewId = _rewId;
    }

    switch (action)
    {
        case AF_CHECK_SUCCESS:
            // 旧核心: player->GetSession()->SendAreaTriggerMessage("人机验证成功，感谢您的配合，祝游戏愉快！")
            session->SendAreaTriggerMessage("人机验证成功，感谢您的配合，祝游戏愉快！");
            UnBan(player);
            sRew->Rew(player, rewId);
            break;
        case AF_CHECK_REPEAT:
            ChatHandler(session).SendNotification("第{}次人机验证失败，请重新验证！", count);

            // 旧核心: AntiFarmTimer = 0(让下一轮超时窗口从零开始)
            {
                std::lock_guard<std::mutex> guard(_mutex);
                GetStateLocked(player->GetGUID()).timer = 0;
            }

            SendCheck(player);
            break;
        case AF_CHECK_FAIL:
            ChatHandler(session).SendNotification("第{}次人机验证失败，无法继续游戏！请重新上线！", count);
            Ban(player);
            break;
        case AF_CHECK_TIME_OUT:
            ChatHandler(session).SendNotification(std::string_view("人机验证超时，你的游戏已被暂停！"));
            Ban(player);
            SendCheck(player);
            break;
        case AF_CHECK_KILL:
            ChatHandler(session).SendNotification(std::string_view("非法验证，无法继续游戏！请重新上线！"));
            Ban(player);
            break;
        default:
            break;
    }
}

void AntiFarm::Ban(Player* player)
{
    if (!player)
        return;

    {
        std::lock_guard<std::mutex> guard(_mutex);

        AntiFarmState& state = GetStateLocked(player->GetGUID());

        state.num    = 0;
        state.count  = 0;
        state.timer  = 0;
        state.banned = true;
    }

    // 旧核心: SetMovement(MOVE_ROOT) —— 新核心已无 SetMovement, 等价物是 SetControlled(true, UNIT_STATE_ROOT)
    player->SetControlled(true, UNIT_STATE_ROOT);
    player->SetStandState(UNIT_STAND_STATE_SIT);
    // 旧核心: SetFlag(PLAYER_FLAGS, PLAYER_FLAGS_UNK24) —— 禁用包括自动攻击在内的全部近战能力
    player->SetPlayerFlag(PLAYER_FLAGS_UNK24);
}

void AntiFarm::UnBan(Player* player)
{
    if (!player)
        return;

    {
        std::lock_guard<std::mutex> guard(_mutex);

        AntiFarmState& state = GetStateLocked(player->GetGUID());

        state.num    = 0;
        state.count  = 0;
        state.timer  = 0;
        state.banned = false;
    }

    player->SetControlled(false, UNIT_STATE_ROOT);
    player->RemovePlayerFlag(PLAYER_FLAGS_UNK24);

    // 注意: 旧核心的 UnBan **不会**复位站立状态(只有 Ban 会 SetStandState(SIT)), 这里保持一致
}

bool AntiFarm::DisableCombat(Player* player)
{
    if (!player)
        return false;

    // 热路径(每次施法一次, 地图线程): 锁内只取一个 bool 快照。
    bool banned = false;

    {
        std::lock_guard<std::mutex> guard(_mutex);
        banned = GetStateLocked(player->GetGUID()).banned;
    }

    if (!banned)
        return false;

    ChatHandler(player->GetSession()).SendNotification(std::string_view("人机验证未通过，无法继续游戏！请重新登录游戏！"));

    player->SetControlled(true, UNIT_STATE_ROOT);
    player->SetStandState(UNIT_STAND_STATE_SIT);
    player->SetPlayerFlag(PLAYER_FLAGS_UNK24);

    return true;
}

void AntiFarm::UpdateTimer(Player* player, uint32 diff)
{
    if (!player)
        return;

    // 锁内只推进计时器并得出"该做什么", 实际动作(可能发奖励 / Ban / 发包)放锁外。
    AntiFarmActions pendingAction = AF_CHECK_SUCCESS;
    bool hasAction   = false;
    bool sendCheck   = false;

    {
        std::lock_guard<std::mutex> guard(_mutex);

        if (!_onOff)
            return;

        AntiFarmState& state = GetStateLocked(player->GetGUID());
        state.timer += diff;

        // 旧 Player.cpp:2331 —— count != 0 表示"已发出验证、等待应答", 此时判超时
        if (state.count != 0)
        {
            if (state.timer > _timeout)
            {
                state.timer  = 0;
                pendingAction = AF_CHECK_TIME_OUT;
                hasAction    = true;
            }
        }
        else if (state.timer >= _interval)
        {
            state.timer = 0;
            sendCheck   = true;
        }
    }

    if (hasAction)
        Action(player, pendingAction);
    else if (sendCheck)
        SendCheck(player);
}

uint32 AntiFarm::GetStateCount(Player* player)
{
    if (!player)
        return 0;

    std::lock_guard<std::mutex> guard(_mutex);
    return GetStateLocked(player->GetGUID()).count;
}

void AntiFarm::ResetState(Player* player)
{
    if (!player)
        return;

    std::lock_guard<std::mutex> guard(_mutex);
    _states.erase(player->GetGUID());
}
