// ==================================================================================================
// mod-zh-pvp / B7 · 序位 65 1v1arena(1V1 竞技场) —— 业务层实现
//
// 旧核心: `Custom/1v1arena/npc_arena1v1.cpp`(410 行, 一个文件里塞了三个脚本类)。
//   ⚠️ 源文件是 **GBK** 编码(第 1 行 `#pragma execution_character_set("utf-8")` 只影响编译出的
//      字面量, 源文件本身仍是 GBK)。本文件是 UTF-8 —— 所有中文文案按 GBK 解码后转录, 逐字未改。
//   ⚠️ 旧文件的两类"看起来能删"的东西都没删, 理由写在 Arena1v1.h:
//        a) `HasForbiddenTalent` 里"计数恒为 0"的那半段(改了会改变畸形配置下的观感);
//        b) `CreateTeam` 里 `Create()` 之后那句多余的 `AddMember`(改了会多/少一条核心日志)。
//
// 一句话概括本次重构: 把"菜单/话术"与"玩法动作"拆开, 并把旧代码里成片的裸数字换成有名字的常量。
// ==================================================================================================

#include "Arena1v1.h"

#include <algorithm>
#include <exception>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "ArenaTeam.h"          // ArenaTeam / ArenaSlotByType / ArenaReqPlayersForType / ERR_ARENA_TEAM_*
#include "ArenaTeamMgr.h"       // sArenaTeamMgr
#include "Battleground.h"       // Battleground / STATUS_WAIT_QUEUE
#include "BattlegroundMgr.h"    // sBattlegroundMgr / BGQueueTypeId / queueToBg
#include "BattlegroundQueue.h"  // BattlegroundQueue / GroupQueueInfo
#include "Chat.h"               // ChatHandler
#include "Common.h"
#include "Config.h"             // sConfigMgr
#include "DBCStores.h"          // sTalentStore / GetBattlegroundBracketByLevel
#include "DBCStructure.h"       // TalentEntry
#include "DisableMgr.h"         // sDisableMgr->IsDisabledFor
#include "GameEventMgr.h"       // sGameEventMgr
#include "Language.h"           // LANG_ARENA_DISABLED
#include "Log.h"
#include "MyString.h"           // sString —— mod-zh-base 序位 1(统计文案走 `__提示文本` 配表)
#include "ObjectAccessor.h"
#include "Opcodes.h"            // CMSG_BATTLEFIELD_PORT / CMSG_ARENA_TEAM_LEAVE
#include "Player.h"
#include "ScriptedGossip.h"     // AddGossipItemFor / SendGossipMenuFor / CloseGossipMenuFor
#include "Tokenize.h"           // Acore::Tokenize(替代旧核心的 `Tokenizer`)
#include "Util.h"               // secsToTimeString
#include "WorldSession.h"       // HandleBattleFieldPortOpcode / HandleArenaTeamLeaveOpcode

// --------------------------------------------------------------------------------------------------
// 统计文案(`__提示文本` 的 ID=98; 旧 `sString->GetText(CORE_STR_TYPES(98))`)
// --------------------------------------------------------------------------------------------------
// ⚠️ 它**必须**继续从配表里读: 运营随时改这句文案, 硬编码进来等于把配置权收走。
constexpr CORE_STR_TYPES ARENA1V1_STATS_TEXT_ID = CORE_STR_TYPES(98);

