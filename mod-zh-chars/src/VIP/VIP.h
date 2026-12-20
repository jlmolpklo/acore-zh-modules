#ifndef MODZH_CHARS_VIP_H__
#define MODZH_CHARS_VIP_H__

#include <cstdint>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "Define.h"
#include "ObjectGuid.h"

class Object;
class Player;

// ==================================================================================================
// 序位 41 VIP —— 会员(B4 收官序位)
//
// 旧核心规模: VIP.h 60 行 + VIP.cpp 250 行; 另有"泡点(在线时长奖励)"三处胶水代码分散在
// MainFunc / Other/TimeReward / 核心 Player::Update 里(见下"★ 泡点")。
//
// --------------------------------------------------------------------------------------------------
// 旧核心的侵入面(逐条列出, 新架构的落点见下)
// --------------------------------------------------------------------------------------------------
//   1) DataLoader.cpp:223  `sVIP->Load()`(世界库 `__会员` 的 13 列配置)。
//   2) Player.h(自定义字段) `player->vipLevel` —— 登录时从**内核表 account 的自定义列
//      `vipLevel`** 装载(VIP.cpp:255), 升级时写回(VIP.cpp:152)。见下"★ 账号级会员等级存哪"。
//   3) MainFunc.cpp:523    `case MF_UPGRADE_VIP: sVIP->AddGossip(pl, obj); break;`(主功能菜单入口)。
//   4) MainFunc.cpp:321    `case SENDER_VIP_CURR: sVIP->AddGossip(pl, obj); return;`(刷新/查看条目)。
//   5) MainFunc.cpp:324    `case SENDER_VIP_UP: sVIP->Up(pl); CloseMenu(pl); return;`(点此升级)。
//      SENDER_VIP_CURR = 8000 / SENDER_VIP_UP = 8001(旧 FunctionCollection.h:8-9)。
//   6) MainFunc.cpp:474-503 `case MF_ABTAIN_TIME_REWARD:` —— **泡点**(见下"★ 泡点")。
//   7) GCAddon.cpp:1065-1078 `GCAddon::SendCharData()` 下发 `GC_S_CHAR`(8 段) ——
//      这是**跨 5 个序位**的数据段, 按分工由本序位(最后落地的那个)统一注册。
//   8) GCAddon.cpp:677-680  `GCAddonPlayerScript::OnUpdateZone` -> 每次换区**补发**一次
//      `GC_S_CHAR`(ZoneId/AreaId 两段会变)。
//   9) Requirement.cpp:432/441 会员等级校验(正=达到, 负=恰好等于)+ :435/:444 播报文案,
//      :242 需求弹窗里的会员标题, :829/:944 需求描述里的会员名称,
//      :322-329 需求文案里的"会员 +N%"成功率加成展示。
//  10) CommonFunc.cpp:874-875 `SetLootRate()` 里的会员掉落倍率。
//  11) CommonFunc.cpp:967    `GetPlayerTotalName()` 里的会员称号/图标(纯文本装饰)。
//  12) ItemMod.cpp:1124/1132/1221/1226/1408 装备强化/符印/升级/移除宝石的成功率加成。
//  13) CommonFunc.cpp:102-106 `SetOnlineRewardedCount()`(泡点计数落库, 写在 characters 列上)。
//  14) DataLoader.cpp:365-375 登录时装载 `characters.onlineRewardedCount`。
//  15) Other/TimeReward.cpp:8-12 登录时设置 `player->timeRewId`(泡点的奖励模板ID)。
//  16) 核心 `Player.cpp:2222-2232` 每帧泡点计时器(PlayerTimeRewType == 2 时自动发放)。
//  17) CustomCommand.cpp:1876(`._add tp` 的额外天赋上限按 VIP 等级分档)与 :2016-2043
//      (`._vip` 命令) —— 见文件尾"命令欠账", 属 GM 命令批次。
//
// --------------------------------------------------------------------------------------------------
// 新核心(零核心改动)的替代
// --------------------------------------------------------------------------------------------------
//   `__会员` Load              -> WorldScript::OnLoadCustomDatabaseTable(只查库, 与 38/39/40 同);
//   Player::vipLevel           -> 类内 `_states`(ObjectGuid -> VipState), 登录装载 / 登出丢弃;
//   MainFunc 四处 case          -> RegisterToMainFunc()(MF_UPGRADE_VIP / MF_ABTAIN_TIME_REWARD /
//                                 SENDER_VIP_CURR / SENDER_VIP_UP);
//   GCAddon 的 GC_S_CHAR        -> RegisterToGCAddon()(RegisterDataSender("CHAR"))
//                                 + PlayerScript::OnPlayerUpdateZone 补发(第 8 条);
//   Requirement 的 5 处直调     -> RegisterToRequirement()(RegisterVipLevelReader + 加成率那一半);
//   CommonFunc 的掉落倍率        -> RegisterToCommonFunc()(RegisterLootRateProvider);
//   CommonFunc 的称号/图标       -> RegisterToCommonFunc()(RegisterVipTitleProvider —— base 早已
//                                 预留该注入口, 见 CommonFunc.h:24-25 的 VipTitleProvider);
//   ItemMod 的成功率加成         -> RegisterToItemMod()(RegisterRateProvider 的 VIP 那一半);
//   account.vipLevel 列         -> 登录库**模块自管表** `_会员_账号` + "从内核表搬列"的迁移块;
//   characters.onlineRewardedCount 列 -> 角色库**模块自管表** `_泡点` + 同款迁移块。
//
// --------------------------------------------------------------------------------------------------
// ★ 账号级会员等级存哪: 为什么不用 `account.vipLevel`
// --------------------------------------------------------------------------------------------------
//   与序位 39 军衔(account.hrLevel -> `_军衔_账号`)**完全同类**: 旧核心把会员等级写在内核表
//   `account` 的自定义列上, 那是核心改动, 与"核心零改动"硬目标冲突, CONVENTIONS.md §4.7 也把
//   `account` 列入"内核自有表(模块不建、不要碰)" ⇒ 改存登录库自管表 `_会员_账号`。
//   旧列**不 DROP**, 存量数据由一段守卫迁移块搬过来(源列存在 + 目标表为空才搬)。
//   ⚠️ 会员等级是**账号级**的: 同一账号的两个角色各自缓存一份 `_states`(与旧核心一致),
//      在 A 角色里升级后 B 角色要重新登录才会看到新等级 —— 旧核心原样, 不"顺手修正"。
//   ⚠️ 旧 `Up()` 的落库语句是 `UPDATE account SET viplevel = viplevel + 1`(库侧自增),
//      本模块写成 `REPLACE INTO _会员_账号 ... (当前等级 + 1)`。两者只有在"库里的值与内存里的
//      值不一致"时才会有差异(旧核心那种情况下会把库里的脏值继续放大), 本模块取内存值为准。
//
// --------------------------------------------------------------------------------------------------
// ★ GC_S_CHAR 段: 为什么由本序位统一注册, 8 段各取自哪里
// --------------------------------------------------------------------------------------------------
//   旧 `GCAddon::SendCharData()` 一次拼出 8 段(GCAddon.cpp:1065-1078):
//     ① `player->vipLevel`            —— 本序位(sVIP->GetVipLevel)
//     ② `sHR->GetHRTiteId(player)`    —— 序位 39 HonorRank(接口已提供, 段留给本序位注册)
//     ③ `player->faction`             —— 序位 61 Faction(B7, 尚未迁移), 走 framework 已注册的
//                                        Req::RegisterFactionReader 读同一份值(见 RegisterToGCAddon)
//     ④ `player->rankLevel`           —— 序位 40 Rank(GetRankLevel)
//     ⑤ `player->reincarnationLv`     —— 序位 29 Reincarnation(GetLevel)
//     ⑥⑦⑧ `GetMapId()` / `GetZoneId()` / `GetAreaId()` —— 新核心原生接口
//   序号 ①②④⑤ 都是**本模块内**的功能(同属 mod-zh-chars), 按 MIGRATION_FINAL §4
//   "领域内功能可直接单例直调" 直接调其单例; 只有 ③ 跨模块(B7 的 mod-zh-pvp)。
//   ⚠️ 协议串是**空格分隔**, 且**最后一段不带尾空格**(旧核心原样, 逐字节复刻)——
//      `a << " " << b << ... << " " << h`。段内出现空格会串段(与 38/39/40 同款旧风险)。
//   ⚠️ 旧核心在**两处**下发本段: `SendAllData`(GC_C_RELOAD / 插件重载)与
//      `OnUpdateZone`(换区)。
//      - 前者 -> `RegisterDataSender("CHAR", ...)`;
//      - 后者 -> PlayerScript::OnPlayerUpdateZone(核心调用点与本仓 30/33/34 的既有用法一致)。
//      ⚠️ framework 的数据段是**后注册覆盖先注册**, 全项目只有本序位注册 "CHAR"。
//
// --------------------------------------------------------------------------------------------------
// ★ 泡点(在线时长奖励): 三处胶水, 全部并入本序位
// --------------------------------------------------------------------------------------------------
//   base 的 features.txt(序位 3 的"删除的旧函数"表)与 framework 的 features.txt(侵入面总表)
//   都把泡点判给 **VIP 域(序位 41)**, 因为它读的 `_会员`.泡点奖励模板ID 就是本序位的配置列。
//   旧核心由三处拼起来:
//     a) `characters.onlineRewardedCount` 列(已领次数) —— 登录装载(DataLoader.cpp:368)与
//        领取时落库(CommonFunc.cpp:102-106, `UPDATE characters SET onlineRewardedCount = …`);
//        ⇒ 本模块改存角色库自管表 `_泡点`, 见该表的 SQL 注释(含"查不到行取几"的判据);
//     b) `Player::timeRewId`(奖励模板ID) —— 登录时由 Other/TimeReward.cpp:10-11 设置:
//        `timeRewId = sVIP->GetTimeRewId(player); if (!timeRewId) 取开关 ST_TIME_REW 的第 1 个字段`
//        ⇒ 本模块在 OnLogin 里等价实现(见 OnLogin 注释)。**这一条把序位 66(Other 拆分)里
//          TimeReward.cpp 那个 2 行脚本整体吸收了** —— 迁 Other 时不要再写一遍, 见文件尾待办。
//     c) 两种发放方式, 由 mod-zh-base 的开关 `ST_TIME_REW` 决定(旧核心是 Switch 里算好的两个
//        全局量, 新架构由 base 的 Switch.h 直接 export, 本模块照读, 不再自己解析):
//          `PlayerTimeRewType == 1` → 玩家点"泡点"菜单手动领(MainFunc.cpp:474-503, 见 ClaimTimeRew);
//          `PlayerTimeRewType == 2` → 每 `PlayerTimeRewIntervals` 自动发一次(核心 Player::Update,
//                                     见 UpdateTimeRew);
//          其余值 → 关闭(菜单只回一句提示)。
//
// --------------------------------------------------------------------------------------------------
// ★ 已知差异(无法在零核心改动下复刻, 逐条记在 features.txt)
// --------------------------------------------------------------------------------------------------
//   (a) framework 的 `Req::Notice()` 把 `vipRateType` / `hrRateType` 两个形参**丢弃**了
//       ([已知差异 B], 与序位 39 共用同一条)。旧核心用到 vipRateType 的展示点共 3 处
//       (ItemMod.cpp:737 / :760 物品升级模式0, :762 模式1), 其中"模式0"出现 2 次、是最主要的
//       展示路径 ⇒ 展示统一取 `VIP_RATE_ITEM_EXCHANGE_0`。真正的**计算**路径
//       (ItemMod.cpp:1124/1132/1221/1226/1408)走 `RegisterToItemMod()`, 带 rateType, 不受影响。
//   (b) 旧 `VIP::Up()` 结尾的 `sCF->SetLootRate(player)` 在新核心是**空实现**
//       (base 的倍率改为 `GetLootRate(player)` 即时汇总) ⇒ 本模块不调用它, 改为常驻注册一个
//       倍率提供者。净效果一致: 会员等级一变, 下一次取掉率就是新值。
//   (c) 旧 `DataLoader.cpp:369` 的 `if (!result) onlineRewardedCount = 10000;` 分支在线上
//       **不可达**(角色必然在 characters 里有行) ⇒ 迁移到自管表后"查不到行"成为可达状态
//       (迁移之后新建的角色), 本模块取 **0**(旧核心那列的默认值)而不是照抄 10000,
//       判据与核对方法见 `_泡点` 的 SQL 注释。
//   (d) 旧核心把 `GC_S_CHAR` 放在 `SendAllData` 的**第 2 位**(SendDBData 之后), 本模块作为
//       数据段注册在末尾(REQ/REW 与其它模块之后)。8 段各自是独立封包, 到达顺序与内容无关。
//
// --------------------------------------------------------------------------------------------------
// ★ 线程安全
// --------------------------------------------------------------------------------------------------
//   两把锁, 固定取锁顺序 `_stateMutex -> _dataMutex`(绝不反向):
//     - `_stateMutex`(**recursive**): 每角色状态。OnPlayerUpdate(泡点计时器)跑在**地图更新线程**
//       (MapUpdater 多线程), 登录/登出/菜单跑在世界会话线程 ⇒ 必须加锁;
//       用 recursive 是因为 `Up()`/`GetReqId()` 这类方法要在**已持有状态锁**的前提下再取一次
//       (旧核心是一段顺序代码, 拆成方法后会自然形成"加锁方法 -> 加锁方法"的边, 与序位 40 同判据)。
//     - `_dataMutex`: `__会员` 配置表。启动装载一次, 之后只读(严格说不需要锁, 与 38/39/40 同款
//       加锁, 防"将来有人热改配置")。
//   ⚠️ **绝不持锁调用别的模块**: `sRew->Rew()` / `sReq->Check()` 都可能在内部回调本模块
//      (Requirement 的读取器、ItemMod 的加成率) ⇒ 一律先取值、放锁、再调用。
//
// --------------------------------------------------------------------------------------------------
// ★ 待办(等对应序位落地后接线, 都已定位到行)
// --------------------------------------------------------------------------------------------------
//   1) 序位 61 Faction(B7): 落地后在它的加载钩子里调 `sReq->RegisterFactionReader(读阵营, 读名称)`
//      —— `GC_S_CHAR` 的第 3 段与需求校验会**同时**生效, 本序位不需要再改任何代码
//      (这也是不让 VIP 自己造第二个"阵营读取器"的原因, 见 framework 的 `Req::GetFaction`)。
//   2) 序位 66 Other 拆分: `Other/TimeReward.cpp` 的 2 行脚本已被本序位吸收(见"★ 泡点"b),
//      迁移时**不要再迁一遍**, 只需在那边登记"已由序位 41 承接"。
//   3) GM 命令批次: `._vip <等级>`(CustomCommand.cpp:2016-2043, 落库语句 = 本模块的
//      `SetAccountVipLevel`)与 `._add tp` 的 VIP 分档上限(CustomCommand.cpp:1876-1885)。
// ==================================================================================================

