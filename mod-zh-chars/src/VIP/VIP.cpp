#include "VIP.h"

#include <cstdlib>
#include <sstream>
#include <string>
#include <utility>

#include "Chat.h"
#include "CommonFunc.h"
#include "DatabaseEnv.h"
#include "GCAddon.h"
#include "HonorRank.h"
// ⚠️ 领域模块之间互相 #include 的红线例外, 与 HonorRank.cpp 同一处依赖(见那边的长注释)。
//    报 `C1083 无法打开包括文件 ItemMod.h` 说明**不是**代码问题, 而是 `mod-zh-items` 不在
//    构建树里: ① `modules/mod-zh-items/` 缺失 ② 被配成 disabled ③ 新增后没重跑 CMake 配置。
#include "ItemMod.h"
#include "Log.h"
#include "MainFunc.h"
#include "MyString.h"
#include "Object.h"
#include "Player.h"
#include "QueryResult.h"
#include "Rank.h"
#include "Reincarnation.h"
#include "Requirement.h"
#include "Reward.h"
#include "ScriptedGossip.h"
#include "Switch.h"
#include "WorldSession.h"

// ==================================================================================================
// 序位 41 VIP —— 会员 + 泡点。侵入面 -> 落点对照与各项决策见 VIP.h 文件头。
// ==================================================================================================

void VIP::Load()
{
    // 旧 VIP::Load 一字未改的双分支:
    //     中文分支 `SELECT 会员等级,升级需求模板ID,…,菜单文本 FROM __会员`
    //     英文分支 `SELECT vipLv,reqId,…,gossipText FROM _vip`
    // 线上跑在中文分支下 ⇒ 沿用 `__会员` + 中文列名, 列序与 SELECT 逐字一致
    // (apps/verify_module.py 第 [6] 项双向核对)。英文表 `_vip` 不迁移(线上未使用)。
    std::vector<VIPTemplate> data;

    if (QueryResult result = WorldDatabase.Query(
            "SELECT `会员等级`, `升级需求模板ID`, `掉落倍率`, `物品升级模式0增加成功百分比`, "
            "`物品升级模式1增加成功百分比`, `物品强化增加成功百分比`, `符印强化增加成功百分比`, "
            "`移除宝石增加成功百分比`, `升级后奖励模板ID`, `图标`, `名称`, `泡点奖励模板ID`, `菜单文本` "
            "FROM `__会员`"))
    {
        do
        {
            Field* fields = result->Fetch();

            VIPTemplate temp;
            temp.vipLv           = fields[0].Get<uint32>();
            temp.reqId           = fields[1].Get<uint32>();
            temp.lootRate        = fields[2].Get<float>();
            temp.exchangeRate_0  = fields[3].Get<uint32>();
            temp.exchangeRate_1  = fields[4].Get<uint32>();
            temp.strengthenRate  = fields[5].Get<uint32>();
            temp.sigilRate       = fields[6].Get<uint32>();
            temp.removeGemRate   = fields[7].Get<uint32>();
            temp.rewId           = fields[8].Get<uint32>();
            temp.icon            = fields[9].Get<std::string>();
            temp.name            = fields[10].Get<std::string>();
            temp.timeRewId       = fields[11].Get<uint32>();
            temp.gossipText      = fields[12].Get<std::string>();
            data.push_back(std::move(temp));
        } while (result->NextRow());
    }

    size_t loaded = data.size();

    {
        std::lock_guard<std::mutex> guard(_dataMutex);
        _vec = std::move(data);
    }

    LOG_INFO("server.loading", ">> 已装载会员(VIP)配置: {} 条。", loaded);
}

// ==================================================================================================
// 配置表查询
//
// ⚠️ 返回的指针指向 `_vec` 的元素, 只在 `Load()` 之后有效 —— `_vec` 只在启动期装载一次,
//    之后只读(与序位 39 `GetUpVec()` 同样是"启动期写、运行期只读"的假设);
//    一旦将来支持热重载配置, 必须改成"出参拷贝"或换用 shared_ptr。
// ==================================================================================================
VIPTemplate const* VIP::FindByLevel(uint32 level) const
{
    std::lock_guard<std::mutex> guard(_dataMutex);

    for (VIPTemplate const& temp : _vec)
        if (temp.vipLv == level)
            return &temp;

    return nullptr;
}

