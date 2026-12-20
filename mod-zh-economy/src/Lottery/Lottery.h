#ifndef MODZH_ECONOMY_LOTTERY_H__
#define MODZH_ECONOMY_LOTTERY_H__

#include <cstdint>
#include <string>
#include <vector>

#include "Define.h"

class Player;
class Object;

// ==================================================================================================
// mod-zh-economy / B6 · 序位 50 Lottery(彩票) —— 业务层
//
// 玩法一句话: 玩家用**积分**押"豹子/大/小"三选一, 每 N 分钟开奖一次; 开奖时按配置的倍数
// 给押中的玩家发积分(不在线的按**账号**补发)。押注总额有上限, 达到上限后不能再压。
//
// 旧核心侵入面 → 新核心落点(逐条见 `LotteryHooks.cpp` 文件头)
// --------------------------------------------------------------------------------------------------
//   `DataLoader.cpp:224 sLottery->Load()`              → WorldScript::OnLoadCustomDatabaseTable
//   `MainFunc.cpp:505 sLottery->AddLotteryGossip(...)` → sMF->RegisterHandler(MF_BUY_LOTTERY, ...)
//   `MainFunc.cpp:645/686/725 输入框分支`               → sMF->RegisterCodeSender(SENDER_LOTTERY_*, ...)
//   `Lottery.cpp:368 Lottery_WorldScript`              → 本模块自己的 WorldScript(同一类)
//
// ★ 本序位的"提升可读性/可维护性"落点
// --------------------------------------------------------------------------------------------------
// (1) 旧核心两个**全局变量** `std::vector<LotteryTemplate> LotteryInfo`(角色库在途压注) 与
//     `std::vector<LotterySetTemplate> LotteryVec`(世界库开奖配置) 收敛成单例的**私有成员**,
//     并给外部只读视图(`IsConfigLoaded()` / `GetIntervalMinutes()`) —— 旧核心的 WorldScript
//     直接摸 `LotteryVec[0].interval`, 等于把"容器布局"暴露给调用方。
// (2) 旧核心三处 `std::ostringstream` 拼接改成 `Acore::StringFormat`(项目约定, 见 AGENTS.md)。
// (3) 旧核心 `LotteryInfo` / `LotteryVec` 的元素**只赋部分字段**就 `push_back` —— 这里给两个
//     结构体补了 NSDMI(默认成员初始化), 消除未初始化读(旧核心 `LotteryType type;` 也一样)。
//
// ★ 已修复的旧核心缺陷(逐条留痕三段式见 `features.txt` 序位 50 节)
// --------------------------------------------------------------------------------------------------
// (a) **运行时字符串被当作 printf 格式串**(`Lottery.cpp:342/364/365`)。
//     旧 `ChatHandler::PSendSysMessage(char const* format, ...) ATTR_PRINTF(2,3)` 是 printf 风格,
//     而调用点传的是 `oss.str().c_str()` / `"[彩票]：1注等于1%s..."` 里塞进 `sString->GetText()`
//     (运营可配的 `__字符串` 内容)。一旦该文本含 `%`, printf 就会去读一个不存在的可变参数
//     ⇒ 未定义行为(实测同类写法在别的功能上崩过)。
//     修复: 全部改走 `PSendSysMessage("{}", msg)`(参数化, 不做格式解析)。
//     影响面: 仅"文本里真的含 `%`"时不同 —— 那是错误状态。回退: 改回直接传字符串。
// (b) **`PlayerCanBuy` 的提示会下溢**(`Lottery.cpp:293`)。
//     `GetLotterAmountLimit() - GetPlayerLotteryAmount(player)` 是 uint32 相减; 当运营把
//     `__彩票.购买总积分上限` **调小**到低于某玩家"已累计压注"时, 该值回绕成一个天文数字,
//     提示变成"本次购买数量将不得超过 4294967xxx"。
//     修复: 用 `remain = (limit > bought) ? limit - bought : 0` 计算(意图明确: "还能买多少", 买不了就是 0)。
//     影响面: 仅在"上限被调小到低于存量"时不同(旧行为是给玩家看一个错误的巨大数字)。回退: 去掉钳位。
// (c) **`GenerateLotteryType()` 无空配置守卫**(`Lottery.cpp:119`)。
//     旧核心函数体第一行就 `LotteryVec[0].aaa_chance`, 配置表为空(`__彩票` 没行 / `ST_LOTTERY`
//     关闭)时是**越界读**。旧核心之所以没炸, 只是因为唯一调用点 `LotteryEnd()` 上游
//     (`OnUpdate`) 先判了 `LotteryVec.empty()` ⇒ 本函数自己是个"不能单独调用"的雷。
//     修复: 函数入口补 `if (m_setVec.empty()) return;`, 并把 `LotteryType type;` 初始化。
//     影响面: 可达路径行为**完全不变**(上游已守卫), 只是消除了"将来有人单独调它"的 UB。回退: 去掉守卫。
// ==================================================================================================

