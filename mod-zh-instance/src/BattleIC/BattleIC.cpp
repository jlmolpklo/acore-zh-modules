#include "BattleIC.h"

#include <algorithm>
#include <cmath>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "BattlegroundIC.h"
#include "Chat.h"
#include "Common.h"
#include "CommonFunc.h"
#include "Creature.h"
#include "GameObject.h"
#include "Map.h"
#include "ObjectAccessor.h"
#include "Player.h"
#include "Position.h"
#include "Reward.h"
#include "Transport.h"
#include "TransportMgr.h"
#include "Unit.h"
#include "WorldPacket.h"

// 本组件复用 47a 落在 CustomEvent.h 里的 `BGIC_EVENT_ID` / `BGIC_EVENT_MAP` /
// `BGIC_SSS_REWARD_ID` / `BGIC_REWARD_ID` / `BGIC_DISPLAY_MAX` / `BGIC_STOP_KILLS`
// (逐字取自旧 `Event.h:22-27`), 以及 `sEvent`(`CustomEvent::instance()` —— 旧 `BGIC::UpdateSpawn()`
// 调 `sEvent->GetTelePos()` 取召唤坐标)。
#include "../CustomEvent/CustomEvent.h"

// ==================================================================================================
// 关闭态说明(与 .h 文件头呼应, 这里是"落地时怎么处理"的结论)
//
// 旧核心 `BGIC_EVENT_ID = 0`, 使 `_Map` 永远为 nullptr ⇒ `Valid()` 恒 false, 于是:
//   - `Unit::SetHealth` / `Unit::Kill` / `Spell::CheckCast` 三处核心侵入在线上**全是空操作**;
//   - `AcceptInvitation` / `Stop` / `UpdateSpawn` 三个入口**全部不可达**;
//   - 只剩 `BGICPlayerScript` 的两个击杀钩子会走到 `OnPVPKill` / `OnCreatureKill`, 而它们
//     除了 `InWar()` 这一层判定(只看地图号, 不看 `_Map`)之外, 其余每一步都作用在空容器上。
//
// ⇒ 本次迁移**逐字复刻**这份关闭态, 不"顺手打开"它(打开需要把 `BGIC_EVENT_ID` 改成真实事件号,
//   那是**运营/策划决策**, 不是缺陷修复 —— 与"旧核心缺陷直接修"的授权是两件事)。
//   唯一遗留的可观测行为(628 地图上 PVP 死亡生成箱子)保持原样。
// ==================================================================================================

namespace
{
    // 旧 `pl->GetGUID()`(uint64) → 本项目统一用低 GUID 索引 + `FindPlayerByLowGUID` 解析
    // (与 47a 的 `_playerData` 同款, 见 CustomEvent.cpp:954)。
    uint32 LowGuidOf(Player* player)
    {
        return player ? player->GetGUID().GetCounter() : 0;
    }

    // 旧 `BattleIC.cpp:9-12` 的 `BGICSort`: 按 kills 降序。
    bool BGICSort(std::pair<uint32, BGICPlayerScore> const& x, std::pair<uint32, BGICPlayerScore> const& y)
    {
        return x.second.kills > y.second.kills;
    }

    // 旧 `BattleIC.cpp:14-20` 的 `BGICSortMapByValue`(逐字: 先拷进 vector 再排序)。
    void BGICSortMapByValue(std::unordered_map<uint32, BGICPlayerScore>& tMap,
                            std::vector<std::pair<uint32, BGICPlayerScore>>& tVector)
    {
        for (auto curr = tMap.begin(); curr != tMap.end(); curr++)
            tVector.push_back(std::make_pair(curr->first, curr->second));

        std::sort(tVector.begin(), tVector.end(), BGICSort);
    }
}

void BGIC::InitParams(uint32 eventId, Map* map)
{
    std::lock_guard<std::recursive_mutex> guard(_stateMutex);

    if (eventId != BGIC_EVENT_ID)
        return;

    if (!map || map->GetId() != BGIC_EVENT_MAP)
        return;

    _Map = map;

    // 旧核心 110..475(含两端) 共 366 个候选坐标位。
    for (uint32 i = 110; i <= 475; i++)
        _PosionNpcPosVec.push_back(i);

    _DieLootItemMap.insert(std::make_pair(25, 100));

    // 旧核心写法是 `if (gunshipHorde = sTransportMgr->CreateTransport(...))`(赋值当条件),
    // 语义相同但会触发 `-Wparentheses`; 拆成两句, 行为不变。
    gunshipHorde = sTransportMgr->CreateTransport(GO_HORDE_GUNSHIP);
    if (gunshipHorde)
        gunshipHorde->EnableMovement(true);

    gunshipAlliance = sTransportMgr->CreateTransport(GO_ALLIANCE_GUNSHIP);
    if (gunshipAlliance)
        gunshipAlliance->EnableMovement(true);
}