VIPTemplate const* VIP::FindByNext(uint32 level) const
{
    std::lock_guard<std::mutex> guard(_dataMutex);

    for (VIPTemplate const& temp : _vec)
        if (temp.vipLv == level + 1)
            return &temp;

    return nullptr;
}

// ⚠️ 返回类型必须**写全 `VIP::VipState`**: `VipState` 是 `VIP` 的私有嵌套类型, 而 MSVC 对
//    "类外成员函数定义的**返回类型**"不做类作用域查找 ⇒ 写成裸 `VipState&` 会报 C2143/C4430/C2761。
//    (同仓 `Stage::CreatureState&` / `AntiCheat::PlayerState&` 都是这个写法。)
VIP::VipState& VIP::EnsureState(ObjectGuid guid)
{
    auto itr = _states.find(guid);
    if (itr == _states.end())
        itr = _states.emplace(guid, VipState{}).first;

    return itr->second;
}

uint32 VIP::GetVipLevel(Player* player)
{
    if (!player)
        return 0;

    std::lock_guard<std::recursive_mutex> guard(_stateMutex);

    auto const itr = _states.find(player->GetGUID());
    // 登录前(理论上不可达)与旧 Player 构造值一致: 0。
    return itr != _states.end() ? itr->second.vipLevel : 0;
}

// GM 命令 `._set viplevel` 的写入口 —— 旧 `CustomCommand.cpp:2025-2026` 的**两步写**, 两步都做:
//   ① `target->vipLevel = vip`          -> `_states` 里的 `vipLevel`(会话内即时值)
//   ② `UPDATE account SET viplevel = …` -> `_会员_账号`(持久化, 私有 `SetAccountVipLevel`)
void VIP::SetVipLevel(Player* player, uint32 level)
{
    if (!player)
        return;

    {
        std::lock_guard<std::recursive_mutex> guard(_stateMutex);
        EnsureState(player->GetGUID()).vipLevel = level;
    }

    // ⚠️ 落库调用放在 `_stateMutex` **之外**: 与本文件其它"先取值、放锁、再调别的模块"的写法一致,
    //    避免在持锁状态下走数据库/别的模块的路径。
    SetAccountVipLevel(player, level);
}

// ==================================================================================================
// 旧 VIP.h 的查询接口
// ==================================================================================================

// 旧 VIP::GetRate: 按"当前等级"命中一行, 再按类型取对应列; 未命中或类型非法都返回 0。
uint32 VIP::GetRate(Player* player, VIPRateTypes type)
{
    VIPTemplate const* temp = FindByLevel(GetVipLevel(player));
    if (!temp)
        return 0;

    switch (type)
    {
        case VIP_RATE_LOOT:
            return uint32(temp->lootRate);
        case VIP_RATE_ITEM_EXCHANGE_0:
            return temp->exchangeRate_0;
        case VIP_RATE_ITEM_EXCHANGE_1:
            return temp->exchangeRate_1;
        case VIP_RATE_ITEM_STRENGTHEN:
            return temp->strengthenRate;
        case VIP_RATE_SIGIL:
            return temp->sigilRate;
        case VIP_RATE_GEM_REMOVE:
            return temp->removeGemRate;
        default:
            // 旧核心这里是 `return 0.0f;`(float 赋给 uint32 返回值 ⇒ 0), 原样保留返回值。
            return 0;
    }
}

// 旧 VIP::GetLootRate: 查不到行时返回 **1.0f**(不是 0 —— base 的 `GetLootRate()` 是连乘汇总)。
float VIP::GetLootRate(Player* player)
{
    VIPTemplate const* temp = FindByLevel(GetVipLevel(player));
    return temp ? temp->lootRate : 1.0f;
}

uint32 VIP::GetReqId(Player* player)
{
    // ⚠️ 旧核心取的是"**下一级**的需求模板ID"(`player->vipLevel == vipLv - 1`), 不是当前级。
    VIPTemplate const* temp = FindByNext(GetVipLevel(player));
    return temp ? temp->reqId : 0;
}

