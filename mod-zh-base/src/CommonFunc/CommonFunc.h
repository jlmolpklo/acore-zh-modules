#ifndef ZHBASE_CommonFunc_h__
#define ZHBASE_CommonFunc_h__

#include <functional>
#include <string>
#include <vector>

#include "DBCEnums.h"
#include "Define.h"

class Battleground;
class Creature;
class Item;
class Map;
class Player;
class WorldSession;

// 跨模块薄钩子（依 MIGRATION_FINAL §4 回调化原则）：
// - 掉落倍率：combat/VIP/HR 等模块注册自己的贡献器，这里只做乘法汇总；
// - 队伍奖励：由各功能模块注册 Reward 处理函数；
// - 名字前后缀：由 chars 模块注册装饰器；
// - VIP 称号：由 VIP 模块注册。
using LootRateProvider   = std::function<float(Player*)>;
using RewardHandler      = std::function<void(Player*, uint32)>;
using NameDecorator      = std::function<std::string(Player*)>;
// VIP 称号提供器（与旧 VIP::GetVIPTitle 参数顺序一致: player, vipTitle, vipIcon, fakeplayer, vip）
using VipTitleProvider   = std::function<void(Player*, std::string&, std::string&, bool, uint32)>;

// --------------------------------------------------------------------------------------------------
// ★ B5 序位 43 MapMod 新增的两个跨模块薄钩子（同样是"回调化原则"的产物）
//
// (1) 生物额外属性(地图级) —— 旧核心把 20 个 `C_xxx` 字段挂在 Creature 上, 有两个写入方:
//       `_属性调整_生物`(生物级) → mod-zh-combat 序位 26 CreatureMod 自管;
//       `_属性调整_地图`(地图级) → B5 序位 43 MapMod(mod-zh-instance) 拥有。
//     新架构禁止领域模块互相 #include ⇒ 由 base 提供这个**中立数据块**与注册点:
//     mod-zh-instance 注册提供器, mod-zh-combat 的 CreatureMod 在**生物级配置没命中**时消费它。
//     规则与旧核心一致: 两级都命中时**生物级整行覆盖地图级整行**(旧核心先 MapMod::SetMod 后
//     CreatureMod::SetMod, 后者无条件覆写全部字段)。未注册时返回 false(向后兼容)。
// --------------------------------------------------------------------------------------------------
constexpr uint8 CREATURE_EXTRA_LOOT_COUNT = 5;              // 必须等于 combat 的 MAX_CUSTOM_LOOT_COUNT

struct CreatureExtraModData
{
    uint8  level{0};                    // 0 = 不覆写(旧 `if (C_Level)`)
    uint32 health{0};                   // 0 = 不覆写(旧 `if (C_Health != 0)`)
    float  hpMod{1.0f};                 // 生命值倍率(旧 `health *= C_HpMod`, 默认 1)
    float  meleeDmg{0.0f};              // >0 覆写, <0 当倍率, 0 = 不生效
    float  spellDmgMod{1.0f};
    float  healMod{1.0f};
    float  reduceDmgPct{0.0f};
    int32  resistance{-1};              // -1 = 不覆写
    int32  armor{-1};                   // -1 = 不覆写
    bool   srcLoot{true};               // 旧 `C_SrcLoot`(新架构下"阻止原掉落"不可实现, 仅留档)
    uint32 lootId[CREATURE_EXTRA_LOOT_COUNT] = { };
    uint32 killRewId{0};
    float  killRewChance{0.0f};
    uint32 killGroupRewId{0};
    float  killGroupRewChance{0.0f};
    bool   killAnnounce{false};
    uint32 attackTime{0};               // 0 = 不覆写
    int32  addTalismanValue{0};
    int32  addRankValue{0};
    uint32 killRewGameObject{0};
    uint32 randSpellGroupId{0};         // 旧核心全库无读取点(死代码, 仅留档)
    std::vector<int32> auraVec;         // 旧 `C_AuraVec`(正数=固定光环, 负数=随机池成员)
    uint32 randomAuraCount{0};          // 旧 `C_RandomAuraCount`: 随机池里保留几个
};

