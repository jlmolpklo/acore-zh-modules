#include "Rank.h"

#include <sstream>
#include <string>
#include <utility>

#include "Chat.h"
#include "CommonFunc.h"
#include "DatabaseEnv.h"
#include "GCAddon.h"
#include "Log.h"
#include "MainFunc.h"
#include "Player.h"
#include "QueryResult.h"
#include "Requirement.h"
#include "Reward.h"
#include "ScriptedGossip.h"
#include "StringFormat.h"
#include "Switch.h"

// ==================================================================================================
// 序位 40 Rank —— 自定义等级(修炼系统)。侵入面 -> 落点对照与各项决策见 Rank.h 文件头。
// ==================================================================================================

void Rank::Load()
{
    // 旧 Rank::Load 一字未改的双分支:
    //     中文分支 `SELECT 等级,升级需达到的值,名称,菜单文本,升级奖励模板ID,玩家名字前缀 FROM __自定义等级`
    //     英文分支 `SELECT level,meetValue,name,gossipText,rewId,prefix FROM _rank`
    // 线上跑在中文分支下 ⇒ 沿用 `__自定义等级` + 中文列名, 列序与 SELECT 逐字一致
    // (apps/verify_module.py 第 [6] 项双向核对)。英文表 `_rank` 不迁移(线上未使用)。
    std::map<uint32, RankTemplate> data;

    if (QueryResult result = WorldDatabase.Query(
            "SELECT `等级`, `升级需达到的值`, `名称`, `菜单文本`, `升级奖励模板ID`, `玩家名字前缀` FROM `__自定义等级`"))
    {
        do
        {
            Field* fields = result->Fetch();
            uint32 level = fields[0].Get<uint32>();

            RankTemplate temp;
            temp.meetValue  = fields[1].Get<uint32>();
            temp.name       = fields[2].Get<std::string>();
            temp.gossipText = fields[3].Get<std::string>();
            temp.rewId      = fields[4].Get<uint32>();
            temp.prefix     = fields[5].Get<std::string>();
            data.emplace(level, std::move(temp));
        } while (result->NextRow());
    }

    {
        std::lock_guard<std::mutex> guard(_dataMutex);
        _data = std::move(data);
    }

    LOG_INFO("server.loading", ">> 已装载自定义等级配置: {} 条。", _data.size());
}

uint32 Rank::GetMeetValue(uint32 level)
{
    std::lock_guard<std::mutex> guard(_dataMutex);

    auto const itr = _data.find(level);
    if (itr != _data.end())
        return itr->second.meetValue;

    return 0;
}

std::string Rank::GetName(uint32 level)
{
    std::lock_guard<std::mutex> guard(_dataMutex);

    auto const itr = _data.find(level);
    if (itr != _data.end())
        return itr->second.name;

    return "[无]";
}

std::string Rank::GetGosstipText(uint32 level)
{
    std::lock_guard<std::mutex> guard(_dataMutex);

    auto const itr = _data.find(level);
    if (itr != _data.end())
        return itr->second.gossipText;

    return "";
}

uint32 Rank::GetRewId(uint32 level)
{
    std::lock_guard<std::mutex> guard(_dataMutex);

    auto const itr = _data.find(level);
    if (itr != _data.end())
        return itr->second.rewId;

    return 0;
}

std::string Rank::GetPrefix(uint32 level)
{
    std::lock_guard<std::mutex> guard(_dataMutex);

    auto const itr = _data.find(level);
    if (itr != _data.end())
        return itr->second.prefix;

    return "";
}

bool Rank::AccountBind()
{
    // 旧 Rank.cpp:88-91: `sSwitch->GetOnOff(ST_RANK_ACCOUNT_BIND)`。
    return sSwitch->GetOnOff(ST_RANK_ACCOUNT_BIND);
}

uint32 Rank::GetMaxLevel()
{
    std::lock_guard<std::mutex> guard(_dataMutex);

    // 旧核心就是 `RankDataMap.size()`(**不是**最大等级键), 原样保留。
    return uint32(_data.size());
}

// ⚠️ 返回类型必须**写全 `Rank::RankState`**: `RankState` 是 `Rank` 的私有嵌套类型, 而 MSVC
//    对"类外成员函数定义的**返回类型**"不做类作用域查找(只对声明符之后的参数/函数体做)
//    ⇒ 写成裸 `RankState&` 会报 C2143/C4430/C2761 一串。同仓 `Stage::CreatureState&` /
//    `AntiCheat::PlayerState&` / `StatPoints` 之外的几处都是这个写法, 保持一致。
Rank::RankState& Rank::EnsureState(ObjectGuid guid)
{
    auto itr = _states.find(guid);
    if (itr == _states.end())
        itr = _states.emplace(guid, RankState{}).first;

    return itr->second;
}

