#ifndef MODZH_CHARS_RECRUIT_H__
#define MODZH_CHARS_RECRUIT_H__

#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "CharacterCache.h"
#include "Define.h"
#include "ObjectGuid.h"

class Group;
class Item;
class Object;
class Player;
class Unit;
struct Loot;

// ==================================================================================================
// 序位 37 Recruit —— 招募(师徒 / 伙伴关系)
//
// 旧核心规模: Recruit.h 110 行 + Recruit.cpp 850 行 = 960 行。
//
// --------------------------------------------------------------------------------------------------
// 旧核心的侵入面(逐条列出, 新架构的落点见下)
// --------------------------------------------------------------------------------------------------
//   1) Player.h:1583  `uint32 recruiterGUIDLow;`(构造函数 Player.cpp:934 置 0)
//         —— "谁在招募我"的**待确认**状态。旧核心用它做假面板的回执依据。
//   2) DataLoader.cpp:217  `sRecruit->Load()`(由 DataLoaderWorldScript::OnAfterConfigLoad 驱动)。
//   3) MainFunc.cpp:517    `case MF_RECRUIT: sRecruit->AddMainMenu(pl, obj);`
//   4) MainFunc.cpp:626/665/705  物品 / NPC / 物体 gossip 选择:
//                          `if (sRecruit->AddSubMenuOrDoAction(player, obj, sender, action)) return;`
//   5) MainFunc.cpp:642/683/722  同一三处 gossip 的**输入框**分支:
//                          `if (sRecruit->RecruitFriend(player, sender, code)) return;`
//   6) MiscHandler.cpp:112 `if (sRecruit->RecruitAcceptOrCancel(GetPlayer(), menuId)) return;`
//         —— ★ 假面板的早派发点, 排在核心所有 gossip 校验**之前**(见下"假面板"一节)。
//   7) Player.cpp:592      `sRecruit->RecruitXPReward(player, xp, _victim, _groupRate, _group)`
//                          (KillRewarder::_RewardPlayer, 击杀经验共享)。
//   8) Player.cpp:8007     `sRecruit->RecruitHonorReward(this, honor)`(Player::RewardHonor, 荣誉共享)。
//   9) Player.cpp:8021     `sRecruit->RecruitXPReward(this, uint32(honor*(3 + getLevel()*0.30f)))`
//                          (同一函数里"战场荣誉折算经验", 经验共享)。
//  10) Player.cpp:26328    `sRecruit->RecruitItemReward(this, newitem, uint32(item->count))`
//                          (Player::StoreLootItem, 掉落物品共享)。
//  11) LootHandler.cpp:188/204   `sRecruit->RecruitMoneyReward(player, goldPerPlayer / loot->gold)`
//      LootHandler.cpp:384/400   同一逻辑在 `HandleLootMoneyFarOpcode` 里的第二份拷贝(金币共享)。
//  12) 世界库配置表 `__招募` / `__招募_掉落共享`(旧 Load() 的 CONFIG_ZHCN_DB 中文分支)
//      与角色库存量表 `character_recruit`。
//
// --------------------------------------------------------------------------------------------------
// 新核心(零核心改动)的替代
// --------------------------------------------------------------------------------------------------
//   Player.recruiterGUIDLow -> 类内私有 `_pendingRecruiter`(被招募者 GUID -> 招募者 guidLow),
//                              确认/取消时消费, 登出 erase(避免 ObjectGuid 复用导致脏读);
//   DataLoader.cpp:217      -> `WorldScript::OnAfterConfigLoad`(见 RecruitHooks.cpp;
//                              ★ 与序位 36 Talisman 不同, 本 Load() **不读**物品/DBC 模板,
//                                所以"旧钩子时机"在这里是对的, 不需要刻意偏离);
//   MainFunc 的 3 类调用点  -> `sRecruit->RegisterToMainFunc()`(注册表形式, 见 .cpp 尾);
//   MiscHandler 的早派发点  -> ★ 重构为**真实 gossip 菜单**(见下"假面板");
//   4 处共享奖励的直调     -> 核心钩子, 见下"4 处共享奖励的落点";
//   世界库两张配置表        -> 旧核心双分支的**中文分支就是线上真实表名**, 沿用, 零迁移;
//   角色库 `character_recruit` -> 旧核心遗留**存量表**(旧核心从未提供 DDL, 源码里也没有
//                              CONFIG_ZHCN_DB 中文分支) ⇒ **沿用英文原名**, DDL 由本模块 SQL
//                              `mod_zh_chars_characters.sql` 提供(详见 .cpp 尾"数据表决策")。
//
// --------------------------------------------------------------------------------------------------
// ★ 假面板(PopMsg)的重构 —— 本序位最需要留意的架构差异
// --------------------------------------------------------------------------------------------------
//   旧核心 `PopMsg` 手搓 `SMSG_GOSSIP_MESSAGE`: 载具 GUID 写的是**被招募者自己**、
//   menuId 硬编码 8000, 且**不填充服务端 gossip 菜单**。它之所以能工作, 全靠
//   `MiscHandler.cpp:112` 那一行早派发:
//       if (sRecruit->RecruitAcceptOrCancel(GetPlayer(), menuId)) return;
//   它排在 `GetItem(gossipListId)` / `GetSenderGUID() == guid` / `guid.IsPlayer()` 三道校验**之前**,
//   所以"服务端菜单里根本没有这个条目"也不会被拒。
//
//   新核心**没有**这个早派发点(铁律 4: 不复用 menuId 分派), 因此改为**真实 gossip 菜单**:
//     ① 显式 `GetGossipMenu().SetMenuId(RECRUIT_MENU_ID)` —— 核心 `guid.IsPlayer()` 分支要求
//        `guid == _player->GetGUID() && menuId == GetGossipMenu().GetMenuId()`
//        (src/server/game/Handlers/MiscHandler.cpp:147);
//     ② 载具 GUID 仍写**被招募者自己**(与旧封包一致)⇒ 该分支通过后落到最后的 `else`
//        → `sScriptMgr->OnPlayerGossipSelect(_player, menuId, sender, action)`;
//     ③ 回执由 RecruitHooks.cpp 的 `PlayerScript::OnPlayerGossipSelect` 转回 `RecruitAcceptOrCancel`。
//   同一手法在 B2 已落地过三处: TransmogrificationItem / TalentReq / ExtraEquipmentNpc。
//   ★ 字段归属**逐字照抄旧封包**: 旧 PopMsg 把 "公告" 写在 Message(选项文本)位、把 `text`
//     写在 BoxMessage(弹窗文本)位(`coded=0`、`boxMoney=0`), 本实现保持不变 —— 不改动客户端呈现。
//
// --------------------------------------------------------------------------------------------------
// ★ 4 处共享奖励的落点(旧核心的 5 个直调点 -> 4 个新钩子)
// --------------------------------------------------------------------------------------------------
//   旧调用点                                  新落点                                  携带的数值
//   ------------------------------------------|---------------------------------------|----------------------
//   Player.cpp:26328 RecruitItemReward        | PlayerScript::OnPlayerLootItem        | item + count ✓
//   Player.cpp:592   RecruitXPReward(击杀)     | PlayerScript::OnPlayerGiveXP          | xp ✓ (XPSOURCE_KILL)
//   Player.cpp:8021  RecruitXPReward(战场荣誉) | PlayerScript::OnPlayerGiveXP          | xp ✓ (XPSOURCE_BATTLEGROUND)
//   LootHandler.cpp:188/204/384/400 金币       | PlayerScript::OnPlayerBeforeLootMoney | Loot*(自行还原份额) ✓
//   Player.cpp:8007  RecruitHonorReward       | **无可用钩子** -> [已知差异 B]
//
//   `OnPlayerGiveXP(player, uint32& amount, Unit* victim, uint8 xpSource)` 的 `xpSource` 是本实现
//   用来**收窄触发面**的关键: 旧核心只在"击杀经验"与"战场荣誉折算经验"两处调 RecruitXPReward,
//   若不按 xpSource 过滤, 任务/探索经验也会被共享(超出旧行为)。过滤后与旧行为一致。
//
// --------------------------------------------------------------------------------------------------
// ★ 刻意偏离旧核心的地方(共 4 处, 全部是修复; 逐条三段式留痕见 features.txt)
// --------------------------------------------------------------------------------------------------
//   (a) `AddSubMenuOrDoAction` 的 `SENDER_RECRUIT_CHAR_DISMISS` / `action == 0` 分支:
//       旧核心写 `DismissRecruit(GetRecruiterData(player)->guidLow, player->GetGUID())`,
//       对 `GetRecruiterData(player)` 的返回值**没有判空** ⇒ 当"招募我的那个角色已被删除"
//       (或角色缓存里查不到)时 `->guidLow` 是**空指针解引用**(崩服)。已补判空。
//   (b) `RecruitAcceptOrCancel` 开头 `ObjectAccessor::FindPlayerInOrOutOfWorld(MAKE_NEW_GUID(
//       player->recruiterGUIDLow, ...))` 排在 `if (player && recruiter)` **之前** ⇒
//       player 为空时先解引用。虽然当前唯一调用点(MiscHandler)传的必非空, 仍调整为先判空。
//   (c) `RecruitAcceptOrCancel` 里的 `RecruitInfo.push_back(RecruitTemp)`:
//       旧核心的 `RecruitTemp` 是 POD, 且只赋了 `recruiterGUIDLow` / `friendGUIDLow` 两个字段
//       ⇒ 其余四个字段是 **indeterminate value(未初始化读, UB)**。
//       危害不止"读到脏值": `friendPlayedTime` 会被"登录补发奖励"当基线
//       (`GetTotalPlayedTime() - playedTime` 在 uint32 下回绕成巨大值) ⇒ **登录当场连发三封
//       奖励邮件**; `timeRewarded1..3` 为随机真值还会让"是否已发过"的判断乱掉。
//       本实现显式置 0 / false。
//   (d) ★ 确认框**可重放** ⇒ 重复发放招募奖励:
//       旧核心的假面板由 `MiscHandler.cpp:112` 的 menuId 早派发驱动, 它排在核心的
//       `GetItem(gossipListId)` / `GetSenderGUID()` 校验**之前**, 且 `RecruitAcceptOrCancel`
//       既不清菜单、也不消费 `player->recruiterGUIDLow` ⇒ 同一个 `CMSG_GOSSIP_SELECT_OPTION`
//       (menuId=8000)可以**反复发送**, 每次都重跑一整套确认流程:
//       `sReq->Des` 再扣一次需求、双方奖励再发一次、`RecruitInfo` 再插一行、
//       `character_recruit` 再写一行、全服公告再刷一次。
//       本实现把"待确认的招募者"做成**一次性令牌**(消费即 erase), 重放时找不到令牌 ⇒ 什么都不做。
//       (判据: 确认框的意图就是"确认一次"; 且危害外溢到对方与数据库。)
//
// --------------------------------------------------------------------------------------------------
// ★ 等价简化 / 等价升级(留痕但不计入"已修复缺陷"数, 避免虚高)
// --------------------------------------------------------------------------------------------------
//   (e) 旧 `Player.cpp:8019` 的 `GiveXP(uint32(honor * (3 + getLevel() * 0.30f)), nullptr)`
//       在新核心里多乘了 `sWorld->getRate(RATE_XP_BATTLEGROUND_BONUS)`(上游后来补的)。
//       本实现**跟随新核心**: 共享出去的 xp 直接用钩子给的值, 不再自己算 ⇒ 招募者拿到的
//       战场经验与"本人拿到的"一致(旧核心反而与本人不一致)。
//   (f) `AddSubMenuOrDoAction` 里旧核心连调 4 次 `GetRecruiterData(player)`(每次都是一遍
//       全表遍历), 结果相同 ⇒ 只取一次。
//   (g) 旧 `player->SetLevel(GetInsLevel(), true)` -> 新核心无 `SetLevel` ⇒
//       `player->GiveLevel(uint8(GetInsLevel()))`。`GiveLevel` 是"升到该等级"的正式路径
//       (含天赋点、等级邮件等副作用), 与本功能"被招募者立即提升等级"的奖励语义一致。
//   (h) 旧 `strcmp(ip1.c_str(), ip2.c_str()) == 0` -> `ip1 == ip2`(std::string 逐字比较)。
//   (i) 旧 `DismissRecruit(..., player->GetGUID())` 把 ObjectGuid 隐式截断成 uint32 传参
//       (恰好等于 guidLow) ⇒ 显式写 `player->GetGUID().GetCounter()`。
//
// --------------------------------------------------------------------------------------------------
// ★ 保留旧行为(看起来奇怪, 但**不要**顺手改)
// --------------------------------------------------------------------------------------------------
//   - `UpdateRecruitDB` 的 INSERT **不做幂等**: 旧核心只在新招募时调一次, 且上游有
//     `IsRecruited` 兜底; 改成 INSERT IGNORE 会改变线上已有重复行的可见行为, 收益为零。
//   - `case SENDER_RECRUIT_CHAR_INFO` 只 `ADD_GOSSIP_ITEM` 而**不重发菜单** ⇒ 客户端看不到
//     这条"名字/等级/公会"信息(旧核心的既有表现), 照抄。
//   - 第三封奖励邮件正文以 `"n\n这是..."` 开头(旧核心把 `\n` 打成了 `n`), 照抄。
//   - `oss << "等级 :" << ... << "\n";;` 的双分号(无副作用), 照抄。
//
// --------------------------------------------------------------------------------------------------
// ★ 已知差异(无法在零核心改动下复刻, 逐条记在 features.txt)
// --------------------------------------------------------------------------------------------------
//   [A] ★ **原"组队金币基数"差异已复刻**(2026-09-18 修订, 实现见 .cpp 的 `RecruitLootMoney`):
//       旧核心传的是"每人份额"(`loot->gold / playersNear.size()`), 而当时选用的
//       `LootScript::OnLootMoney(player, gold)` 给的是**掉落总额** ⇒ 曾登记为差异。
//       现改用 `PlayerScript::OnPlayerBeforeLootMoney(Player*, Loot*)`(`LootHandler.cpp:199`,
//       **只触发一次**、早于 `NotifyMoneyRemoved()` 与 `loot->gold = 0`), 由模块把总额还原成份额。
//   [A'] 上述复刻的唯一残差: 核心在 `PLAYER_FLAGS_NO_PLAY_TIME` 时于 `LootHandler.cpp:197`
//       提前 return, **连钩子都不触发** ⇒ "无游戏时间"的账号拾取时, 旧核心仍会共享、本实现不会。
//       影响面仅限受限账号(且该分支下拾取者本人也拿不到钱), 判定为可接受。
//   [B] `RecruitHonorReward`(荣誉共享)**无可用钩子**:
//       新核心 `Player::RewardHonor` 体内只有 `OnPlayerVictimRewardBefore/After`, 而
//       `OnPlayerVictimRewardAfter` 拿到的 `honor_f` 是**除以 groupsize / 乘光环 / 乘 RATE_HONOR
//       之前**的原始值, 且只在"击杀玩家"分支触发 ⇒ 既算不准, 也覆盖不到战场荣誉跳数。
//       评估过的替代(被否): 用 `OnPlayerVictimRewardAfter` 自己复算 —— 会与核心公式重复维护。
//       ⇒ 保留 `RecruitHonorReward` 的**实现与 public 接口**(将来若有钩子/命令批次可直接调),
//          但本序位**没有任何调用点**; `__招募_掉落共享` 里 `物品ID = 1` 那一行因此不生效。
//   [C] `RecruitXPReward` 透传给招募者的 `groupRate`:
//       旧核心把击杀者的 `_groupRate` 原样传给 `recruiter->GiveXP(xp, _victim, _groupRate)`;
//       新钩子不提供该值 ⇒ 本实现用默认 `1.0f`。该参数在 `Player::GiveXP` 里**只**用于
//       `SendLogXPGain(..., group_rate)`(客户端经验日志的显示值), **不影响经验数量**
//       ⇒ 影响仅为招募者经验日志那一行的显示。
//   [D] `RecruitXPReward` 的宠物经验分支: 旧核心用 `_group`(KillRewarder 的成员)判断
//       `pet->GivePetXP(_group ? xp/2 : xp)`; 新钩子不提供 ⇒ 调用侧改传 `player->GetGroup()`,
//       语义等价(被奖励的玩家与击杀者同组)。
//
// --------------------------------------------------------------------------------------------------
// ★ 死代码(原样保留, 不启用也不删)
// --------------------------------------------------------------------------------------------------
//   - 旧 `Recruit.h` 里没有任何被注释掉的声明; 但旧 `FunctionCollection.cpp:158/793/805/828/841/
//     863/876` 有 **7 处被整段注释掉的** `sRecruit->AddMainMenu / AddSubMenuOrDoAction /
//     RecruitFriend` 调用 —— 那是更早一版的 gossip 挂载方式(按实体具名脚本), 已被
//     `MainFunc.cpp` 的版本取代。不迁移, 仅在此登记。
//   - 旧 `Load()` 的英文分支 `_recruit` / `_recruit_lootshare` —— 线上跑中文分支, 不迁移。
//   - `UpdateHasRewad` 的拼写(应为 Reward)—— **逐字保留旧名**, 便于与旧核心逐行对照。
//
// --------------------------------------------------------------------------------------------------
// ★ 线程安全: 用 std::recursive_mutex(不是 std::mutex)
// --------------------------------------------------------------------------------------------------
//   这些状态会被**不同线程**触碰, 必须加锁:
//     - PlayerScript::OnPlayerLogin / OnPlayerLogout、OnPlayerGossipSelect、MainFunc handler
//       -> 世界会话线程;
//     - PlayerScript::OnPlayerGiveXP(击杀经验, 由 KillRewarder 驱动) -> **地图更新线程**
//       (MapUpdater 多线程并行);
//     - PlayerScript::OnPlayerLootItem / OnPlayerBeforeLootMoney -> 会话线程(拾取 handler),
//       但拾取也可能由地图线程驱动 ⇒ 一并按"可能并发"处理。
//
//   选 recursive 而不是普通锁的判据是"**有多少条『加锁方法 -> 另一个加锁方法』的边**"
//   (判据是"数边", 不是"有没有环"):
//     RecruitAcceptOrCancel -> GetRecruiterData, UpdateRecruitDB
//     AddSubMenuOrDoAction  -> GetRecruiterData, GetFriendsDataList, DismissRecruit,
//                              RecruitTelePort, GetDissReqId1/2
//     RecruitFriend         -> IsRecruited, GetFriendAmount, IsRecruitYourRecruiter,
//                              CrossFaction, GetPlayersLimit, GetRecReqId, PopMsg
//     RecruitItemReward     -> GetItemCount, GetRecruiterData
//     RecruitMoneyReward    -> GetItemCount, GetRecruiterData
//     RecruitXPReward       -> GetItemCount, GetRecruiterData
//     RecruitHonorReward    -> GetItemCount, GetRecruiterData
//     OnLogin               -> GetRecruiterData, UpdateHasRewad
//   共 20+ 条边 ⇒ 普通 `std::mutex` **必然**同线程死锁
//   (例: AddSubMenuOrDoAction 持锁 -> GetRecruiterData 再取锁)。
//   故用 `std::recursive_mutex` + `mutable`(const 查询方法也要能加锁)。
//
//   仍遵守两条纪律:
//     1) 锁粒度收紧 —— 能在一个临界区里做完的不要拆开;
//     2) 耗时的外部调用(发封包 / 落库 / AddItem / MailRew)**尽量放到锁外**,
//        见 .cpp 里"先在锁内取数据、再在锁外做动作"的分段写法。
// ==================================================================================================