using CreatureExtraModProvider = std::function<bool(Creature*, CreatureExtraModData&)>;

// --------------------------------------------------------------------------------------------------
// (2) 区域触发器**前置**处理器 —— 旧核心 HandleAreaTriggerOpcode 的顺序是
//       `if (!sChallengeMod->AddGossipOrTele(player, triggerId)) sMapMod->PopOrTele(...)`
//     即"挑战模式(序位 46)优先, 地图进入需求(序位 43)兜底"。新核心
//     `areatrigger_scripts` 每个触发器**只能绑一个脚本**(ScriptMgr::OnAreaTrigger 查表单条),
//     故由 43 的脚本持有该触发器, 并把"46 等模块是否先接管"表达成本注册表:
//     返回 true = 已接管(43 的兜底逻辑跳过)。**当前无人注册**(46 落地时注册), 空表即空操作。
// --------------------------------------------------------------------------------------------------
using AreaTriggerHandler = std::function<bool(Player*, uint32)>;

// --------------------------------------------------------------------------------------------------
// (3) 地图进入资格复检器 —— 旧核心由 **Rank** 在两处主动调 `sMapMod->OnEnterMap(player)`:
//       Rank.cpp:120(自定义等级提升后) 与 Rank.cpp:242(登录装载后)。
//     语义: "玩家状态变了, 重新判定他还够不够资格待在当时那张地图; 不够就送回炉石点"。
//     MapMod(序位 43) 拥有那份配置表, Rank(序位 40) 拥有触发时机 ⇒ 由 base 做中立接缝:
//     mod-zh-instance 注册复检器, mod-zh-chars 的 Rank 到点调 RunMapEnterChecks(player)。
//     未注册时是空操作(模块可被单独禁用)。
// --------------------------------------------------------------------------------------------------
using MapEnterChecker = std::function<void(Player*)>;

// --------------------------------------------------------------------------------------------------
// (4) 地图当前挑战等级读取器 —— B5 序位 46 Challenge 新增的跨模块接缝。
//     旧核心把 `uint32 challengeLv` 直接挂在 `Map` 上(`Map.h:288`), 有两个写入方/读取方:
//       写: 旧 `InstanceMap::AddPlayerToMap` 开头(`if (challengeLv == 0) challengeLv = player->ChallengeLv;`);
//       读: `_属性调整_地图`(MapMod 序位 43) / `_属性调整_生物`(CreatureMod 序位 26) /
//           `_副本_限时模式`(Deadline 序位 44) 三张配置表都把它当匹配键的一部分。
//     新核心 `Map` 没有这个字段 ⇒ 由 base 提供中立取值口: mod-zh-instance 的 Challenge 注册
//     提供器, 上面三个模块改成 `sCF->GetMapChallengeLevel(map)`(它们此前一律硬编码 0)。
//     未注册(或本模块被单独禁用)时返回 0 —— 与迁移前的行为完全一致, 不会更糟。
//     约束: 提供器必须**只做一次哈希查找、不回调、不发包**(它会被别的模块在自己的配置锁内调到)。
// --------------------------------------------------------------------------------------------------
using MapChallengeLevelProvider = std::function<uint32(Map*)>;