// 旧 VIP.h:1-10。⚠️ 顺序必须与 mod-zh-items 的 `ItemModRateType` **同序**
// (ItemMod.h:197-208 的注释明确写了"枚举取值与旧核心 VIPRateTypes / HRRateTypes 完全同序"),
// 否则注入进 ItemMod 的加成会串到别的列上。
enum VIPRateTypes : uint8_t
{
    VIP_RATE_NONE,
    VIP_RATE_LOOT,
    VIP_RATE_ITEM_EXCHANGE_0,
    VIP_RATE_ITEM_EXCHANGE_1,
    VIP_RATE_ITEM_STRENGTHEN,
    VIP_RATE_SIGIL,
    VIP_RATE_GEM_REMOVE,
};

// 旧 VIP.h:11-26。⚠️ 成员声明顺序与旧核心一致; 而 `__会员` 的**列顺序**是
// `…升级后奖励模板ID, 图标, 名称, 泡点奖励模板ID, 菜单文本`(旧 SELECT 原样, 图标在名称前)——
// 两边顺序不同是旧核心本来就有的("按位置取字段、按名字赋值"), 见 SQL 注释。
struct VIPTemplate
{
    uint32      vipLv{ 0 };             // 会员等级
    uint32      reqId{ 0 };             // 升级需求模板ID
    float       lootRate{ 0.0f };       // 掉落倍率
    uint32      exchangeRate_0{ 0 };    // 物品升级模式0增加成功百分比
    uint32      exchangeRate_1{ 0 };    // 物品升级模式1增加成功百分比
    uint32      strengthenRate{ 0 };    // 物品强化增加成功百分比
    uint32      sigilRate{ 0 };         // 符印强化增加成功百分比
    uint32      removeGemRate{ 0 };     // 移除宝石增加成功百分比
    uint32      rewId{ 0 };             // 升级后奖励模板ID
    std::string name;                   // 名称
    std::string icon;                   // 图标
    uint32      timeRewId{ 0 };         // 泡点奖励模板ID
    std::string gossipText;             // 菜单文本
};

