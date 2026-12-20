#include "Challenge.h"

#include <cstdint>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "Chat.h"
#include "CommonFunc.h"
#include "DBCEnums.h"
#include "DBCStores.h"
#include "DatabaseEnv.h"
#include "Group.h"
#include "GroupReference.h"
#include "Log.h"
#include "Map.h"
#include "ObjectAccessor.h"
#include "ObjectMgr.h"
#include "Player.h"
#include "QueryResult.h"
#include "Requirement.h"
#include "ScriptedGossip.h"
#include "WorldSession.h"

// ==================================================================================================
// 挑战模式 (Challenge) —— 序位 46, 数据层 + 业务层
//
// 旧核心: xiaohuaiazcore/src/server/scripts/Custom/Challenge/challenge.cpp(388 行)
//         (同目录的 stage.cpp 是"闯关模式", 见 Stage.h / Stage.cpp)
//
// 与旧实现的差异(逐条对应 Challenge.h 文件头的 [已知差异] 与"新落点"):
//   1) `Player::ChallengeLv` / `Map::challengeLv` 两个自定义字段改为本模块自管的
//      `_pendingLv` / `_mapLv`(见 Challenge.h ★ 的时序说明);
//   2) `player->ChallengeLv` 的对外取值口经 **mod-zh-base 的中立注册表** 提供给
//      combat 序位 26 / 本域序位 43 / 序位 44(它们此前一律硬编码 0);
//   3) `MiscHandler.cpp` 里那句 `if (!sChallengeMod->AddGossipOrTele(...))` 改为
//      `sCF->RegisterAreaTriggerHandler(...)` 注册(由序位 43 的区域触发器脚本问它);
//   4) 表名只保留中文分支(`_副本_挑战模式`; 旧英文名 `_challenge` 不迁移);
//   5) gossip 改用新核心的真弹窗 API(`AddGossipItemFor` / `SendGossipMenuFor`),
//      但面板标识 `menuId = 7891` 与各 action 值逐字保留(见 Challenge.h [已知差异 6]);
//   6) 钩子接线全在 ChallengeHooks.cpp, 本文件只管业务。
// ==================================================================================================

namespace
{
    // 旧核心 `abs(reqId)` / `abs(itr->ReqId)`: 对 INT_MIN 是 UB(`abs` 溢出)。
    // 需求模板 ID 在线上都是几万以内的小整数, 收窄到该范围不可能改变任何可写入的合法值。
    // (与序位 43 MapMod.cpp 的 `SafeAbs` 同款加固。)
    int32 SafeAbs(int32 v)
    {
        return v == INT32_MIN ? INT32_MAX : (v < 0 ? -v : v);
    }
}

// --------------------------------------------------------------------------------------------------
// 装载(旧 DataLoader.cpp:222 sChallengeMod->Load())
// --------------------------------------------------------------------------------------------------
void Challenge::Load()
{
    std::lock_guard<std::mutex> guard(_dataMutex);

    _challengeVec.clear();

    // 旧核心双分支(challenge.cpp:18-22):
    //   中文 `SELECT 地图ID, 挑战等级, 需求模板ID, 菜单文本 FROM _副本_挑战模式`
    //   英文 `SELECT MapId, ChallengeLv, ReqId, GossipText FROM _challenge`
    // 线上库跑在 CONFIG_ZHCN_DB = true 下 ⇒ 真实表名是中文那个; 本模块**只按中文名读写**
    // (英文表 `_challenge` 不迁移, 线上未使用)。
    // 列序即"位置契约": 旧核心用 fields[0..3] 按位置取值, 与 sql/base 的建表列序逐字一致
    // (apps/verify_module.py 第 [6] 项会双向核对)。
    if (QueryResult result = WorldDatabase.Query(
            //  0      1        2          3
            "SELECT 地图ID, 挑战等级, 需求模板ID, 菜单文本 FROM `_副本_挑战模式`"))
    {
        do
        {
            Field* fields = result->Fetch();

            ChallengeTemplate temp;
            temp.mapId      = fields[0].Get<uint32>();
            temp.level      = fields[1].Get<uint32>();
            // 旧 `fields[2].GetInt32()` ⇒ **有符号**。`reqId < 0` 在旧核心里是一个有含义的分支
            // (见 ChangeLevel: 负数表示"只校验队长"), 所以不能收窄成 uint32。
            temp.reqId      = fields[2].Get<int32>();
            temp.gossipText = fields[3].Get<std::string>();

            _challengeVec.push_back(std::move(temp));
        } while (result->NextRow());

        LOG_INFO("server.loading", ">> 已装载 {} 条挑战模式配置。", _challengeVec.size());
    }
    else
        // ⚠️ 本分支**只在"表存在但 0 行"时**才会走到 —— 表**不存在**时 `MySQLConnection::_HandleMySQLErrno`
        //   对 `ER_NO_SUCH_TABLE` 会 `LOG_FATAL + ABORT()` **直接终止进程**(2026-09-22 定案) ⇒ worldserver 起不来。
        //   所以本表 DDL 必须在 `sql/base/` 里(已并入)。旧文案"未找到"会误导成"缺表也能开服"。
        LOG_INFO("server.loading", ">> `_副本_挑战模式` 表内无数据, 序位 46 的挑战模式不生效。");
}

