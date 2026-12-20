#include "Stage.h"

#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "Chat.h"
#include "Creature.h"
#include "CreatureAI.h"
#include "DatabaseEnv.h"
#include "GameEventMgr.h"
#include "Log.h"
#include "Map.h"
#include "Player.h"
#include "QueryResult.h"
#include "ScriptedGossip.h"
#include "Switch.h"

// ==================================================================================================
// 闯关模式 (Stage) —— 序位 46 的数据层 + 业务层
//
// 旧核心: xiaohuaiazcore/src/server/scripts/Custom/Challenge/stage.cpp(198 行)
//         (同目录的 challenge.cpp 是"挑战模式", 见 Challenge.h / Challenge.cpp)
//
// 本文件**不含**任何核心钩子: AI(`StageNPCAI`)与两个脚本类都在 StageHooks.cpp
// (与序位 42–45 的 "业务 .cpp / 钩子 Hooks.cpp" 分工一致)。
//
// 与旧实现的差异(逐条对应 Stage.h 文件头的 [已知差异]):
//   1) `Creature::stage` / `Creature::summonsClear` 两个自定义字段 → 本模块自管的 `_creatureState`;
//   2) 表名只保留中文分支(`_副本_闯关模式`; 旧英文名 `_stage` 不迁移);
//   3) `me->MonsterSay(...)` → `Unit::Say(std::string_view, Language, ...)`(在 StageHooks.cpp);
//   4) gossip 改用新核心 API(`AddGossipItemFor` / `SendGossipMenuFor` / `CloseGossipMenuFor`),
//      但**面板内容与 action 值逐字保留**(`GOSSIP_ACTION_INFO_DEF` / `+1`);
//   5) `Switch` 的取值改用 base 已经封装好的 `GetValueByIndex`(就是旧的
//      `atoi(GetFlagByIndex(...).c_str())`, 见 Switch.cpp:121)。
// ==================================================================================================

// --------------------------------------------------------------------------------------------------
// 装载(旧 DataLoader.cpp:226 sStage->Load())
// --------------------------------------------------------------------------------------------------
void Stage::Load()
{
    std::lock_guard<std::mutex> guard(_dataMutex);

    _stageVec.clear();

    // 旧核心双分支(stage.cpp:10-14):
    //   中文 `SELECT 关卡ID,召唤生物组ID,通关召唤物体ID,菜单文本 FROM _副本_闯关模式`
    //   英文 `SELECT stageRank,summonsGroupId,rewGobId,description FROM _stage`
    // 线上库跑在 CONFIG_ZHCN_DB = true 下 ⇒ 真实表名是中文那个; 本模块**只按中文名读写**
    // (英文表 `_stage` 不迁移, 线上未使用)。
    // 列序即"位置契约": 旧核心用 fields[0..3] 按位置取值, 与 sql/base 的建表列序逐字一致
    // (apps/verify_module.py 第 [6] 项会双向核对)。
    if (QueryResult result = WorldDatabase.Query(
            //  0       1              2               3
            "SELECT 关卡ID, 召唤生物组ID, 通关召唤物体ID, 菜单文本 FROM `_副本_闯关模式`"))
    {
        do
        {
            Field* fields = result->Fetch();

            StageTemplate temp;
            temp.stageRank          = fields[0].Get<uint32>();
            temp.summonsGroupId     = fields[1].Get<uint32>();
            temp.rewardGameobjectId = fields[2].Get<uint32>();
            temp.description        = fields[3].Get<std::string>();

            _stageVec.push_back(std::move(temp));
        } while (result->NextRow());

        LOG_INFO("server.loading", ">> 已装载 {} 条闯关模式配置。", _stageVec.size());
    }
    else
        // ⚠️ 本分支**只在"表存在但 0 行"时**才会走到 —— 表**不存在**时 `MySQLConnection::_HandleMySQLErrno`
        //   对 `ER_NO_SUCH_TABLE` 会 `LOG_FATAL + ABORT()` **直接终止进程**(2026-09-22 定案) ⇒ worldserver 起不来。
        LOG_INFO("server.loading", ">> `_副本_闯关模式` 表内无数据, 序位 46 的闯关模式不生效。");
}

// **调用方需持 `_dataMutex`**(旧 3 个 getter 的公共部分: 取第一个命中项)
StageTemplate const* Stage::FindTemplate(uint32 stage) const
{
    for (StageTemplate const& temp : _stageVec)
        if (stage == temp.stageRank)
            return &temp;

    return nullptr;
}

// --------------------------------------------------------------------------------------------------
// 配置查询(旧 GetSumId / GetGobId / GetDescription)
// --------------------------------------------------------------------------------------------------
uint32 Stage::GetSumId(uint32 stage) const
{
    std::lock_guard<std::mutex> guard(_dataMutex);

    StageTemplate const* temp = FindTemplate(stage);
    // ⚠️ 旧核心查不到时返回 **1**(不是 0) ⇒ "配置里没有这个关卡"会去召唤第 1 组。
    //    看着像笔误但是活代码, 逐字保留(见 Stage.h [已知差异 5])。
    return temp ? temp->summonsGroupId : 1;
}