// 旧 FunctionCollection.h:8-9(旧核心是 `#define`; 与序位 39/40 同款常量)。
// ⚠️ 数值不能改 —— 线上 gossip 是运行期生成的, 但旧插件/操作习惯可能依赖。
constexpr uint32 SENDER_VIP_CURR = 8000;
constexpr uint32 SENDER_VIP_UP   = 8001;

// 旧 `DataLoader.cpp:369` 的 10000 兜底值在线上不可达(见文件头 [已知差异] (c));
// 本模块对"`_泡点` 查不到行"取 0 = 旧核心那列的默认值。**上线前请用
// `SHOW COLUMNS FROM characters LIKE 'onlineRewardedCount'` 核对列默认值**, 不一致就改这里。
constexpr uint32 kDefaultOnlineRewardedCount = 0;

class VIP
{
public:
    static VIP* instance()
    {
        static VIP instance;
        return &instance;
    }

    // ---- 数据加载(旧 DataLoader.cpp:223 `sVIP->Load()`) ----
    void Load();

    // ---- 旧 VIP.h 的同名接口(逐字保留语义) ----
    // 未命中任何一行时: GetRate 返回 0, GetLootRate 返回 1.0f, GetVIPTitle/GetVIP/GetNextVIP
    // 不动出参, GetVIPName/GetGossipText 返回 "", GetReqId/GetTimeRewId 返回 0。
    uint32      GetRate(Player* player, VIPRateTypes type);
    float       GetLootRate(Player* player);
    void        Up(Player* player);
    void        AddGossip(Player* player, Object* obj);
    uint32      GetReqId(Player* player);            // ⚠️ 是"**下一级**"的需求模板ID(旧核心原样)
    uint32      GetTimeRewId(Player* player);        // ⚠️ 是"**当前等级**"的泡点奖励模板ID
    void        GetVIPTitle(Player* player, std::string& vipTitle, std::string& vipIcon,
                            bool fakeplayer = false, uint32 vip = 0);
    std::string GetVIPName(uint32 vipLv);
    void        GetVIP(Player* player, std::string& vipTitle, std::string& vipIcon);
    void        GetNextVIP(Player* player, std::string& vipTitle, std::string& vipIcon);
    std::string GetGossipText(Player* player, bool next = false);