void BGIC::Reset()
{
    std::lock_guard<std::recursive_mutex> guard(_stateMutex);

    _Timer = 0;
    _SpawnUpdateTimer = 0;
    _PosionNpcPosVec.clear();
    _ChestGobPosVec.clear();
    _DieLootItemMap.clear();
    _PlayersMap.clear();

    if (gunshipHorde)
    {
        gunshipHorde->CleanupsBeforeDelete();
        gunshipHorde->AddObjectToRemoveList();
        gunshipHorde = nullptr;
    }

    if (gunshipAlliance)
    {
        gunshipAlliance->CleanupsBeforeDelete();
        gunshipAlliance->AddObjectToRemoveList();
        gunshipAlliance = nullptr;
    }

    if (_Map)
        for (auto itr = _PoisonNpcGUIDVec.begin(); itr != _PoisonNpcGUIDVec.end(); itr++)
            if (Creature* c = _Map->GetCreature(*itr))
                c->RemoveFromWorld();

    // ★ 已修复的旧核心缺陷 (3): `_PoisonNpcGUIDVec` 从不清空
    //   旧行为: `Reset()` 清掉了 `_PosionNpcPosVec` / `_ChestGobPosVec` / `_DieLootItemMap` /
    //           `_PlayersMap`, 唯独漏掉 `_PoisonNpcGUIDVec` ⇒ 上一轮召唤的剧毒 NPC 的 GUID
    //           一直留在表里, 下一轮 `Reset()` 又逐个 `GetCreature()` 查一遍(返回 nullptr, 无害),
    //           容器无界增长(单轮上限 366 条)。
    //   修复: 在**移除循环之后**清空。⚠️ 顺序不能反 —— 这些 NPC 是
    //         `TEMPSUMMON_MANUAL_DESPAWN`(旧核心把自动 despawn 的时间参数注释掉了), 不会自己
    //         消失, 清空早了就再也没人回收它们, 会永久留在世界里。
    //   影响面: 关闭态下不可达; 启用后行为不变(只是内存有界)。回退: 删掉下面这一行。
    _PoisonNpcGUIDVec.clear();

    _Map = nullptr;
}

void BGIC::UpdateSpawn(uint32 diff)
{
    std::lock_guard<std::recursive_mutex> guard(_stateMutex);

    if (!_Map)
        return;

    _Timer += diff;

    if (_Timer < IN_MILLISECONDS)
        return;

    _Timer = 0;
    _SpawnUpdateTimer += 1;

    if (!_PosionNpcPosVec.empty())
    {
        uint32 i = urand(0, _PosionNpcPosVec.size() - 1);
        uint32 posId = _PosionNpcPosVec[i];
        _PosionNpcPosVec.erase(_PosionNpcPosVec.begin() + i);

        uint32 mapId = 0;
        float x = 0.0f;
        float y = 0.0f;
        float z = 0.0f;
        float o = 0.0f;
        sEvent->GetTelePos(posId, mapId, x, y, z, o);

        if (mapId != 0)
        {
            Position pos;
            pos.Relocate(x, y, z, o);

            // 旧核心把自动 despawn 的参数注释掉了 ⇒ 用默认 `TEMPSUMMON_MANUAL_DESPAWN`,
            // 由 `Reset()` 的移除循环负责回收(见缺陷 (3))。
            if (Creature* c = _Map->SummonCreature(BGIC_NPC_POSION, pos))
                _PoisonNpcGUIDVec.push_back(c->GetGUID());
        }
    }
}

void BGIC::AddPlayer(Player* pl)
{
    std::lock_guard<std::recursive_mutex> guard(_stateMutex);

    BGICPlayerScore Temp;
    Temp.kills = 0;
    Temp.killeds = 0;

    _PlayersMap.insert(std::make_pair(LowGuidOf(pl), Temp));

    InitPlayer(pl);
    TeleToShip(pl);
    SetHealth(nullptr, pl, BGIC_HEALTH_MAX);
}