// **调用方需持 `_dataMutex`**(旧核心那 2 个 `for` 循环的公共部分: 取第一行命中的)
ChallengeTemplate const* Challenge::FindTemplate(uint32 mapId, uint32 lv) const
{
    for (ChallengeTemplate const& temp : _challengeVec)
        if (mapId == temp.mapId && lv == temp.level)
            return &temp;

    return nullptr;
}

// --------------------------------------------------------------------------------------------------
// 注册跨模块接缝(旧核心的"直调"在新架构下由 base 的中立注册表表达)
// --------------------------------------------------------------------------------------------------
void Challenge::RegisterProviders()
{
    // ① 旧 `Map::challengeLv` 的取值口 —— combat 序位 26 CreatureMod / 本域序位 43 MapMod /
    //    序位 44 Deadline 都按它做匹配键的一部分。未注册时 `sCF->GetMapChallengeLevel` 返回 0,
    //    而那三个模块此前就是按 0 硬编码的 ⇒ 关掉本模块等于回到迁移前的行为(不会更糟)。
    sCF->RegisterMapChallengeLevelProvider([](Map* map) { return sChallenge->GetMapChallengeLevel(map); });

    // ② 旧 `MiscHandler.cpp:1028`
    //        `if (!sChallengeMod->AddGossipOrTele(player, triggerId)) sMapMod->PopOrTele(player, triggerId);`
    //    —— 顺序是"挑战模式先, 地图进入需求兜底"。
    //    新核心 `areatrigger_scripts` 每触发器只能绑一个脚本, 该触发器由序位 43 的
    //    `ZhInstanceMapModAreaTrigger` 持有, 它**先问本注册表**再自己兜底(见 MapModHooks.cpp ★ (E))
    //    ⇒ 本模块只注册处理器, 不去抢绑定(顺序由注册表的"先问"语义保证, 与注册先后无关)。
    sCF->RegisterAreaTriggerHandler([](Player* player, uint32 triggerId)
    {
        return sChallenge->AddGossipOrTele(player, triggerId);
    });

    // ③ 旧 `player->ChallengeLv` 的**写入口** —— 2026-09-19 补(旧核心这个字段有两个写入方):
    //      ① 本模块自己的 `ChangeLevel`(菜单点档 / 跟队长进本) ⇒ 直接调 SetPendingChallengeLevel,
    //         不经过本接缝;
    //      ② **GM 命令** `_go x y z [mapid] [diff] [challengelv]` 的第 6 个参数
    //         (旧 `CustomCommand.cpp:292 player->ChallengeLv = atoi(s_challengelv);`)。
    //    ② 的调用点在 mod-zh-framework(它不认识本模块), 而值的持有者是本模块
    //    ⇒ 与 ① 同款的中立接缝。未注册时 `sCF->SetPlayerChallengeLevel` 是空操作。
    sCF->RegisterPlayerChallengeLevelSetter([](Player* player, uint32 lv)
    {
        sChallenge->SetPendingChallengeLevel(player, lv);
    });
}

// --------------------------------------------------------------------------------------------------
// 配置查询(旧 GetGossipText / GetReqId / IsChallengeMap)
// --------------------------------------------------------------------------------------------------
std::string Challenge::GetGossipText(uint32 mapId, uint32 lv) const
{
    std::lock_guard<std::mutex> guard(_dataMutex);

    ChallengeTemplate const* temp = FindTemplate(mapId, lv);
    return temp ? temp->gossipText : std::string();
}