uint32 Stage::GetGobId(uint32 stage) const
{
    std::lock_guard<std::mutex> guard(_dataMutex);

    StageTemplate const* temp = FindTemplate(stage);
    return temp ? temp->rewardGameobjectId : 0;
}

std::string Stage::GetDescription(uint32 stage) const
{
    std::lock_guard<std::mutex> guard(_dataMutex);

    StageTemplate const* temp = FindTemplate(stage);
    return temp ? temp->description : std::string();
}

// --------------------------------------------------------------------------------------------------
// 逐生物状态(旧 `Creature::stage` / `Creature::summonsClear`)
// --------------------------------------------------------------------------------------------------
// **调用方需持 `_stateMutex`**
Stage::CreatureState& Stage::GetOrCreateState(Creature* creature)
{
    return _creatureState[creature];
}

Stage::CreatureState Stage::GetCreatureState(Creature* creature) const
{
    if (!creature)
        return CreatureState();

    std::lock_guard<std::mutex> guard(_stateMutex);

    // 查不到就返回默认值 `{1, true}` —— 与旧核心"`Creature::Respawn()` 里
    // `AI()->Reset()` 之后"的取值一致, 所以即使 `Reset()` 没被调到也不会走样(见 Stage.h [1])。
    auto const itr = _creatureState.find(creature);
    return itr != _creatureState.end() ? itr->second : CreatureState();
}

void Stage::SetCreatureStage(Creature* creature, uint32 stage)
{
    if (!creature)
        return;

    std::lock_guard<std::mutex> guard(_stateMutex);
    GetOrCreateState(creature).stage = stage;
}

void Stage::SetCreatureSummonsClear(Creature* creature, bool clear)
{
    if (!creature)
        return;

    std::lock_guard<std::mutex> guard(_stateMutex);
    GetOrCreateState(creature).summonsClear = clear;
}

void Stage::ResetCreatureState(Creature* creature)
{
    if (!creature)
        return;

    std::lock_guard<std::mutex> guard(_stateMutex);

    CreatureState& state = GetOrCreateState(creature);
    state.stage         = 1;
    state.summonsClear  = true;
}

void Stage::OnCreatureRemoveWorld(Creature* creature)
{
    if (!creature)
        return;

    // 新架构新增的一步: 旧核心状态挂在 Creature 对象上、随对象销毁;
    // 本模块按 `Creature*` 索引 ⇒ 必须显式 erase, 否则地址被新建生物复用时
    // 新生物会"继承"上一只的关卡进度(与序位 43 的 `_lastMap` / Deadline 的 `_states` 同理)。
    std::lock_guard<std::mutex> guard(_stateMutex);
    _creatureState.erase(creature);
}

// --------------------------------------------------------------------------------------------------
// 对话 NPC(旧 StageNPC::OnGossipHello, stage.cpp:73-95)
// --------------------------------------------------------------------------------------------------
bool Stage::OnGossipHello(Player* player, Creature* creature)
{
    if (!player || !creature)
        return false;

    ClearGossipMenuFor(player);

    // 旧 stage.cpp:77 `uint32 eventid = atoi(sSwitch->GetFlagByIndex(ST_STAGE, 1).c_str());`
    //   ⚠️ `GetFlagByIndex` 是 **1 基**索引(`return vec[index - 1]`, Switch.cpp:110)
    //      ⇒ 这里的 `1` = Switch 配置串的第 1 个字段。逐字保留。
    int32 const eventid = sSwitch->GetValueByIndex(ST_STAGE, 1);

    // 旧 stage.cpp:79 `if (eventid != 0 && !sGameEventMgr->IsActiveEvent(eventid))`
    //   提示后 `return false`(旧语义 = "本脚本不接管这个对话") ⇒ 新核心同样返回 false,
    //   让核心继续走它自己的默认对话(与旧核心"脚本没处理 -> 核心默认流程"一致)。
    if (eventid != 0 && !sGameEventMgr->IsActiveEvent(uint16(eventid)))
    {
        ChatHandler(player->GetSession()).PSendSysMessage("{}", "当前时间不允许挑战！");
        return false;
    }

    CreatureState const state = GetCreatureState(creature);

    // 旧 stage.cpp:85 `if (creature->summonsClear && creature->stage <= StageVec.size())`
    //   ⚠️ 尺寸在**锁内**取(下面还要用它拼菜单文本), 与 `GetCreatureState` 是两把不同的锁,
    //      但两者都是叶子调用、无回调 ⇒ 顺序无风险(见 Stage.h ★ 线程安全第 3 条)。
    uint32 stageCount = 0;
    {
        std::lock_guard<std::mutex> guard(_dataMutex);
        stageCount = uint32(_stageVec.size());
    }

    if (state.summonsClear && state.stage <= stageCount)
    {
        std::ostringstream oss;
        oss << "挑战等级:" << state.stage;

        // 旧 `player->ADD_GOSSIP_ITEM(GOSSIP_ICON_CHAT, oss.str(), creature->stage, GOSSIP_ACTION_INFO_DEF + 1)`
        //   ⇒ 新 5 参版 `AddGossipItemFor(player, icon, text, sender, action)` 逐位对应
        //     (sender = 旧第 3 参 = creature->stage)。
        AddGossipItemFor(player, GOSSIP_ICON_CHAT, oss.str(), state.stage, GOSSIP_ACTION_INFO_DEF + 1);

        // 旧 `player->ADD_GOSSIP_ITEM(GOSSIP_ICON_CHAT, sStage->GetDescription(creature->stage),
        //                             creature->stage, GOSSIP_ACTION_INFO_DEF)`
        AddGossipItemFor(player, GOSSIP_ICON_CHAT, GetDescription(state.stage), state.stage,
                         GOSSIP_ACTION_INFO_DEF);
    }

    // 旧 `player->SEND_GOSSIP_MENU(DEFAULT_GOSSIP_MESSAGE, creature->GetGUID());`
    //   ⚠️ 即使上面没加任何条目(不能挑战 / 关卡数超了)也要发一次菜单 —— 逐字保留。
    SendGossipMenuFor(player, uint32(DEFAULT_GOSSIP_MESSAGE), creature->GetGUID());

    return true;
}