void BGIC::RemovePlayer(Player* pl)
{
    std::lock_guard<std::recursive_mutex> guard(_stateMutex);

    auto itr = _PlayersMap.find(LowGuidOf(pl));

    if (itr != _PlayersMap.end())
    {
        _PlayersMap.erase(itr);

        ChatHandler(pl->GetSession()).PSendSysMessage(std::string_view("你已经离开吃鸡战场！"));
        ResetPlayer(pl);
    }
}

void BGIC::InitPlayer(Player* pl)
{
    // 旧核心这里整个函数体都被注释掉了(复活 + 把血量拉到 1000 的那两段), 是一个**空实现**。
    // 逐字保留成空实现 —— 不要"顺手补全", 因为真正管血量的是 `SetHealth()` + 核心那两处
    // 被 `Valid()` 挡住的侵入点(见 .h 文件头)。
    (void)pl;
}

void BGIC::ResetPlayer(Player* pl)
{
    std::lock_guard<std::recursive_mutex> guard(_stateMutex);

    if (!pl->IsAlive())
    {
        pl->ResurrectPlayer(1.0f);
        pl->SpawnCorpseBones();
    }

    pl->UpdateMaxHealth();
}

void BGIC::TeleToShip(Player* pl)
{
    std::lock_guard<std::recursive_mutex> guard(_stateMutex);

    uint32 random = urand(TEAM_ALLIANCE, TEAM_HORDE);

    MotionTransport* transport = random == TEAM_ALLIANCE ? gunshipAlliance : gunshipHorde;
    float x = BG_IC_HangarTrigger[random].GetPositionX();
    float y = BG_IC_HangarTrigger[random].GetPositionY();
    float z = BG_IC_HangarTrigger[random].GetPositionZ();

    if (transport)
    {
        // ⚠️ 新核心的 `CalculatePassengerPosition` 多一个 `float* o = nullptr` 形参(默认值),
        //    旧核心是 3 参 ⇒ 这里保持 3 参调用, 语义不变。
        transport->CalculatePassengerPosition(x, y, z);
        pl->TeleportTo(pl->GetMapId(), x, y, z + 1.0f, pl->GetOrientation(), TELE_TO_NOT_LEAVE_TRANSPORT);
        transport->AddPassenger(pl, true);
    }
}

void BGIC::OnPVPKill(Player* killer, Player* victim)
{
    std::lock_guard<std::recursive_mutex> guard(_stateMutex);

    if (!InWar(killer) || !InWar(victim))
        return;

    std::string text = "吃鸡战场:" + sCF->GetNameLink(killer) + "击杀了" + sCF->GetNameLink(victim) + "!";

    // [不可表达] 旧核心这里还有一整段"打碎死者身上匹配的装备 → 塞进这个箱子"的逻辑:
    //     `chest->LootExtraItems.insert(std::make_pair(entry, 1))`
    //   —— 旧 `GameObject::LootExtraItems`(`GameObject.h:795`)由**核心**消费:
    //      `LootMgr.cpp:480-487` 在 `Loot::FillLoot()` 里逐条 `AddItem()`,
    //      `Player.cpp:9853` 在开箱时 `loot->LootExtraItems = go->LootExtraItems;`。
    //   新核心既没有 `GameObject::LootExtraItems` 字段, `Loot::FillLoot()` 也没有钩子 ⇒ **不可表达**。
    //   ⚠️ 关键判断: 只迁移"销毁装备"那一半是**危险的**(玩家装备被销毁却再也捡不回来) ⇒
    //      宁可**整段不迁移**。影响面为零: `_DieLootItemMap` 只由 `InitParams()` 填, 而关闭态下
    //      它永不执行 ⇒ 旧核心这段循环本来也一次都不会命中(见 features.txt [已知差异 2])。
    //   唯一保留下来的是"生成箱子"这一步(它是本组件在线上**唯一**的可观测行为)。
    victim->SummonGameObject(BGIC_GOB_KILL_CHEST, victim->GetPositionX(), victim->GetPositionY(),
                             victim->GetPositionZ(), 0, 0, 0, 0, 0, 0);

    SendScreenMessage(text);

    InitPlayer(victim);
    TeleToShip(victim);

    for (auto itr = _PlayersMap.begin(); itr != _PlayersMap.end(); itr++)
    {
        if (itr->first == LowGuidOf(victim))
            itr->second.killeds++;
        else if (itr->first == LowGuidOf(killer))
            itr->second.kills++;
    }
}