int32 Challenge::GetReqId(uint32 mapId, uint32 lv) const
{
    std::lock_guard<std::mutex> guard(_dataMutex);

    ChallengeTemplate const* temp = FindTemplate(mapId, lv);
    return temp ? temp->reqId : 0;
}

bool Challenge::IsChallengeMap(Player* player, uint32 mapId) const
{
    // 旧 challenge.cpp:215-216 原样:
    //     if (player->GetMap()->IsDungeon() && player->GetMapId() != 230)
    //         return false;
    // 即"人在副本里(且不是 230 号图)就不可能是在选挑战难度"。看着别扭但是**活代码**,
    // 逐字保留(230 是旧核心自己留的例外; 见 Challenge.h [已知差异 3])。
    // 加固: `player->GetMap()` 在"尚未进世界"时为 null(旧核心此处会解空指针) —— 这里按
    // "不在副本里"处理, 直接往下走配置查询。
    if (player && player->GetMap() && player->GetMap()->IsDungeon() && player->GetMapId() != 230)
        return false;

    std::lock_guard<std::mutex> guard(_dataMutex);

    for (ChallengeTemplate const& temp : _challengeVec)
        if (mapId == temp.mapId)
            return true;

    return false;
}

// --------------------------------------------------------------------------------------------------
// 难度绑定(旧 ReplaceChallenge / HasChallenge / ResetChallenge)
// --------------------------------------------------------------------------------------------------
void Challenge::ReplaceChallenge(Player* player, uint32 mapId, uint32 lv)
{
    if (!player)
        return;

    // 旧 challenge.cpp:39-41 原样: 选挑战难度时把 地下城/团队 难度一起钉成 0
    // (挑战模式不靠 Difficulty 表达, 靠 challengeLv)。
    player->SetDungeonDifficulty(Difficulty(CHALLENGE_BIND_INSTANCE_DIFF));
    player->SetRaidDifficulty(Difficulty(CHALLENGE_BIND_INSTANCE_DIFF));

    // 旧 challenge.cpp:41 `player->ChallengeLv = challengeLv;`(待消费的值, 见 OnPlayerEnterMap)
    // 旧 challenge.cpp:43-60 的"存在则改、不存在则插"(它的 `exsist` 标志就是在模拟唯一键)
    std::lock_guard<std::mutex> guard(_stateMutex);

    _pendingLv[player->GetGUID()] = lv;
    _playerChallenge[player->GetGUID().GetCounter()][mapId] = lv;
}

bool Challenge::HasChallenge(Player* player, uint32 mapId, uint32 lv) const
{
    if (!player)
        return false;

    std::lock_guard<std::mutex> guard(_stateMutex);

    auto const itr = _playerChallenge.find(player->GetGUID().GetCounter());
    if (itr == _playerChallenge.end())
        return false;

    auto const itr2 = itr->second.find(mapId);
    return itr2 != itr->second.end() && itr2->second == lv;
}

void Challenge::ResetChallenge(uint32 guidLow, uint32 mapId)
{
    std::lock_guard<std::mutex> guard(_stateMutex);

    // 旧 challenge.cpp:74-80: 删掉**全部**命中的行(新实现里 (guid, map) 本来就唯一)
    auto const itr = _playerChallenge.find(guidLow);
    if (itr != _playerChallenge.end())
        itr->second.erase(mapId);
}

// --------------------------------------------------------------------------------------------------
// 挑战等级的"当前值"存取(旧 `Player::ChallengeLv` / `Map::challengeLv`)
// --------------------------------------------------------------------------------------------------
void Challenge::SetPendingChallengeLevel(Player* player, uint32 lv)
{
    if (!player)
        return;

    std::lock_guard<std::mutex> guard(_stateMutex);
    _pendingLv[player->GetGUID()] = lv;
}

uint32 Challenge::GetPendingChallengeLevel(Player* player) const
{
    if (!player)
        return 0;

    std::lock_guard<std::mutex> guard(_stateMutex);

    auto const itr = _pendingLv.find(player->GetGUID());
    return itr != _pendingLv.end() ? itr->second : 0;
}