// --------------------------------------------------------------------------------------------------
// 对话回执(旧 StageNPC::OnGossipSelect, stage.cpp:97-108)
// --------------------------------------------------------------------------------------------------
bool Stage::OnGossipSelect(Player* player, Creature* creature, uint32 /*sender*/, uint32 action)
{
    if (!player || !creature)
        return false;

    // 旧 stage.cpp:99-103: `action == GOSSIP_ACTION_INFO_DEF + 1` ⇒ 只是**重新弹一次菜单**
    //   (等于"刷新"); 不做任何召唤。逐字保留。
    if (action == GOSSIP_ACTION_INFO_DEF + 1)
    {
        OnGossipHello(player, creature);
        return true;
    }

    // 旧 stage.cpp:104-106:
    //     creature->SummonCreatureGroup(sStage->GetSumId(creature->stage));
    //     creature->summonsClear = false;
    //     player->CLOSE_GOSSIP_MENU();
    //   ⚠️ 没有 `sender` 校验(同 Challenge.h [已知差异 7]) —— 逐字保留。
    //   ⚠️ `WorldObject::SummonCreatureGroup(uint8 group, ...)` 的形参是 uint8 ⇒ 显式收窄
    //      (旧核心是隐式转换, 结果相同)。
    CreatureState const state = GetCreatureState(creature);

    creature->SummonCreatureGroup(uint8(GetSumId(state.stage)));
    SetCreatureSummonsClear(creature, false);

    // 旧 `player->CLOSE_GOSSIP_MENU()` → 新核心的 `CloseGossipMenuFor(player)`
    CloseGossipMenuFor(player);

    return true;
}

// --------------------------------------------------------------------------------------------------
// 进图(旧 StagePlayerScript::OnMapChanged, stage.cpp:164-191)
// --------------------------------------------------------------------------------------------------
void Stage::OnPlayerMapChanged(Player* player)
{
    if (!player)
        return;

    // 旧 stage.cpp:166 `uint32 mapId = atoi(sSwitch->GetFlagByIndex(ST_STAGE, 2).c_str());`
    //   ⇒ 第 2 个字段 = "闯关地图"的地图 ID。0 = 未配置(下面必然 return)。
    uint32 const mapId = uint32(sSwitch->GetValueByIndex(ST_STAGE, 2));

    if (player->GetMapId() != mapId)
        return;

    // 旧 stage.cpp:171 `uint32 size = atoi(sSwitch->GetFlagByIndex(ST_STAGE, 4).c_str());`
    //   第 4 个字段 = 人数上限。
    //   ⚠️ 旧核心把 `atoi` 的结果直接存进 uint32 ⇒ 配置写成负数时会变成一个巨大的上限(等于放行)。
    //      逐字保留这个收窄(见 Stage.h [已知差异 6])。
    uint32 const size = uint32(sSwitch->GetValueByIndex(ST_STAGE, 4));

    Map* map = player->GetMap();
    if (!map)
        return;

    uint32 const count = map->GetPlayersCountExceptGMs();

    if (count > size)
    {
        // 旧 stage.cpp:179 `player->RepopAtGraveyard(); return;`
        //   超员 ⇒ 直接送回墓地(拒绝进入)。
        player->RepopAtGraveyard();
        return;
    }

    if (count != 1)
        return;

    // 旧 stage.cpp:185-188: 场上只剩自己 ⇒ 把关卡台 NPC 的 AI 重置(回到第 1 关)。
    //   第 3 个字段 = 关卡台 NPC 的 creature_template.entry。
    //   ⚠️ `FindNearestCreature(entry, range, alive = true)` 的默认值调优与旧核心一致。
    uint32 const npcId = uint32(sSwitch->GetValueByIndex(ST_STAGE, 3));

    if (Creature* creature = player->FindNearestCreature(npcId, 150.0f))
        creature->AI()->Reset();
}