// --------------------------------------------------------------------------------------------------
// 一次性注册: 把 1v1 补进核心竞技场类型系统的三张公有静态表(另两条映射走钩子, 见 Arena1v1.h 对照表)
// --------------------------------------------------------------------------------------------------
void Arena1v1::RegisterArenaTypesOnce()
{
    static std::once_flag onceFlag;

    std::call_once(onceFlag, []()
    {
        // [1] 旧 `ArenaTeam.cpp:585` —— `GetSlotByType(1v1)` 应该返回哪个槽位。
        ArenaTeam::ArenaSlotByType[ARENA1V1_TEAM_TYPE] = ARENA1V1_TEAM_SLOT;

        // [2] 旧 `ArenaTeam.cpp:1040` —— 打一场 1v1 需要几个人。
        //     核心创建 BG 时用它算 `maxPlayersPerTeam = 2 / 2 = 1`, 队列公告里也用它。
        ArenaTeam::ArenaReqPlayersForType[ARENA1V1_ARENA_TYPE] = ARENA1V1_REQUIRED_PLAYERS;

        // [3] 旧 `BattlegroundMgr.cpp:1147` —— 队列号 ⇄ 战场模板。
        //     ⚠️ 少了这一条, `BGTemplateId(11)` 会返回 `BattlegroundTypeId(0)` ⇒ 离队/入场路径
        //        拿到的 BG 类型是错的(`BattlegroundQueue.cpp:1043` / `BattleGroundHandler.cpp:666`)。
        BattlegroundMgr::queueToBg[ARENA1V1_QUEUE_ID] = BATTLEGROUND_AA;

        // [4][5] 另两条双向映射(type ⇄ queue)走**钩子**(见 `OnTypeIDToQueueID` /
        //        `OnQueueIdToArenaType`) —— 官方为此专门开了钩子, 不必写表。
        LOG_INFO("module.mod-zh-pvp", "1v1arena: registered type={} teamType={} queue={} slot={}",
            ARENA1V1_ARENA_TYPE, ARENA1V1_TEAM_TYPE, ARENA1V1_QUEUE_ID, ARENA1V1_TEAM_SLOT);
    });
}

// ==================================================================================================
//  配置
// ==================================================================================================
void Arena1v1::LoadConfig(bool /*reload*/)
{
    Arena1v1Config cfg;

    cfg.enabled               = sConfigMgr->GetOption<bool>("Arena.1v1.Enable", true);
    cfg.minLevel              = sConfigMgr->GetOption<int32>("Arena.1v1.MinLevel", 80);
    cfg.costs                 = sConfigMgr->GetOption<int32>("Arena.1v1.Costs", 400000);
    cfg.eventId               = sConfigMgr->GetOption<uint32>("Arena.1v1.Event", 130);
    cfg.arenaPointsMultiplier = sConfigMgr->GetOption<float>("Arena.1v1.ArenaPointsMulti", 0.64f);
    cfg.blockForbiddenTalents = sConfigMgr->GetOption<bool>("Arena.1v1.BlockForbiddenTalents", true);
    cfg.forbiddenTalentPoints = sConfigMgr->GetOption<int32>("Arena.1v1.ForbiddenTalentpoints", 35);
    cfg.forbiddenTalentIds    = ParseTalentIds(sConfigMgr->GetOption<std::string>("Arena.1v1.ForbiddenTalentsIDs", ""));

    // ⚠️ `Arena.1v1.Announcer` / `Arena.1v1.VendorRating` **不迁移**: 旧核心只把它们读进配置表,
    //    全仓**零消费者**(照 MainFunc 那条红线: 没有代码读的配置项就等于不存在)。
    //    本模块因此也不打印它们 —— 配了也没有效果, 与旧核心完全一致。

    if (cfg.forbiddenTalentPoints <= 0)
    {
        // 只加诊断, 不改行为: 一旦配成 0(或负数), 旧核心那句"投入超过 N 点天赋"会**拦住所有人**。
        LOG_WARN("module.mod-zh-pvp",
            "Arena.1v1.ForbiddenTalentpoints = {}, all players would be blocked from 1v1 queue.",
            cfg.forbiddenTalentPoints);
    }

    std::lock_guard<std::mutex> guard(m_mutex);
    m_config = std::move(cfg);
}

std::vector<uint32> Arena1v1::ParseTalentIds(std::string const& text)
{
    std::vector<uint32> ids;

    for (std::string_view token : Acore::Tokenize(text, ',', false))
    {
        if (token.empty())
            continue;

        try
        {
            ids.push_back(static_cast<uint32>(std::stoul(std::string(token))));
        }
        catch (std::exception const&)
        {
            // 旧核心在这里是 `std::stoi`(抛异常 ⇒ 装载中断, 整个 scripting 初始化失败)。
            // 本实现跳过非法 token 并打日志 —— 一行脏配置不该让 1v1 NPC 整体不可用。
            LOG_ERROR("module.mod-zh-pvp", "Arena.1v1.ForbiddenTalentsIDs: ignored invalid talent id '{}'", token);
        }
    }

    return ids;
}

Arena1v1Config Arena1v1::SnapshotConfig() const
{
    std::lock_guard<std::mutex> guard(m_mutex);
    return m_config;
}

