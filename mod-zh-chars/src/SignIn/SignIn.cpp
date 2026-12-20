#include "SignIn.h"

#include <cstdlib>

#include "Chat.h"
#include "DatabaseEnv.h"
#include "GCAddon.h"
#include "Player.h"
#include "QueryResult.h"
#include "Reward.h"
#include "ScriptedGossip.h"
#include "StringFormat.h"

// ==================================================================================================
// 序位 31 SignIn —— 数据层 + 业务层(整体停用态, 见 SignIn.h 文件头)
//
// 与旧核心 Custom/SignIn/SignIn.cpp 逐函数对应, 只做两类替换:
//   player->signinTime / signinDays -> 本模块自管 _states;
//   characters.signin_time / signin_days 两列 -> 模块自管角色库表 `_签到`(**本模块不建该表**,
//   理由见 SignIn.h 文件头与 sql/base/verify_exempt.txt; 表中引用的 SQL 属停用代码, 不会被执行)。
// ==================================================================================================

SignInState SignIn::GetState(Player* player) const
{
    std::lock_guard<std::mutex> guard(_mutex);

    auto const itr = _states.find(player->GetGUID());
    return itr != _states.end() ? itr->second : SignInState();
}

void SignIn::SetState(Player* player, SignInState const& state)
{
    std::lock_guard<std::mutex> guard(_mutex);
    _states[player->GetGUID()] = state;
}

// 旧 SignIn::Load() —— **停用态**: 旧核心把整个查询体注释掉了(SignIn.cpp:17-31),
// 因此 SignInMap 恒为空、GetRewId() 恒返回 0。本模块逐字保留该停用状态。
//
// 启用方式(与旧核心一致): 解除下面的注释, 并把 `_签到_奖励` 表按
// (天数, 奖励模板ID) 填好, 再在 SignInHooks.cpp 里把 AddSC_zh_chars_signin() 的脚本注册补上。
void SignIn::Load()
{
    _map.clear();

    // QueryResult result = WorldDatabase.Query("SELECT `天数`, `奖励模板ID` FROM `_签到_奖励`");
    // if (!result)
    //     return;
    //
    // do
    // {
    //     Field* fields = result->Fetch();
    //     uint32 day   = fields[0].Get<uint32>();
    //     uint32 rewId = fields[1].Get<uint32>();
    //     _map.insert(std::make_pair(day, rewId));
    // } while (result->NextRow());
}

// 旧 SignIn::GetRewId(uint32 day)
uint32 SignIn::GetRewId(uint32 day)
{
    std::lock_guard<std::mutex> guard(_mutex);

    auto const itr = _map.find(day);

    if (itr != _map.end())
        return itr->second;

    // 找不到当天配置时回落到"最大天数"的配置(旧核心行为, 逐字保留)
    uint32 maxday = 0;

    for (auto const& [cfgDay, rewId] : _map)
    {
        (void)rewId;

        if (maxday < cfgDay)
            maxday = cfgDay;
    }

    auto const maxItr = _map.find(maxday);
    return maxItr != _map.end() ? maxItr->second : 0;
}

// 旧 SignIn::GetInfo(Player*, time_t&, uint32&)
void SignIn::GetInfo(Player* player, time_t& signinTime, uint32& signinDays)
{
    if (!player)
        return;

    // 旧核心: SELECT signin_time,signin_days FROM characters WHERE guid = '%u'
    QueryResult result = CharacterDatabase.Query("SELECT `签到时间`, `连续天数` FROM `_签到` WHERE `角色GUID` = {}",
                                                 player->GetGUID().GetCounter());

    if (!result)
        return;

    Field* fields = result->Fetch();

    signinTime = time_t(fields[0].Get<uint32>());
    signinDays = fields[1].Get<uint32>();
}

// 旧 SignIn::CanSignIn(Player*)
bool SignIn::CanSignIn(Player* player)
{
    if (!player)
        return false;

    return GetDiffDay(time(nullptr), GetState(player).time) != 0;
}

