#include "SpiritPower.h"

#include "Chat.h"
#include "DatabaseEnv.h"
#include "GCAddon.h"
#include "Log.h"
#include "Player.h"
#include "QueryResult.h"
#include "Requirement.h"

// ==================================================================================================
// 序位 28 SpiritPower —— 数据层 + 业务层
//
// 与旧核心 Custom/SpiritPower/SpiritPower.cpp 逐函数对应, 只做两类替换:
//   1) player->SpiritPower / MaxSpiritPower / SpiritPowerTimer  -> 本模块自管 _states 里的同名字段;
//   2) characters 表的 2 列                                       -> 模块自管角色库表 `_灵力`。
// 其它一律照抄(包括"Update 不落库、只有 UpdateMax 立即落库"这条旧核心的既有行为)。
//
// 表名在 SQL 字符串里**直接写全**(不用 {} 占位), 便于静态校验脚本按列序核对 —— 与 B2/B3 同风格。
//
// 钩子接入见 SpiritPowerHooks.cpp(文件头有"旧调用点 -> 新钩子"对照表)。
// ==================================================================================================

SpiritPowerState& SpiritPower::Ensure(Player* player)
{
    return _states[player->GetGUID()];
}

SpiritPowerState const* SpiritPower::Find(Player* player) const
{
    auto const itr = _states.find(player->GetGUID());
    return itr != _states.end() ? &itr->second : nullptr;
}

int32 SpiritPower::GetValue(Player* player) const
{
    if (!player)
        return 0;

    std::lock_guard<std::mutex> guard(_mutex);
    SpiritPowerState const* state = Find(player);
    return state ? state->value : SpiritPowerState().value;
}

uint32 SpiritPower::GetMaxValue(Player* player) const
{
    if (!player)
        return 0;

    std::lock_guard<std::mutex> guard(_mutex);
    SpiritPowerState const* state = Find(player);
    return state ? state->maxValue : SpiritPowerState().maxValue;
}

// 旧 SpiritPower::Init —— 登录时读库 + 下发
void SpiritPower::Init(Player* player)
{
    if (!player)
        return;

    GetDBValue(player);
    SendPacket(player);
}

// 旧 SpiritPower::OnLogin / OnLogout 的挂点(见 SpiritPowerHooks.cpp)
void SpiritPower::OnLogin(Player* player)
{
    Init(player);
}

void SpiritPower::OnLogout(Player* player)
{
    if (!player)
        return;

    SaveToDB(player);

    // 旧核心该状态挂在 Player 对象上, 随对象销毁自动消失; 模块自管容器必须显式 erase,
    // 否则长期运行会按"历史上线过的角色数"无限增长。
    std::lock_guard<std::mutex> guard(_mutex);
    _states.erase(player->GetGUID());
}

// 旧 SpiritPower::SendPacket
void SpiritPower::SendPacket(Player* player)
{
    if (!player)
        return;

    int32  value    = 0;
    uint32 maxValue = 0;
    {
        std::lock_guard<std::mutex> guard(_mutex);
        SpiritPowerState& state = Ensure(player);
        value    = state.value;
        maxValue = state.maxValue;
    }

    // 旧核心: oss << player->SpiritPower << " "; oss << player->MaxSpiritPower;
    // 注意 SpiritPower 是 int32, 格式化时必须保持有符号(负值在旧核心会原样发给客户端)。
    sGCAddon->SendPacketTo(player, "GC_S_SPIRITPOWER", Acore::StringFormat("{} {}", value, maxValue));
}

// 旧 SpiritPower::Update
void SpiritPower::Update(Player* player, uint32 value, bool ins, bool notice)
{
    if (!player)
        return;

    int32 gap = 0;
    {
        std::lock_guard<std::mutex> guard(_mutex);
        SpiritPowerState& state = Ensure(player);

        int32 ori = state.value;

        if (!ins)
        {
            state.value -= int32(value);

            if (state.value < 0)
                state.value = 0;
        }
        else
        {
            state.value += int32(value);

            // 旧核心此处是 `if (player->SpiritPower > player->MaxSpiritPower)`,
            // 即 int32 与 uint32 比较 —— 负数会被隐式转成巨大的 uint32 从而必然命中夹取。
            // 逐字保留该语义(不要"顺手"改成有符号比较)。
            if (uint32(state.value) > state.maxValue)
                state.value = int32(state.maxValue);
        }

        gap = ori - state.value;
    }

    if (gap == 0)
        return;

    if (notice)
    {
        if (gap > 0)
            ChatHandler(player->GetSession()).PSendSysMessage("[灵力]消耗{}", uint32(gap));
        else
            ChatHandler(player->GetSession()).PSendSysMessage("[灵力]增加{}", uint32(-gap));
    }

    SendPacket(player);
}