// --------------------------------------------------------------------------------------------------
// (5) 玩家"待消费挑战等级"写入器 —— 旧 `player->ChallengeLv` 的**写入口**(2026-09-19 补)。
//     旧核心这个字段有两个写入方:
//       ① `Challenge::ChangeLevel`(玩家在菜单里点档 / 跟队长进本)—— 迁移后是 Challenge 自己的
//          `SetPendingChallengeLevel`, 不经过本接缝;
//       ② **GM 命令** `_go x y z [mapid] [diff] [challengelv]` 的第 6 个参数
//          (旧 `CustomCommand.cpp:292 player->ChallengeLv = atoi(s_challengelv);`)。
//     ② 的调用点在 mod-zh-framework(它不认识 Challenge), 而值的持有者在 mod-zh-instance
//     ⇒ 与 (4) 同款的中立接缝: Challenge 注册写入器, framework 到点调 SetPlayerChallengeLevel。
//     未注册(或 instance 域被 `-DDISABLED_AC_MODULES` 关掉)时**静默跳过** —— 旧核心此时是
//     "写进一个没人读的字段", 效果同样是空操作, 不会更糟。
//     约束: 写入器只做一次哈希插入(取 Challenge 自己的 `_stateMutex`), **不回调、不发包**。
// --------------------------------------------------------------------------------------------------
using PlayerChallengeLevelSetter = std::function<void(Player*, uint32)>;

// --------------------------------------------------------------------------------------------------
// (6) 玩家**积分**读写口 —— B6 经济域(mod-zh-economy)新增的跨模块中立接缝。
//
// 旧核心把积分做在 CommonFunc 里, 值挂在内核表 `account.tokenAmount` 上, 任何模块直接
// `sCF->GetTokenAmount(pl)` / `sCF->UpdateTokenAmount(pl, n, add, 原因)` 即可读写。
// 迁移后:
//   * 值的持有者是 **mod-zh-economy**(模块自管表 `_积分_账号`), 且 `modules/` 下禁止
//     "领域→领域"的 include ⇒ 别的域**拿不到**这两个函数;
//   * framework 只预留了**注册侧**的口(`sReq->RegisterTokenReader` / `sRew->RegisterTokenRewarder`),
//     它们不是"给指定玩家加任意数量积分"的**调用侧**入口。
// ⇒ 由 base 提供中立调用口: mod-zh-economy 注册实现, 其它域(已知: mod-zh-instance 的
//   擂台赛下注, 见 `ArenaDuel.cpp` [不可表达 1])到点调用。
//
// 未注册时(经济域被 `-DDISABLED_AC_MODULES` 关掉、或本模块尚未加载):
//   * `GetPlayerToken` 返回 0  —— 与"旧核心里该账号积分为 0"同效, 不会更糟;
//   * `UpdatePlayerToken` **静默跳过**(不扣也不给), 调用方自己决定如何降级。
//     ⚠️ 调用方必须把"未注册"当**合法态**处理: 若直接拿它做"先扣后给"的赌博逻辑,
//        必须先用 `HasTokenProvider()` 判断, 否则会变成"扣不成功但照发"的漏洞。
// 约束: 实现方**不做重活**(读 = 一次哈希查找; 写 = 一次哈希读改写 + 一次异步落库),
//       不回调、不发包给别的模块。
// --------------------------------------------------------------------------------------------------
using TokenValueGetter = std::function<int64(Player*)>;
using TokenValueSetter = std::function<void(Player*, int64 /*amount*/, bool /*add*/, std::string const& /*action*/)>;

// --------------------------------------------------------------------------------------------------
// (7) 物品"当售卖时"查询口 —— B6 经济域与 B2 物品域之间的中立接缝(2026-09-20 新增)。
//
// 旧核心两边是**直接互相调用**的:
//   * `SellReward.cpp:23/59` 调 `sItemMod->GetSaleInfo(entry, rewId, chance, command)`;
//   * `SellReward.cpp:39/43` 直接遍历 `ItemSaleVec` 判"这件物品是否可退换";
//   * `ItemMod.cpp:2427` 反向遍历 `RecoveryMap` 填 UI 汇总表的 `recoveryRewId` 列。
// 迁移后 `modules/` 禁止"领域→领域"include(唯一例外 `chars→items`, 见 §8.2), 而数据的
// **持有者**是 `mod-zh-items`(`ItemSaleVec` 由 `LoadBuyEquipSaleUse()` 从
// `_物品_当售卖时` / `_itemmod_on_sale` 装载) ⇒ 与 (6) 同款: 由 base 提供中立口,
// **物品域注册实现, 经济域到点调用**。
//
// 未注册时(物品域被 `-DDISABLED_AC_MODULES` 关掉、或本模块尚未加载):
//   三个出参**保持调用方传入的初值**。约定: 调用方**必须先把它们置 0/空串**,
//   此时等价于"这件物品没有配置售卖奖励" —— 与"表里没有这一行"完全同效, 不会更糟。
// 约束: 实现方只做一次线性查找(旧 `GetSaleInfo` 即如此), 不回调、不发包、不落库。
// --------------------------------------------------------------------------------------------------
using ItemSaleInfoGetter = std::function<void(uint32 entry, uint32& rewId, uint32& rewChance, std::string& command)>;

