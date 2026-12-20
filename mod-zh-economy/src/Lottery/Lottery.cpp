#include "Lottery.h"

#include <cstdlib>
#include <string>
#include <vector>

#include "CharacterCache.h"
#include "Chat.h"
#include "CommonFunc.h"
#include "DatabaseEnv.h"
#include "GossipDef.h"
#include "Log.h"
#include "MyString.h"
#include "Object.h"
#include "ObjectAccessor.h"
#include "ObjectGuid.h"
#include "Player.h"
#include "QueryResult.h"
#include "Random.h"
#include "ScriptedGossip.h"
#include "StringFormat.h"
#include "Switch.h"
#include "Token.h"
#include "WorldSession.h"

// --------------------------------------------------------------------------------------------------
// 旧 `sWorld->SendScreenMessage(text)` 的等价实现。
//
// ★ 2026-09-20 从本文件的**全局自由函数**收敛到 base 的 `sCF->BroadcastScreenMessage()`
//   (`mod-zh-base/src/CommonFunc/CommonFunc.{h,cpp}`)。原因: 序位 51 LuckDraw 也要同一份实现,
//   而"全局同名自由函数"在同一个 worldserver 里会**重复定义**(链接失败);
//   写成匿名命名空间/成员函数虽可绕开, 但同一份旧核心等价实现散在四处是维护负担。
//   实现在 base, 本文件与 LotteryHooks.cpp / LuckDraw.cpp 都调 `sCF->BroadcastScreenMessage()`。
// --------------------------------------------------------------------------------------------------

// --------------------------------------------------------------------------------------------------
// 数据加载
// --------------------------------------------------------------------------------------------------

// 旧 `Lottery::Load()`(`Lottery.cpp:10-39`)。调用点 = 旧 `DataLoader.cpp:224`。
//
// ⚠️ 旧核心是 `CONFIG_ZHCN_DB ? 中文 : 英文` 双分支, 线上跑在 `CONFIG_ZHCN_DB = true` 下
//    ⇒ 真实表名是 `__彩票`(框架级前缀, 与 CONVENTIONS §1.2 一致)。与其它已迁模块同款:
//    **只按中文名读写**, 英文分支 `_lottery` 不迁移。
//
// ⚠️ 旧核心**只读第一行** —— `result->Fetch()` 之后**没有** `NextRow()` 循环。线上若配了多行,
//    只有第一行生效。这里逐字保留(不"顺手改成遍历"), 因为改了就变成"发明行为"。
void Lottery::Load()
{
    m_setVec.clear();

    // 旧核心的开关: `__通用配置` 里 `ST_LOTTERY`(42) 关掉时**连表都不查** ⇒ 开奖功能整体停摆。
    if (!sSwitch->GetOnOff(ST_LOTTERY))
        return;

    if (QueryResult result = WorldDatabase.Query(
            "SELECT `购买总积分上限`,`开奖间隔`,`开豹子翻倍数`,`开大翻倍数`,`开小翻倍数`,"
            "`开豹子几率`,`开大几率`,`开小几率` FROM `__彩票`"))
    {
        Field* fields = result->Fetch();

        LotterySetTemplate temp;
        temp.tokenLimit  = fields[0].Get<uint32>();
        temp.interval    = fields[1].Get<uint32>();
        temp.aaa_muil    = fields[2].Get<uint32>();
        temp.max_muil    = fields[3].Get<uint32>();
        temp.min_muil    = fields[4].Get<uint32>();
        temp.aaa_chance  = fields[5].Get<uint32>();
        temp.max_chance  = fields[6].Get<uint32>();
        temp.min_chance  = fields[7].Get<uint32>();

        m_setVec.push_back(temp);
    }

    if (!m_setVec.empty())
        SetLotteryAmountLimit(m_setVec[0].tokenLimit);
}

// 旧 `Lottery::LoadLotterData()`(`Lottery.cpp:41-55`)。调用点 = 旧 `Lottery_WorldScript::OnStartup()`。
//
// ⚠️ 表名/列名**沿用英文原名**: 旧核心全程写死 `character_lottery`(`guidLow,lotteryType,lotteryAmount`),
//    **没有** `CONFIG_ZHCN_DB` 分支 ⇒ 线上库里本来就是英文名。硬改中文名会建出一张空表。
//    详见 `sql/base/mod_zh_economy_characters.sql` 的注释。
void Lottery::LoadLotterData()
{
    m_infoVec.clear();

    if (QueryResult result = CharacterDatabase.Query(
            "SELECT `guidLow`,`lotteryType`,`lotteryAmount` FROM `character_lottery`"))
    {
        do
        {
            Field* fields = result->Fetch();

            LotteryEntry entry;
            entry.guidLow       = fields[0].Get<uint32>();
            entry.lotteryType   = LotteryType(fields[1].Get<uint32>());
            entry.lotteryAmount = fields[2].Get<uint32>();

            m_infoVec.push_back(entry);
        } while (result->NextRow());
    }

    LOG_INFO("server.loading", ">> 已装载彩票在途压注: {} 条。", uint32(m_infoVec.size()));
}