uint32 Rank::GetRankLevel(Player* player)
{
    if (!player)
        return 0;

    std::lock_guard<std::recursive_mutex> guard(_stateMutex);

    auto const itr = _states.find(player->GetGUID());
    // 登录前(理论上不可达)与旧 Player 构造值一致: 0。
    return itr != _states.end() ? itr->second.level : 0;
}

void Rank::SendPacket(Player* player)
{
    if (!player)
        return;

    std::ostringstream oss;

    {
        std::lock_guard<std::recursive_mutex> guard(_stateMutex);

        auto const itr = _states.find(player->GetGUID());
        RankState const state = itr != _states.end() ? itr->second : RankState{};

        oss << state.value << " ";
        oss << state.maxValue << " ";
    }

    // 旧 Rank::SendPacket: `GetName(player->rankLevel)`。名称不在两段数字里加空格隔离
    // (旧协议就是空格分隔, 名称里带空格会串段 —— 与旧核心同款风险, 原样保留)。
    oss << GetName(GetRankLevel(player));

    sGCAddon->SendPacketTo(player, "GC_S_RANKVALUE", oss.str());
}

void Rank::Update(Player* player, uint32 value /* = 0*/, bool updateDB /* = false*/)
{
    if (!player)
        return;

    {
        std::lock_guard<std::recursive_mutex> guard(_stateMutex);

        RankState& state = EnsureState(player->GetGUID());

        // 旧 Rank.cpp:109: 满级时整个 Update 是空操作(连 SendPacket 都不发), 原样保留。
        if (state.level >= GetMaxLevel())
            return;

        state.value += value;
        state.maxValue = GetMeetValue(state.level);

        if (state.value > state.maxValue)
        {
            state.level++;

            // 旧 Rank.cpp:118。核心 ChatHandler 系走 Acore::StringFormat ⇒ 占位符用 `{}`。
            ChatHandler(player->GetSession()).PSendSysMessage(
                Acore::StringFormat("|cffFF0000[修炼系统]|r 进阶{}", GetName(state.level)));
            sRew->Rew(player, GetRewId(state.level));

            // [待办 2] ✅ 已由 B5 序位 43 落地。旧 Rank.cpp:120 此处调 `sMapMod->OnEnterMap(player)`
            //  —— 升级可能让玩家重新满足(也可能不再满足)当前地图的进入需求, 需要立即复检。
            //  领域模块之间禁止互相 #include ⇒ 走 mod-zh-base 的中立注册表
            //  (`sMapMod` 在注册时把 OnEnterMap 挂上来, 本行只发出"该复检了"的信号)。
            //  未装载 mod-zh-instance 时是空操作(模块可被单独禁用)。
            sCF->RunMapEnterChecks(player);

            // [待办 1 · 终态] 旧 Rank.cpp:126 此处调 `sCharNameMod->UpdatePrefix(player, GetPrefix(...))`
            //  —— ❌ CharNameMod(B8 序位 73)**已定案不迁移**: 新核心无 `Player::namePrefix`、
            //  无 `World::UpdateNamePrefixSuffix`、名字查询无任何钩子 ⇒ 不可表达。**不要补调**。
            //  (`GetPrefix` 照常返回配置值 ⇒ 数据不丢, 只是名字上不显示。)

            state.value -= state.maxValue;
            state.maxValue = GetMeetValue(state.level);

            // 旧 Rank.cpp:128-129 的溢出递归。递归时 updateDB 固定传 false
            // (旧核心把外层的 updateDB 传了下去 ⇒ 连升两级会连写两次库, 见 Rank.h 缺陷 (a));
            // 落库统一由本函数最外层执行。
            if (state.value > state.maxValue)
                Update(player, 0, false);
        }
    }

    if (value > 0)
        SendPacket(player);

    if (updateDB)
        UpdateDBValue(player);
}