// ==================================================================================================
//  gossip 入口
// ==================================================================================================
void Arena1v1::OnGossipHello(Player* player, Creature* creature)
{
    if (!player || !creature)
        return;

    Arena1v1Config const cfg = SnapshotConfig();

    if (!cfg.enabled)
    {
        ChatHandler(player->GetSession()).SendSysMessage("1VS1已被禁止");
        return;
    }

    std::string countdown;
    if (!IsEventRunning(cfg, countdown))
    {
        if (countdown.empty())
            ChatHandler(player->GetSession()).SendSysMessage("错误的事件ID");
        else
            ChatHandler(player->GetSession()).PSendSysMessage("1V1活动将在{}后开始", countdown);

        return;
    }

    if (!IsLevelAllowed(*player, cfg))
    {
        ChatHandler(player->GetSession()).PSendSysMessage("你的等级需要达到{}，快去练级！", cfg.minLevel);
        CloseGossipMenuFor(player);
        return;
    }

    BuildMenu(*player, *creature, cfg);
}

void Arena1v1::OnGossipSelect(Player* player, Creature* creature, uint32 action)
{
    if (!player || !creature)
        return;

    ClearGossipMenuFor(player);

    switch (action)
    {
        case ARENA1V1_ACTION_JOIN_RATED:
        case ARENA1V1_ACTION_JOIN_SKIRMISH:
        {
            // 顺序必须保持: 旧 `case 2/20` 是 `CheckTalents(player) && Join(...) == false`
            // ⇒ 被天赋拦下的人**不会**看到那句"加入队列发生了部分错误."。
            bool const rated = (action == ARENA1V1_ACTION_JOIN_RATED);

            if (!HasForbiddenTalent(*player, SnapshotConfig()))
            {
                Arena1v1JoinResult const result = JoinQueue(*player, rated, SnapshotConfig());

                if (result != Arena1v1JoinResult::Ok)
                {
                    LOG_DEBUG("module.mod-zh-pvp", "1v1arena: {} (rated={}) failed to join queue, reason={}",
                        player->GetName(), rated, static_cast<uint8>(result));
                    ChatHandler(player->GetSession()).SendSysMessage("加入队列发生了部分错误.");
                }
            }

            CloseGossipMenuFor(player);
            return;
        }

        case ARENA1V1_ACTION_LEAVE_QUEUE:
            LeaveQueue(*player);
            CloseGossipMenuFor(player);
            return;

        case ARENA1V1_ACTION_STATISTICS:
            SendStats(*player);
            CloseGossipMenuFor(player);
            return;

        case ARENA1V1_ACTION_DISBAND_TEAM:
            DisbandTeam(*player);
            // ⚠️ 旧 `case 5` **无条件**发这句成功提示(即使上面没有队伍可删)—— 逐字保留。
            ChatHandler(player->GetSession()).SendSysMessage("1V1竞技场队伍被删除!");
            CloseGossipMenuFor(player);
            return;

        default:
            break;
    }

    // 未列出的 action(含旧 `case 7 "返回"`、旧 `case 8 "Script Info"`)落到 switch 外
    // ⇒ 旧核心是重调 `OnGossipHello`, 本实现同。
    OnGossipHello(player, creature);
}

void Arena1v1::OnGossipSelectCode(Player* player, Creature* creature, uint32 action, std::string const& code)
{
    if (!player || !creature)
        return;

    ClearGossipMenuFor(player);

    if (action != ARENA1V1_ACTION_CREATE_TEAM)
    {
        CloseGossipMenuFor(player);
        return;
    }

    Arena1v1Config const cfg = SnapshotConfig();

    if (IsLevelAllowed(*player, cfg))
    {
        // ⚠️ 负数金额没有意义: 旧代码直接拿 int32 与 uint32 金币做 `>=` 比较(负数会被隐式转成
        //    一个巨大的无符号数 ⇒ 永远不满足)。本实现按"金额取绝对值后再比较"的口径写成下面的
        //    显式形式 ⇒ 正常配置下二者完全等价, 畸形配置下不再依赖整型回绕。
        uint32 const costs = cfg.costs > 0 ? uint32(cfg.costs) : 0u;

        if (player->GetMoney() >= costs && CreateTeam(*player, code))
        {
            player->ModifyMoney(-int32(costs));
            OnGossipHello(player, creature);
            return;
        }
    }
    else
    {
        ChatHandler(player->GetSession()).PSendSysMessage("你必须达到{}+级别才能创建1v1竞技场团队 .", cfg.minLevel);
    }

    CloseGossipMenuFor(player);
}