// 旧 ChatHandler.cpp:464-465:
//     if (GetPlayer()->ChallengeLv > 0)
//         msg = sChallengeMod->GetGossipText(GetPlayer()->GetMapId(), GetPlayer()->ChallengeLv) + msg;
// ⇒ 把"当前档位的菜单文本"直接前缀到玩家自己发的队伍消息前面。
//   ⚠️ 调用方必须只在 CHAT_MSG_PARTY / CHAT_MSG_PARTY_LEADER 上调用(旧核心这两处才有) ——
//      新核心的 `Group*` 重载还服务 RAID 系, 不过滤就是"团队频道也被加前缀"的新行为。
void Challenge::PrependChatPrefix(Player* player, std::string& msg) const
{
    if (!player)
        return;

    // 旧 `GetPlayer()->ChallengeLv`(本模块自管的"待消费挑战等级")
    uint32 const lv = GetPendingChallengeLevel(player);
    if (lv == 0)
        return;

    // 旧 `sChallengeMod->GetGossipText(GetPlayer()->GetMapId(), GetPlayer()->ChallengeLv)`
    // ⚠️ 两次取锁是**先后关系**不是嵌套关系(先 `_stateMutex` 再 `_dataMutex`),
    //    与 Challenge.h ★ 线程安全第 3 条的固定顺序一致。
    std::string const prefix = GetGossipText(player->GetMapId(), lv);
    if (prefix.empty())
        return;

    msg = prefix + msg;
}

// 旧 `InstanceMap::AddPlayerToMap` 开头两句(旧 Map.cpp:2721-2724):
//     if (challengeLv == 0) challengeLv = player->ChallengeLv;
//     player->ChallengeLv = 0;
// 新落点 = `AllMapScript::OnPlayerEnterAll`(必须早于所有 `PlayerScript::OnPlayerMapChanged`,
// 原因见 Challenge.h ★)。这里只管数据, 钩子接线在 ChallengeHooks.cpp。
void Challenge::OnPlayerEnterMap(Map* map, Player* player)
{
    if (!map || !player)
        return;

    // 旧代码只存在于 `InstanceMap::AddPlayerToMap` ⇒ 只有副本地图(地下城/团队)才涉及。
    // 战场/竞技场走 `BattlegroundMap`(直接继承 Map, 不是 InstanceMap), 野外图走
    // `Map::AddPlayerToMap` ⇒ 都不该动这张图上的挑战等级。
    if (!map->IsDungeon())
        return;

    std::lock_guard<std::mutex> guard(_stateMutex);

    // ① 旧 `if (challengeLv == 0) challengeLv = player->ChallengeLv;`
    //    ⇒ "第一次赋值者胜": 一张副本实例被赋过值之后, 后来的玩家不会覆盖它
    //    (旧核心原样, 见 Challenge.h [已知差异 2])。
    //    实现上只在"没有记录 / 记录为 0"且待消费值非 0 时插入 —— 与旧核心逐字等价
    //    (`_mapLv` 里不存在 与 存在且为 0 对外都是 0)。
    auto const mitr = _mapLv.find(map);
    if (mitr == _mapLv.end() || mitr->second == 0)
    {
        auto const pitr = _pendingLv.find(player->GetGUID());
        if (pitr != _pendingLv.end() && pitr->second != 0)
            _mapLv[map] = pitr->second;
    }

    // ② 旧 `player->ChallengeLv = 0;` —— **无条件清零**(不管上面有没有真赋值)。
    //    逐字保留: 这正是"旧核心里进本之后 `player->ChallengeLv` 就查不到了"的原因,
    //    也是那处队伍聊天前缀只在传送窗口内生效的原因(见 Challenge.h [已知差异 1])。
    auto const pitr = _pendingLv.find(player->GetGUID());
    if (pitr != _pendingLv.end())
        pitr->second = 0;
}

uint32 Challenge::GetMapChallengeLevel(Map* map) const
{
    if (!map)
        return 0;

    // ⚠️ 这是**跨模块读取口**: combat 序位 26 / 本域序位 43 / 序位 44 会在自己的配置锁内调它
    //    (它们此前都硬编码 0, 现在改成 `sCF->GetMapChallengeLevel(...)`)。
    //    这里只取 `_stateMutex` 做一次哈希查找, 不回调、不反查任何模块, 也不发包
    //    ⇒ 不会形成跨模块的锁环(见 Challenge.h ★ 线程安全第 3 条)。
    std::lock_guard<std::mutex> guard(_stateMutex);

    auto const itr = _mapLv.find(map);
    return itr != _mapLv.end() ? itr->second : 0;
}