void BGIC::OnCreatureKill(Creature* creature, Player* victim)
{
    std::lock_guard<std::recursive_mutex> guard(_stateMutex);

    // ⚠️ 旧核心的 `creature` 参数在整个函数体里**从未被使用**(只用来匹配签名), 逐字保留。
    (void)creature;

    if (!InWar(victim))
        return;

    std::string text = "吃鸡战场:" + sCF->GetNameLink(victim) + "被剧毒吞噬!";

    // 同上: "打碎装备塞进箱子"那一半不可表达, 只保留生成箱子。
    victim->SummonGameObject(BGIC_GOB_KILL_CHEST, victim->GetPositionX(), victim->GetPositionY(),
                             victim->GetPositionZ(), 0, 0, 0, 0, 0, 0);

    SendScreenMessage(text);

    InitPlayer(victim);
    TeleToShip(victim);
}

void BGIC::SendScreenMessage(std::string text)
{
    std::lock_guard<std::recursive_mutex> guard(_stateMutex);

    if (text.empty())
        return;

    WorldPacket data;
    ChatHandler::BuildChatPacket(data, CHAT_MSG_RAID_BOSS_EMOTE, LANG_UNIVERSAL,
                                 static_cast<WorldObject const*>(nullptr),
                                 static_cast<WorldObject const*>(nullptr), text);

    for (auto itr = _PlayersMap.begin(); itr != _PlayersMap.end(); itr++)
        if (Player* pl = ObjectAccessor::FindPlayerByLowGUID(itr->first))
            if (WorldSession* session = pl->GetSession())
                session->SendPacket(&data);
}

void BGIC::CheckStop()
{
    std::lock_guard<std::recursive_mutex> guard(_stateMutex);

    uint32 max = 0;

    for (auto itr = _PlayersMap.begin(); itr != _PlayersMap.end(); itr++)
        // ⚠️ 旧核心这一层"必须能 FindPlayer 到"的守卫是**有意的**(下线的玩家不计入),
        //    逐字保留: 它决定了"最后一个在场者的击杀数"才会触发结束。
        if (ObjectAccessor::FindPlayerByLowGUID(itr->first))
            if (itr->second.kills >= max)
                max = itr->second.kills;

    if (max >= BGIC_STOP_KILLS)
        Stop();
}

void BGIC::Stop()
{
    std::lock_guard<std::recursive_mutex> guard(_stateMutex);

    // ★ 已修复的旧核心缺陷 (1): 排序结果被丢弃 ⇒ "吃鸡榜"顺序与吃鸡者归属都是随机的
    //   旧行为: 这里调了 `BGICSortMapByValue(_PlayersMap, tVector)`(把战绩按 kills 降序排好),
    //           然后**两个循环都去遍历 `_PlayersMap`**(unordered_map, 哈希序) ⇒
    //             ① "吃鸡榜"显示的是哈希序里的前 11 个人, 不是击杀榜;
    //             ② `itr == _PlayersMap.begin()` 判出的"吃鸡者"(拿 `BGIC_SSS_REWARD_ID`)其实是
    //                哈希序里的第一个人 —— 与击杀数无关。
    //   修复: 用排好序的 `tVector` 决定榜单顺序, 并把吃鸡者定为**排序后第一个仍在线的**玩家
    //         (旧核心也要求吃鸡者在线才会发奖, 这里保持这一点)。
    //   影响面: 关闭态下 `Stop()` 不可达(`CheckStop()` 要求 `_PlayersMap` 非空) ⇒ 线上零影响;
    //           启用后行为 = 作者写了排序函数又调用了它、显然的本意。
    //   回退: 把 `for (auto const& entry : tVector)` 换回 `_PlayersMap` 遍历, 并恢复
    //         `if (itr == _PlayersMap.begin())` 判吃鸡者。
    std::vector<std::pair<uint32, BGICPlayerScore>> tVector;
    BGICSortMapByValue(_PlayersMap, tVector);

    std::ostringstream oss;
    oss << "吃鸡榜\n\n";

    uint32 count = 0;

    // ⚠️ `count > BGIC_DISPLAY_MAX` 逐字保留(不是 `>=`): 旧核心这里会多显示 1 个名字。
    //    意图不明确(常量名说 10 却显示 11 个), 且只影响榜单多一行 ⇒ 只登记, 不修。
    for (auto const& entry : tVector)
    {
        if (count > BGIC_DISPLAY_MAX)
            break;

        if (Player* pl = ObjectAccessor::FindPlayerByLowGUID(entry.first))
        {
            count++;
            oss << sCF->GetNameLink(pl) << " - " << entry.second.kills << "\n";
        }
    }

    uint32 winnerGuid = 0;

    for (auto const& entry : tVector)
    {
        if (ObjectAccessor::FindPlayerByLowGUID(entry.first))
        {
            winnerGuid = entry.first;
            break;
        }
    }

    for (auto itr = _PlayersMap.begin(); itr != _PlayersMap.end(); itr++)
    {
        Player* pl = ObjectAccessor::FindPlayerByLowGUID(itr->first);

        if (!pl)
            continue;

        // ★ 已修复的旧核心缺陷 (2): `oss1` 未逐玩家重置
        //   旧行为: `oss1` 声明在两个循环之外且从不清空 ⇒ 第 N 个玩家收到的消息里叠着前
        //           N-1 个玩家的"你的个人战绩"行(越往后消息越长)。
        //   修复: 每个玩家一份全新的 `oss1`。
        //   影响面: 同缺陷 (1)(关闭态下不可达); 启用后行为 = 每人只看得到自己的战绩。
        //   回退: 把 `std::ostringstream oss1;` 移回函数开头。
        std::ostringstream oss1;

        if (itr->first == winnerGuid)
        {
            oss1 << "\n大吉大利，今晚吃鸡！\n";
            oss1 << "\n你的个人战绩" << " - " << itr->second.kills << "\n";
            sRew->Rew(pl, BGIC_SSS_REWARD_ID);
        }
        else
        {
            oss1 << "你的个人战绩" << " - " << itr->second.kills;
            sRew->Rew(pl, BGIC_REWARD_ID, itr->second.kills);
        }

        sCF->SendAcceptOrCancel(pl, 0, oss.str() + oss1.str());
    }

    Reset();
}