// ==================================================================================================
//  钩子入口
// ==================================================================================================
void Arena1v1::OnGameEventStop(uint16 eventId)
{
    if (eventId != SnapshotConfig().eventId)
        return;

    // 旧 `eventstop::OnStop` —— 活动结束的那一刻把竞技场点数结算掉。
    sArenaTeamMgr->DistributeArenaPoints();
}

void Arena1v1::OnGetArenaPoints(ArenaTeam* team, float& points) const
{
    // 旧 `ArenaTeam.cpp:627` —— `else if (Type == ARENA_TEAM_1v1) points *= 倍率;`
    if (team && team->GetType() == ARENA1V1_TEAM_TYPE)
        points *= SnapshotConfig().arenaPointsMultiplier;
}

void Arena1v1::OnTypeIDToQueueID(uint8 arenaType, uint32& queueTypeID) const
{
    // 旧 `BattlegroundMgr.cpp:818-819` 的 switch 分支。`arenaType == 0` 表示"不是竞技场",
    // 核心此时不会调本钩子 ⇒ 这里只需要认自己的类型。
    if (arenaType == ARENA1V1_ARENA_TYPE)
        queueTypeID = ARENA1V1_QUEUE_ID;
}

void Arena1v1::OnQueueIdToArenaType(uint32 bgQueueTypeId, uint8& arenaType) const
{
    // 旧 `BattlegroundMgr.cpp:851-852` 的 switch 分支(反向对照)。
    if (bgQueueTypeId == ARENA1V1_QUEUE_ID)
        arenaType = ARENA1V1_ARENA_TYPE;
}

// ==================================================================================================
//  判据
// ==================================================================================================
bool Arena1v1::IsLevelAllowed(Player const& player, Arena1v1Config const& cfg) const
{
    // 旧 `JoinQueueArena:52` / `OnGossipHello:249` —— `MinLevel > 玩家等级` ⇒ 不允许。
    return cfg.minLevel <= int32(player.GetLevel());
}

bool Arena1v1::IsEventRunning(Arena1v1Config const& cfg, std::string& outMessage) const
{
    uint16 const eventId = uint16(cfg.eventId);

    if (sGameEventMgr->IsActiveEvent(eventId))
        return true;

    // ⚠️ 下面三段是旧 `OnGossipHello:220-240` 的逐字复刻 —— 注意它们**没生成任何新分支**:
    //    eventId == 0 / 越界 / 事件行无效, 这三种情况都会走到"错误的事件ID"。
    if (!eventId)
        return false;

    GameEventMgr::GameEventDataMap const& events = sGameEventMgr->GetEventMap();
    if (eventId >= events.size())
        return false;

    GameEventData const& eventData = events[eventId];
    if (!eventData.isValid())
        return false;

    // 到这里: 事件存在且有效、只是没在跑 ⇒ 告诉玩家还有多久开始。
    outMessage = secsToTimeString(sGameEventMgr->NextCheck(eventId), true);
    return false;
}

bool Arena1v1::HasForbiddenTalent(Player& player, Arena1v1Config const& cfg) const
{
    if (!cfg.blockForbiddenTalents)
        return false;

    // ⚠️ 逐字复刻的旧判据: 它**只看这张表里有没有配**, 不看 `player` 是否真点了那个天赋。
    //    具体参看过 Arena1v1.h 的"刻意不修的旧行为" —— 改了就会改变畸形配置下的线上观感。
    for (uint32 talentRow = 0; talentRow < sTalentStore.GetNumRows(); ++talentRow)
    {
        TalentEntry const* talentEntry = sTalentStore.LookupEntry(talentRow);
        if (!talentEntry)
            continue;

        if (std::find(cfg.forbiddenTalentIds.begin(), cfg.forbiddenTalentIds.end(), talentEntry->TalentID)
            != cfg.forbiddenTalentIds.end())
        {
            ChatHandler(player.GetSession()).SendSysMessage("你有1v1竞技场被禁止的天赋,不能加入1V1竞技场.");
            return true;
        }
    }

    // ⚠️ 下面这个变量在旧核心里叫 `count`, 而且**从未被自增**(旧代码的内层 rank 循环体只有
    //    一句 `continue`)⇒ 恒为 0 ⇒ 下面那句只有在 `ForbiddenTalentpoints <= 0` 时才会成立。
    //    本实现把它改名为 `spentPoints` 并保留全部行为(含这条分支)。
    //    修复 = 删掉下面这个 if + 用真正的"玩家已投入点数"替换它 —— 那是**行为变更**, 不做。
    uint32 const spentPoints = 0;

    if (spentPoints >= uint32(cfg.forbiddenTalentPoints))
    {
        ChatHandler(player.GetSession()).PSendSysMessage("你在治疗或者坦克天赋中投入超过{}点天赋,被禁止进入1V1竞技场",
            cfg.forbiddenTalentPoints);
        return true;
    }

    return false;
}

