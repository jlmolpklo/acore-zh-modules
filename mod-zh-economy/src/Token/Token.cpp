#include "Token.h"

#include <ctime>
#include <sstream>

#include "Chat.h"
#include "CommonFunc.h"
#include "DatabaseEnv.h"
#include "GCAddon.h"
#include "Log.h"
#include "Player.h"
#include "QueryResult.h"
#include "Requirement.h"
#include "Reward.h"
#include "ScriptMgr.h"
#include "StringFormat.h"
#include "WorldSession.h"

// 说明见 Token.h 的文件头(为什么不是某个序位 / 存哪 / 流水表名 / 已修复缺陷 / [已知差异])。

namespace
{
    // 旧 `AntiCheat::GetTimeString` 的等价实现(格式逐字一致: "20xx年x月x日星期x x时x分")。
    // ⚠️ **刻意不复用** `mod-zh-combat` 的那一份: `modules/` 下禁止"领域→领域" include
    //    (MIGRATION_FINAL §1.2 / MIGRATION_PROGRESS.md §4.2 E 节), 而为一个 15 行的格式化函数
    //    去 base 加接缝不划算 ⇒ 本模块自带一份。
    std::string EconomyTimeString()
    {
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

    // 流水表 `chatacters_token_monitor` 的两个文本列(角色名 / 备注)走 `Acore::StringFormat`
    // 直接内插 ⇒ 这里做一次最小转义, 避免值里出现单引号或反斜杠时把 INSERT 拆坏。
    // (角色名受客户端校验、备注是模块常量, 正常都不会出现; 属防御性写法。)
    std::string SqlEscape(std::string value)
    {
        std::string out;
        out.reserve(value.size() + 8);

        for (char const c : value)
        {
            if (c == '\'' || c == '\\')
                out.push_back('\\');

            out.push_back(c);
        }

        return out;
    }
}

// ==================================================================================================
// 账号状态缓存
// ==================================================================================================

Token::AccountTokenState& Token::EnsureLoaded(uint32 accountId)
{
    auto iter = _states.find(accountId);
    if (iter != _states.end())
        return iter->second;

    // 读穿: 未命中才查一次库(旧 `CommonFunc.cpp:57` 是**每次调用**都查库, 见 Token.h 缺陷 (1))。
    AccountTokenState state;
    if (QueryResult result = LoginDatabase.Query("SELECT `积分` FROM `_积分_账号` WHERE `账号ID` = {}", accountId))
        state.amount = result->Fetch()[0].Get<int64>();

    return _states.emplace(accountId, state).first->second;
}

int64 Token::ReadTotalFromDb(uint32 accountId) const
{
    // 旧 `CommonFunc.cpp:68` `SELECT totalTokenAmount FROM account WHERE id = '%u'`;
    // 查不到行时返回 0(旧实现 `if (!result) return 0`)。
    if (QueryResult result = LoginDatabase.Query("SELECT `累计积分` FROM `_积分_账号` WHERE `账号ID` = {}", accountId))
        return result->Fetch()[0].Get<int64>();

    return 0;
}

void Token::SaveToDb(uint32 accountId, int64 amount) const
{
    // ⚠️ **不能用 `REPLACE INTO`**: 它等价于"DELETE + INSERT", 会把本表的第 3 列 `累计积分`
    //    一并重置为默认值 0(而 `累计积分` 由外部网页/商城维护, 见 Token.h [已知差异] (b))。
    //    ⇒ 用 `INSERT ... ON DUPLICATE KEY UPDATE` 只更新 `积分` 一列。
    //    (B4 序位 41 的 `_会员_账号` 只有 2 列, 用 `REPLACE INTO` 无害; 本表有 3 列, 不能照抄。)
    LoginDatabase.Execute("INSERT INTO `_积分_账号` (`账号ID`, `积分`) VALUES ({}, {}) "
                          "ON DUPLICATE KEY UPDATE `积分` = {}",
                          accountId, amount, amount);
}

void Token::InsertMonitor(uint32 accountId, Player* player, std::string const& action, int64 delta) const
{
    // 旧 `CharacterDatabase.cpp:596` 的 `CHAR_INS_TOKEN`(CONNECTION_ASYNC):
    //   INSERT INTO chatacters_token_monitor (time, name, guid, account, action, amount) VALUES (?,?,?,?,?,?)
    // ⇒ 表名与列名**逐字沿用**(少一个 r 的历史拼写, 见 Token.h)。异步写与旧核心一致。
    CharacterDatabase.Execute("INSERT INTO `chatacters_token_monitor` "
                              "(`time`, `name`, `guid`, `account`, `action`, `amount`) "
                              "VALUES ('{}', '{}', {}, {}, '{}', {})",
                              EconomyTimeString(),
                              SqlEscape(player ? player->GetName() : std::string()),
                              player ? player->GetGUID().GetCounter() : 0u,
                              accountId,
                              SqlEscape(action),
                              delta);
}

// ==================================================================================================
// 业务口
// ==================================================================================================

int64 Token::GetTokenAmount(Player* player)
{
    if (!player)
        return 0;

    std::lock_guard<std::mutex> guard(_mutex);
    return EnsureLoaded(player->GetSession()->GetAccountId()).amount;
}

int64 Token::GetTokenAmountByAccount(uint32 accountId)
{
    std::lock_guard<std::mutex> guard(_mutex);
    return EnsureLoaded(accountId).amount;
}

int64 Token::GetTotalTokenAmountByAccount(uint32 accountId) const
{
    // 不缓存(见 Token.h [已知差异] (b))。
    return ReadTotalFromDb(accountId);
}

int64 Token::GetTotalTokenAmount(Player* player)
{
    if (!player)
        return 0;

    // 不缓存(见 Token.h [已知差异] (b): 该值不由游戏侧增长, 只读直查)。
    return ReadTotalFromDb(player->GetSession()->GetAccountId());
}

int64 Token::Apply(uint32 accountId, Player* player, int64 amount, bool add, std::string const& action)
{
    // `amount` 的语义与旧核心一致: **绝对值**, 方向由 `add` 决定。
    // (旧签名是 `uint32 amount`, 不可能传负数; 这里兼容一下, 传负数按绝对值处理。)
    int64 const magnitude = (amount < 0) ? -amount : amount;
    int64 const delta     = add ? magnitude : -magnitude;

    std::lock_guard<std::mutex> guard(_mutex);

    AccountTokenState& state = EnsureLoaded(accountId);

    int64 updated = state.amount + delta;
    if (updated < 0)
    {
        // ★ 已修复的旧核心缺陷 (2): 扣减没有余额守卫 ⇒ 可把积分扣成负数。
        //   旧 `CommonFunc.cpp:82` 无条件 `UPDATE account SET tokenAmount = tokenAmount - '%u'`。
        //   修法: 钳到 0 + 告警(把余额与扣款额都打出来, 便于定位漏了前置 Check 的调用点)。
        LOG_WARN("modules.mod-zh-economy",
                 "Token: 账号 {} 扣减 {} 会使积分为负(当前 {}), 已钳到 0。action={}",
                 accountId, magnitude, state.amount, action);
        updated = 0;
    }

    int64 const applied = updated - state.amount;
    state.amount = updated;

    SaveToDb(accountId, updated);

    // 旧 `CommonFunc.cpp:84` `sGCAddon->SendTokenUpdateData(player, amount, ins)`。
    // 这里传**实际生效的增量**(正常情况下与 `delta` 相同; 只有钳位时不同), 让客户端显示与库一致。
    if (player)
        sGCAddon->SendTokenUpdateData(player, applied, true);

    // 旧 `CommonFunc.cpp:86-99` 的积分流水。
    InsertMonitor(accountId, player, action, applied);

    return applied;
}

int64 Token::UpdateTokenAmount(Player* player, int64 amount, bool add, std::string const& action)
{
    if (!player)
        return 0;

    return Apply(player->GetSession()->GetAccountId(), player, amount, add, action);
}

int64 Token::UpdateTokenAmountOffline(uint32 accountId, int64 amount, std::string const& action, bool add)
{
    // 旧 `Reward.cpp:351-353`: 接收者不在线时按**账号**加积分
    //   (`UPDATE account SET tokenAmount = tokenAmount + '%u'`)。
    // ⚠️ framework 的 `RewardTokenOfflineFn` 签名**没有 `add` 参数** —— 该回调的唯一调用点
    //    (`Reward.cpp:310`) 是"招募奖励发放", 语义恒为**增加** ⇒ 那里走默认形参 add = true;
    //   只有 GM 命令 `.token del` 曾显式传 false(离线扣积分) —— 该命令已于 2026-09-24 删除
    //   ⇒ 当前**无调用点显式传 false**(形参保留, 默认值保证既有行为逐字不变)。
    if (accountId == 0)
        return 0;

    return Apply(accountId, nullptr, amount, add, action);
}

void Token::SendTokenData(Player* player)
{
    if (!player)
        return;

    // 旧 `GCAddon.cpp:1081-1086`: `oss << sCF->GetTokenAmount(player)` → `GC_S_TOKEN`。
    sGCAddon->SendPacketTo(player, "GC_S_TOKEN", Acore::StringFormat("{}", GetTokenAmount(player)));
}

// ==================================================================================================
// 注册到各枢纽
// ==================================================================================================

void Token::RegisterToFramework()
{
    // ---- (1) framework 的需求校验: 读值 + 扣值 ----
    // 旧 `Requirement.cpp:600`(`sCF->GetTokenAmount`)与 `:707`(`sCF->UpdateTokenAmount(..., false, "[REQ]扣除")`)。
    sReq->RegisterTokenReader([](Player* player) -> int32
    {
        // framework 的读值口是 int32(ReqValueGetter)。钳一次, 避免极端值溢出成负数后
        // 让"积分 >= N"的校验**意外通过**。
        int64 const amount = sToken->GetTokenAmount(player);
        return (amount > INT32_MAX) ? INT32_MAX : int32(amount);
    },
    [](Player* player, uint32 amount, std::string const& action)
    {
        sToken->UpdateTokenAmount(player, int64(amount), false, action);
    });

    // ---- (2) framework 的发奖: 在线 + 离线 ----
    // 旧 `Reward.cpp:185`(在线 `"[REW]奖励"`)与 `:351`(离线 `"招募奖励"`)。
    sRew->RegisterTokenRewarder([](Player* player, int32 amount, bool add, std::string const& action)
    {
        sToken->UpdateTokenAmount(player, int64(amount), add, action);
    });

    sRew->RegisterTokenRewarderOffline([](uint32 accountId, int32 amount, std::string const& action)
    {
        sToken->UpdateTokenAmountOffline(accountId, int64(amount), action);
    });

    // ---- (3) base 的中立接缝: 供其它域直接读写积分 ----
    // 已知调用方: mod-zh-instance 的 ArenaDuel 下注(旧 `ArenaDuel.cpp:683/689/634/648`),
    // 该子系统在 47b-3 落地时因"经济域未迁移"被整块停用, 恢复路径写在
    // `ArenaDuelHooks.cpp` ★ 2 / `ArenaDuel.cpp` [不可表达 1] 的注释里。
    sCF->RegisterTokenProvider([](Player* player) -> int64
    {
        return sToken->GetTokenAmount(player);
    },
    [](Player* player, int64 amount, bool add, std::string const& action)
    {
        sToken->UpdateTokenAmount(player, amount, add, action);
    });
}

void Token::RegisterToGCAddon()
{
    // 旧 `GCAddon.cpp:692` 的 `SendAllData()` 里有一句 `SendTokenData(player)`。
    // 新框架的 `GCAddon::SendAllData` **只遍历 `m_dataSenders`**, 不会主动调 `m_tokenSender`
    // ⇒ 这里按"数据段名"注册一次, 保证客户端全量刷新(`GC_C_RELOAD`)的报文与旧核心逐字一致;
    //   同时注册到框架预留的 token 专用口, 便于将来框架自己触发。
    sGCAddon->RegisterDataSender("TOKEN", [](Player* player) { sToken->SendTokenData(player); });
    sGCAddon->RegisterTokenDataSender([](Player* player) { sToken->SendTokenData(player); });
}

// ==================================================================================================
// 生命周期
// ==================================================================================================

void Token::OnLogin(Player* player)
{
    if (!player)
        return;

    uint32 const accountId = player->GetSession()->GetAccountId();

    std::lock_guard<std::mutex> guard(_mutex);

    // 强制重载: 同账号可能有另一个角色在线(缓存里是"那个角色写入的最新值"), 但库才是权威,
    // 且运营可能在角色离线期间改过库(见 Token.h [已知差异] (a))⇒ 登录时一律以库为准。
    _states.erase(accountId);
    EnsureLoaded(accountId);
}

void Token::OnLogout(Player* player)
{
    if (!player)
        return;

    // 缓存**从不脏**(每次变更都立即写库)⇒ 登出直接丢弃即可;
    // 同账号另一个角色若仍在线, 它的下一次读取会重新读穿一次库, 结果依然正确。
    std::lock_guard<std::mutex> guard(_mutex);
    _states.erase(player->GetSession()->GetAccountId());
}

// ==================================================================================================
// 注册
// ==================================================================================================

class ZhEconomyToken_PlayerScript : public PlayerScript
{
public:
    ZhEconomyToken_PlayerScript() : PlayerScript("ZhEconomyToken_PlayerScript", {
        PLAYERHOOK_ON_LOGIN,
        PLAYERHOOK_ON_LOGOUT
    }) { }

    void OnPlayerLogin(Player* player) override
    {
        sToken->OnLogin(player);
    }

    void OnPlayerLogout(Player* player) override
    {
        sToken->OnLogout(player);
    }
};

void AddSC_zh_economy_token()
{
    new ZhEconomyToken_PlayerScript();

    // 旧核心里积分是 CommonFunc 的一部分、被 GCAddon / Requirement / Reward 硬编码直调;
    // 新架构改为"经济域实现 + 向各枢纽注册"。注册点放在 `AddSC_*()` 里是 B4 起的既定做法
    // (见 HonorRankHooks.cpp:81-99): 脚本装载早于世界初始化, 保证任何 Req::Check 之前就绪。
    sToken->RegisterToFramework();
    sToken->RegisterToGCAddon();
}