// ---- 旧 Recruit.h 的 7 个 gossip sender(逐字保留) ----
#define SENDER_RECRUIT_NEW               6000
#define SENDER_RECRUIT_CHAR_INFO_LIST    6001
#define SENDER_RECRUIT_CHAR_DISS_LIST    6002
#define SENDER_RECRUIT_CHAR_TELE_LIST    6006
#define SENDER_RECRUIT_CHAR_DISMISS      6003
#define SENDER_RECRUIT_TELE              6004
#define SENDER_RECRUIT_CHAR_INFO         6005

// 旧 Recruit.cpp 的 `#define RECRUIT_MENU_ID 8000`(假面板的 menuId)。
// 新架构下它变成"真实 gossip 菜单的 menuId", 由 PopMsg 显式 SetMenuId 写入。
#define RECRUIT_MENU_ID 8000

// 招募信息结构体(旧 Recruit.h 逐字保留)。
struct RecruitTemplate
{
    uint32 recruiterGUIDLow;
    uint32 friendGUIDLow;
    uint32 friendPlayedTime;
    bool   timeRewarded1;
    bool   timeRewarded2;
    bool   timeRewarded3;
};

// 招募 / 解除招募的配置(旧 Recruit.h 逐字保留)。
struct RecruitOrDissTemplate
{
    uint32 recruitReqId;
    uint32 rewId1;
    uint32 rewId2;
    uint32 disReqId1;
    uint32 disReqId2;
    uint32 playersLimit;
    uint32 crossFaction;
    uint32 insLevel;
    uint32 timeForRew1;
    uint32 timeForRewId1;
    uint32 timeForRew2;
    uint32 timeForRewId2;
    uint32 timeForRew3;
    uint32 timeForRewId3;
};

