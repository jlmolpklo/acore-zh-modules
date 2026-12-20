#ifndef MODZH_CHARS_HONORRANK_H__
#define MODZH_CHARS_HONORRANK_H__

#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

#include "Define.h"

class Object;
class Player;

// ==================================================================================================
// 序位 39 HonorRank —— 军衔
//
// 旧核心规模: HonorRank.h 52 行 + HonorRank.cpp 454 行(另在 CommonFunc 里有 3 个配套函数)。
//
// --------------------------------------------------------------------------------------------------
// 旧核心的侵入面(逐条列出, 新架构的落点见下)
// --------------------------------------------------------------------------------------------------
//   1) DataLoader.cpp:216  `sHR->Load()`(世界库 `__军衔` 的 9 列配置)。
//   2) MainFunc.cpp:313/316 `case SENDER_HR_MENU` / `case SENDER_HR_UP`(子菜单翻页 + 升级回执)。
//   3) MainFunc.cpp:513    `case MF_UPGRADE_HR`(主功能菜单进入军衔树)。
//   4) GCAddon.cpp:935-945 `SendHRData()` —— 登录 / GC_C_RELOAD 时逐行下发 `GC_S_HR`。
//   5) GCAddon.cpp:1069    `SendCharData()` 的 `GC_S_CHAR` 第 2 个字段 = `sHR->GetHRTiteId()`。
//   6) Requirement.cpp:452/840 `sHR->GetHRRank()` / `sHR->GetHRTitle(player, rank)`(需求校验与文案)。
//   7) Requirement.cpp:323-329 `sHR->GetRate(player, HRRateTypes(hrRateType))`(成功率加成展示)。
//   8) CommonFunc.cpp:871-872 `SetLootRate()` 里的军衔掉落倍率。
//   9) ItemMod.cpp:1124/1132/1222/1227/1408(装备升级/强化/符印/移除宝石的成功率加成)
//      —— 属 **mod-zh-items**, 该模块已预留 `ItemMod::RegisterRateProvider` 注入口。
//  10) OnLogin.cpp:20-21   账号绑定开关打开时 `sCF->updateHRTitle(player)`。
//      HonorRank.cpp:416-417 升级后同样调一次(把新军衔写回账号)。
//  11) 旧 `CommonFunc::updateHRTitle/getAccountHrTitleLevel` 直接 `UPDATE/SELECT account.hrLevel`
//      —— **在内核 account 表上加了自定义列**, 是核心改动。
//
// --------------------------------------------------------------------------------------------------
// 新核心(零核心改动)的替代
// --------------------------------------------------------------------------------------------------
//   DataLoader 的 Load()          -> WorldScript::OnLoadCustomDatabaseTable(只查库);
//   MainFunc 的两个 case          -> `RegisterToMainFunc()`(MF_UPGRADE_HR + 两个 sender);
//   GCAddon 的 SendHRData         -> `RegisterToGCAddon()`(RegisterDataSender("HR"));
//                                    `GC_S_CHAR` 字段留给序位 41 VIP 统一注册, 本序位只提供
//                                    公开 API `GetHRTiteId()` 供它取用;
//   Requirement 的两处直调         -> `RegisterToRequirement()`(RegisterHrLevelReader +
//                                    RegisterRateReader 的军衔那一半);
//   CommonFunc 的掉落倍率          -> `RegisterToCommonFunc()`(RegisterLootRateProvider);
//   ItemMod 的成功率加成           -> `RegisterToItemMod()`(RegisterRateProvider 的军衔那一半);
//   OnLogin 的账号绑定             -> PlayerScript::OnPlayerLogin -> `OnLogin()`;
//   account.hrLevel 列            -> 登录库**模块自管表** `_军衔_账号`(`账号ID` + `军衔等级`)
//                                    + 一段"从内核表搬列"的迁移块。见下"★ 账号级军衔等级存哪"。
//
// --------------------------------------------------------------------------------------------------
// ★ 账号级军衔等级存哪: 为什么不用 `account.hrLevel`
// --------------------------------------------------------------------------------------------------
//   旧核心把每个账号的军衔等级写在**内核表 `account` 的自定义列 `hrLevel`** 上
//   (CommonFunc.cpp:822 `UPDATE account SET hrLevel = ...` / :846 `SELECT hrLevel FROM account`)。
//   那是核心改动, 与本轮"核心零改动"的硬目标冲突; CONVENTIONS.md §4.7 也把 `account` 明确列入
//   "内核自有表(模块不建、不要碰)"。
//   ⇒ 改存登录库自管表 `_军衔_账号`。代价是线上存量数据要靠一段迁移块从 `account.hrLevel` 搬过来
//     (守卫: 该列存在 + 目标表为空), 且**旧的 `account.hrLevel` 列不再被写** —— 若将来回滚到
//     旧核心, 需要反向搬一次(列本身我们不 DROP)。
//
// --------------------------------------------------------------------------------------------------
// ★ 线程安全: std::mutex(不是 recursive)
// --------------------------------------------------------------------------------------------------
//   `_upVec` 在启动时加载一次, 之后被世界线程(菜单/需求校验/gossip)与**地图更新线程**
//   (ItemMod 的成功率计算在 MapUpdater 下并行跑)同时读 ⇒ 读写都要加锁。
//   判据与序位 38 StatPoints 相同 —— **数"加锁方法 -> 加锁方法"的边**: 本类里这个数是 **0**
//   (SetHRTitle / AddNextHRMenu / GetRate 都只在**不持锁**的状态下调用 GetReqId 等),
//   故普通 `std::mutex` 足够。⚠️ 若将来在加锁的临界区里再调 GetReqId / GetRewId / GetRate,
//   必须换成 `std::recursive_mutex`(同线程二次取锁会立即死锁)。
//
// --------------------------------------------------------------------------------------------------
// ★ 刻意偏离旧核心的地方(共 2 处, 逐条见 features.txt)
// --------------------------------------------------------------------------------------------------
//   (a) `GetRate()` 的 `default:` 分支与"查不到行"时返回 `0.0f`(赋给 uint32 返回值 ⇒ 0)。
//       本模块保持返回 0, 但**调用方**的兜底语义不同: CommonFunc 的旧代码是
//       `if (hrRate == 0) hrRate = 1.0f;`, 本模块在 `GetLootRate()` 里显式做了同样的兜底
//       ⇒ 掉率侧语义与旧核心完全一致(见 .cpp)。
//   (b) 旧 `AddCurrHRMenu` 与 `GetCurrHR` 是**同一段 28 分支的 if/else 抄了两遍**。本模块让
//       `AddCurrHRMenu` 直接调 `GetCurrHR`, 消除副本(文案逐字未改, 行为一致)。
//
// --------------------------------------------------------------------------------------------------
// ★ 已知差异(无法在零核心改动下复刻, 记在 features.txt)
// --------------------------------------------------------------------------------------------------
//   [已知差异 A] `SetHRTitle` 结尾的 `sCF->SetLootRate(player)` 在新核心是**空实现**
//       (base 的倍率改为 `GetLootRate(player)` 即时汇总, 不再写进玩家字段)
//       ⇒ 本序位不调用它, 改为在 `RegisterToCommonFunc()` 里常驻注册一个倍率提供者。
//       净效果一致: 军衔一变, 下一次取掉率就是新值(旧核心是"立刻重算并存字段")。
//   [已知差异 B] framework 的 `Req::Notice()` 把 `vipRateType` / `hrRateType` 两个形参
//       **丢弃**了(`(void)`), 军衔加成率因此**不再按类型区分** —— 无论这行需求配的是
//       掉落 / 升级 / 强化 / 符印 / 移除宝石, 展示出来的都是同一个值。
//       ⇒ 本模块注册时只能提供"一个"军衔加成率; 取哪一列见 .cpp 的选择说明。
//       真正的**计算**路径不受影响 —— ItemMod 走的是带 rateType 的注入口(第 9 条)。
//   [已知差异 C] 旧 `updateHRTitle` 在"账号等级 > 玩家等级"的补发循环里写的是
//       `if (!titleInfo) return;`(而不是 `continue`)。1..14 / 15..28 在 DBC 里都存在
//       ⇒ 该分支**不可达**, 本模块**原样保留**(不修不可达的分支, 避免无谓偏离)。
//
// --------------------------------------------------------------------------------------------------
// ★ 死代码(原样记录, 不搬)
// --------------------------------------------------------------------------------------------------
//   - 旧 `FunctionCollection.cpp:155/612/618/620` 整段被注释掉的军衔菜单入口 —— 那是**更早的**
//     一版入口, 已被 MainFunc 的 `SENDER_HR_*` 取代, 不搬。
//   - 旧 `Load()` 的英文分支 `_hr` —— 线上跑 CONFIG_ZHCN_DB 的中文分支 `__军衔`, 不迁移。
//   - `WeaponPermEnchant.cpp` 只 `#include "../HonorRank/HonorRank.h"` 而**没有**任何 sHR 调用
//     ⇒ 本模块不需要为它做任何事。
// ==================================================================================================