    // ---- 每角色状态(旧 Player 三个泡点字段 + player->vipLevel 的替身) ----
    // 登录: 旧 VIPLogin::OnLogin(会员等级) + DataLoader 的 onlineRewardedCount + TimeReward 的
    //       timeRewId 三段合并(旧核心就是三个独立的 OnLogin 脚本, 顺序无关)。
    void OnLogin(Player* player);
    // 登出: 旧核心把这三个值挂在 Player 上(随对象销毁); 新架构显式丢弃, 不留悬空 GUID 键。
    // (三者的落库时机都是"变更即写", 登出**没有**额外要写的东西。)
    void OnLogout(Player* player);

    // 当前会员等级(供 framework 的 Requirement 读取器与 GC_S_CHAR 第 1 段取用)。
    uint32 GetVipLevel(Player* player);

    // ---- 新架构新增: GM 命令 `._set viplevel` 的写入口(2026-09-26) ----
    // 旧核心命令(`CustomCommand.cpp:2025-2026`)是**两步写**:
    //     LoginDatabase.DirectPExecute("UPDATE account SET viplevel = …");  ← 持久化
    //     target->vipLevel = vip;                                            ← 让当前会话立刻看到
    // 新架构这两半分别落在 `_会员_账号`(私有 `SetAccountVipLevel`)与 `_states.vipLevel` 上,
    // 而 `SetAccountVipLevel` 是私有 ⇒ 对外只开这一个口, **两步都做**:
    //   * 只做持久化 ⇒ 当前会话要重登才看到新等级;
    //   * 只改内存   ⇒ 重登就回退。
    // ⚠️ 只负责"等级"本身; 升级特效 / 全服播报由命令侧按旧核心的顺序自己发(见 CharsCommandScript.cpp)。
    void SetVipLevel(Player* player, uint32 level);