uint32 VIP::GetTimeRewId(Player* player)
{
    // 旧核心取的是"**当前等级**"的泡点奖励模板ID(`player->vipLevel == vipLv`)。
    VIPTemplate const* temp = FindByLevel(GetVipLevel(player));
    return temp ? temp->timeRewId : 0;
}

std::string VIP::GetVIPName(uint32 vipLv)
{
    VIPTemplate const* temp = FindByLevel(vipLv);
    // 旧核心未命中时返回空串(不是 "[无]")—— 需求播报里会变成"当前，需达到会员3"这样的文案,
    // 与旧核心逐字一致。
    return temp ? temp->name : "";
}

void VIP::GetVIPTitle(Player* player, std::string& vipTitle, std::string& vipIcon, bool fakeplayer, uint32 vip)
{
    // 假人路径(旧 CommonFunc.cpp:967 的 `sVIP->GetVIPTitle(NULL, …, true, vip)`):
    // 用调用方传来的 vip 等级查名称, **不解引用 player**。
    VIPTemplate const* temp = fakeplayer ? FindByLevel(vip) : FindByLevel(GetVipLevel(player));
    if (!temp)
        return;

    vipTitle = temp->name;
    // 旧核心这里的图标尺寸串是 `:14:14:0:-2|t`(与 GetVIP/GetNextVIP 的 `:14:14:0:0|t` 不同), 原样保留。
    vipIcon  = "|TInterface/ICONS/" + temp->icon + ":14:14:0:-2|t";
}

void VIP::GetVIP(Player* player, std::string& vipTitle, std::string& vipIcon)
{
    VIPTemplate const* temp = FindByLevel(GetVipLevel(player));
    if (!temp)
        return;

    vipTitle = temp->name;
    vipIcon  = "|TInterface/ICONS/" + temp->icon + ":14:14:0:0|t";
}

void VIP::GetNextVIP(Player* player, std::string& vipTitle, std::string& vipIcon)
{
    VIPTemplate const* temp = FindByNext(GetVipLevel(player));
    if (!temp)
        return;

    vipTitle = temp->name;
    vipIcon  = "|TInterface/ICONS/" + temp->icon + ":14:14:0:0|t";
}

std::string VIP::GetGossipText(Player* player, bool next)
{
    VIPTemplate const* temp = next ? FindByNext(GetVipLevel(player)) : FindByLevel(GetVipLevel(player));
    return temp ? temp->gossipText : "";
}

// ==================================================================================================
// 账号级会员等级(旧 `account.vipLevel` 列 -> 登录库自管表 `_会员_账号`)
// ==================================================================================================
uint32 VIP::GetAccountVipLevel(Player* player)
{
    // 旧: `SELECT vipLevel FROM account WHERE id = '%u'`; 查不到行时置 0(等价于"非会员")。
    if (QueryResult result = LoginDatabase.Query("SELECT `会员等级` FROM `_会员_账号` WHERE `账号ID` = {}",
                                                 player->GetSession()->GetAccountId()))
        return result->Fetch()[0].Get<uint32>();

    return 0;
}

void VIP::SetAccountVipLevel(Player* player, uint32 level)
{
    // 旧: `UPDATE account SET viplevel = viplevel + 1 WHERE id = '%u'`。
    // 自管表主键 = 账号ID ⇒ 用 REPLACE INTO 一步 upsert(与序位 39 `_军衔_账号` 同款写法)。
    LoginDatabase.Execute("REPLACE INTO `_会员_账号` (`账号ID`, `会员等级`) VALUES ({}, {})",
                          player->GetSession()->GetAccountId(), level);
}

// ==================================================================================================
// 泡点(在线时长奖励)的持久化(旧 characters.onlineRewardedCount 列 -> 角色库自管表 `_泡点`)
// ==================================================================================================
uint32 VIP::LoadOnlineRewardedCount(Player* player)
{
    // 旧 DataLoader.cpp:368: `SELECT onlineRewardedCount FROM characters WHERE guid = '%u'`。
    // 查不到行时取 `kDefaultOnlineRewardedCount`(旧列默认值 0, 判据见 VIP.h [已知差异] (c))。
    if (QueryResult result = CharacterDatabase.Query("SELECT `已领泡点次数` FROM `_泡点` WHERE `角色GUID` = {}",
                                                     player->GetGUID().GetCounter()))
        return result->Fetch()[0].Get<uint32>();

    return kDefaultOnlineRewardedCount;
}