// 旧 HonorRank.h:16-25。⚠️ 顺序必须与 mod-zh-items 的 `ItemModRateType` **同序**
// (ItemMod.h:190 的注释明确写了"与旧核心 VIPRateTypes / HRRateTypes 完全同序"),
// 否则注入进 ItemMod 的加成会串到别的列上。
enum HRRateTypes : uint8_t
{
    HR_RATE_NONE,
    HR_RATE_LOOT,
    HR_RATE_ITEM_EXCHANGE_0,
    HR_RATE_ITEM_EXCHANGE_1,
    HR_RATE_ITEM_STRENGTHEN,
    HR_RATE_SIGIL,
    HR_RATE_GEM_REMOVE,
};

// 旧 HonorRank.h:1-12。`__军衔` 表一行 = 一个军衔的升级需求/奖励/各项加成。
struct HRUpTemplate
{
    uint32 title{ 0 };            // 军衔ID(联盟 1-14 / 部落 15-28, 与 CharTitles 的 bit_index 同值)
    uint32 reqId{ 0 };            // 升级需求模板ID
    uint32 rewId{ 0 };            // 升级后奖励模板ID
    uint32 lootRate{ 0 };         // 掉落倍率(旧代码用 GetFloat() 读进 uint32 ⇒ 小数被截断)
    uint32 exchangeRate_0{ 0 };   // 物品升级模式0增加成功百分比
    uint32 exchangeRate_1{ 0 };   // 物品升级模式1增加成功百分比
    uint32 strengthenRate{ 0 };   // 物品强化增加成功百分比
    uint32 sigilRate{ 0 };        // 符印强化增加成功百分比
    uint32 removeGemRate{ 0 };    // 移除宝石增加成功百分比
};

