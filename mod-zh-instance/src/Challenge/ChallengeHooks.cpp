#include "Challenge.h"

#include <string>

#include "Group.h"
#include "Map.h"
#include "Player.h"
#include "ScriptMgr.h"
#include "SharedDefines.h"

// ==================================================================================================
// 序位 46 之"挑战模式"半边 —— 核心钩子接入
//
// 旧调用点 -> 新钩子 对照表
// --------------------------------------------------------------------------------------------------
//   旧核心位置                                          | 新核心落点                        | 级别
//   ----------------------------------------------------|----------------------------------|------
//   DataLoader.cpp:222 sChallengeMod->Load()            | WorldScript::                     | (A)
//                                                        |  OnLoadCustomDatabaseTable        |
//   Map.cpp:2721-2724 (InstanceMap::AddPlayerToMap 开头) | AllMapScript::OnPlayerEnterAll    | (C)
//     if (challengeLv == 0) challengeLv = player->...    |   ★ 必须早于所有                    |
//     player->ChallengeLv = 0;                           |     PlayerScript::OnPlayerMapChanged|
//   MiscHandler.cpp:1028-1029                           | sCF->RegisterAreaTriggerHandler   | (E)
//     if (!sChallengeMod->AddGossipOrTele(...)) ...      |   (由序位 43 的触发器脚本先问)      |
//   MiscHandler.cpp 的回执                              | PlayerScript::OnPlayerGossipSelect | (A)
//     ChallengePlayerScript::OnGossipSelect(7891)        |                                   |
//   ChatHandler.cpp:464-465 队伍聊天前缀                 | PlayerScript::OnPlayerCanUseChat  | (D)
//                                                        |   (..., Group*)  ★ 见下 5         |
//   Player.h:1319 uint32 ChallengeLv(自定义字段)         | Challenge.cpp 的 `_pendingLv`      | (C)
//   Map.h:288     uint32 challengeLv (自定义字段)        | Challenge.cpp 的 `_mapLv`          | (C)
//                                                        |   + base 的 `MapChallengeLevel-`  |
//                                                        |     Provider`(跨模块取值口)       |
//
//   (A) = 语义完全等价;  (C) = 语义等价但"旧值"需本模块自管;
//   (D) = 语义等价, 但钩子被核心复用到多个频道, 必须自己按 type 过滤;
//   (E) = 从"核心硬编码调用"改为 base 的中立注册表(领域模块禁止互相 #include)。
//
// --------------------------------------------------------------------------------------------------
// ★ 1) 为什么 `OnPlayerEnterMap` 挂在 `AllMapScript::OnPlayerEnterAll`
//
//   旧核心在 `InstanceMap::AddPlayerToMap` **开头**做那两句赋值。新核心该函数没有可插手的
//   位置, 唯一的入口是它末尾调的 `Map::AddPlayerToMap(player)`, 而后者又以
//       sScriptMgr->OnPlayerEnterMap(this, player);
//   收尾 —— 里面先 `AllMapScript::OnPlayerEnterAll`, **再** `PlayerScript::OnPlayerMapChanged`
//   (AllMapScript.cpp:190-193)。
//
//   为什么不能挂 `OnPlayerMapChanged`: 本模块**不是**这份挑战等级的唯一读取方 ——
//   combat 序位 26 CreatureMod、instance 序位 43 MapMod、序位 44 Deadline 都在
//   `OnPlayerMapChanged` 里读它(Deadline 的 `SetActive` 甚至在那个钩子的末尾!)。挂在同一个
//   钩子上就要靠 `ScriptLoader.cpp` 的注册顺序去赌"谁先跑", 一旦顺序反了, 挑战副本里的
//   限时/地图属性/生物属性会按"非挑战"的配置生效 —— **无报错、静默错配**。
//   挂在 `OnPlayerEnterAll` 则由核心保证"一定早于所有 OnPlayerMapChanged", 顺序风险归零
//   (Deadline 也用了同一条推导, 见 DeadlineHooks.cpp ★ 1)。
//   代价: 位置上比旧核心晚了一点(旧是"加进地图之前", 这里是"加进地图之后立刻"),
//   这中间核心只做 SendInitTransports/SendInitSelf/UpdateObjectVisibility/尸体转骨头,
//   都不读挑战等级 ⇒ 语义等价(记为 Challenge.h [已知差异 1])。
//
// --------------------------------------------------------------------------------------------------
// ★ 2) `OnDestroyMap` 为什么要接
//
//   旧 `Map::challengeLv` 随 Map 对象销毁自动消失; 新架构按 `Map*` 存 `_mapLv` ⇒ 必须在
//   `AllMapScript::OnDestroyMap` 里 erase, 否则地址被后续新建的同址地图复用时,
//   新副本会错误地"继承"上一份挑战等级(ZoneAura 序位 21 / Deadline 序位 44 同款处理)。
//
// --------------------------------------------------------------------------------------------------
// ★ 3) 区域触发器: 只注册抢占处理器, 不去抢 `areatrigger_scripts` 的绑定
//
//   旧核心(MiscHandler.cpp)的顺序是
//       `if (!sChallengeMod->AddGossipOrTele(player, triggerId)) sMapMod->PopOrTele(player, triggerId);`
//   —— 挑战模式优先, 地图进入需求(序位 43)兜底。
//   新核心每个触发器只能绑**一个**脚本(`areatrigger_scripts` + ScriptMgr 的查表取单条),
//   该触发器由序位 43 的 `ZhInstanceMapModAreaTrigger` 持有, 而它**先问**
//   `sCF->RunAreaTriggerHandlers(...)` 再自己兜底(见 MapModHooks.cpp ★ (E))
//   ⇒ 本模块只 `RegisterAreaTriggerHandler` 注册, 顺序由注册表的"先问"语义保证, 与注册先后无关。
//
// --------------------------------------------------------------------------------------------------
// ★ 4) `OnGossipSelect` 的枚举必须列出来
//
//   核心用 `CALL_ENABLED_HOOKS(PlayerScript, PLAYERHOOK_ON_GOSSIP_SELECT, ...)`
//   (PlayerScript.cpp:32)分发 ⇒ 属于"显式列了集合就必须列全"的那一类。同理 `ON_LOGOUT`
//   (`PlayerScript.cpp` 同样走 `CALL_ENABLED_HOOKS`)与 `CAN_PLAYER_USE_GROUP_CHAT`。
//
// --------------------------------------------------------------------------------------------------
// ★ 5) 队伍聊天前缀: 新钩子被核心复用到多个频道 ⇒ 必须按 `type` 过滤
//
//   旧核心只在 `case CHAT_MSG_PARTY: case CHAT_MSG_PARTY_LEADER:` 分支里做前缀
//   (ChatHandler.cpp:464)。新核心把这段逻辑改成了 `OnPlayerCanUseChat(..., Group*)` 钩子, 而
//   该重载在新核心里被 **PARTY / PARTY_LEADER / RAID / RAID_LEADER / RAID_WARNING / ...** 共用
//   (ChatHandler.cpp:466/513/532 等)
//   ⇒ 不过滤就是"团队频道也被加上挑战等级前缀", 那是旧核心**没有**的行为。
//   ⚠️ 另外 `msg` 是引用参数, 在钩子里改它就是改最终广播出去的内容 —— 与旧核心"改完 msg 再
//      `sScriptMgr->OnPlayerChat(...)`"的时机一致(新核心这个钩子就位于构包之前)。
// ==================================================================================================