// 招募掉落共享配置(旧 Recruit.h 逐字保留, 含 `Rucruit` 这个旧核心的拼写)。
// `shareChance` / `rewChanceOnShare` 是**百分数**(旧核心 `frand(0, 100) <= x`)。
struct RucruitLootShareTemplate
{
    uint32 shareCountLimit;
    uint32 rewCountLimit;
    float  shareChance;
    float  rewChanceOnShare;
};

class Recruit
{
public:
    static Recruit* instance()
    {
        static Recruit instance;
        return &instance;
    }

    // ---- 旧 Recruit.h 的同名接口(逐字保留; 仅返回类型随核心替换而变) ----

    // 弹出确认框。旧核心手搓 SMSG_GOSSIP_MESSAGE(载具 GUID = 玩家自己, menuId = 8000);
    // 新核心没有 menuId 早派发点 ⇒ 重构为**真实 gossip 菜单**(见文件头"假面板"一节)。
    void PopMsg(Player* player, uint32 menuId, std::string text);

    bool IsRecruited(Player* player);                                        // 是否被招募过
    bool IsRecruitYourRecruiter(uint32 recruiterGUIDLow, uint32 friendGUIDLow); // 是否在招募你的招募者
    uint32 GetFriendAmount(Player* recruiter);                               // 获取招募的玩家数量