uint32 VIP::GetOnlineRewardedCount(Player* player)
{
    if (!player)
        return 0;

    std::lock_guard<std::recursive_mutex> guard(_stateMutex);

    auto const itr = _states.find(player->GetGUID());
    return itr != _states.end() ? itr->second.onlineRewardedCount : kDefaultOnlineRewardedCount;
}

uint32 VIP::GetStateTimeRewId(Player* player)
{
    if (!player)
        return 0;

    std::lock_guard<std::recursive_mutex> guard(_stateMutex);

    auto const itr = _states.find(player->GetGUID());
    return itr != _states.end() ? itr->second.timeRewId : 0;
}

void VIP::SetOnlineRewardedCount(Player* player, uint32 count)
{
    if (!player)
        return;

    {
        std::lock_guard<std::recursive_mutex> guard(_stateMutex);
        EnsureState(player->GetGUID()).onlineRewardedCount = count;
    }

    // 旧 CommonFunc::SetOnlineRewardedCount 是"改内存 + 立即落库", 两步都保留。
    CharacterDatabase.Execute("REPLACE INTO `_泡点` (`角色GUID`, `已领泡点次数`) VALUES ({}, {})",
                              player->GetGUID().GetCounter(), count);
}

// ==================================================================================================
// 生命周期
// ==================================================================================================
void VIP::OnLogin(Player* player)
{
    if (!player)
        return;

    // 旧核心这里是三个独立的 OnLogin 脚本, 顺序无关, 本模块合并到一处:
    //   1) VIPLogin::OnLogin(VIP.cpp:255)        -> 会员等级(账号级)
    //   2) LoaderDataOnLogin(DataLoader.cpp:368) -> 泡点已领次数(角色级)
    //   3) TimeReward::OnLogin(Other/TimeReward.cpp:10) -> 泡点奖励模板ID
    //      `timeRewId = sVIP->GetTimeRewId(player); if (!timeRewId) 取开关 ST_TIME_REW 的第 1 个字段`
    uint32 const vipLevel = GetAccountVipLevel(player);
    uint32 const rewCount = LoadOnlineRewardedCount(player);

    {
        std::lock_guard<std::recursive_mutex> guard(_stateMutex);

        VipState& state = EnsureState(player->GetGUID());
        state.vipLevel            = vipLevel;
        state.onlineRewardedCount = rewCount;
        state.onlineRewTimer      = 0;   // 旧 Player 构造函数(Player.cpp:850)置 0, 每次登录重新计时
    }

    // timeRewId 依赖**已装载的**会员等级 ⇒ 必须放在上面之后(旧核心靠 OnLogin 脚本的先后顺序,
    // 新核心没有跨脚本顺序保证, 所以在这里串起来算)。
    uint32 timeRewId = GetTimeRewId(player);
    if (timeRewId == 0)
        timeRewId = uint32(atoi(sSwitch->GetFlagByIndex(ST_TIME_REW, 1).c_str()));

    {
        std::lock_guard<std::recursive_mutex> guard(_stateMutex);
        EnsureState(player->GetGUID()).timeRewId = timeRewId;
    }
}

void VIP::OnLogout(Player* player)
{
    if (!player)
        return;

    // 旧核心的 vipLevel / onlineRewardedCount / timeRewId / onlineRewTimer 都挂在 Player 对象上,
    // 随对象销毁; 新架构显式丢弃(下次登录重新装载), 不留悬空的 ObjectGuid 键。
    // 三者的落库时机都是"变更即写"(等级变更写 `_会员_账号`, 领泡点写 `_泡点`), 登出无需补写。
    std::lock_guard<std::recursive_mutex> guard(_stateMutex);
    _states.erase(player->GetGUID());
}