    // ---- GC 下行: GC_S_CHAR 数据段(旧 GCAddon::SendCharData) ----
    void SendCharData(Player* player);

    // ---- 泡点 ----
    // 旧 MainFunc.cpp:474-503 的 `case MF_ABTAIN_TIME_REWARD:`(手动领取, 开关值 == 1)。
    void ClaimTimeRew(Player* player);
    // 旧 Player.cpp:2222-2232(自动发放, 开关值 == 2; 判据是 `timer > 间隔`, 不是 `>=`)。
    void UpdateTimeRew(Player* player, uint32 diff);
    uint32 GetOnlineRewardedCount(Player* player);
    // 旧 CommonFunc::SetOnlineRewardedCount(改内存 + 立即落库)。
    void SetOnlineRewardedCount(Player* player, uint32 count);
    // ---- 新架构新增: 注册到 framework / 其它模块 ----
    void RegisterToMainFunc();     // MF_UPGRADE_VIP + MF_ABTAIN_TIME_REWARD + 两个 sender
    void RegisterToGCAddon();      // GC_S_CHAR 数据段
    void RegisterToRequirement();  // VipLevelReader(等级 + 名称) + 加成率那一半
    void RegisterToCommonFunc();   // 掉落倍率 + 称号/图标提供器
    void RegisterToItemMod();      // 成功率加成那一半

private:
    VIP() = default;
    ~VIP() = default;
    VIP(VIP const&) = delete;
    VIP& operator=(VIP const&) = delete;