// --------------------------------------------------------------------------------------------------
// 开奖配置查询(旧 `Lottery.cpp:57-113`)
// --------------------------------------------------------------------------------------------------
uint32 Lottery::GetMuilByType(LotteryType type)
{
    if (m_setVec.empty())
        return 0;

    switch (type)
    {
        case LOTTERY_TYPE_AAA: return m_setVec[0].aaa_muil;
        case LOTTERY_TYPE_MAX: return m_setVec[0].max_muil;
        case LOTTERY_TYPE_MIN: return m_setVec[0].min_muil;
        default:               return 0;
    }
}

// 旧核心的写法很绕: 先按 `type` 把**该类型的累计压注额**求和, 再乘该类型的倍数。
// 因为 `type` 已经决定了走哪个 case, 三个局部累加器其实只有一个会被用到 ——
// 保留这个形状是为了与旧代码逐行可对照(见 Lottery.h 的"可维护性"说明)。
uint32 Lottery::GetRewardTokenAmountByType(LotteryType type)
{
    uint32 aaaAmount = 0;
    uint32 maxAmount = 0;
    uint32 minAmount = 0;

    for (LotteryEntry const& entry : m_infoVec)
    {
        if (type != entry.lotteryType)
            continue;

        switch (type)
        {
            case LOTTERY_TYPE_AAA: aaaAmount += entry.lotteryAmount; break;
            case LOTTERY_TYPE_MAX: maxAmount += entry.lotteryAmount; break;
            case LOTTERY_TYPE_MIN: minAmount += entry.lotteryAmount; break;
            default: break;
        }
    }

    switch (type)
    {
        case LOTTERY_TYPE_AAA: return aaaAmount * GetMuilByType(LOTTERY_TYPE_AAA);
        case LOTTERY_TYPE_MAX: return maxAmount * GetMuilByType(LOTTERY_TYPE_MAX);
        case LOTTERY_TYPE_MIN: return minAmount * GetMuilByType(LOTTERY_TYPE_MIN);
        default:               return 0;
    }
}

// 旧 `Lottery::GenerateLotteryType()`(`Lottery.cpp:115-184`)。
//
// 两条互斥的判定路线:
//   * 三个几率列**全 0** ⇒ 走"按累计压注额最少者胜"的确定性分支(押得少的那个方向开出来, 庄家少赔);
//     四个 `==` 兜底分支处理各种并列(并列时 `urand` 随机)。
//   * 三个几率列**有非 0** ⇒ 走加权随机。
// 逐字保留, 只做两件事:
//   (1) 入口补空配置守卫(见 Lottery.h 缺陷 (c));
//   (2) 局部变量 `min`/`max` 改名 `minAmount`/`maxAmount` —— 旧名与 `std::min`/`std::max` 撞名,
//       一旦某个头文件带进 `using namespace std;` 就会编译失败(实测同类改名在别的序位踩过)。
void Lottery::GenerateLotteryType()
{
    if (m_setVec.empty())
        return;

    LotteryType type = LOTTERY_TYPE_AAA;

    if (m_setVec[0].aaa_chance == 0 && m_setVec[0].max_chance == 0 && m_setVec[0].min_chance == 0)
    {
        uint32 const aaaAmount = GetRewardTokenAmountByType(LOTTERY_TYPE_AAA);
        uint32 const maxAmount = GetRewardTokenAmountByType(LOTTERY_TYPE_MAX);
        uint32 const minAmount = GetRewardTokenAmountByType(LOTTERY_TYPE_MIN);

        uint32 leastAmount = 0;

        if (aaaAmount >= maxAmount)
        {
            leastAmount = maxAmount;
            type        = LOTTERY_TYPE_MAX;
        }
        else
        {
            leastAmount = aaaAmount;
            type        = LOTTERY_TYPE_AAA;
        }

        if (leastAmount >= minAmount)
            type = LOTTERY_TYPE_MIN;

        if (aaaAmount == maxAmount && aaaAmount < minAmount)
            type = (urand(0, 1) == 0 ? LOTTERY_TYPE_MAX : LOTTERY_TYPE_AAA);

        if (aaaAmount == minAmount && aaaAmount < maxAmount)
            type = (urand(0, 1) == 0 ? LOTTERY_TYPE_MIN : LOTTERY_TYPE_AAA);

        if (maxAmount == minAmount && maxAmount < aaaAmount)
            type = (urand(0, 1) == 0 ? LOTTERY_TYPE_MIN : LOTTERY_TYPE_MAX);

        if (maxAmount == minAmount && maxAmount == aaaAmount)
        {
            switch (urand(0, 2))
            {
                case 0:  type = LOTTERY_TYPE_AAA; break;
                case 1:  type = LOTTERY_TYPE_MAX; break;
                case 2:  type = LOTTERY_TYPE_MIN; break;
                default: break;
            }
        }
    }
    else
    {
        uint32 const all    = m_setVec[0].aaa_chance + m_setVec[0].max_chance + m_setVec[0].min_chance;
        uint32 const minmax = m_setVec[0].max_chance + m_setVec[0].min_chance;
        uint32 const lower  = m_setVec[0].max_chance < m_setVec[0].min_chance
                                  ? m_setVec[0].max_chance
                                  : m_setVec[0].min_chance;

        if (urand(0, all) < m_setVec[0].aaa_chance)
            type = LOTTERY_TYPE_AAA;
        else if (urand(0, minmax) < lower)
            type = m_setVec[0].max_chance < m_setVec[0].min_chance ? LOTTERY_TYPE_MAX : LOTTERY_TYPE_MIN;
        else
            type = m_setVec[0].max_chance < m_setVec[0].min_chance ? LOTTERY_TYPE_MIN : LOTTERY_TYPE_MAX;
    }

    SetLotteryType(type);
}