// --------------------------------------------------------------------------------------------------
// 清理(新架构新增: 旧核心这两份状态挂在 Player/Map 对象上, 随对象一起消失)
// --------------------------------------------------------------------------------------------------
void Challenge::OnPlayerLogout(Player* player)
{
    if (!player)
        return;

    std::lock_guard<std::mutex> guard(_stateMutex);

    _pendingLv.erase(player->GetGUID());

    // ⚠️ **刻意不清** `_playerChallenge`: 旧核心的 `PlayerChallengeVec` 也是登出后留着
    //    (它只按 (guidLow, mapId) 记一行, 只有菜单里的"重置该难度"会清)。
    //    逐字保留该行为 —— 它不悬空(键是数值, 不是指针), 而且在旧核心里正是靠它做到
    //    "同一个角色再次进同一张图时仍是那个难度"。
}

void Challenge::OnDestroyMap(Map* map)
{
    if (!map)
        return;

    std::lock_guard<std::mutex> guard(_stateMutex);
    _mapLv.erase(map);
}

// --------------------------------------------------------------------------------------------------
// 选难度并传送全队(旧 ChallengeMod::ChangeLevel, challenge.cpp:102-211)
// --------------------------------------------------------------------------------------------------
void Challenge::ChangeLevel(Player* leader, uint32 triggerId, uint32 lv)
{
    if (!leader)
        return;

    AreaTriggerTeleport const* at = sObjectMgr->GetAreaTriggerTeleport(triggerId);
    if (!at)
        return;

    uint32 const mapId = at->target_mapId;
    int32  const reqId = GetReqId(mapId, lv);
    bool   teleport    = true;

    Group* group = leader->GetGroup();

    // ---- 第一轮: 校验(有人在副本里 / 有人不满足需求 ⇒ 整体取消) ----
    // 旧核心的 `reqId > 0` / `reqId < 0` 分支**不对称**, 逐字保留:
    //   * `reqId > 0`: 对**每个成员**(含队长)都校验;
    //   * `reqId < 0`: 只对**队长**校验(负数 = "只认队长"的语义);
    //   * 无队伍: 无论正负都只校验队长本人。
    if (group)
    {
        for (GroupReference* itr = group->GetFirstMember(); itr != nullptr; itr = itr->next())
        {
            if (Player* member = itr->GetSource())
            {
                if (member->GetMap() && member->GetMap()->IsDungeon())
                {
                    teleport = false;
                    ChatHandler(member->GetSession()).PSendSysMessage("{}", "你在副本中，选择难度失败");
                    if (leader->GetGUID() != member->GetGUID())
                        ChatHandler(leader->GetSession()).PSendSysMessage("{}在副本中，选择难度失败",
                                                                        sCF->GetNameLink(member));
                }

                if (reqId > 0)
                {
                    if (!HasChallenge(member, mapId, lv) && !sReq->Check(member, uint32(SafeAbs(reqId))))
                    {
                        teleport = false;
                        ChatHandler(member->GetSession()).PSendSysMessage("{}", "未达到进入条件，选择难度失败");
                        if (leader->GetGUID() != member->GetGUID())
                            ChatHandler(leader->GetSession()).PSendSysMessage("{}", "未达到进入条件，选择难度失败");
                    }
                }
            }
        }

        if (reqId < 0)
        {
            if (!HasChallenge(leader, mapId, lv) && !sReq->Check(leader, uint32(SafeAbs(reqId))))
            {
                teleport = false;
                ChatHandler(leader->GetSession()).PSendSysMessage("{}", "未达到进入条件，选择难度失败");
            }
        }
    }
    else if (!HasChallenge(leader, mapId, lv) && !sReq->Check(leader, uint32(SafeAbs(reqId))))
    {
        teleport = false;
        ChatHandler(leader->GetSession()).PSendSysMessage("{}", "未达到进入条件，选择难度失败");
    }

    if (!teleport)
        return;

    // ---- 第二轮: 绑定 + 重置副本 + 逐人传送 ----
    // 旧核心 `sCF->ResetInstance(member, Difficulty(0|1), mapEntry->IsRaid(), mapId)`:
    // 把该图的**普通难度与英雄难度两套绑定**都重置(挑战模式换档时不能残留旧绑定)。
    // 注意顺序: `!haschallenge` 才重置 + 扣需求(已绑过该档的人不重复扣)。
    if (group)
    {
        group->SetDungeonDifficulty(Difficulty(CHALLENGE_BIND_INSTANCE_DIFF));
        group->SetRaidDifficulty(Difficulty(CHALLENGE_BIND_INSTANCE_DIFF));

        for (GroupReference* itr = group->GetFirstMember(); itr != nullptr; itr = itr->next())
        {
            if (Player* member = itr->GetSource())
            {
                bool const haschallenge = HasChallenge(member, mapId, lv);

                if (!haschallenge)
                {
                    if (MapEntry const* mapEntry = sMapStore.LookupEntry(mapId))
                    {
                        sCF->ResetInstance(member, Difficulty(0), mapEntry->IsRaid(), mapId);
                        sCF->ResetInstance(member, Difficulty(1), mapEntry->IsRaid(), mapId);
                    }
                }

                // ⚠️ 旧核心这里只判 `reqId > 0`(负数档位**不**对队员扣需求), 逐字保留。
                if (!haschallenge && reqId > 0)
                    sReq->Des(member, uint32(SafeAbs(reqId)));

                ReplaceChallenge(member, mapId, lv);
                member->TeleportTo(at->target_mapId, at->target_X, at->target_Y, at->target_Z,
                                   at->target_Orientation, TELE_TO_NOT_LEAVE_TRANSPORT);
            }
        }

        // ⚠️ 队长的"负数档位"扣需求发生在**循环之后**(旧核心原样)。
        if (!HasChallenge(leader, mapId, lv) && reqId < 0)
            sReq->Des(leader, uint32(SafeAbs(reqId)));
    }
    else
    {
        bool const haschallenge = HasChallenge(leader, mapId, lv);

        if (!haschallenge)
        {
            if (MapEntry const* mapEntry = sMapStore.LookupEntry(mapId))
            {
                sCF->ResetInstance(leader, Difficulty(0), mapEntry->IsRaid(), mapId);
                sCF->ResetInstance(leader, Difficulty(1), mapEntry->IsRaid(), mapId);
            }
        }

        // ⚠️ 单人路径的 `Des` **没有** `reqId > 0` 前置(负数 / 0 也会走) —— 与上面队伍路径不对称。
        //    旧核心原样, 逐字保留(`sReq->Des(pl, 0)` 在需求模块里是空操作)。
        if (!haschallenge)
            sReq->Des(leader, uint32(SafeAbs(reqId)));

        ReplaceChallenge(leader, mapId, lv);
        leader->TeleportTo(at->target_mapId, at->target_X, at->target_Y, at->target_Z,
                           at->target_Orientation, TELE_TO_NOT_LEAVE_TRANSPORT);
    }
}