// 旧 FunctionCollection.h:2-3(旧核心是 `#define`)。
// ⚠️ 数值不能改 —— 线上 `__主功能配置` 里配的子菜单 sender 就是这两个,
// 改了会让"当前军阶"那一条点了没反应(静默失效)。
constexpr uint32 SENDER_HR_UP   = 7991;
constexpr uint32 SENDER_HR_MENU = 7992;

class HonorRank
{
public:
    static HonorRank* instance()
    {
        static HonorRank instance;
        return &instance;
    }

    // ---- 数据加载(旧 DataLoader.cpp:216) ----
    void Load();

    // ---- 旧 HonorRank.h 的同名接口(逐字保留语义) ----
    uint32      GetHRRank(Player* player);
    std::string GetHRTitle(Player* player);
    std::string GetHRTitle(Player* player, uint32 rank);
    void        AddCurrHRMenu(Player* player);
    void        AddNextHRMenu(Player* player, Object* obj);
    void        SetHRTitle(Player* player, uint32 id);
    std::string GetCurrHR(Player* player);
    uint32      GetReqId(uint32 title);
    uint32      GetRewId(uint32 title);
    uint32      GetRate(Player* player, HRRateTypes type);
    uint32      GetHRTiteId(Player* player);

    // ---- 新架构新增: 状态生命周期 ----
    // 旧 OnLogin.cpp:20-21: 账号绑定开关打开时把账号上的军衔等级补发给本角色。
    void OnLogin(Player* player);

    // ---- 新架构新增: 供 framework / 其它模块读取 ----
    // 掉落倍率(旧 CommonFunc::SetLootRate 里的 hrRate)。返回 **乘数**, 无加成时为 1.0f
    // (旧核心: `hrRate = GetRate(...); if (hrRate == 0) hrRate = 1.0f;`)。
    // 非 const —— 它要调 `GetRate()`(加锁), 不标 const 是为了避免"const 方法调非 const 方法"。
    float GetLootRate(Player* player);

    // `__军衔` 配置行的快照(供 GC 下发; 加锁拷贝, 不暴露内部容器)。
    std::vector<HRUpTemplate> GetUpVec() const;

    // ---- 新架构新增: 注册到 framework / 其它模块 ----
    void RegisterToGCAddon();      // GC_S_HR 数据段
    void RegisterToMainFunc();     // MF_UPGRADE_HR + SENDER_HR_MENU / SENDER_HR_UP
    void RegisterToRequirement();  // 军衔等级读取器 + 加成率读取器(军衔那一半)
    void RegisterToCommonFunc();   // 掉落倍率提供者
    void RegisterToItemMod();      // ItemMod 成功率加成(军衔那一半)

private:
    HonorRank() = default;
    ~HonorRank() = default;
    HonorRank(HonorRank const&) = delete;
    HonorRank& operator=(HonorRank const&) = delete;

    // ---- 账号级军衔等级(旧 `account.hrLevel`, 现搬进登录库自管表 `_军衔_账号`) ----
    uint32 GetAccountHrTitleLevel(Player* player);
    void   SetAccountHrTitleLevel(Player* player, uint32 level);
    // 旧 CommonFunc::updateHRTitle 的函数体(双向同步: 账号高就补发头衔, 玩家高就回写账号)。
    void   UpdateAccountTitle(Player* player);

    // 旧 `std::vector<HRUpTemplate> HRUpVec;`(全局变量)。
    std::vector<HRUpTemplate> _upVec;

    mutable std::mutex _mutex;
};

#define sHR HonorRank::instance()

#endif // MODZH_CHARS_HONORRANK_H__