// ==================================================================================================
//  玩法动作
// ==================================================================================================
void Arena1v1::BuildMenu(Player& player, Creature& creature, Arena1v1Config const& cfg) const
{
    bool const  queued = player.InBattlegroundQueueForBattlegroundQueueType(BattlegroundQueueTypeId(ARENA1V1_QUEUE_ID));
    uint32 const teamId = player.GetArenaTeamId(ARENA1V1_TEAM_SLOT);

    if (queued)
        AddGossipItemFor(&player, GOSSIP_ICON_CHAT, "离开1V1竞技场队列", GOSSIP_SENDER_MAIN,
            ARENA1V1_ACTION_LEAVE_QUEUE, "你确定吗?", 0, false);
    else
        AddGossipItemFor(&player, GOSSIP_ICON_CHAT, "加入1V1竞技场(练习赛)", GOSSIP_SENDER_MAIN,
            ARENA1V1_ACTION_JOIN_SKIRMISH);

    if (teamId == 0)
    {
        // ⚠️ 金额那一栏旧代码直接喂 `int32` 配置值; 这里同样做了上面的非负规范化。
        uint32 const costs = cfg.costs > 0 ? uint32(cfg.costs) : 0u;

        AddGossipItemFor(&player, GOSSIP_ICON_CHAT, "创建1V1竞技场队伍", GOSSIP_SENDER_MAIN,
            ARENA1V1_ACTION_CREATE_TEAM,
            "请在兑换验证码中输入你想创建的战队名\n\n是否花费以下货币创建战队\n\n你确定吗?",
            costs, true);
    }
    else
    {
        if (!queued)
        {
            AddGossipItemFor(&player, GOSSIP_ICON_CHAT, "加入1V1竞技场(竞技赛)", GOSSIP_SENDER_MAIN,
                ARENA1V1_ACTION_JOIN_RATED);
            AddGossipItemFor(&player, GOSSIP_ICON_CHAT, "删除你的竞技场队伍", GOSSIP_SENDER_MAIN,
                ARENA1V1_ACTION_DISBAND_TEAM, "你确定吗?\n\n删除后所有1v1数据全部清理!!!", 0, false);
        }

        AddGossipItemFor(&player, GOSSIP_ICON_CHAT, "查阅1V1竞技场统计数据", GOSSIP_SENDER_MAIN,
            ARENA1V1_ACTION_STATISTICS);
    }

    SendGossipMenuFor(&player, ARENA1V1_GOSSIP_TEXT_ID, creature.GetGUID());
}

bool Arena1v1::CreateTeam(Player& player, std::string const& teamName) const
{
    // ⚠️ `ARENA1V1_TEAM_SLOT` 之所以能直接当槽位用, 是因为 `RegisterArenaTypesOnce` 已经把它
    //    写进 `ArenaTeam::ArenaSlotByType[1v1]` ⇒ 核心内部的 `ArenaTeam::GetSlot()` 也认这个值。
    //    旧 `CreateArenateam:139-141` 那个 `slot == 0` 判据因此恒成立 false(1v1 → 槽 2), 不迁移。
    if (player.GetArenaTeamId(ARENA1V1_TEAM_SLOT))
    {
        // 这里同时也是"已经有 5v5 队伍"时的出口(两个类型共用槽位 2, 见 Arena1v1.h)。
        player.GetSession()->SendArenaTeamCommandResult(ERR_ARENA_TEAM_CREATE_S, player.GetName(), "",
            ERR_ALREADY_IN_ARENA_TEAM);
        return false;
    }

    ArenaTeam* arenaTeam = new ArenaTeam();

    if (!arenaTeam->Create(player.GetGUID(), ARENA1V1_TEAM_TYPE, teamName, ARENA1V1_EMBLEM_BACKGROUND_COLOR,
            ARENA1V1_EMBLEM_STYLE, ARENA1V1_EMBLEM_COLOR, ARENA1V1_EMBLEM_BORDER_STYLE,
            ARENA1V1_EMBLEM_BORDER_COLOR))
    {
        delete arenaTeam;
        return false;
    }

    sArenaTeamMgr->AddArenaTeam(arenaTeam);

    // ⚠️ 这一句在今天的任何一个核心里都是**无效的**: `ArenaTeam::Create` 内部已经把队长加进来了,
    //    `AddMember` 的"已拥有同类型战队"守卫会把它挡掉(旧核心也是这两行)⇒ 只剩一条 ERROR 日志。
    //    逐字保留 —— 删掉它除了少一条日志外什么也不改变, 但会让读者误以为"这里少了什么"。
    arenaTeam->AddMember(player.GetGUID());

    ChatHandler(player.GetSession()).SendSysMessage("竞技场队伍创建完成!");
    return true;
}