// --------------------------------------------------------------------------------------------------
// 区域触发器入口(旧 ChallengeMod::AddGossipOrTele, challenge.cpp:225-331)
//
// 返回值: true = 已接管(旧核心此时不再走 `sMapMod->PopOrTele`), false = 不关本模块的事。
// --------------------------------------------------------------------------------------------------
bool Challenge::AddGossipOrTele(Player* player, uint32 triggerId)
{
    if (!player || !player->GetMap())
        return false;

    // 旧原样: 不在副本里 ⇒ 把"待消费的挑战等级"清掉(旧 challenge.cpp:227-228)
    if (!player->GetMap()->IsDungeon())
        SetPendingChallengeLevel(player, 0);

    AreaTriggerTeleport const* at = sObjectMgr->GetAreaTriggerTeleport(triggerId);
    if (!at)
        return false;

    uint32 const mapId = at->target_mapId;

    // 旧原样: 不是挑战地图就**不接管**(旧核心此处还留着一句被注释掉的 TeleportTo, 不迁移)。
    // 这一步也是本模块"不抢别人的触发器"的护栏: 酒馆 / 战场 / OutdoorPvP 触发器的目标地图
    // 不会出现在 `_副本_挑战模式` 里 ⇒ IsChallengeMap 为假 ⇒ 交回核心原生流程。
    if (!IsChallengeMap(player, mapId))
        return false;

    // ---- (a) 队伍跟随: 自己不是队长, 但队长已经在目标图里 ⇒ 不弹菜单, 直接跟随 ----
    if (Group* group = player->GetGroup())
    {
        // 旧核心用 `ObjectAccessor::FindPlayerInOrOutOfWorld`; 新核心的等价物是
        // `ObjectAccessor::FindConnectedPlayer`(都是 `HashMapHolder<Player>::Find`,
        //  **不检查 IsInWorld** —— 逐字等价, 见 features.txt 序位 46 的 API 对照)。
        if (Player* leader = ObjectAccessor::FindConnectedPlayer(group->GetLeaderGUID()))
        {
            if (leader->GetGUID() != player->GetGUID())
            {
                if (leader->GetMapId() == mapId)
                {
                    // 旧 `leader->GetMap()->challengeLv` ⇒ 队长所在那张副本图的挑战等级
                    uint32 const leaderLv = GetMapChallengeLevel(leader->GetMap());

                    bool const haschallenge = HasChallenge(player, mapId, leaderLv);
                    int32 const reqId       = GetReqId(mapId, leaderLv);

                    if (!haschallenge && reqId > 0)
                    {
                        if (sReq->Check(player, uint32(SafeAbs(reqId))))
                        {
                            sReq->Des(player, uint32(SafeAbs(reqId)));
                            if (MapEntry const* mapEntry = sMapStore.LookupEntry(mapId))
                            {
                                sCF->ResetInstance(player, Difficulty(0), mapEntry->IsRaid(), mapId);
                                sCF->ResetInstance(player, Difficulty(1), mapEntry->IsRaid(), mapId);
                            }
                            ReplaceChallenge(player, mapId, leaderLv);
                            player->TeleportTo(at->target_mapId, at->target_X, at->target_Y,
                                               at->target_Z, at->target_Orientation,
                                               TELE_TO_NOT_LEAVE_TRANSPORT);
                        }
                    }
                    else
                    {
                        if (MapEntry const* mapEntry = sMapStore.LookupEntry(mapId))
                        {
                            sCF->ResetInstance(player, Difficulty(0), mapEntry->IsRaid(), mapId);
                            sCF->ResetInstance(player, Difficulty(1), mapEntry->IsRaid(), mapId);
                        }
                        ReplaceChallenge(player, mapId, leaderLv);
                        player->TeleportTo(at->target_mapId, at->target_X, at->target_Y,
                                           at->target_Z, at->target_Orientation,
                                           TELE_TO_NOT_LEAVE_TRANSPORT);
                    }
                }
                else
                    ChatHandler(player->GetSession()).PSendSysMessage("{}", "等待队长选择难度");

                // 旧原样: 只要"队伍里有队长且队长不是自己", 无论走哪条分支都返回 true(已接管,
                // 不再走地图进入需求兜底)。
                return true;
            }
        }
    }

    // ---- (b) 弹难度菜单 ----
    ClearGossipMenuFor(player);

    // 旧 challenge.cpp:292-305 有一整段被注释掉的"团队副本不允许切换难度"(含
    // `player->ADD_GOSSIP_ITEM(...)`), 注释掉的死代码不迁移(与序位 42 同款判据)。

    // 先把"目标地图的所有档"拷出来: 下面既要按 `_dataMutex` 读配置, 又要按 `_stateMutex` 查绑定,
    // 分两步做 ⇒ **两把锁不嵌套**(见 Challenge.h ★ 线程安全第 3 条)。
    std::vector<ChallengeTemplate> rows;
    {
        std::lock_guard<std::mutex> guard(_dataMutex);

        for (ChallengeTemplate const& temp : _challengeVec)
            if (mapId == temp.mapId)
                rows.push_back(temp);
    }

    // 旧 challenge.cpp:307-316: 遍历全部档, **后命中者胜**(没有 break), 取到已绑定那档的文本
    // ⇒ 用它拼"重置该难度"条目(带二次确认框)。
    std::string boundText;

    for (ChallengeTemplate const& row : rows)
        if (HasChallenge(player, row.mapId, row.level))
            boundText = row.gossipText;

    if (!boundText.empty())
    {
        // 旧 `ADD_GOSSIP_ITEM_EXTENDED(GOSSIP_ICON_CHAT, text + " - 重置该难度", triggerId,
        //                              10000, "重置" + text + "\n将解除绑定，确定重置吗？", 0, false)`
        // 与新 8 参版 `AddGossipItemFor(player, icon, text, sender, action, popupText, money, coded)`
        // 逐位对应。`coded = false` ⇒ 客户端不要求输入文本(回执走 OnPlayerGossipSelect)。
        AddGossipItemFor(player, GOSSIP_ICON_CHAT, boundText + " - 重置该难度", triggerId,
                         CHALLENGE_RESET_ACTION,
                         "重置" + boundText + "\n将解除绑定，确定重置吗？", 0, false);
    }

    // 旧 challenge.cpp:318-325: 每个档一个条目 —— 已绑定 => 普通条目(标题带" - 已绑定该难度");
    // 未绑定 => 带确认框的条目(框里展示需求内容与所需金币)。
    for (ChallengeTemplate const& row : rows)
    {
        if (HasChallenge(player, row.mapId, row.level))
            AddGossipItemFor(player, GOSSIP_ICON_CHAT, row.gossipText + " - 已绑定该难度",
                             triggerId, row.level);
        else
            AddGossipItemFor(player, GOSSIP_ICON_CHAT, row.gossipText, triggerId, row.level,
                             sReq->Notice(player, uint32(SafeAbs(row.reqId)), "选择", row.gossipText),
                             sReq->Golds(uint32(SafeAbs(row.reqId))), false);
    }

    // 旧 challenge.cpp:327-328: `SetMenuId(7891)` + `SEND_GOSSIP_MENU(DEFAULT_GOSSIP_MESSAGE, guid)`。
    // 面板标识 7891 是**回执路由的钥匙**(见 OnGossipSelect), 逐字保留。
    player->PlayerTalkClass->GetGossipMenu().SetMenuId(CHALLENGE_MENU_ID);
    SendGossipMenuFor(player, uint32(DEFAULT_GOSSIP_MESSAGE), player->GetGUID());

    return true;
}