// --------------------------------------------------------------------------------------------------
// (8) 物品图标查询口 —— B6 经济域与 B4 角色域之间的中立接缝(2026-09-20 新增)。
//
// 旧核心里三个地方**调的就是同一个函数** `Talisman::GetIcon`:
//   * `LuckDraw.cpp:73`     抽奖面板下发图标(B6 序位 51, 本次迁移);
//   * `Player.cpp:2367`     十连保底 MIDITEM 下发图标;
//   * `Talisman.cpp:197`    法宝槽位列表下发图标(B4 序位 36, 本模块自己的界面)。
// 迁移后 `LuckDraw` 在 mod-zh-economy、`Talisman` 在 mod-zh-chars ⇒ 若各写一份就是**两处实现**,
// 而旧核心只有一处 ⇒ 与 (7) 同款: 由 base 提供**唯一实现**, 两个域各自调用。
//
// 与 (1)~(7) 的关键区别: 这里**不需要注册回调** —— 该函数是**纯函数**
// (只读 `sObjectMgr->GetItemTemplate` 与 `sItemDisplayInfoStore`, 不碰任何模块状态;
//  旧核心的 `Talisman::GetIcon` 正因如此自己都不加锁, 注释写明"可以从任何线程被调用")。
// 用注册表反而会引入"未注册 ⇒ 静默拿不到图标"的降级路径, 对纯查表是净损失。
//
// 返回值: 命中返回 `ItemDisplayInfo.inventoryIcon`; 否则返回调用方传入的 `fallback`。
//   ⚠️ `fallback` 由调用方决定, base **不硬编码** —— 旧核心两处的兜底并不相同:
//      `Talisman::GetIcon` 失败返回客户端内置占位图 `"TALISMAN_DEFAULT"`,
//      而 framework 的 `GCAddon::GetItemIcon` 失败返回空串。
//      本函数**不替换** `GCAddon::GetItemIcon`, 两者并存(后者在 framework, 语义不同)。
// --------------------------------------------------------------------------------------------------

// --------------------------------------------------------------------------------------------------
// (9) 物品"找回奖励 ID"查询口 —— B2 物品域与 B6 经济域之间的中立接缝(2026-09-20 新增)。
//
// 旧核心是**直接互调**: `ItemMod.cpp:2427-2452` 反向遍历 `RecoveryMap`(经济域持有)去填
// `UIItemEntryMap` 的 `recoveryRewId` 列。迁移后禁止"领域→领域"include ⇒ 与 (7) **反向**同款:
// **经济域注册实现, 物品域到点调用**( (7) 是物品域注册、经济域调用)。
//
// ⚠️ 与 (7) 的**第二个**区别 —— 调用时机: (7) 在**运行时**(玩家卖物品)调用; 本接缝**也**在运行时
//    (客户端上行 `GC_C_ITEMENTRY` 时)调用, **刻意不在装载期**:
//      * 旧核心在装载期填这一列, 而 `RecoveryMap` 与 `UIItemEntryMap` 分属两个模块、装载顺序取决于
//        `modules/CMakeLists.txt` 的模块列表 ⇒ 装载期调用会引入"谁先装载"的隐式顺序假设
//        (同类脆弱性已在本轮 `AntiCheat::SetParams` 处修掉一次);
//      * 且经济域的 `Recovery::Load()` 现已可被 `.reload config` 重跑(见 `RecoveryHooks.cpp`),
//        运行时现查能自动跟上, 装载期快照则会留下陈旧值。
//    ⇒ 本接缝**不要求任何装载顺序**; 未注册时返回 false(物品域/经济域任一被禁用都安全)。
//
// 语义: `entry` 在 `_物品_回收` 里命中 ⇒ 返回 true 并把 `rewid` 写为**奖励模板 ID**
//    (`RecoveryTemplate::rewid`, 0 = 不发放); 未命中 ⇒ 返回 false 且 `rewid` **不变**。
//    ⚠️ 用 bool 而不是"返回 0 表示没有" —— 因为 `rewid == 0` 是**合法的配置值**(不发放奖励),
//      不能用它兼作"未命中"哨兵。
//
// 约束: 提供器只做**一次哈希查找**, 不回调、不发包、不写库(它会被物品域在自己的代码路径上调到)。
// --------------------------------------------------------------------------------------------------
using RecoveryRewIdGetter = std::function<bool(uint32 entry, uint32& rewid)>;