// 旧 `Lottery::LotteryRunNotice()`(`Lottery.cpp:186-205`)。
// 旧核心是 `std::ostringstream` + `sWorld->SendScreenMessage(oss.str().c_str())`, 这里改成
// `Acore::StringFormat` + base 的 `sCF->BroadcastScreenMessage`(呈现方式逐字等价, 见 Lottery.h)。
void Lottery::LotteryRunNotice()
{
    std::string text;

    switch (GetLotteryType())
    {
        case LOTTERY_TYPE_AAA:
            text = Acore::StringFormat("[彩票]：开出[|cFFFF1717豹子|r]，|cFFFF1717{}|r倍奖励...",
                                       GetMuilByType(LOTTERY_TYPE_AAA));
            break;
        case LOTTERY_TYPE_MAX:
            text = Acore::StringFormat("[彩票]：开出[|cFFFF1717大|r]，|cFFFF1717{}|r倍奖励...",
                                       GetMuilByType(LOTTERY_TYPE_MAX));
            break;
        case LOTTERY_TYPE_MIN:
            text = Acore::StringFormat("[彩票]：开出[|cFFFF1717小|r]，|cFFFF1717{}|r倍奖励...",
                                       GetMuilByType(LOTTERY_TYPE_MIN));
            break;
        default:
            break;
    }

    // 旧核心无条件调用(即使 type 非法时 text 为空也照发) —— 逐字保留。
    // 可达性说明: `LotteryEnd()` 里先 `GenerateLotteryType()` 再调本函数, 而前者只要配置非空
    // 就一定会设成三种之一 ⇒ 空串分支实际不可达。
    sCF->BroadcastScreenMessage(text);
}

// 旧 `Lottery::LotteryEnd()`(`Lottery.cpp:207-219`)。步骤顺序逐字保留。
void Lottery::LotteryEnd()
{
    // 开奖
    GenerateLotteryType();
    // 开奖信息
    LotteryRunNotice();
    // 奖励中奖玩家
    RewardPlayer(GetLotteryType());
    // 清空彩票容器
    m_infoVec.clear();
    // 清空数据表
    CharacterDatabase.Execute("TRUNCATE TABLE `character_lottery`");
}