Arena1v1JoinResult Arena1v1::JoinQueue(Player& player, bool rated, Arena1v1Config const& cfg) const
{
    // 下面每一步都与旧 `JoinQueueArena`(npc_arena1v1.cpp:47-131)同序 ——
    // 旧代码把所有失败都捆成一个 `false`, 本实现按**同一个顺序**返回具体原因(只用于日志)。
    if (!IsLevelAllowed(player, cfg))
        return Arena1v1JoinResult::LevelTooLow;

    if (player.InBattleground())
        return Arena1v1JoinResult::AlreadyInBattleground;

    Battleground* bg = sBattlegroundMgr->GetBattlegroundTemplate(BATTLEGROUND_AA);
    if (!bg)
        return Arena1v1JoinResult::NoTemplate;

    if (sDisableMgr->IsDisabledFor(DISABLE_TYPE_BATTLEGROUND, BATTLEGROUND_AA, nullptr))
    {
        ChatHandler(player.GetSession()).PSendSysMessage(LANG_ARENA_DISABLED);
        return Arena1v1JoinResult::ArenaDisabled;
    }

    BattlegroundTypeId const  bgTypeId      = bg->GetBgTypeID();
    BattlegroundQueueTypeId const queueTypeId = BattlegroundQueueTypeId(ARENA1V1_QUEUE_ID);
    PvPDifficultyEntry const* bracketEntry  = GetBattlegroundBracketByLevel(bg->GetMapId(), player.GetLevel());
    if (!bracketEntry)
        return Arena1v1JoinResult::NoBracket;

    if (player.GetBattlegroundQueueIndex(queueTypeId) < PLAYER_MAX_BATTLEGROUND_QUEUES)
        return Arena1v1JoinResult::AlreadyQueued;

    if (!player.HasFreeBattlegroundQueueId())
        return Arena1v1JoinResult::NoFreeQueueSlot;

    uint32 ateamId          = 0;
    uint32 arenaRating      = 0;
    uint32 matchmakerRating = 0;

    if (rated)
    {
        ateamId = player.GetArenaTeamId(ARENA1V1_TEAM_SLOT);

        ArenaTeam* arenaTeam = sArenaTeamMgr->GetArenaTeamById(ateamId);
        if (!arenaTeam)
        {
            player.GetSession()->SendNotInArenaTeamPacket(ARENA1V1_ARENA_TYPE);
            return Arena1v1JoinResult::NoArenaTeam;
        }

        arenaRating      = arenaTeam->GetRating();
        matchmakerRating = arenaRating;

        // 旧 `JoinQueueArena:112-113`: 0 分战队按 1 分进撮合, 避免被当成"没分数的队伍"。
        if (arenaRating <= 0)
            arenaRating = 1;
    }

    BattlegroundQueue& bgQueue = sBattlegroundMgr->GetBattlegroundQueue(queueTypeId);

    // ⚠️ 旧 `JoinQueueArena:117` 给的是**模板 BG** 置 Rated —— 这是作用在共享 template 上的。
    //    核心 `CreateNewBattleground` 之后会用真正的实例再设一次, 所以这一句实际只是"顺带",
    //    逐字保留(省略它会改变 template 对象的状态, 虽然暂时没有其它读者)。
    bg->SetRated(rated);

    // 新版 `AddGroup` 比旧核心多了两个形参(队列所属的 bgTypeId / 上一组对手),
    //   剩下的实参顺序与旧 `JoinQueueArena:119` 完全一致。
    GroupQueueInfo* ginfo = bgQueue.AddGroup(&player, nullptr, bgTypeId, bracketEntry, ARENA1V1_ARENA_TYPE,
        rated, false, arenaRating, matchmakerRating, ateamId);

    uint32 const avgTime   = bgQueue.GetAverageQueueWaitTime(ginfo);
    uint32 const queueSlot = player.AddBattlegroundQueueId(queueTypeId);

    WorldPacket data;
    sBattlegroundMgr->BuildBattlegroundStatusPacket(&data, bg, queueSlot, STATUS_WAIT_QUEUE, avgTime, 0,
        ARENA1V1_ARENA_TYPE, TEAM_NEUTRAL, rated);
    player.GetSession()->SendPacket(&data);

    if (ateamId)
    {
        // 旧 `sBattlegroundMgr->ScheduleArenaQueueUpdate(ateamId, bgQueueTypeId, bracketId)`
        // ⇒ 新核心没有 `ScheduleArenaQueueUpdate`, 与之对应的是 `ScheduleQueueUpdate`, 且第一个
        //    形参从"战队 id"换成了"撮合分"。这里照新核心自己的竞技场入场那条路径
        //    (`BattleGroundHandler.cpp:925`)写, 语义 = "让这个队列马上去撮合一次"。
        sBattlegroundMgr->ScheduleQueueUpdate(matchmakerRating, ARENA1V1_ARENA_TYPE, queueTypeId, bgTypeId,
            bracketEntry->GetBracketId());
    }

    return Arena1v1JoinResult::Ok;
}