class CommonFunc
{
public:
    static CommonFunc* instance()
    {
        static CommonFunc instance;
        return &instance;
    }

    // ---- 基础工具 ----
    bool IsInclude(uint32 mask, uint32 totalMask);
    uint32 getX(uint32 action) const { return (uint32)(action >> 24); }
    uint32 getY(uint32 action) const { return (uint32)(action & 0xFFFFFF); }
    uint32 joinXY(uint8 x, uint32 y) const { return (uint32)((x << 24) | (y & 0xFFFFFF)); }

    // ---- 文本映射 ----
    std::string GetNameLink(Player* player);
    void        GetNameLink(Player* player, std::string& nameLink, std::string& nameLinkWithColor, bool fakeplayer = false, uint8 fakeclass = 0, std::string fakename = "");
    void        GetRace(Player* player, std::string& race, std::string& raceIcon, bool fakeplayer = false, uint8 fakerace = 0, uint8 gender = 0);
    void        GetClass(Player* player, std::string& _class, std::string& classIcon, bool fakeplayer = false, uint8 fakeclass = 0);

    // ---- 军衔标题（纯文本映射，不再触碰 account 表）----
    void        GetHRTitle(Player* player, std::string& hrTitle, std::string& hrIcon, bool fakeplayer = false, uint8 fakehr = 0);
    std::string GetHRTitle(uint32 rank);
    uint32      getPlayerHrTitleLevel(Player* player);

    // ---- 物品图标与链接 ----
    std::string GetItemIcon(uint32 entry, uint32 width, uint32 height, int x, int y);
    // 纯查表: 命中返回 ItemDisplayInfo.inventoryIcon, 否则返回 fallback(见文件上方说明 (8))。
    // 调用方: mod-zh-chars 的 Talisman::GetIcon / mod-zh-economy 的 LuckDraw。
    std::string GetItemInventoryIcon(uint32 entry, std::string const& fallback) const;
    std::string GetItemLink(uint32 entry);
    std::string GetItemLink(Item* item, WorldSession* session);

    // ---- 综合显示名 ----
    std::string GetPlayerTotalName(Player* player, std::string const& flag, bool fakeplayer = false, uint8 fake_class = 0,
        uint8 fake_race = 0, uint8 fake_hr = 0, std::string fake_name = "", uint32 vip = 0, uint8 gender = 0);

    // ---- 功能性 ----
    void   TeleToTarget(Player* player, Player* target);
    void   TeleToTarget(Player* player, Player* target, float x, float y, float z);
    void   CompleteQuest(Player* player, uint32 questId);
    void   ResetInstance(Player* player, Difficulty diff, bool isRaid = false, uint32 mapId = 0);
    void   SetSpeed(Player* player, float multi);
    void   PlayCustomSound(uint32 soundId);
    void   AddOrMailItem(Player* player, uint32 itemId, uint32 count);
    uint32 GetAchievementPoints(Player* player);
    uint32 GetGemCountByEntry(Player* player, uint32 itemEntry);
    uint32 GetCommercePoints(Player* player);
    void   GroupReward(Player* player, uint32 rewardTemplateId, uint32 chance);