bool BGIC::InWar(Player* pl)
{
    // ⚠️ 本函数**不看 `_Map`、也不看 `Valid()`** —— 它只看"人在不在 628 地图上、在不在战场里"。
    //    这是旧核心的写法, 也是本组件关闭态下唯一还能返回 true 的判定 ⇒ 逐字保留。
    if (pl->GetMapId() != BGIC_EVENT_MAP)
        return false;

    if (pl->GetBattleground())
        return false;

    return true;
}

bool BGIC::Valid(Unit* caster)
{
    // 旧 `Unit.cpp:14387` / `:16558` / `Spell.cpp:6526` 三处核心侵入用的就是它。
    // 新核心不可表达(见 .h 文件头), 保留只为对照; `_Map` 在关闭态下恒为 nullptr ⇒ 恒 false。
    if (!caster || !_Map || _Map->GetId() != BGIC_EVENT_MAP || caster->GetTypeId() != TYPEID_PLAYER
        || caster->ToPlayer()->InBattleground() || caster->GetMapId() != BGIC_EVENT_MAP)
        return false;

    return true;
}

bool BGIC::IsAllowed(Unit* caster, uint32 spellId)
{
    if (!Valid(caster))
        return false;

    // 旧核心注释: "以下技能允许平静状态下使用" —— 但下面**没有任何实现**, 直接 `return false`。
    // 逐字保留(它使 `Spell.cpp:6526` 那处侵入变成双重死代码)。
    (void)spellId;
    return false;
}

void BGIC::SetHealth(Player* attacker, Player* victim, int32 val)
{
    std::lock_guard<std::recursive_mutex> guard(_stateMutex);

    if (attacker)
    {
        if (val <= 0)
        {
            OnPVPKill(attacker, victim);
            CheckStop();
            val = BGIC_HEALTH_MAX;
        }
    }

    if (val > BGIC_HEALTH_MAX)
        val = BGIC_HEALTH_MAX;

    // 旧核心直接写 `UNIT_FIELD_HEALTH` / `UNIT_FIELD_MAXHEALTH` 两个字段 —— 之所以能这么干,
    // 是因为 `Unit::SetHealth` 被 `sBGIC->Valid()` 挡住了(那处侵入不可表达, 见 .h 文件头)。
    // 新核心改用公开接口。⚠️ 这是"半截可表达": 新核心的 `SetHealth()` 会按**真实最大血量**夹取,
    //    不会像旧核心那样把上限压到 100。由于 `SetHealth()` 只由 `AddPlayer()` 调用、而
    //    `AddPlayer()` 在关闭态下不可达 ⇒ 影响面为零(登记在 features.txt [已知差异 3])。
    victim->SetHealth(uint32(val));
    victim->SetMaxHealth(BGIC_HEALTH_MAX);
}