void Arena1v1::LeaveQueue(Player& player) const
{
    // 旧 `case 3` 的做法: 手工拼一个 CMSG_BATTLEFIELD_PORT 再喂给处理器(action = 0 ⇒ 离队)。
    // 这样做的好处是"离队"这一整套后续动作(队列清理 / 状态包 / 冷却)与玩家自己点取消完全同路。
    WorldPacket data(CMSG_BATTLEFIELD_PORT);
    data << uint8(ARENA1V1_ARENA_TYPE);
    data << uint8(0);                          // unk2
    data << uint32(BATTLEGROUND_AA);
    data << uint16(0);                         // unk
    data << uint8(0);                          // action: 0 = 离队, 1 = 入场

    player.GetSession()->HandleBattleFieldPortOpcode(data);
}

void Arena1v1::DisbandTeam(Player& player) const
{
    // 旧 `case 5` 同样手工拼 CMSG_ARENA_TEAM_LEAVE(包体只有一个战队 id)。
    WorldPacket data(CMSG_ARENA_TEAM_LEAVE);
    data << uint32(player.GetArenaTeamId(ARENA1V1_TEAM_SLOT));

    player.GetSession()->HandleArenaTeamLeaveOpcode(data);
}

void Arena1v1::SendStats(Player& player) const
{
    ArenaTeam* arenaTeam = sArenaTeamMgr->GetArenaTeamById(player.GetArenaTeamId(ARENA1V1_TEAM_SLOT));
    if (!arenaTeam)
        return;

    ArenaTeamStats const& stats = arenaTeam->GetStats();

    // ⚠️ `CoreString::Format` 用的是**静态缓冲**(mod-zh-base `MyString.cpp:31`)⇒ 必须立刻拷出来。
    // ⚠️ 参数顺序必须与配表里的占位符顺序一致 —— 旧 `npc_arena1v1.cpp:352` 逐字搬到这里。
    std::string text(sString->Format(sString->GetText(ARENA1V1_STATS_TEXT_ID), arenaTeam->GetName().c_str(),
        stats.Rating, stats.Rank, stats.SeasonGames, stats.SeasonWins, stats.WeekGames, stats.WeekWins));

    sString->Replace(text, "@", "\n");

    // ⚠️ 旧核心用的是 `PSendSysMessage(text)` —— 文案来自**运营配表**, 里面若出现格式占位符就会被
    //    当成格式串解析 ⇒ 本实现用 `SendSysMessage`(只回显, 不解析), 见 Arena1v1.h 缺陷 [2]。
    ChatHandler(player.GetSession()).SendSysMessage(text);
}