// ==================================================================================================
// 升级(旧 VIP::Up)
// ==================================================================================================
void VIP::Up(Player* player)
{
    if (!player)
        return;

    uint32 const curLevel = GetVipLevel(player);

    // 旧核心是"遍历整张配置表, 命中 `vipLv == 当前等级 + 1` 的行就尝试升级, 需求不满足则继续试下一行"
    // —— 线上若出现**同一等级多行**(配置事故), 旧核心会一直试到有一条需求通过为止。
    // 这里先把候选行快照出来(数据锁内), 再在**不持锁**的状态下逐条尝试(见 VIP.h "★ 线程安全")。
    std::vector<std::pair<uint32, uint32>> candidates;   // (需求模板ID, 奖励模板ID)
    {
        std::lock_guard<std::mutex> guard(_dataMutex);

        for (VIPTemplate const& temp : _vec)
            if (temp.vipLv == curLevel + 1)
                candidates.emplace_back(temp.reqId, temp.rewId);
    }

    for (auto const& [reqId, rewId] : candidates)
    {
        // 需求校验/扣除与发奖都在别的模块里跑(Requirement / Reward), 它们可能反向回调本模块
        // (需求播报会读会员等级与加成率) ⇒ **不持锁**调用。
        if (!sReq->Check(player, reqId))
            continue;

        sReq->Des(player, reqId);
        sRew->Rew(player, rewId);

        // 旧核心是 `player->vipLevel++`(固定 +1)与 `viplevel = viplevel + 1`(库侧 +1);
        // 上面的筛选已保证"下一级 = 当前等级 + 1" ⇒ 三者等价。
        uint32 const newLevel = curLevel + 1;

        {
            std::lock_guard<std::recursive_mutex> guard(_stateMutex);
            EnsureState(player->GetGUID()).vipLevel = newLevel;
        }

        SetAccountVipLevel(player, newLevel);

        // 旧核心此处还有 `sCF->SetLootRate(player)` —— 新核心是空实现(倍率改为即时汇总),
        // 不调用; 见 VIP.h [已知差异] (b)。

        std::string title;
        std::string icon;
        GetVIPTitle(player, title, icon);

        // 旧核心: 屏幕中央提示 + 视觉特效 + 全服飘字, 三件套逐条保留。
        std::ostringstream oss;
        oss << "获得新的会员等级!" << icon << title;
        player->GetSession()->SendAreaTriggerMessage(oss.str());

        player->CastSpell(player, 61456, true, nullptr, nullptr, player->GetGUID());

        // 旧核心 `sWorld->SendScreenMessage(msg)` —— 全服屏幕中央提示(与序位 39 同款替代)。
        // ⚠️ 字符串表里的文案用 `%s` 占位(与核心 ChatHandler 的 `{}` 是两套, 见 framework features.txt)。
        std::string const text = sString->Format(sString->GetText(CORE_STR_TYPES(STR_VIP_UP)),
                                                 sCF->GetNameLink(player).c_str(), title.c_str());
        sCF->SendMsGToAll(text);
        return;
    }
}

// ==================================================================================================
// gossip 菜单(旧 VIP::AddGossip)
// ==================================================================================================
void VIP::AddGossip(Player* player, Object* obj)
{
    if (!player || !obj)
        return;

    std::string title;
    std::string icon;
    GetNextVIP(player, title, icon);

    AddGossipItemFor(player, GOSSIP_ICON_CHAT, GetGossipText(player), SENDER_VIP_CURR, GOSSIP_ACTION_INFO_DEF);

    // 旧核心遍历配置取 maxLevel(不是"行数", 也不是最后一个元素)。
    uint32 maxLevel = 0;
    {
        std::lock_guard<std::mutex> guard(_dataMutex);
        for (VIPTemplate const& temp : _vec)
            if (maxLevel < temp.vipLv)
                maxLevel = temp.vipLv;
    }

    if (GetVipLevel(player) < maxLevel)
    {
        // 旧核心 `ADD_GOSSIP_ITEM_EXTENDED(..., sReq->Notice(...), sReq->Golds(...), false)`。
        AddGossipItemFor(player, GOSSIP_ICON_CHAT, "\n<<点此升级会员等级>>\n", SENDER_VIP_UP, GOSSIP_ACTION_INFO_DEF,
                         sReq->Notice(player, GetReqId(player), "升级", title),
                         sReq->Golds(GetReqId(player)), false);
    }

    // 旧核心: 生物载体用生物模板自带的对话文本, 其它载体用默认对话框 —— 与 framework 同款。
    uint32 const npcTextId = obj->IsCreature() ? obj->GetEntry() : uint32(DEFAULT_GOSSIP_MESSAGE);

    SendGossipMenuFor(player, npcTextId, obj->GetGUID());
}