void Rank::UpdateDBValue(Player* player)
{
    if (!player)
        return;

    uint32 accountId = 0;
    uint32 guidLow = 0;
    uint32 level = 0;
    uint32 value = 0;

    {
        std::lock_guard<std::recursive_mutex> guard(_stateMutex);

        auto const itr = _states.find(player->GetGUID());
        if (itr == _states.end())
            return;

        level = itr->second.level;
        value = itr->second.value;
    }

    if (AccountBind())
    {
        accountId = player->GetSession()->GetAccountId();

        // 与旧核心 LoginDatabase.cpp:102 逐字一致(REPLACE = upsert)。
        LoginDatabase.Execute("REPLACE INTO `account_rank` (`account`, `level`, `value`) VALUES ({}, {}, {})",
                              accountId, level, value);
    }
    else
    {
        guidLow = player->GetGUID().GetCounter();

        // 与旧核心 CharacterDatabase.cpp:601 逐字一致。
        CharacterDatabase.Execute("REPLACE INTO `character_rank` (`guid`, `level`, `value`) VALUES ({}, {}, {})",
                                  guidLow, level, value);
    }
}

void Rank::GetDBValue(Player* player, uint32& rankLevel, uint32& rankValue)
{
    if (!player)
        return;

    // 旧 Rank::GetDBValue: 两张表都不分中英分支(存量表, 见 Rank.h "★ 存量表");
    // 查不到行时保持调用方传入的默认值(旧 OnLogin 的默认是 1/1)。
    if (AccountBind())
    {
        if (QueryResult result = LoginDatabase.Query(
                "SELECT `level`, `value` FROM `account_rank` WHERE `account` = {}",
                player->GetSession()->GetAccountId()))
        {
            Field* fields = result->Fetch();
            rankLevel = fields[0].Get<uint32>();
            rankValue = fields[1].Get<uint32>();
        }
    }
    else
    {
        if (QueryResult result = CharacterDatabase.Query(
                "SELECT `level`, `value` FROM `character_rank` WHERE `guid` = {}",
                player->GetGUID().GetCounter()))
        {
            Field* fields = result->Fetch();
            rankLevel = fields[0].Get<uint32>();
            rankValue = fields[1].Get<uint32>();
        }
    }
}

void Rank::OnLogin(Player* player)
{
    if (!player)
        return;

    // 旧 RankScript::OnLogin(Rank.cpp:219-243)的函数体, 逻辑未改:
    uint32 rankLevel = 1;
    uint32 rankValue = 1;

    GetDBValue(player, rankLevel, rankValue);

    {
        std::lock_guard<std::recursive_mutex> guard(_stateMutex);

        RankState& state = EnsureState(player->GetGUID());
        state.level = rankLevel;
        state.value = rankValue;
        state.maxValue = GetMeetValue(state.level);

        // 满级角色: 面板显示 100/100(旧核心原样)。
        if (state.level >= GetMaxLevel())
        {
            state.value = 100;
            state.maxValue = 100;
        }
    }

    // [待办 1 · 终态] 旧 Rank.cpp:238 `sCharNameMod->UpdatePrefix(player, sRank->GetPrefix(...))`
    //  —— ❌ CharNameMod(B8 序位 73)**已定案不迁移**(不可表达), **不要补调**。见文件头待办 1。
    // [待办 3] ✅ 已由序位 41 落地: 旧 Rank.cpp:240 `sGCAddon->SendCharData(player)` 的
    //  GC_S_CHAR 段(内含 rankLevel)已由 VIP 统一注册为 "CHAR" 数据段(含换区补发),
    //  本序位只提供 GetRankLevel(), 无需再改。
    // [待办 2] ✅ 已由 B5 序位 43 落地: 旧 Rank.cpp:242 此处调 `sMapMod->OnEnterMap(player)`
    //  (登录装载后复检当前地图的进入资格), 现走 mod-zh-base 的中立注册表(同上面 Update 里那一处)。
    //  (GC_S_RANKVALUE 不需要在这里补发: 旧核心登录时也不发它, 面板数据靠 GC_C_RELOAD 拉取。)
    sCF->RunMapEnterChecks(player);
}

void Rank::OnLogout(Player* player)
{
    if (!player)
        return;

    // 旧 RankScript::OnLogout: 只落库。新架构额外把内存状态一并丢弃(下次登录重新装载),
    // 与序位 38 StatPoints 的生命周期一致 —— 不留悬空的 ObjectGuid 键。
    UpdateDBValue(player);

    std::lock_guard<std::recursive_mutex> guard(_stateMutex);
    _states.erase(player->GetGUID());
}