// 开奖结果的三种类型。**数值与旧核心逐字一致** —— 它们会落库到 `character_lottery.lotteryType`
// (旧核心直接 `uint32(type)` 存, 见 `Lottery.cpp:249`), 改了会让线上在途压注错位。
enum LotteryType
{
    LOTTERY_TYPE_AAA = 0,   // 豹子
    LOTTERY_TYPE_MAX = 1,   // 大
    LOTTERY_TYPE_MIN = 2    // 小
};

// --------------------------------------------------------------------------------------------------
// gossip 输入框条目的 sender。
//
// ⚠️ **这是本序位唯一"有意改动旧核心取值"的地方**:
//   旧核心直接拿 `LotteryType`(0/1/2)当 sender 用(`Lottery.cpp:356-358`)。sender 在客户端
//   只是"原样回传的标识", 玩家看不见 ⇒ 改值**不影响任何可感知行为**。
//   但新架构的 sender 是 `MainFunc::RegisterCodeSender` 的**全局注册表键**(键唯一, 后注册覆盖先注册),
//   而 0/1/2 正是 framework 给"主菜单条目"编码用的值(`MainFunc::HL(H(sender), L(sender))` 的
//   menu/entry 低位) ⇒ 必须避开。
//   已占用/已预留的键: 6000(招募 37) / 9991(兑换码 53) / 4001、7777、7991、7992、9001(其它域的子菜单)。
//   取值 9980-9982, 并用 `LotterySender()` / `LotteryTypeFromSender()` 成对换算(不写裸字面量)。
// --------------------------------------------------------------------------------------------------
constexpr uint32 SENDER_LOTTERY_BASE = 9980;   // AAA=9980 / MAX=9981 / MIN=9982

constexpr uint32 LotterySender(LotteryType type)
{
    return SENDER_LOTTERY_BASE + uint32(type);
}

// 只允许用 `LotterySender()` 的返回值调用(本模块自己注册的 sender 才走这里)。
constexpr LotteryType LotteryTypeFromSender(uint32 sender)
{
    return LotteryType(sender - SENDER_LOTTERY_BASE);
}

// 旧 `struct LotteryTemplate`(`Lottery.h:10-15`): `character_lottery` 的一行 = 一次压注。
struct LotteryEntry
{
    uint32      guidLow{ 0 };                     // 压注角色 GUID(characters.guid)
    LotteryType lotteryType{ LOTTERY_TYPE_AAA };  // 压注类型
    uint32      lotteryAmount{ 0 };               // 压注数量(1 注 = 1 积分)
};

// 旧 `struct LotterySetTemplate`(`Lottery.h:18-29`): `__彩票` 表的一行 = 开奖配置。
// ⚠️ 列名沿用旧核心的英文短名(`aaa_muil` 等) —— 它们与表头注释里的"中文列名"一一对应,
//    改字段名会让"对着旧代码逐行核对"变难, 而这里没有可读性收益(注释已写清中文含义)。
struct LotterySetTemplate
{
    uint32 tokenLimit{ 0 };   // 购买总积分上限
    uint32 interval{ 0 };     // 开奖间隔(分钟)
    uint32 aaa_muil{ 0 };     // 开豹子翻倍数
    uint32 max_muil{ 0 };     // 开大翻倍数
    uint32 min_muil{ 0 };     // 开小翻倍数
    uint32 aaa_chance{ 0 };   // 开豹子几率
    uint32 max_chance{ 0 };   // 开大几率
    uint32 min_chance{ 0 };   // 开小几率
};