// ==================================================================================================
// GC 下行: GC_S_CHAR(旧 GCAddon::SendCharData, GCAddon.cpp:1065-1078)
// ==================================================================================================
void VIP::SendCharData(Player* player)
{
    if (!player)
        return;

    std::ostringstream oss;

    // ⚠️ 协议的 8 段与分隔严格照抄旧核心: **7 个空格分隔符, 最后一段没有尾空格**。
    //    ①②④⑤ 是本模块内的功能(直接单例直调), ③ 跨模块(走 framework 已注册的阵营读取器),
    //    ⑥⑦⑧ 是新核心原生接口。取值来源见 VIP.h "★ GC_S_CHAR 段"。
    oss << GetVipLevel(player) << " ";
    oss << sHR->GetHRTiteId(player) << " ";
    oss << uint32(sReq->GetFaction(player)) << " ";
    oss << sRank->GetRankLevel(player) << " ";
    oss << sReincarnation->GetLevel(player) << " ";
    oss << player->GetMapId() << " ";
    oss << player->GetZoneId() << " ";
    oss << player->GetAreaId();

    sGCAddon->SendPacketTo(player, "GC_S_CHAR", oss.str());
}

// ==================================================================================================
// 泡点: 手动领取(旧 MainFunc.cpp:474-503 的 `case MF_ABTAIN_TIME_REWARD:`)
// ==================================================================================================
void VIP::ClaimTimeRew(Player* player)
{
    if (!player)
        return;

    if (PlayerTimeRewType != 1)
    {
        // 旧核心的两句提示语逐字保留(1 = 手动领取 / 2 = 自动发放 / 其余 = 关闭)。
        if (PlayerTimeRewType != 2)
            ChatHandler(player->GetSession()).SendNotification("泡点奖励已关闭！");
        else
            ChatHandler(player->GetSession()).SendNotification("领取泡点已关闭，请保持在线，等待系统发放奖励");

        return;
    }

    // 旧核心按**小时**结算: 累计在线小时数(向下取整)- 已领次数。
    int32 unRewardNum = int32(player->GetTotalPlayedTime() / 3600) - int32(GetOnlineRewardedCount(player));

    if (unRewardNum <= 0)
    {
        // 旧核心的"还剩几分钟"算式,**逐字照抄**(含 float 与整数除法的混用)——
        // 改写成等价的清晰写法会改掉玩家看到的分钟数, 那不是本次迁移的自留地。
        uint32 minu = player->GetTotalPlayedTime() > 3600
            ? uint32(60 - (float(player->GetTotalPlayedTime()) / 3600 - player->GetTotalPlayedTime() / 3600) * 60)
            : (60 - player->GetTotalPlayedTime() / 60);

        std::ostringstream oss;
        oss << minu << "分钟后可领取泡点";

        // 旧核心这里 `SendNotification` + `PSendSysMessage` 两条都发, 原样保留。
        // ⚠️ 新核心的 WorldSession 上没有 SendNotification(只有 ChatHandler 有), 见 mod-zh-items
        //    features.txt 的同类记录; `PSendSysMessage` 传 std::string 走 string_view 重载
        //    (与序位 34/35 的同类改法一致), 不再传 `c_str()`。
        ChatHandler(player->GetSession()).SendNotification(oss.str());
        ChatHandler(player->GetSession()).PSendSysMessage(oss.str());
        return;
    }

    uint32 const newCount = GetOnlineRewardedCount(player) + uint32(unRewardNum);
    SetOnlineRewardedCount(player, newCount);

    // 旧核心先落库(把"已领次数"一次加到目标值)再逐次发奖 —— 顺序保留, 避免中途异常时重复发。
    // ⚠️ 用的是**登录时算好的** `player->timeRewId`(可能是 VIP 配置为 0 时的开关兜底值),
    //    不是配置表里那一列 ⇒ 取状态而不是 `GetTimeRewId()`。
    uint32 const rewId = GetStateTimeRewId(player);
    for (int32 i = 0; i < unRewardNum; ++i)
        sRew->Rew(player, rewId);
}