// --------------------------------------------------------------------------------------------------
// 压注(旧 `Lottery.cpp:221-310`)
// --------------------------------------------------------------------------------------------------
bool Lottery::PlayerBuyLottery(Player* player, LotteryType type, uint32 lotteryAmount)
{
    if (!player)
        return false;

    bool flag = true;

    if (lotteryAmount == 0)
    {
        ChatHandler(player->GetSession()).SendNotification(std::string_view("压注失败，请输入正确格式的购买彩票的数量！"));
        flag = false;
    }

    if (type != LOTTERY_TYPE_AAA && type != LOTTERY_TYPE_MIN && type != LOTTERY_TYPE_MAX)
        flag = false;

    // 旧 `sCF->GetTokenAmount(player)` —— 迁移后是 base 的中立接缝(值持有者是本域的 Token)。
    // ⚠️ 类型从 uint32 变成 int64(Token 的返回值有符号, 见 Token.h 缺陷 (3)) ⇒ 显式转换后再比。
    int64 const tokenCount = sCF->GetPlayerToken(player);

    if (int64(lotteryAmount) > tokenCount)
    {
        std::string const msg = Acore::StringFormat("压注失败，{}不足！", sString->GetText(STR_TOKEN));
        ChatHandler(player->GetSession()).SendNotification(std::string_view(msg));
        flag = false;
    }

    if (!flag)
        return false;

    if (PlayerCanBuy(player, lotteryAmount))
    {
        // ⚠️ 旧核心是 `INSERT INTO character_lottery VALUES('%u','%u','%u')`(**没有列名列表**)。
        //    这里补上列名列表: 线上表若将来多出一列, 旧写法会直接插错/报错, 新写法不受影响。
        //    (列的顺序与旧写法一致, 不改变现有行为。)
        CharacterDatabase.Execute(
            "INSERT INTO `character_lottery` (`guidLow`,`lotteryType`,`lotteryAmount`) VALUES ({}, {}, {})",
            player->GetGUID().GetCounter(), uint32(type), lotteryAmount);

        // ⚠️ 旧核心这里还有一行 `uint32 accountId = sObjectMgr->GetPlayerAccountIdByGUID(...)`,
        //    但 `accountId` **从未被使用**(它是旧"直接改 `account.tokenAmount`"实现的残留)
        //    ⇒ 属死代码, 且 `-Werror` 下 `-Wunused-but-set-variable` 是硬错误, 不迁移。
        //    (积分扣减现在走 Token 自己的账号解析路径, 见 Token.cpp::Apply。)
        sCF->UpdatePlayerToken(player, int64(lotteryAmount), false, "购买彩票");

        LotteryEntry entry;
        entry.guidLow       = player->GetGUID().GetCounter();
        entry.lotteryType   = type;
        entry.lotteryAmount = lotteryAmount;
        m_infoVec.push_back(entry);

        std::string msg = "你压";
        switch (type)
        {
            case LOTTERY_TYPE_AAA: msg += "[|cFFFF1717豹子|r]"; break;
            case LOTTERY_TYPE_MAX: msg += "[|cFFFF1717大|r]";   break;
            case LOTTERY_TYPE_MIN: msg += "[|cFFFF1717小|r]";   break;
            default: break;
        }

        msg += Acore::StringFormat(" X |cFFFF1717{}|r注，成功！", lotteryAmount);
        player->GetSession()->SendAreaTriggerMessage(msg);
    }

    CloseGossipMenuFor(player);
    return true;
}

// 旧 `Lottery::PlayerCanBuy()`(`Lottery.cpp:286-299`)。
//
// ⚠️ 提示里的"本次购买数量将不得超过 N"按**剩余可购买量**计算 —— 旧核心直接
//    `limit - bought` 做 uint32 减法, 上限被调小到低于存量时会**回绕**成天文数字(见 Lottery.h 缺陷 (b))。
bool Lottery::PlayerCanBuy(Player* player, uint32 lotteryAmount)
{
    uint32 const limit  = GetLotterAmountLimit();
    uint32 const bought = GetPlayerLotteryAmount(player);

    if (bought + lotteryAmount > limit)
    {
        uint32 const remain = limit > bought ? limit - bought : 0;

        std::string const msg = Acore::StringFormat(
            "限制购买彩票总计{},\n你已累计购买彩票{}\n本次购买数量将不得超过{}",
            limit, bought, remain);

        ChatHandler(player->GetSession()).SendNotification(std::string_view(msg));
        return false;
    }

    return true;
}

// 旧 `Lottery::GetPlayerLotteryAmount()`(`Lottery.cpp:301-310`)。
uint32 Lottery::GetPlayerLotteryAmount(Player* player)
{
    uint32 amount = 0;
    uint32 const guidLow = player->GetGUID().GetCounter();

    for (LotteryEntry const& entry : m_infoVec)
    {
        if (guidLow == entry.guidLow)
            amount += entry.lotteryAmount;
    }

    return amount;
}