    // ---- 全服消息 ----
    void SendMsGToAll(std::string const& str, uint32 type = 0);
    // 旧 `sWorld->SendScreenMessage(text)` 的等价实现(屏幕中央大号表情文字的全服广播)。
    //
    // 实现: `ChatHandler::BuildChatPacket(data, CHAT_MSG_RAID_BOSS_EMOTE, LANG_UNIVERSAL,
    //        nullptr, nullptr, text)` + `sWorldSessionMgr->SendGlobalMessage(&data)`。
    // ⚠️ **不要**改用上面的 `SendMsGToAll()`: 它 type=0 发 `AreaTriggerMessage`、
    //    type!=0 发 `SMSG_NOTIFICATION`, 与"屏幕中央大号表情文字"**不是同一种呈现**。
    //
    // 2026-09-20 收敛到 base: 原先 mod-zh-economy 的 `Lottery.cpp` 与本次的 `LuckDraw.cpp`
    // 各要一份**全局**同名自由函数, 两者都链进 worldserver ⇒ 会**重复定义**(链接失败)。
    // 各模块自己写成员函数虽然不冲突(`Reincarnation::` / `Recruit::` / `CustomEvent::` 即如此),
    // 但同一份"旧核心等价实现"散在四处是维护负担 ⇒ 公共工具放 base, 各模块调这里。
    void BroadcastScreenMessage(std::string const& text) const;

    // ---- IP 限制 ----
    uint32 GetOnlineIpCount(Player* player);
    uint32 GetBgIpCount(Player* player, Battleground* bg);
    bool   onlineIsAllowed(Player* player);
    bool   joinBgIsAllowed(Player* player, Battleground* bg);
    static uint32 GetIpCount();

    // ---- 掉落倍率（模块内缓存，不依赖自定义核心字段）----
    float         GetLootRate(Player* player);
    void          SetLootRate(Player* player);
    void          RegisterLootRateProvider(LootRateProvider fn);

    // ---- 回调注册 ----
    void RegisterRewardHandler(RewardHandler fn);
    void RegisterNameDecorator(NameDecorator fn);
    void RegisterVipTitleProvider(VipTitleProvider fn);

    // ---- B5 序位 43 的两个薄钩子（见文件上方说明）----
    void RegisterCreatureExtraModProvider(CreatureExtraModProvider fn);
    // 未注册时返回 false 且 out 不变。
    bool GetCreatureExtraModData(Creature* creature, CreatureExtraModData& out) const;

    void RegisterAreaTriggerHandler(AreaTriggerHandler fn);
    // 任一处理器返回 true 即视为已接管(短路, 不再问后面的)。无处理器时返回 false。
    bool RunAreaTriggerHandlers(Player* player, uint32 triggerId) const;

    // ---- B5 序位 43 的第三个薄钩子：地图进入资格复检(见文件上方说明)----
    void RegisterMapEnterChecker(MapEnterChecker fn);
    // 未注册时是空操作。
    void RunMapEnterChecks(Player* player) const;

    // ---- B5 序位 46 的薄钩子：地图当前挑战等级(见文件上方说明 (4))----
    void RegisterMapChallengeLevelProvider(MapChallengeLevelProvider fn);
    // 未注册时返回 0(等价于迁移前 combat/MapMod/Deadline 三方硬编码 0 的行为)。
    uint32 GetMapChallengeLevel(Map* map) const;

    // ---- B5 序位 46 的薄钩子：玩家"待消费挑战等级"写入口(见文件上方说明 (5))----
    //   调用方 = mod-zh-framework 的 GM 命令 `_go` 第 6 个参数(旧 `player->ChallengeLv = ...`)。
    void RegisterPlayerChallengeLevelSetter(PlayerChallengeLevelSetter fn);
    // 未注册时是空操作(模块可被单独禁用)。
    void SetPlayerChallengeLevel(Player* player, uint32 lv) const;