// ==================================================================================================
// 泡点: 自动发放(旧 Player.cpp:2222-2232)
// ==================================================================================================
void VIP::UpdateTimeRew(Player* player, uint32 diff)
{
    if (!player || PlayerTimeRewType != 2)
        return;

    uint32 rewId = 0;

    {
        std::lock_guard<std::recursive_mutex> guard(_stateMutex);

        VipState& state = EnsureState(player->GetGUID());
        state.onlineRewTimer += diff;

        // 旧核心的判据是 `timer > 间隔`(**不是** `>=`), 原样保留。
        if (state.onlineRewTimer <= PlayerTimeRewIntervals)
            return;

        state.onlineRewTimer = 0;
        rewId = state.timeRewId;
    }

    // 放锁之后再发奖: sRew->Rew 会触发别的模块(掉落/物品/需求), 那些模块可能反向读本模块
    // 的等级与加成率 ⇒ 不持锁调用, 见 VIP.h "★ 线程安全"。
    sRew->Rew(player, rewId);
}

// ==================================================================================================
// 注册到 framework / 其它模块
// ==================================================================================================
void VIP::RegisterToMainFunc()
{
    // 旧 MainFunc.cpp:523 `case MF_UPGRADE_VIP: sVIP->AddGossip(pl, obj); break;`
    // (第 7 步的 default 分发: framework 已先 ClearMenu(pl) 并展示过 curMenu, 这里**不**再清菜单。)
    sMF->RegisterHandler(MF_UPGRADE_VIP, [](Player* pl, Object* obj, uint32 /*sender*/, uint32 /*action*/)
    {
        sVIP->AddGossip(pl, obj);
    }, "会员");

    // 旧 MainFunc.cpp:321 `case SENDER_VIP_CURR: sVIP->AddGossip(pl, obj); return;`
    // ⚠️ 旧 DoAction 开头就 ClearMenu(pl); 新架构把"已注册的 sender"提到最前面分发,
    //    **还没清菜单** ⇒ 这里补一次 ClearMenu, 否则旧菜单项会残留在面板上(与 39/40 同)。
    sMF->RegisterSender(SENDER_VIP_CURR, [](Player* pl, Object* obj, uint32 /*sender*/, uint32 /*action*/)
    {
        sMF->ClearMenu(pl);
        sVIP->AddGossip(pl, obj);
    }, "会员");

    // 旧 MainFunc.cpp:324 `case SENDER_VIP_UP: sVIP->Up(pl); CloseMenu(pl); return;`
    sMF->RegisterSender(SENDER_VIP_UP, [](Player* pl, Object* /*obj*/, uint32 /*sender*/, uint32 /*action*/)
    {
        sMF->ClearMenu(pl);
        sVIP->Up(pl);
        sMF->CloseMenu(pl);
    }, "会员");

    // 旧 MainFunc.cpp:474-503 `case MF_ABTAIN_TIME_REWARD:`(泡点。结尾的 CloseMenu 是旧核心就有的)
    sMF->RegisterHandler(MF_ABTAIN_TIME_REWARD, [](Player* pl, Object* /*obj*/, uint32 /*sender*/, uint32 /*action*/)
    {
        sVIP->ClaimTimeRew(pl);
        sMF->CloseMenu(pl);
    }, "泡点");
}

void VIP::RegisterToGCAddon()
{
    // 旧 GCAddon.cpp:691 `SendAllData` 里的 `SendCharData(player)` —— 全量刷新(GC_C_RELOAD)时
    // 由 framework 的数据段机制下发。第 8 条(换区补发)在 PlayerScript::OnPlayerUpdateZone 里。
    sGCAddon->RegisterDataSender("CHAR", [](Player* player)
    {
        sVIP->SendCharData(player);
    });
}