class Lottery
{
public:
    static Lottery* instance()
    {
        static Lottery instance;
        return &instance;
    }

    // ---- 数据加载 ----
    // 旧 `Lottery::Load()`(`Lottery.cpp:10`) —— 世界库 `__彩票`(只读**第一行**, 见 .cpp 注释)。
    void Load();
    // 旧 `Lottery::LoadLotterData()`(`Lottery.cpp:41`) —— 角色库 `character_lottery`(在途压注)。
    void LoadLotterData();

    // ---- 开奖配置的只读视图(供 LotteryHooks 的开奖循环使用)----
    bool   IsConfigLoaded() const { return !m_setVec.empty(); }
    uint32 GetIntervalMinutes() const { return m_setVec.empty() ? 0 : m_setVec[0].interval; }

    // ---- 开奖 ----
    LotteryType GetLotteryType() const { return m_type; }
    void        SetLotteryType(LotteryType type) { m_type = type; }

    void GenerateLotteryType();
    void LotteryRunNotice();
    void LotteryEnd();

    uint32      GetMuilByType(LotteryType type);
    uint32      GetRewardTokenAmountByType(LotteryType type);
    std::string GetLotteryName(LotteryType type);

    // ---- 压注 ----
    bool   PlayerBuyLottery(Player* player, LotteryType type, uint32 lotteryAmount);
    bool   PlayerCanBuy(Player* player, uint32 lotteryAmount);
    uint32 GetPlayerLotteryAmount(Player* player);

    void   SetLotteryAmountLimit(uint32 limit) { m_lotteryAmountLimit = limit; }
    uint32 GetLotterAmountLimit() const { return m_lotteryAmountLimit; }

    // ---- 发奖 ----
    void RewardPlayer(LotteryType type);

    // ---- 菜单 ----
    void AddLotteryGossip(Player* player, Object* obj);

private:
    Lottery() = default;
    ~Lottery() = default;
    Lottery(Lottery const&) = delete;
    Lottery& operator=(Lottery const&) = delete;

    // 旧全局 `LotteryVec`(世界库配置) ⇒ 私有成员。只读第一行, 见 .cpp::Load 的注释。
    std::vector<LotterySetTemplate> m_setVec;
    // 旧全局 `LotteryInfo`(角色库在途压注) ⇒ 私有成员。
    std::vector<LotteryEntry>       m_infoVec;

    LotteryType m_type{ LOTTERY_TYPE_AAA };
    uint32      m_lotteryAmountLimit{ 0 };
};

#define sLottery Lottery::instance()

// --------------------------------------------------------------------------------------------------
// 旧 `sWorld->SendScreenMessage(text)`(`World/World.cpp:2451`)的等价实现:
//     ChatHandler::BuildChatPacket(data, CHAT_MSG_RAID_BOSS_EMOTE, LANG_UNIVERSAL, NULL, target, text)
//     + SendGlobalMessage
// 与 `Reincarnation::BroadcastScreenMessage`(Reincarnation.cpp:284) / Recruit 的同名助手是
// **同一手法**(同批次既有先例, 逐字一致)。
//
// ⚠️ **不要**改用 `sCF->SendMsGToAll()`: 那个 type=0 发的是 `AreaTriggerMessage`、
//    type!=0 发的是 `SMSG_NOTIFICATION`, 与旧核心"屏幕中央大号表情文字"**不是同一种呈现**。
//
// ★ 2026-09-20: 实现已从本模块的**全局自由函数**收敛到 base 的
//   `sCF->BroadcastScreenMessage()`(`mod-zh-base/src/CommonFunc/CommonFunc.h`)。
//   原因: 序位 51 LuckDraw 需要同一份实现, 而全局同名自由函数在同一个 worldserver 里
//   会**重复定义**(链接失败) ⇒ 公共工具放 base, 本文件与 LotteryHooks.cpp 都调 `sCF->`。
// --------------------------------------------------------------------------------------------------

#endif // MODZH_ECONOMY_LOTTERY_H__