// --------------------------------------------------------------------------------------------------
// 配置装载(旧 DataLoader.cpp:222)
// --------------------------------------------------------------------------------------------------
class ZhInstanceChallenge_WorldScript : public WorldScript
{
public:
    ZhInstanceChallenge_WorldScript() : WorldScript("ZhInstanceChallenge_WorldScript", {
        WORLDHOOK_ON_LOAD_CUSTOM_DATABASE_TABLE,
        WORLDHOOK_ON_AFTER_CONFIG_LOAD
    }) { }

    void OnLoadCustomDatabaseTable() override
    {
        sChallenge->Load();

        // 装载完再注册跨模块接缝(提供器读的是上面刚装载的表, 顺序上必须在其后)。
        // 旧 `Map::challengeLv` 的取值口 —— combat 序位 26 / instance 序位 43 / 序位 44 消费。
        sChallenge->RegisterProviders();
    }

    // 旧 `DataLoader.cpp:281 DataLoaderWorldScript::OnAfterConfigLoad(bool)` —— 手工 `.reload config`。
    // ⚠️ `if (reload)` 守卫**必需**: 启动时本钩子(`World.cpp:297`, 实参 `false`)**早于**
    //    `OnLoadCustomDatabaseTable`(`:376`), 不加守卫会在启动时把表白读一遍。
    // ⚠️ 本分支**只**重跑 `Load()`, **不**重跑 `RegisterProviders()` —— 那是往 base 的中立注册表里
    //    `Register*`(覆盖同一个 lambda 无意义, 且属"只允许注册一次"的装配动作)。提供器读的是
    //    `sChallenge` 的成员, 而成员已被本次 `Load()` 换新 ⇒ 无需重新注册。
    void OnAfterConfigLoad(bool reload) override
    {
        if (reload)
            sChallenge->Load();
    }
};

