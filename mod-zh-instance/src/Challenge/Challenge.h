// ==================================================================================================
// mod-zh-instance / B5 · 序位 46 Challenge(挑战模式)—— 头文件
//
// 旧核心位置: xiaohuaiazcore/src/server/scripts/Custom/Challenge/
//                 challenge.h(42) + challenge.cpp(388)   —— 挑战模式(选副本难度并传送)
//                 stage.h(25)     + stage.cpp(198)       —— 闯关模式(逐关召唤/通关)
//             + DataLoader.cpp:222 `sChallengeMod->Load()` / :226 `sStage->Load()`
//             ！旧核心把这个目录里的两个小功能合起来算一个序位(共 653 行), 本模块同样一起交付,
//               `Stage` 的部分在 Stage.h / Stage.cpp。
//
// --------------------------------------------------------------------------------------------------
// 玩法(挑战模式)
//
//   `_副本_挑战模式`(地图ID / 挑战等级 / 需求模板ID / 菜单文本)给同一张副本地图配**多个难度档**。
//   玩家踩到通往该副本的区域触发器(areatrigger)时:
//     * 不在队伍 / 自己是队长  ⇒ 弹一个 gossip 菜单(menuId = 7891), 每档一个条目:
//         未绑定 → 点它扣需求(`需求模板ID`)并把该档绑到自己身上, 然后传送进本;
//         已绑定 → 条目标题带" - 已绑定该难度", 点它只是重新选一次;
//         另有"重置该难度"条目(action = 10000) → 解绑并重置副本(需二次确认)。
//     * 在队伍里且自己不是队长 ⇒ 看队长在哪:
//         队长已在目标图里 ⇒ 直接跟着队长的挑战等级进本(不弹菜单);
//         队长还没进去     ⇒ 只提示"等待队长选择难度"。
//   绑定信息同时把 `player->ChallengeLv` 置为该档, 供 `InstanceMap::AddPlayerToMap` 取走。
//
// --------------------------------------------------------------------------------------------------
// 旧核心侵入面(逐条 -> 新落点; 详见 ChallengeHooks.cpp 文件头与 features.txt 序位 46)
//
//   旧调用点                                                    | 新落点
//   ------------------------------------------------------------|----------------------------------
//   DataLoader.cpp:222  sChallengeMod->Load()                   | WorldScript::
//   DataLoader.cpp:226  sStage->Load()                          |   OnLoadCustomDatabaseTable
//   Map.cpp:2721-2724   if (challengeLv == 0) challengeLv =     | AllMapScript::OnPlayerEnterAll
//                         player->ChallengeLv;                  |   (★ 必须早于所有
//                       player->ChallengeLv = 0;                |      PlayerScript::OnPlayerMapChanged)
//   MiscHandler.cpp:1028 sChallengeMod->AddGossipOrTele(...)    | sCF->RegisterAreaTriggerHandler
//   MiscHandler.cpp 回执  ChallengePlayerScript::               | PlayerScript::OnPlayerGossipSelect
//     OnGossipSelect(menu_id == 7891)                           |
//   ChatHandler.cpp:464 `GetPlayer()->ChallengeLv > 0` 队伍前缀 | PlayerScript::OnPlayerCanUseChat
//                                                                |   (..., Group*)
//   Player.h:1319       uint32 ChallengeLv(自定义字段)           | 本模块自管 `_pendingLv`
//   Map.h:288           uint32 challengeLv(自定义字段)           | 本模块自管 `_mapLv`
//   Creature.h:459-460  uint32 stage / bool summonsClear         | Stage.cpp 自管 `_creatureState`
//   CustomCommand.cpp:292 `player->ChallengeLv = atoi(...)`      | ✗ 见 [已知差异 5]
//
// --------------------------------------------------------------------------------------------------
// ★ 本序位最关键的一处: `AllMapScript::OnPlayerEnterAll` 而不是 `OnPlayerMapChanged`
//
//   旧核心在 `InstanceMap::AddPlayerToMap` **开头**做:
//       if (challengeLv == 0) challengeLv = player->ChallengeLv;
//       player->ChallengeLv = 0;
//   新核心 `InstanceMap::AddPlayerToMap` 没有可插手的位置, 唯一的入口是它末尾那句
//   `Map::AddPlayerToMap(player)`, 而后者又只以
//       sScriptMgr->OnPlayerEnterMap(this, player);
//   收尾 —— 里面先 `AllMapScript::OnPlayerEnterAll`, **再** `PlayerScript::OnPlayerMapChanged`
//   (AllMapScript.cpp:184-193)。
//
//   为什么不能挂在 `OnPlayerMapChanged` 里: 本模块**不是**这份挑战等级的唯一读取方 ——
//   combat 序位 26 CreatureMod、instance 序位 43 MapMod、序位 44 Deadline 都在
//   `OnPlayerMapChanged` 里读它(Deadline 的 `SetActive` 甚至在那个钩子的末尾!)。挂在同一个
//   钩子上就要靠 `ScriptLoader.cpp` 的注册顺序去赌"谁先跑", 一旦顺序反了, 挑战副本里的
//   限时/地图属性/生物属性会按"非挑战"的配置生效 —— **无报错、静默错配**。
//   挂在 `OnPlayerEnterAll` 则由核心保证"一定早于所有 OnPlayerMapChanged"
//   (见 DeadlineHooks.cpp 同款推导), 顺序风险归零。
//   代价: 位置上比旧核心晚了一点点(旧核心在"加进地图之前", 这里是"加进地图之后立刻"),
//   这中间核心只做 SendInitTransports/SendInitSelf/UpdateObjectVisibility/尸体转骨头,
//   都不读挑战等级 ⇒ 语义等价, 记入 [已知差异 1]。
//
// --------------------------------------------------------------------------------------------------
// ★ 已知差异(无法在"核心零改动"下等价实现 / 或旧核心本就如此)
//
//   [1] 上面那条时序微移(进入"之后"而非"之前"赋值)。**唯一可观测的差异**是"队伍聊天前缀"
//       的窗口: 旧核心里 `player->ChallengeLv` 进本就被清零, 所以 `ChatHandler.cpp:464` 那个
//       前缀本来也只在"点了菜单 → 传送落地"这段窗口里生效(实测约几百毫秒), 现在窗口更短。
//       逐字保留功能本身(见 PrependChatPrefix), 不放大。
//   [2] `Map::challengeLv` 的"只在为 0 时才赋值"这一条:
//         旧 `if (challengeLv == 0) challengeLv = player->ChallengeLv;`
//       ⇒ 一张副本实例一旦被赋过挑战等级, **后来的玩家不会覆盖它**(哪怕他们选的是另一档)。
//       本模块逐字保留(判定放在 `_mapLv` 上, 语义相同)。
//   [3] `ChallengeMod::IsChallengeMap` 里那句
//         旧 `if (player->GetMap()->IsDungeon() && player->GetMapId() != 230) return false;`
//       即"人在副本里(且不是 230 号图)就不可能是在选挑战难度"。看着别扭但**是活代码**,
//       逐字保留(230 是旧核心自己留的例外, 照抄)。
//   [4] 旧核心 `Map::CanEnter` / `InstanceMap::CanEnter` 里**没有**任何挑战相关的分支
//       ⇒ 本序位没有"内核函数本体加 if"那一类不可表达项(与序位 45 的 `是否唯一` 不同)。
//   [5] GM 命令 `.go <x> <y> <z> [mapid] [diff] [challengelv]` 的**第 6 个参数(挑战等级)
//       在 B1 迁移 mod-zh-framework 时被丢掉了**(mod-zh-framework/src/Command/Command.cpp
//       的 HandleGoCommand 只读到第 5 个参数)。本序位**不**回改别的模块(那属于 B1 的交付物),
//       如实记录: 该形参现在无法通过 `.go` 设置。要恢复就在 Command.cpp 里多读一个 token 并
//       `sCF->` 侧调用本模块的 setter —— 但 base 目前没有"设置挑战等级"的接缝, 而这条只是
//       GM 调试通道, 故本轮不动(见 features.txt 序位 46 的 [跨模块待办])。
//   [6] gossip 的"确认弹窗"(`ADD_GOSSIP_ITEM_EXTENDED`)在新核心是**真弹窗**
//       (`AddGossipItemFor(player, icon, text, sender, action, popupText, popupMoney, coded)`),
//       与旧的假面板不同 ⇒ 这里**不折叠**(迁移铁律 4 只针对旧 `CommonFunc::SendAcceptOrCancel`
//       那种"假 gossip 面板 + menuId 核心分派", 真弹窗本来就等价)。回执仍然只走
//       `OnPlayerGossipSelect`(`OnPlayerGossipSelectCode` 不收 —— 旧核心的 coded=false 只影响
//       客户端是否要求输入文本, 回执路径相同)。
//   [7] 旧 `ChallengePlayerScript::OnGossipSelect` 只按 `menu_id == 7891` 分发, **不看 sender**
//       ⇒ 任何只要把 menuId 设成 7891 的面板都能触发选难度。这是旧核心的行为, 逐字保留
//       (不"顺手"加 sender 校验 —— 线上可能有别的作者依赖它)。
//
// --------------------------------------------------------------------------------------------------
// ★ 线程安全
//
//   1) 配置表 `_challengeVec`: `Load()` 在世界初始化(单线程)时写入, 之后只读; 读写都用
//      `_dataMutex` 保护(house style 同序位 42/43/44)。
//   2) 逐角色/逐地图状态 `_playerChallenge` / `_pendingLv` / `_mapLv`: 只有世界会话线程会写
//      (`OnPlayerGossipSelect` / `OnPlayerEnterAll`), 但**读**发生在并行的地图线程上
//      (`GetMapChallengeLevel` 被 AllMapScript::OnMapUpdate 那条路读到 —— 见 Deadline 的多线程
//      红线) ⇒ 必须用 `_stateMutex` 保护。
//   3) ⚠️ 锁的嵌套方向: `GetMapChallengeLevel` **只取 `_stateMutex`**, 不回调、不反查任何模块。
//      别的模块(combat/MapMod/Deadline)在自己的 `_dataMutex` 里调它是安全的 —— 那是一条
//      单向的"别人的配置锁 → 本模块的状态锁", 本模块从不反向获取别人的锁。
//      本模块内部固定顺序: 先 `_stateMutex` 后 `_dataMutex`(与 MapMod 一致, 绝不反向)。
//   4) `_stateMutex` 的临界区只做哈希查找 / POD 拷贝; 所有会发包、回调、遍历队伍的操作
//      (TeleportTo / ResetInstance / sReq->Check+Des / 发 gossip)**一律在锁外**。
//   5) 玩家登出时清 `_pendingLv`; Map 销毁时清 `_mapLv`(不留悬空键)。
//      `_playerChallenge`(旧 `PlayerChallengeVec`)按旧核心的行为**不清理** —— 它只按
//      (guidLow, mapId) 记一行, 登出后仍留着(旧核心原样; 见 .cpp 的说明)。
// ==================================================================================================