    // 旧 player->vipLevel / onlineRewardedCount / timeRewId / onlineRewTimer 四个字段的替身。
    struct VipState
    {
        uint32 vipLevel{ 0 };            // 旧 Player::vipLevel(登录前为 0, 与旧构造函数一致)
        uint32 onlineRewardedCount{ 0 }; // 旧 Player::onlineRewardedCount
        uint32 timeRewId{ 0 };           // 旧 Player::timeRewId
        uint32 onlineRewTimer{ 0 };      // 旧 Player::onlineRewTimer(Player.cpp:850 置 0)
    };

    // ---- 配置表查询(全部按等级精确匹配, 与旧核心的三种比对口径一一对应) ----
    // `vipLv == level`(旧 GetVIPTitle/GetVIP/GetTimeRewId/GetGossipText(false))
    VIPTemplate const* FindByLevel(uint32 level) const;
    // `vipLv == level + 1`(旧 GetNextVIP/GetReqId/GetGossipText(true))
    VIPTemplate const* FindByNext(uint32 level) const;

    // 无锁助手: 取(或建)玩家状态, 调用者必须已持有 _stateMutex。
    VipState& EnsureState(ObjectGuid guid);

    // 账号级会员等级(旧 `SELECT vipLevel FROM account` / `UPDATE account SET viplevel = …`)。
    uint32 GetAccountVipLevel(Player* player);
    void   SetAccountVipLevel(Player* player, uint32 level);

    // 泡点计数的持久化(旧 characters.onlineRewardedCount 列的读/写)。
    uint32 LoadOnlineRewardedCount(Player* player);
    // 旧 `player->timeRewId`(登录时算好的泡点奖励模板ID; VIP 配置为 0 时是开关的兜底值)
    // —— 发放路径取的是它, 不是配置列, 见 ClaimTimeRew / UpdateTimeRew。
    uint32 GetStateTimeRewId(Player* player);

    // 旧全局 `std::vector<VIPTemplate> VIPVec`。启动装载, 之后只读。
    std::vector<VIPTemplate> _vec;
    mutable std::mutex       _dataMutex;

    std::unordered_map<ObjectGuid, VipState> _states;
    // recursive: Up() / GetReqId() 这类方法在持锁状态下会再取一次状态锁(见文件头"★ 线程安全")。
    std::recursive_mutex _stateMutex;
};

#define sVIP VIP::instance()

#endif // MODZH_CHARS_VIP_H__