// --------------------------------------------------------------------------------------------------
// 进图赋挑战等级 + 地图销毁清理(旧 Map.cpp:2721-2724)
// --------------------------------------------------------------------------------------------------
class ZhInstanceChallenge_MapScript : public AllMapScript
{
public:
    ZhInstanceChallenge_MapScript() : AllMapScript("ZhInstanceChallenge_MapScript", {
        ALLMAPHOOK_ON_PLAYER_ENTER_ALL,
        ALLMAPHOOK_ON_DESTROY_MAP
    }) { }

    // 旧 `InstanceMap::AddPlayerToMap` 开头的两句(见文件头 ★ 1)
    void OnPlayerEnterAll(Map* map, Player* player) override
    {
        sChallenge->OnPlayerEnterMap(map, player);
    }

    void OnDestroyMap(Map* map) override
    {
        sChallenge->OnDestroyMap(map);
    }
};

// --------------------------------------------------------------------------------------------------
// 菜单回执 + 队伍聊天前缀 + 逐角色状态清理
// --------------------------------------------------------------------------------------------------
class ZhInstanceChallenge_PlayerScript : public PlayerScript
{
public:
    // ⚠️ 枚举必须列全(见文件头 ★ 4): 三个钩子在新核心都由 `CALL_ENABLED_HOOKS` /
    //    `CALL_ENABLED_BOOLEAN_HOOKS` 分发, 漏列 = 静默失效。
    ZhInstanceChallenge_PlayerScript() : PlayerScript("ZhInstanceChallenge_PlayerScript", {
        PLAYERHOOK_ON_GOSSIP_SELECT,
        PLAYERHOOK_CAN_PLAYER_USE_GROUP_CHAT,
        PLAYERHOOK_ON_LOGOUT
    }) { }

    // 旧 ChallengePlayerScript::OnGossipSelect(player, menu_id, triggerId, action)
    //   ⚠️ 旧核心的 gossip sender 就是 triggerId(菜单条目的第 3 参), 逐位对应。
    void OnPlayerGossipSelect(Player* player, uint32 menuId, uint32 sender, uint32 action) override
    {
        sChallenge->OnGossipSelect(player, menuId, sender, action);
    }

    // 旧 ChatHandler.cpp:464-465 —— 见文件头 ★ 5(**必须**按 type 过滤)。
    bool OnPlayerCanUseChat(Player* player, uint32 type, uint32 /*lang*/, std::string& msg,
                            Group* /*group*/) override
    {
        if (type != CHAT_MSG_PARTY && type != CHAT_MSG_PARTY_LEADER)
            return true;

        sChallenge->PrependChatPrefix(player, msg);
        return true;
    }

    // 新架构新增: 丢弃逐角色的"待消费挑战等级"(`_pendingLv` 以 ObjectGuid 为键,
    // 玩家对象销毁后不清会留悬空键)。旧核心这个值挂在 Player 字段上, 随对象消失。
    // ⚠️ `_playerChallenge`(旧 PlayerChallengeVec)**刻意不清** —— 见 Challenge.cpp 的说明。
    void OnPlayerLogout(Player* player) override
    {
        sChallenge->OnPlayerLogout(player);
    }
};

void AddSC_zh_instance_challenge()
{
    new ZhInstanceChallenge_WorldScript();
    new ZhInstanceChallenge_MapScript();
    new ZhInstanceChallenge_PlayerScript();
}