    // 获取招募者信息。旧核心返回 `GlobalPlayerData const*`(xinef 的全局玩家缓存);
    // 新核心的官方等价物是 `CharacterCache`, 故返回 `CharacterCacheEntry const*`。
    // ⚠️ 返回的是缓存内部指针, **只在当前调用内使用**, 不要跨 tick 保存。
    CharacterCacheEntry const* GetRecruiterData(Player* player);

    // 获取被招募的玩家列表(同上, 元素是缓存内部指针)。
    void GetFriendsDataList(std::vector<CharacterCacheEntry const*>& friendsDataList, Player* player);

    bool RecruitAcceptOrCancel(Player* player, uint32 menuId);               // 确认招募
    bool UpdateRecruitDB(uint32 recruiterGUIDLow, uint32 friendGUIDLow);     // 更新数据库
    void Load();                                                             // 加载数据库
    void DismissRecruit(uint32 recruiterGUIDLow, uint32 friendGUIDLow);      // 解除招募关系

    void RecruitItemReward(Player* player, Item* newItem, uint32 count);     // 共享掉落物品
    void RecruitMoneyReward(Player* player, uint32 count);                   // 共享金币(把 count 发给招募者)
    // ★ 金币共享的**钩子入口**。核心 `PlayerScript::OnPlayerBeforeLootMoney` 给的是本次
    // **掉落总额** + `Loot*`; 本函数把总额还原成"拾取者本人实际到手的那一份"再交给
    // `RecruitMoneyReward` —— 还原判据逐字对齐 `HandleLootMoneyOpcode`, 见 .cpp 的实现注释。
    // (旧核心是在拾取处理器内部拿到 `goldPerPlayer` 的, 所以这里必须自己算。)
    void RecruitLootMoney(Player* player, Loot* loot);
    void RecruitXPReward(Player* player, uint32 xp, Unit* victim = nullptr,
                         float groupRate = 1.0f, Group* group = nullptr);    // 共享经验
    // 共享荣誉。⚠️ [已知差异 B] 新核心没有任何钩子能拿到"本次获得的荣誉值"
    // ⇒ 本序位**没有调用点**, 保留实现与接口备将来接线(详见文件头)。
    void RecruitHonorReward(Player* player, uint32 honor);
    void GetItemCount(uint32 entry, uint32 count, uint32& recruiterItemCount, uint32& followerItemCount);