#ifndef MODZH_INSTANCE_CHALLENGE_H__
#define MODZH_INSTANCE_CHALLENGE_H__

#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "Define.h"
#include "ObjectGuid.h"

class Map;
class Player;

// 旧 challenge.h:1 `#define BIND_INSTANCE_DIFF 0`
// —— 选挑战难度时把 地下城/团队 难度一起钉成 0(挑战模式不靠 Difficulty 表达, 靠 challengeLv)。
constexpr uint8 CHALLENGE_BIND_INSTANCE_DIFF = 0;

// 旧 challenge.cpp:327 / :288 `SetMenuId(7891)` 与 `ClearMenus()`。
// 这是**面板标识**, 逐字保留(改值等于改客户端看到的面板)。
constexpr uint32 CHALLENGE_MENU_ID = 7891;

// 旧 challenge.cpp:316 `..., triggerId, 10000, "重置" + text + ...`
// —— "重置该难度"条目的 action。挑战等级本身是 1..N 的小整数, 10000 不会撞车。
constexpr uint32 CHALLENGE_RESET_ACTION = 10000;

// --------------------------------------------------------------------------------------------------
// `_副本_挑战模式` 的一行(4 列)
// --------------------------------------------------------------------------------------------------
// ⚠️ 字段名与**旧核心源码**逐字一致(旧 challenge.h:3-9 的 `ChallengeTemplate`)。
struct ChallengeTemplate
{
    uint32 mapId{0};        // 地图ID
    uint32 level{0};        // 挑战等级   (旧成员名 `Level`)
    int32  reqId{0};        // 需求模板ID (旧成员名 `ReqId`; **有符号**, 旧核心对它取 abs)
    std::string gossipText; // 菜单文本
};