// --------------------------------------------------------------------------------------------------
// 菜单回执(旧 ChallengePlayerScript::OnGossipSelect, challenge.cpp:339-382)
// --------------------------------------------------------------------------------------------------
void Challenge::OnGossipSelect(Player* player, uint32 menuId, uint32 sender, uint32 action)
{
    if (!player)
        return;

    // 旧原样: 只认面板标识(见 Challenge.h [已知差异 7] —— 旧核心也不看 sender)。
    if (menuId != CHALLENGE_MENU_ID)
        return;

    // 旧核心把 gossip 的 sender 当 triggerId 用(菜单条目的 sender 就是当初那个触发器 entry)。
    uint32 const triggerId = sender;

    if (action == CHALLENGE_RESET_ACTION)
    {
        // ---- "重置该难度": 解绑 + 重置副本(队伍里每人各做一份), 然后重新弹菜单 ----
        AreaTriggerTeleport const* at = sObjectMgr->GetAreaTriggerTeleport(triggerId);
        if (!at)
            return;

        uint32 const mapId = at->target_mapId;

        if (Group* group = player->GetGroup())
        {
            for (GroupReference* itr = group->GetFirstMember(); itr != nullptr; itr = itr->next())
                if (Player* member = itr->GetSource())
                {
                    if (MapEntry const* mapEntry = sMapStore.LookupEntry(mapId))
                    {
                        sCF->ResetInstance(member, Difficulty(0), mapEntry->IsRaid(), mapId);
                        sCF->ResetInstance(member, Difficulty(1), mapEntry->IsRaid(), mapId);
                    }

                    ResetChallenge(member->GetGUID().GetCounter(), mapId);
                }
        }
        else
        {
            if (MapEntry const* mapEntry = sMapStore.LookupEntry(mapId))
            {
                sCF->ResetInstance(player, Difficulty(0), mapEntry->IsRaid(), mapId);
                sCF->ResetInstance(player, Difficulty(1), mapEntry->IsRaid(), mapId);
            }

            ResetChallenge(player->GetGUID().GetCounter(), mapId);
        }

        // 旧原样: 重置完再调一次 AddGossipOrTele ⇒ 菜单刷新成"全部未绑定"的样子。
        AddGossipOrTele(player, triggerId);
    }
    else
        // 旧原样: 其余 action 直接当"挑战等级"用。
        ChangeLevel(player, triggerId, action);
}