    void RecruitTelePort(Player* player, uint32 targetGUIDLow);              // 传送

    void AddMainMenu(Player* player, Object* obj);
    bool AddSubMenuOrDoAction(Player* player, Object* obj, uint32 sender, uint32 action);
    bool RecruitFriend(Player* player, uint32 sender, char const* name);

    uint32 GetRecReqId();
    uint32 GetRewId1();
    uint32 GetRewId2();
    uint32 GetDissReqId1();
    uint32 GetDissReqId2();
    uint32 GetPlayersLimit();
    bool   CrossFaction();
    uint32 GetInsLevel();
    uint32 GetTimeForRew1();
    uint32 GetTimeForRewId1();
    uint32 GetTimeForRew2();
    uint32 GetTimeForRewId2();
    uint32 GetTimeForRew3();
    uint32 GetTimeForRewId3();

    // ⚠️ 拼写沿用旧核心(应为 Reward), 逐字保留便于与旧核心逐行对照。
    void UpdateHasRewad(Player* player, uint32 flag);

    // ---- 新架构新增: 状态生命周期 ----
    // 旧核心把"待确认的招募者"放在 Player 字段 `recruiterGUIDLow` 上(登录时由角色库读回),
    // 新核心无该字段 ⇒ 由模块自管 `_pendingRecruiter`, 并在登出时 erase。
    // OnLogin 还承接旧 `RecruitPlayerScript::OnLogin` 的"按累计游戏时长补发招募奖励邮件"。
    void OnLogin(Player* player);
    void OnLogout(Player* player);