class Challenge
{
public:
    static Challenge* instance()
    {
        static Challenge instance;
        return &instance;
    }

    // ---- 配置装载(旧 DataLoader.cpp:222 sChallengeMod->Load())----
    void Load();

    // ---- 注册跨模块接缝(旧核心的"直调"在新架构下由注册表表达)----
    //   ① MapChallengeLevelProvider —— 旧 `Map::challengeLv` 的**取值口**
    //      (combat 序位 26 / instance 序位 43 / 序位 44 消费)
    //   ② AreaTriggerHandler —— 旧 `MiscHandler.cpp:1028 sChallengeMod->AddGossipOrTele(...)`
    //      (序位 43 的 ZoneAreaTrigger 脚本先问它, 没人抢才做地图进入需求兜底)
    //   ③ PlayerChallengeLevelSetter —— 旧 `player->ChallengeLv` 的**写入口**
    //      (2026-09-19 补; 调用方 = mod-zh-framework 的 GM 命令 `_go` 第 6 个参数,
    //       旧 `CustomCommand.cpp:292`)
    void RegisterProviders();

    // ---- 配置查询(旧 GetGossipText / GetReqId / IsChallengeMap)----
    std::string GetGossipText(uint32 mapId, uint32 lv) const;
    int32       GetReqId(uint32 mapId, uint32 lv) const;
    bool        IsChallengeMap(Player* player, uint32 mapId) const;