void VIP::RegisterToRequirement()
{
    // 旧 Requirement.cpp:432/441 的会员等级校验与 :435/:444 的播报文案、:242 的弹窗标题、
    // :829/:944 的描述文案 —— framework 的校验规则(正=至少达到 / 负=恰好等于)与旧核心一致,
    // 这里只注入"读等级"与"等级 -> 名称"。
    sReq->RegisterVipLevelReader([](Player* player) -> int32
    {
        return int32(sVIP->GetVipLevel(player));
    },
    [](int32 level) -> std::string
    {
        return sVIP->GetVIPName(uint32(level));
    });

    // 旧 Requirement.cpp:322-329 需求文案里的 "会员 +N%"。
    // ⚠️ [已知差异] (a): framework 的 `Req::Notice()` 丢弃了 `vipRateType` ⇒ 只能提供**一个**
    //    不区分类型的加成率。旧核心用到 vipRateType 的展示点共 3 处(ItemMod.cpp:737 / :760
    //    物品升级模式0, :762 模式1), "模式0"出现 2 次、是最主要的展示路径 ⇒ 取
    //    `VIP_RATE_ITEM_EXCHANGE_0`(与序位 39 取 `HR_RATE_ITEM_EXCHANGE_0` 同一判据)。
    //    真正的**计算**路径走 `RegisterToItemMod()`, 带 rateType, 不受本差异影响。
    //    军衔那一半传 nullptr —— framework 已改成"nullptr 不覆盖已注册的一方"。
    sReq->RegisterRateReader([](Player* player) -> int32
    {
        return int32(sVIP->GetRate(player, VIP_RATE_ITEM_EXCHANGE_0));
    }, nullptr);
}

void VIP::RegisterToCommonFunc()
{
    // 旧 CommonFunc.cpp:874-875 `if (!VIPVec.empty()) vipRate = sVIP->GetLootRate(player);`
    // base 的 `GetLootRate()` 把各提供者**相乘**汇总 ⇒ 无加成时必须返回 1.0f(不能返回 0);
    // 配置表为空时 `GetLootRate()` 也返回 1.0f, 等价于旧核心的 `!VIPVec.empty()` 守卫。
    sCF->RegisterLootRateProvider([](Player* player) -> float
    {
        return sVIP->GetLootRate(player);
    });

    // 旧 CommonFunc.cpp:965-967 `GetPlayerTotalName()` 里的会员称号(名类型 301/310/311)。
    // base 早已预留该注入口(CommonFunc.h:24-25 的 `VipTitleProvider`, 参数顺序与旧
    // `VIP::GetVIPTitle` 一致)⇒ 这里只把调用转过去, 未注册前那两个名类型为空串。
    sCF->RegisterVipTitleProvider([](Player* player, std::string& vipTitle, std::string& vipIcon,
                                     bool fakeplayer, uint32 vip)
    {
        sVIP->GetVIPTitle(player, vipTitle, vipIcon, fakeplayer, vip);
    });
}

void VIP::RegisterToItemMod()
{
    // 旧 ItemMod.cpp:1124 / :1132 / :1221 / :1226 / :1408 的成功率加成
    //   `rate = chance + sVIP->GetRate(player, VIP_RATE_*) + sHR->GetRate(player, HR_RATE_*)`
    // mod-zh-items 已预留 `ItemMod::RegisterRateProvider`(且 `ItemModRateType` 与
    // `VIPRateTypes` **同序**)⇒ 这里只注入会员那一半。
    // ⚠️ 约定: 多播注入**只用 `+=` 累加自己那一半**, 不要给另一半赋值
    //    (ItemMod 已把两个出参清零, 赋值会清掉军衔先加进来的值)。
    sItemMod->RegisterRateProvider([](Player* player, uint32 rateType, uint32& vipRate, uint32& /*hrRate*/)
    {
        vipRate += sVIP->GetRate(player, VIPRateTypes(rateType));
    });
}