std::string Lottery::GetLotteryName(LotteryType type)
{
    switch (type)
    {
        case LOTTERY_TYPE_AAA: return "[|cFFFF1717豹子|r]";
        case LOTTERY_TYPE_MAX: return "[|cFFFF1717大|r]";
        case LOTTERY_TYPE_MIN: return "[|cFFFF1717小|r]";
        default:               return "";
    }
}

// 旧 `Lottery::RewardPlayer()`(`Lottery.cpp:328-351`)。
void Lottery::RewardPlayer(LotteryType type)
{
    for (LotteryEntry const& entry : m_infoVec)
    {
        if (type != entry.lotteryType)
            continue;

        uint32 const tokenAmount = entry.lotteryAmount * GetMuilByType(type);

        ObjectGuid const guid = ObjectGuid::Create<HighGuid::Player>(entry.guidLow);

        // 旧 `ObjectAccessor::FindPlayerInOrOutOfWorld(...)` 的等价物是 `FindConnectedPlayer`
        // (`FindPlayer` 多一道 `IsInWorld()` 判定, 会把"刚登录还没进世界"的玩家判成离线)。
        if (Player* player = ObjectAccessor::FindConnectedPlayer(guid))
        {
            std::string const msg = Acore::StringFormat(
                "[彩票]：你中了|cFFFF1717{}|r注{}，获得{}{}",
                entry.lotteryAmount, GetLotteryName(type), tokenAmount, sString->GetText(STR_TOKEN));

            player->GetSession()->SendAreaTriggerMessage(msg);
            // ⚠️ 旧核心传的是 `oss.str().c_str()`(运行时字符串)当 **printf 格式串**, 内容含 `%`
            //    时会读越界可变参数(UB); 新核心的 `PSendSysMessage` 是 fmt 版, 遇到 `{}` 会抛异常
            //    ⇒ 一律用 `"{}"` 占位(见 Lottery.h 缺陷 (a))。
            ChatHandler(player->GetSession()).PSendSysMessage("{}", msg);

            sCF->UpdatePlayerToken(player, int64(tokenAmount), true, "彩票中奖");
        }
        else
        {
            // 旧核心直接 `UPDATE account SET tokenAmount = tokenAmount + ...`(核心表) —— 迁移后
            // 走 Token 的**离线发奖口**(值持有者是本域的 `_积分_账号`)。
            // 旧核心的 `accountId` 为 0 时也会执行 UPDATE(等于什么都没改) ⇒ 这里显式跳过更清晰。
            uint32 const accountId = sCharacterCache->GetCharacterAccountIdByGuid(guid);

            if (accountId != 0)
                sToken->UpdateTokenAmountOffline(accountId, int64(tokenAmount), "彩票中奖");
        }
    }
}

// --------------------------------------------------------------------------------------------------
// 菜单(旧 `Lottery.cpp:353-366`)
// --------------------------------------------------------------------------------------------------
void Lottery::AddLotteryGossip(Player* player, Object* obj)
{
    ClearGossipMenuFor(player);

    // 三个"带输入框"的条目: 玩家点一个 → 客户端弹输入框 → 填数量 → 走 `code` 分支
    // (`MainFunc::DoActionCode` → 本模块注册的 code handler)。
    // 旧核心的 sender 直接用 `LotteryType`(0/1/2), 这里换成 `LotterySender()` 的专用键, 原因见 Lottery.h。
    AddGossipItemFor(player, GOSSIP_ICON_CHAT, "压豹子", LotterySender(LOTTERY_TYPE_AAA),
                     GOSSIP_ACTION_INFO_DEF, "", 0, true);
    AddGossipItemFor(player, GOSSIP_ICON_CHAT, "压大", LotterySender(LOTTERY_TYPE_MAX),
                     GOSSIP_ACTION_INFO_DEF, "", 0, true);
    AddGossipItemFor(player, GOSSIP_ICON_CHAT, "压小", LotterySender(LOTTERY_TYPE_MIN),
                     GOSSIP_ACTION_INFO_DEF, "", 0, true);

    if (obj->IsCreature())
        SendGossipMenuFor(player, obj->GetEntry(), obj->GetGUID());
    else
        SendGossipMenuFor(player, DEFAULT_GOSSIP_MESSAGE, obj->GetGUID());

    ChatHandler chat(player->GetSession());
    chat.PSendSysMessage("{}", "[彩票]：请点击你要压注的彩票类型，并输入你要压注的数量");
    chat.PSendSysMessage("[彩票]：1注等于1{}，压注正确奖励翻倍！", sString->GetText(STR_TOKEN));
}