    // ---- 难度绑定(旧 ReplaceChallenge / HasChallenge / ResetChallenge)----
    void ReplaceChallenge(Player* player, uint32 mapId, uint32 lv);
    bool HasChallenge(Player* player, uint32 mapId, uint32 lv) const;
    void ResetChallenge(uint32 guidLow, uint32 mapId);

    // ---- 玩法(旧 ChangeLevel / AddGossipOrTele / ChallengePlayerScript::OnGossipSelect)----
    //   `ChangeLevel`: 玩家在菜单里点了某个难度档(或由队伍跟随路径直接调)。
    void ChangeLevel(Player* leader, uint32 triggerId, uint32 lv);
    //   `AddGossipOrTele`: 区域触发器的入口 —— 弹菜单 或 跟着队长直接进本。
    //   返回值: true = 已接管(旧核心此时不再走 `sMapMod->PopOrTele`), false = 不关本模块的事。
    bool AddGossipOrTele(Player* player, uint32 triggerId);
    //   旧 `ChallengePlayerScript::OnGossipSelect(player, menu_id, triggerId, action)`
    void OnGossipSelect(Player* player, uint32 menuId, uint32 sender, uint32 action);

    //   旧 `ChatHandler.cpp:464-465` —— 队伍聊天时若 `player->ChallengeLv > 0`, 把"当前档的菜单文本"
    //   前缀到消息前面。⚠️ 旧核心只在 **CHAT_MSG_PARTY / CHAT_MSG_PARTY_LEADER** 分支里做,
    //   而新核心的 `OnPlayerCanUseChat(..., Group*)` 重载同时服务 PARTY / RAID / RAID_LEADER /
    //   RAID_WARNING ⇒ 调用方必须按 `type` 过滤(见 ChallengeHooks.cpp ★ 5)。
    void PrependChatPrefix(Player* player, std::string& msg) const;

    // ---- 挑战等级的"当前值"存取(旧 `Player::ChallengeLv` / `Map::challengeLv`)----
    //   旧 `player->ChallengeLv = lv;`
    void   SetPendingChallengeLevel(Player* player, uint32 lv);
    //   旧 `GetPlayer()->ChallengeLv`(队伍聊天前缀读它)
    uint32 GetPendingChallengeLevel(Player* player) const;
    //   旧 `InstanceMap::AddPlayerToMap` 开头那两句(见文件头 ★ 的时序说明)
    void   OnPlayerEnterMap(Map* map, Player* player);
    //   旧 `map->challengeLv`(经 base 的 `sCF->GetMapChallengeLevel` 对外; 内部一把叶子锁)
    uint32 GetMapChallengeLevel(Map* map) const;

    // ---- 新架构新增: 丢弃悬空键(旧核心这两份状态挂在 Player/Map 对象上, 随对象消失)----
    void OnPlayerLogout(Player* player);
    void OnDestroyMap(Map* map);

private:
    Challenge() = default;

    // **调用方需持 `_dataMutex`**, 内部不加锁(便于一次锁内完成"取一行")
    ChallengeTemplate const* FindTemplate(uint32 mapId, uint32 lv) const;

    std::vector<ChallengeTemplate> _challengeVec;    // `_副本_挑战模式`
    mutable std::mutex            _dataMutex;

    // 旧 `PlayerChallengeVec`(旧 challenge.cpp:12): 逐角色"已绑定哪些 (地图, 难度)"。
    //   guidLow -> (mapId -> challengeLv)
    // 旧核心是 `std::vector<PlayerChallengeTemplate>` 线性扫描, 这里换成两级哈希 ——
    // `ReplaceChallenge` 的"存在则改、不存在则插"语义与 `ResetChallenge` 的"删掉全部命中"语义
    // 都比线性版更直白, 且 (guid, map) 本来就是唯一键(旧代码 `exsist` 标志就是在模拟这一点)。
    std::unordered_map<uint32, std::unordered_map<uint32, uint32>> _playerChallenge;

    // 旧 `Player::ChallengeLv`(自定义字段): 玩家身上那个"待消费的挑战等级"。
    // 在 **选难度** 时写入、在 **进入副本** 时被取走并清零(旧 `InstanceMap::AddPlayerToMap`)。
    std::unordered_map<ObjectGuid, uint32> _pendingLv;

    // 旧 `Map::challengeLv`(自定义字段): 每个副本实例的挑战等级。
    std::unordered_map<Map*, uint32> _mapLv;

    mutable std::mutex _stateMutex;
};

#define sChallenge Challenge::instance()

#endif // MODZH_INSTANCE_CHALLENGE_H__