// 旧 SignIn::SendPacket(Player*)
void SignIn::SendPacket(Player* player)
{
    if (!player)
        return;

    SignInState state = GetState(player);

    std::string lastSignIn = "---";

    if (state.time != 0)
        lastSignIn = GetTimeString(state.time);

    if (GetDiffDay(state.time, time(nullptr)) > 1)
        state.days = 0;

    uint32 const canSignIn = CanSignIn(player) ? 1 : 0;
    uint32 const rewId = GetRewId(state.days + 1);

    // 旧核心下发格式: "GC_SMSG_OPC_SIGN_IN@<上次签到>#<今天>#<连续天数>#<可否签到>#<奖励串>"
    // 注意: 旧核心这里**没有**真正下发(下发语句被注释, SignIn.cpp:76), 逐字保留。
    std::string const payload = Acore::StringFormat("GC_SMSG_OPC_SIGN_IN@{}#{}#{}#{}#{}",
                                                    lastSignIn, GetTimeString(time(nullptr)),
                                                    state.days, canSignIn,
                                                    sGCAddon->GetRewString(player, rewId));

    // sGCAddon->SendPacketTo(player, "GC_SMSG_OPC_SIGN_IN", payload);

    (void)payload;
}

// 旧 SignIn::DoAction(Player*) —— 全库无调用点(唯一入口在 FunctionCollection 的注释块里)
void SignIn::DoAction(Player* player)
{
    if (!player || !CanSignIn(player))
        return;

    SignInState state = GetState(player);

    // 旧核心注释: 签到间隔超过 1 天时
    if (GetDiffDay(state.time, time(nullptr)) > 1)
        state.days = 0;

    state.time = time(nullptr);
    ++state.days;

    SetState(player, state);

    sRew->Rew(player, GetRewId(state.days));

    // 旧核心走角色库预编译语句 CHAR_UPD_SIGN_IN(UPDATE characters SET signin_time = ?,signin_days = ?)。
    // 新核心 `characters` 表没有这两列(零核心改动) ⇒ 落到模块自管表。
    CharacterDatabase.Execute("REPLACE INTO `_签到` (`角色GUID`, `签到时间`, `连续天数`) VALUES ({}, {}, {})",
                              player->GetGUID().GetCounter(),
                              uint32(state.time), state.days);
}

// 旧 SignIn::OpenPanel(Player*)
void SignIn::OpenPanel(Player* player)
{
    if (!player)
        return;

    SendPacket(player);
    CloseGossipMenuFor(player);
}

// 旧 SignIn::GetDiffDay(time_t, time_t) —— 逐字保留(含 nDaySec 的整数秒换算)
uint32 SignIn::GetDiffDay(time_t time1, time_t time2)
{
    uint32 nDaySec = 3600 * 24;
    //uint32 nDaySec = 60;

    int32 day1 = time1 / nDaySec;
    int32 day2 = time2 / nDaySec;

    return uint32(abs(day2 - day1));
}

// 旧 SignIn::GetTimeString(time_t) —— 逐字保留(含 "20" 前缀写死的两位年)
std::string SignIn::GetTimeString(time_t time)
{
    tm localTime;
    localtime_r(&time, &localTime);

    int year  = localTime.tm_year % 100;
    int month = localTime.tm_mon + 1;
    int day   = localTime.tm_mday;

    std::string result = Acore::StringFormat("20{}-", year);

    if (month < 10)
        result += Acore::StringFormat("0{}-", month);
    else
        result += Acore::StringFormat("{}-", month);

    if (day < 10)
        result += Acore::StringFormat("0{}", day);
    else
        result += Acore::StringFormat("{}", day);

    return result;
}

// 旧 SignInPlayerScript::OnLogin(读 characters 两列) —— 旧核心**未注册**该脚本, 本模块同样不注册
void SignIn::OnLogin(Player* player)
{
    if (!player)
        return;

    time_t signinTime = 0;
    uint32 signinDays = 0;

    GetInfo(player, signinTime, signinDays);

    // 旧核心注释: 未连续签到
    if (GetDiffDay(signinTime, time(nullptr)) > 1)
        signinDays = 0;

    SetState(player, SignInState{ signinTime, signinDays });
}

void SignIn::OnLogout(Player* player)
{
    if (!player)
        return;

    std::lock_guard<std::mutex> guard(_mutex);
    _states.erase(player->GetGUID());
}