// 旧 SpiritPower::UpdateMax
void SpiritPower::UpdateMax(Player* player, uint32 maxValue)
{
    if (!player)
        return;

    // 旧核心写的是 `if (maxValue <= 0)`, maxValue 为 uint32 ⇒ 等价于 `== 0`
    if (maxValue == 0)
        return;

    {
        std::lock_guard<std::mutex> guard(_mutex);
        Ensure(player).maxValue = maxValue;
    }

    SendPacket(player);

    // 旧核心: CharacterDatabase.DirectPExecute("UPDATE characters SET MaxSpiritPower = %u WHERE guid = %u", ...)
    // 新核心 `characters` 表没有这两列(零核心改动) ⇒ 落到模块自管表。
    // 用 INSERT ... ON DUPLICATE KEY UPDATE 而非裸 UPDATE: 旧核心 UPDATE 的是必然存在的 characters 行,
    // 而本模块的表行是登录后按需创建的, 裸 UPDATE 在新角色上会静默不生效。
    CharacterDatabase.Execute("INSERT INTO `_灵力` (`角色GUID`, `最大灵力`) VALUES ({}, {}) "
                              "ON DUPLICATE KEY UPDATE `最大灵力` = {}",
                              player->GetGUID().GetCounter(), maxValue, maxValue);

    ChatHandler(player->GetSession()).PSendSysMessage("最大[灵力]设置为{}", maxValue);
}

// 旧 SpiritPower::GetDBValue
void SpiritPower::GetDBValue(Player* player)
{
    if (!player)
        return;

    // 旧核心: SELECT SpiritPower,MaxSpiritPower FROM characters WHERE guid = %u
    // 新核心: 同列序的模块自管表。查不到行时保留构造默认值(0 / 100), 与旧核心读到的
    // characters 默认列值一致。
    QueryResult result = CharacterDatabase.Query("SELECT `灵力`, `最大灵力` FROM `_灵力` WHERE `角色GUID` = {}",
                                                 player->GetGUID().GetCounter());

    std::lock_guard<std::mutex> guard(_mutex);
    SpiritPowerState& state = Ensure(player);

    if (!result)
        return;

    Field* fields = result->Fetch();
    state.value    = fields[0].Get<int32>();
    state.maxValue = fields[1].Get<uint32>();
}

// 旧 SpiritPower::SaveToDB —— 只落 `灵力`, 不落 `最大灵力`(后者只在 UpdateMax 里落库)
void SpiritPower::SaveToDB(Player* player)
{
    if (!player)
        return;

    int32 value = 0;
    uint32 maxValue = 0;
    {
        std::lock_guard<std::mutex> guard(_mutex);
        SpiritPowerState& state = Ensure(player);
        value    = state.value;
        maxValue = state.maxValue;
    }

    // 旧核心: UPDATE characters SET SpiritPower = %u WHERE guid = %u
    CharacterDatabase.Execute("INSERT INTO `_灵力` (`角色GUID`, `灵力`, `最大灵力`) VALUES ({}, {}, {}) "
                              "ON DUPLICATE KEY UPDATE `灵力` = {}",
                              player->GetGUID().GetCounter(), value, maxValue, value);
}

// 旧 Player::Update 里的 2 秒计时器段落(Player.cpp:2258-2263)
void SpiritPower::UpdateTimer(Player* player, uint32 diff)
{
    if (!player)
        return;

    bool tick = false;
    {
        std::lock_guard<std::mutex> guard(_mutex);
        SpiritPowerState& state = Ensure(player);

        state.timer += diff;

        // 旧核心用的是 `>`(不是 `>=`), 逐字保留
        if (state.timer > INTERVAL)
        {
            state.timer = 0;
            tick = true;
        }
    }

    if (tick)
        Update(player, 1, true, false);
}

// 替代旧核心 Requirement.cpp:713 的 `sSpiritPower->Update(player, desSpiritPower, false)`
// 与 Requirement 里对 player->SpiritPower 的直接读取。
void SpiritPower::RegisterToRequirement()
{
    sReq->RegisterSpiritPowerReader(
        [](Player* player) -> int32
        {
            return sSpiritPower->GetValue(player);
        },
        [](Player* player, uint32 count, std::string const& /*reason*/)
        {
            // 旧核心 Requirement.cpp:713 是 `Update(player, desSpiritPower, false)`
            // (ins=false, notice 取默认 true), 逐字对应。
            sSpiritPower->Update(player, count, false);
        });

    LOG_INFO("module.zhchars", "SpiritPower: 已向 Requirement 注册 灵力 读取器/扣除器");
}