    // ---- B6 经济域的薄钩子：玩家积分读写(见文件上方说明 (6))----
    // 由 mod-zh-economy 的 Token 注册(它是积分值的唯一持有者)。
    void RegisterTokenProvider(TokenValueGetter readToken, TokenValueSetter writeToken);
    bool HasTokenProvider() const { return m_tokenReader != nullptr && m_tokenWriter != nullptr; }
    // 未注册时返回 0。
    int64 GetPlayerToken(Player* player) const;
    // 未注册时是空操作(调用方需自行用 HasTokenProvider() 判断"能不能扣")。
    void UpdatePlayerToken(Player* player, int64 amount, bool add, std::string const& action) const;

    // ---- B6 经济域的薄钩子：物品"当售卖时"查询(见文件上方说明 (7))----
    // 由 mod-zh-items 的 ItemMod 注册(它是 `_物品_当售卖时` 表的唯一持有者)。
    void RegisterItemSaleInfoProvider(ItemSaleInfoGetter fn);
    bool HasItemSaleInfoProvider() const { return m_itemSaleInfoGetter != nullptr; }
    // 未注册时三个出参保持调用方传入的初值(调用方需先置 0 / 空串)。
    void GetItemSaleInfo(uint32 entry, uint32& rewId, uint32& rewChance, std::string& command) const;

    // ---- B6 经济域与 B2 物品域的薄钩子：物品"找回奖励 ID"查询(见文件上方说明 (9))----
    // 由 mod-zh-economy 的 Recovery 注册(它是 `_物品_回收` 表的唯一持有者)。
    void RegisterRecoveryRewIdProvider(RecoveryRewIdGetter fn);
    bool HasRecoveryRewIdProvider() const { return m_recoveryRewIdGetter != nullptr; }
    // 未注册、或该 entry 没有回收配置 ⇒ 返回 false 且 `rewid` 不变。
    bool GetRecoveryRewId(uint32 entry, uint32& rewid) const;

    // ---- 弹窗（仅负责封包，事件处理下放到各功能模块）----
    void SendAcceptOrCancel(Player* player, uint32 id, std::string text, bool quest = false);

private:
    CommonFunc() = default;
    ~CommonFunc() = default;
    CommonFunc(CommonFunc const&) = delete;
    CommonFunc& operator=(CommonFunc const&) = delete;

    RewardHandler      m_rewardHandler;
    NameDecorator      m_nameDecorator;
    VipTitleProvider   m_vipTitleProvider;
    std::vector<LootRateProvider> m_lootRateProviders;
    CreatureExtraModProvider      m_creatureExtraModProvider;
    std::vector<AreaTriggerHandler> m_areaTriggerHandlers;
    MapEnterChecker               m_mapEnterChecker;
    MapChallengeLevelProvider     m_mapChallengeLevelProvider;
    PlayerChallengeLevelSetter    m_playerChallengeLevelSetter;
    TokenValueGetter              m_tokenReader;
    TokenValueSetter              m_tokenWriter;
    ItemSaleInfoGetter            m_itemSaleInfoGetter;
    RecoveryRewIdGetter           m_recoveryRewIdGetter;
};

#define sCF CommonFunc::instance()

// ---- 全局工具函数 ----
std::vector<std::string> SplitStr(std::string const& str, std::string const& pattern);
std::string GetDBName(std::string const& str);
void SplitStr(const char* delim, char* args, char** arg1, char** arg2);
void EncodeStr(std::string& c);
void DecodeStr(std::string& c);
char* url_encode(const char* s, int len, int* new_length);
void  url_encode(std::string& s);
std::string SecTimeString(uint64 timeInSecs, bool shortText);
void PrintStr(std::string const& s);
bool IsGCValidString(std::string const& s, std::string const& description, WorldSession* session);

#endif