void Rank::AddGossip(Player* player, Object* obj)
{
    if (!player || !obj)
        return;

    uint32 const rankLevel = GetRankLevel(player);

    {
        std::lock_guard<std::mutex> guard(_dataMutex);

        // 旧 Rank::AddGossip(Rank.cpp:181-201): 逐级染色(未达=红 / 当前=蓝 / 已过=白)。
        for (auto const& [level, temp] : _data)
        {
            std::string text;

            if (level > rankLevel)
                text = "|cffFF0000" + temp.name + "|r";
            else if (level == rankLevel)
                text = "|cff0033FF" + temp.name + "|r";
            else
                text = temp.name;

            AddGossipItemFor(player, 0, text, SENDER_RANK, GOSSIP_ACTION_INFO_DEF + level);
        }
    }

    // 旧核心: 生物载体用生物模板自带的对话文本, 其它载体用默认对话框 —— 与 framework 同款。
    uint32 const npcTextId = obj->IsCreature() ? obj->GetEntry() : uint32(DEFAULT_GOSSIP_MESSAGE);

    SendGossipMenuFor(player, npcTextId, obj->GetGUID());
}

void Rank::Action(Player* player, uint32 action, Object* obj)
{
    if (!player || !obj)
        return;

    // 旧 Rank::Action(Rank.cpp:203-212): action == GOSSIP_ACTION_INFO_DEF 是"查看等级"按钮
    // (把等级列表再画一遍), 其余是具体等级条目(展示该级的菜单文本)。
    if (action == GOSSIP_ACTION_INFO_DEF)
    {
        AddGossip(player, obj);
    }
    else
    {
        AddGossipItemFor(player, 0, GetGosstipText(action - GOSSIP_ACTION_INFO_DEF),
                         SENDER_RANK, GOSSIP_ACTION_INFO_DEF);
        SendGossipMenuFor(player, uint32(DEFAULT_GOSSIP_MESSAGE), obj->GetGUID());
    }
}

void Rank::RegisterToMainFunc()
{
    // 旧 MainFunc.cpp:535 `case MF_RANK: sRank->AddGossip(pl, obj); break;`
    // (第 7/8 步分发: framework 已先 ClearMenu(pl), 这里**不**再清菜单 —— 与序位 39 同。)
    sMF->RegisterHandler(MF_RANK, [](Player* pl, Object* obj, uint32 /*sender*/, uint32 /*action*/)
    {
        sRank->AddGossip(pl, obj);
    }, "自定义等级");

    // 旧 MainFunc.cpp:348 `case SENDER_RANK: sRank->Action(pl, action, obj); return;`
    // ⚠️ 旧 DoAction 开头就 ClearMenu(pl); 新架构把"已注册的 sender"提到最前面分发,
    //    还没清菜单 ⇒ 这里补一次 ClearMenu, 否则旧菜单项会残留在面板上(与序位 39 同)。
    sMF->RegisterSender(SENDER_RANK, [](Player* pl, Object* obj, uint32 /*sender*/, uint32 action)
    {
        sMF->ClearMenu(pl);
        sRank->Action(pl, action, obj);
    }, "自定义等级");
}

void Rank::RegisterToGCAddon()
{
    // 旧 GCAddon.cpp:694 `SendAllData` 里的 `sRank->SendPacket(player)` —— 登录 / GC_C_RELOAD 时
    // 由 framework 的数据段机制统一下发。
    sGCAddon->RegisterDataSender("RANKVALUE", [](Player* player)
    {
        sRank->SendPacket(player);
    });
}

void Rank::RegisterToRequirement()
{
    // 旧 Requirement.cpp:514/523 的 `player->rankLevel` 需求校验与 :253/:811 的 `sRank->GetName`
    // 文案。framework 的校验规则(正=至少达到 / 负=恰好等于)与旧核心一致,
    // 文案格式串由 framework 提供, 这里只注入"读等级"与"等级 -> 名称"。
    sReq->RegisterRankLevelReader([](Player* player) -> int32
    {
        return int32(sRank->GetRankLevel(player));
    },
    [](int32 level) -> std::string
    {
        return sRank->GetName(uint32(level));
    });
}

void Rank::RegisterToReward()
{
    // 旧 CreatureMod.cpp:166-177 的 `sRank->Update(killer/member, |值|, true)` —— mod-zh-combat
    // 已落地 `sRew->AddKillRankValue(...)` 调用(正负分支与队伍遍历都在那边), 这里只接回调。
    // saveNow: combat 侧对 Rank 恒传 true(旧核心第三个实参恒为 true, 每次都落库)。
    sRew->RegisterKillRankValueFn([](Player* player, int32 value, bool saveNow)
    {
        if (value <= 0)
            return;

        sRank->Update(player, uint32(value), saveNow);
    });
}