    // ---- 新架构新增: 注册到 framework ----
    // 旧 MainFunc.cpp:517 / :626,642 / :665,683 / :705,722 共 7 个调用点 -> 注册表形式。
    void RegisterToMainFunc();

private:
    Recruit() = default;
    ~Recruit() = default;
    Recruit(Recruit const&) = delete;
    Recruit& operator=(Recruit const&) = delete;

    // 旧 `extern std::vector<RecruitTemplate> RecruitInfo`(收进类内, 避免全局命名空间污染)。
    std::vector<RecruitTemplate> _info;

    // 旧 `extern std::vector<RecruitOrDissTemplate> RecruitOrDissVec`。
    std::vector<RecruitOrDissTemplate> _orDissVec;

    // 旧 `extern std::unordered_map<uint32, RucruitLootShareTemplate> RecruitLootMap`。
    // 键是"伪物品 ID": 0 = 金币, 1 = 荣誉, 2 = 经验, 其余 = 真实物品 entry。
    std::unordered_map<uint32, RucruitLootShareTemplate> _lootMap;

    // 旧 `Player::recruiterGUIDLow` —— 被招募者 GUID -> "正在招募他"的招募者 guidLow。
    // 由 RecruitFriend 写入、RecruitAcceptOrCancel 消费、登出 erase。
    std::unordered_map<ObjectGuid, uint32> _pendingRecruiter;

    mutable std::recursive_mutex _mutex;

    // 无锁助手: 取"谁在招募我"的 guidLow。调用者必须已持有 _mutex。
    // 返回 0 表示没有待确认的招募(与旧核心 `recruiterGUIDLow == 0` 同义)。
    uint32 GetPendingRecruiterLow(ObjectGuid guid) const
    {
        auto const itr = _pendingRecruiter.find(guid);
        return itr != _pendingRecruiter.end() ? itr->second : 0;
    }

    // 无锁助手: 取招募关系记录(被招募者 guidLow)。调用者必须已持有 _mutex。
    // 返回 false 表示该玩家没被招募过。旧核心的对应写法是遍历 `RecruitInfo` 并 `break`。
    bool GetRecruitRow(uint32 friendGUIDLow, RecruitTemplate& out) const
    {
        for (RecruitTemplate const& row : _info)
        {
            if (row.friendGUIDLow == friendGUIDLow)
            {
                out = row;
                return true;
            }
        }

        return false;
    }
};

#define sRecruit Recruit::instance()

#endif // MODZH_CHARS_RECRUIT_H__
