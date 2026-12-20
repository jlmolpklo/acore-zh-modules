#include "Scripts.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>

#include "Chat.h"
#include "Cell.h"
#include "CellImpl.h"
#include "CommonFunc.h"
#include "Creature.h"
#include "CreatureData.h"
#include "DatabaseEnv.h"
#include "GameObject.h"
#include "GridNotifiers.h"
#include "GridNotifiersImpl.h"
#include "Log.h"
#include "Map.h"
#include "MotionMaster.h"
#include "ObjectAccessor.h"
#include "ObjectGuid.h"
#include "ObjectMgr.h"
#include "Player.h"
#include "QueryResult.h"
#include "ScriptMgr.h"
#include "ScriptedCreature.h"
#include "SpellInfo.h"
#include "SpellMgr.h"
#include "Unit.h"
#include "WorldSession.h"
#include "WorldSessionMgr.h"

// ==================================================================================================
// 表驱动事件脚本引擎 (序位 12)
// 数据来源 (世界库):
//   `_自定义AI_物体` —— 物体被玩家使用时触发动作 (物体ID 或 负的 GUID 匹配)
//   `_自定义AI_生物` —— 生物事件脚本 (进入战斗/血量阈值/死亡等)
//   `_模板_坐标`     —— 共享传送点, 供 召唤/传送 动作复用
// ==================================================================================================

// 生物 AI 内部事件(不与 ActionVec 的事件 ID 冲突, ActionVec 从 2 开始)
constexpr uint32 EVENT_HP_CHECK = 1;

void CustomScript::Load()
{
    LoadGobScripts();
    LoadCreatureScripts();
    LoadCoordinates();

    LOG_INFO("module.zhframework", "Scripts: custom script tables loaded");
}

void CustomScript::LoadGobScripts()
{
    std::lock_guard<std::mutex> guard(_scriptLoadMutex);

    _gobGraveyard.emplace_back(std::make_unique<GobTable>());
    GobTable* table = _gobGraveyard.back().get();

    QueryResult result = WorldDatabase.Query("SELECT `物体ID`,`动作类型`,`动作参数1`,`动作参数2` FROM `_自定义AI_物体`");
    if (!result)
    {
        LOG_INFO("module.zhframework", "Script: 世界库表 `_自定义AI_物体` 不存在或为空, 跳过");
        // ⚠️ 旧实现在此 `return`(容器已 clear ⇒ 空表) —— 发布空表复刻该语义。
        _gobTable.store(table, std::memory_order_release);
        return;
    }

    do
    {
        Field* fields = result->Fetch();

        GobScriptTemplate temp;
        temp.ID = fields[0].Get<int32>();

        std::string const& actionType = fields[1].Get<std::string>();

        if (actionType == "传送玩家")
            temp.gobActionType = gob_ACTION_TYPE_TELE;
        else if (actionType == "激活或使失活")
            temp.gobActionType = gob_ACTION_TYPE_ACTIVE_OR_DEACTIVE_OBJECT;
        else if (actionType == "释放技能")
            temp.gobActionType = gob_ACTION_TYPE_AURA;
        else if (actionType == "说话")
            temp.gobActionType = gob_ACTION_TALK;
        else if (actionType == "召唤")
            temp.gobActionType = gob_ACTION_SUMMON;
        else
            temp.gobActionType = gob_ACTION_TYPE_NONE;

        temp.actionParam1 = fields[2].Get<std::string>();
        temp.actionParam2 = fields[3].Get<int32>();

        table->push_back(std::move(temp));
    } while (result->NextRow());

    _gobTable.store(table, std::memory_order_release);

    LOG_INFO("module.zhframework", "Script: loaded {} game object scripts", table->size());
}

void CustomScript::LoadCreatureScripts()
{
    std::lock_guard<std::mutex> guard(_scriptLoadMutex);

    _creatureGraveyard.emplace_back(std::make_unique<CreatureTable>());
    CreatureTable* table = _creatureGraveyard.back().get();

    QueryResult result = WorldDatabase.Query("SELECT `生物ID`,`事件类型`,`事件阶段ID`,`最小重复时间`,`最大重复时间`,`动作类型`,`动作参数1`,`动作参数2`,`延迟时间`,`动作参数3` FROM `_自定义AI_生物`");
    if (!result)
    {
        LOG_INFO("module.zhframework", "Script: 世界库表 `_自定义AI_生物` 不存在或为空, 跳过");
        // ⚠️ 旧实现在此 `return`(容器已 clear ⇒ 空表) —— 发布空表复刻该语义。
        _creatureTable.store(table, std::memory_order_release);
        return;
    }

    do
    {
        Field* fields = result->Fetch();

        CreatureScriptTemplate temp;

        temp.entry = fields[0].Get<uint32>();

        // 事件类型
        std::string const& eventType = fields[1].Get<std::string>();

        if (eventType == "进入战斗")
            temp.eventType = EVENT_TYPE_COMBAT;
        else if (eventType == "杀死玩家")
            temp.eventType = EVENT_TYPE_KILL;
        else if (eventType == "怪物死亡")
            temp.eventType = EVENT_TYPE_DIED;
        else if (eventType == "血量低于90%")
            temp.eventType = EVENT_TYPE_HP_90;
        else if (eventType == "血量低于75%")
            temp.eventType = EVENT_TYPE_HP_75;
        else if (eventType == "血量低于50%")
            temp.eventType = EVENT_TYPE_HP_50;
        else if (eventType == "血量低于25%")
            temp.eventType = EVENT_TYPE_HP_25;
        else if (eventType == "血量低于10%")
            temp.eventType = EVENT_TYPE_HP_10;
        else if (eventType == "重置AI")
            temp.eventType = EVENT_TYPE_RESET;
        else
            temp.eventType = EVENT_TYPE_NONE;

        temp.eventPhase    = fields[2].Get<uint32>();
        temp.repeatMinTime = fields[3].Get<uint32>() * 1000;
        temp.repeatMaxTime = fields[4].Get<uint32>() * 1000;
        temp.delayTime     = fields[8].Get<uint32>() * 1000;
        temp.actionParam3  = fields[9].Get<int32>();

        // 动作类型
        std::string const& actionType = fields[5].Get<std::string>();

        if (actionType == "释放技能")
            temp.actionType = ACTION_TYPE_CAST_SPELL;
        else if (actionType == "激活或使失活")
            temp.actionType = ACTION_TYPE_ACTIVE_OR_DEACTIVE_OBJECT;
        else if (actionType == "设定阶段")
            temp.actionType = ACTION_TYPE_ALT_PHASE;
        else if (actionType == "说话")
            temp.actionType = ACTION_TYPE_TALK;
        else if (actionType == "召唤")
            temp.actionType = ACTION_TYPE_SUMMON;
        else if (actionType == "转换")
            temp.actionType = ACTION_TYPE_ALT_GOB;
        else if (actionType == "移动范围")
            temp.actionType = ACTION_TYPE_MOVE_RANDOM;
        else
            temp.actionType = ACTION_TYPE_NONE;

        temp.actionParam1 = fields[6].Get<std::string>();
        temp.actionParam2 = fields[7].Get<int32>();
        temp.actionFlags  = 0;

        table->push_back(std::move(temp));
    } while (result->NextRow());

    _creatureTable.store(table, std::memory_order_release);

    LOG_INFO("module.zhframework", "Script: loaded {} creature scripts", table->size());
}

void CustomScript::LoadCoordinates()
{
    std::lock_guard<std::mutex> guard(_coordMutex);

    coordMap.clear();

    QueryResult result = WorldDatabase.Query("SELECT `坐标ID`,`地图ID`,`X坐标`,`Y坐标`,`Z坐标`,`O坐标` FROM `_模板_坐标`");
    if (!result)
    {
        LOG_INFO("module.zhframework", "Script: 世界库表 `_模板_坐标` 不存在或为空, 跳过");
        return;
    }

    do
    {
        Field* fields = result->Fetch();

        CoordTemplate coord;
        coord.MapId = fields[1].Get<uint32>();
        coord.X     = fields[2].Get<float>();
        coord.Y     = fields[3].Get<float>();
        coord.Z     = fields[4].Get<float>();
        coord.O     = fields[5].Get<float>();

        coordMap.insert(std::make_pair(fields[0].Get<uint32>(), coord));
    } while (result->NextRow());

    LOG_INFO("module.zhframework", "Script: loaded {} coordinates", coordMap.size());
}

bool CustomScript::GetCoord(uint32 coordId, CoordTemplate& out) const
{
    // ★ 锁内"查一次 + 拷一份"即放锁 —— 调用点拿到的已是独立副本, 锁外随便用。
    std::lock_guard<std::mutex> guard(_coordMutex);

    auto itr = coordMap.find(coordId);
    if (itr == coordMap.end())
        return false;

    out = itr->second;
    return true;
}

void CustomScript::TelePlayer(Player* player, uint32 coordId)
{
    if (!player)
        return;

    CoordTemplate coord;
    if (!GetCoord(coordId, coord))
        return;

    player->TeleportTo(coord.MapId, coord.X, coord.Y, coord.Z, coord.O);
}

bool CustomScript::HasCreatureScript(uint32 entry) const
{
    for (CreatureScriptTemplate const& tmpl : GetCreatureScripts())
        if (tmpl.entry == entry)
            return true;

    return false;
}

// ==================================================================================================
// 技能修正工具 (供 Spell 脚本 / 其它模块调用)
// ==================================================================================================

void CustomScript::Cast(Unit* caster, Unit* target, uint32 spellId, int32 value)
{
    if (!caster || !target)
        return;

    if (!sSpellMgr->GetSpellInfo(spellId))
        return;

    // 正值为直接数值; 0 值也照常施放 (基础点 0)
    int32 bp = value;
    caster->CastCustomSpell(target, spellId, &bp, nullptr, nullptr, true);
}

// 范围内玩家搜索器(含 GM 过滤与存活过滤, 对应旧 helpers CastSpellToNearbyPlayers)
class NearbyPlayerInRangeCheck
{
public:
    NearbyPlayerInRangeCheck(WorldObject const* obj, float range)
        : _obj(obj), _range(range) { }

    bool operator()(Player* player) const
    {
        if (!player || !player->IsInWorld() || !player->IsAlive())
            return false;

        if (player->IsGameMaster() || player->IsSpectator())
            return false;

        return _obj->IsWithinDistInMap(player, _range);
    }

private:
    WorldObject const* _obj;
    float _range;
};

// 范围内生物搜索器 (含世界首领/副本Boss 过滤)
class NearbyCreatureInCheck
{
public:
    NearbyCreatureInCheck(WorldObject const* obj, float range)
        : _obj(obj), _range(range) { }

    bool operator()(Creature* creature) const
    {
        if (!creature || !creature->IsInWorld() || !creature->IsAlive())
            return false;

        if (creature->isWorldBoss() || creature->IsDungeonBoss())
            return false;

        return _obj->IsWithinDistInMap(creature, _range);
    }

private:
    WorldObject const* _obj;
    float _range;
};

void CustomScript::CastSpellToNearbyPlayers(Unit* caster, uint32 eSpellId, uint32 fSpellId, float range)
{
    if (!caster)
        return;

    std::list<Player*> playersNearby;
    NearbyPlayerInRangeCheck checker(caster, range);
    Acore::PlayerListSearcher<NearbyPlayerInRangeCheck> searcher(caster, playersNearby, checker);
    Cell::VisitObjects(caster, searcher, range);

    for (Player* pl : playersNearby)
    {
        if (!pl || !pl->IsInWorld() || !pl->IsAlive())
            continue;

        if (caster->IsFriendlyTo(pl))
        {
            if (pl->HasAura(fSpellId))
                pl->RemoveAura(fSpellId);
            caster->CastSpell(pl, fSpellId, true);
        }
        else
        {
            if (pl->HasAura(eSpellId))
                pl->RemoveAura(eSpellId);
            caster->CastSpell(pl, eSpellId, true);
        }
    }
}

void CustomScript::CastSpellToNearbyCreatures(Unit* caster, uint32 eSpellId, uint32 fSpellId, float range)
{
    if (!caster)
        return;

    std::list<Creature*> creaturesNearby;
    NearbyCreatureInCheck creatureCheck(caster, range);
    Acore::CreatureListSearcher<NearbyCreatureInCheck> creatureSearcher(caster, creaturesNearby, creatureCheck);
    Cell::VisitObjects(caster, creatureSearcher, range);

    for (Creature* creature : creaturesNearby)
    {
        if (!creature || !creature->IsInWorld() || !creature->IsAlive())
            continue;

        if (caster->IsFriendlyTo(creature))
        {
            if (creature->HasAura(fSpellId))
                creature->RemoveAura(fSpellId);
            caster->CastSpell(creature, fSpellId, true);
        }
        else
        {
            if (creature->HasAura(eSpellId))
                creature->RemoveAura(eSpellId);
            caster->CastSpell(creature, eSpellId, true);
        }
    }
}

// ==================================================================================================
// 物体使用脚本 (表驱动, 通过 AllGameObjectScript 全量 hook)
// ==================================================================================================
//
// 新核心没有 PlayerScript::OnUseGameObject, 改用 AllGameObjectScript::CanGameObjectBasedHello
// 在 GameObject::Use() 时最先调用 OnGossipHello hooks; 命中表驱动规则时执行并返回 true 拦截, 否则交给默认行为。

class ZhFrameworkCustomGameObjectScript : public AllGameObjectScript
{
public:
    ZhFrameworkCustomGameObjectScript() : AllGameObjectScript("ZhFrameworkCustomGameObjectScript") { }

    bool CanGameObjectGossipHello(Player* player, GameObject* go) override
    {
        if (!player || !go)
            return false;

        uint32 entry = go->GetEntry();
        int32  guid  = int32(go->GetSpawnId());

        for (GobScriptTemplate const& tmpl : sCustomScript->GetGobScripts())
        {
            int32 ID = tmpl.ID;

            if (int32(entry) != ID && guid != std::abs(ID))
                continue;

            int32 i_actionParam1 = atoi(tmpl.actionParam1.c_str());
            int32 i_actionParam2 = tmpl.actionParam2;

            switch (tmpl.gobActionType)
            {
                case gob_ACTION_TYPE_AURA:
                {
                    if (i_actionParam1 > 0)
                        player->AddAura(uint32(i_actionParam1), player);
                    if (i_actionParam2 > 0)
                        player->AddAura(uint32(i_actionParam2), player);
                    break;
                }
                case gob_ACTION_TYPE_TELE:
                {
                    if (i_actionParam2 > 0 && player->HasAura(uint32(i_actionParam2)))
                    {
                        player->GetSession()->SendAreaTriggerMessage("|cFFFF1717[{}]|r正处于冷却中，传送失败...", go->GetName());
                        break;
                    }

                    if (i_actionParam2 > 0)
                        player->AddAura(uint32(i_actionParam2), player);

                    sCustomScript->TelePlayer(player, uint32(i_actionParam1));
                    break;
                }
                case gob_ACTION_TYPE_ACTIVE_OR_DEACTIVE_OBJECT:
                {
                    uint32 lowGuid  = uint32(std::abs(i_actionParam1));
                    bool   active   = i_actionParam1 > 0;
                    bool   isCreature = i_actionParam2 == 0;

                    if (isCreature)
                    {
                        Map::CreatureBySpawnIdContainer& store = go->GetMap()->GetCreatureBySpawnIdStore();
                        for (auto const& itr : store)
                        {
                            if (itr.first != lowGuid)
                                continue;

                            if (Creature* target = itr.second)
                                active ? target->SetUnitFlag(UnitFlags::UNIT_FLAG_NONE) : target->SetUnitFlag(UnitFlags::UNIT_FLAG_NON_ATTACKABLE | UnitFlags::UNIT_FLAG_NOT_SELECTABLE);
                        }
                    }
                    else
                    {
                        Map::GameObjectBySpawnIdContainer& store = go->GetMap()->GetGameObjectBySpawnIdStore();
                        for (auto const& itr : store)
                        {
                            if (itr.first != lowGuid)
                                continue;

                            if (GameObject* target = itr.second)
                                active ? target->ReplaceAllGameObjectFlags(GameObjectFlags(0)) : target->SetGameObjectFlag(GO_FLAG_NOT_SELECTABLE);
                        }
                    }
                    break;
                }
                case gob_ACTION_TALK:
                {
                    std::string text = tmpl.actionParam1;
                    switch (i_actionParam2)
                    {
                        case 1:
                            go->GetMap()->SendZoneText(go->GetZoneId(), text.c_str(), nullptr);
                            break;
                        case 2:
                        {
                            go->GetMap()->DoForAllPlayers([&](Player* p)
                            {
                                if (p && p->GetZoneId() == go->GetZoneId())
                                    p->GetSession()->SendAreaTriggerMessage(text.c_str());
                            });
                            break;
                        }
                        case 4:
                            sWorldSessionMgr->SendServerMessage(SERVER_MSG_STRING, text);
                            break;
                        default:
                            break;
                    }
                    break;
                }
                case gob_ACTION_SUMMON:
                {
                    bool   isCreature  = i_actionParam1 > 0;
                    uint32 entryValue  = uint32(std::abs(i_actionParam1));
                    uint32 despawntime = uint32(i_actionParam2) * MINUTE * IN_MILLISECONDS;

                    if (isCreature)
                        go->SummonCreature(entryValue, go->GetPositionX(), go->GetPositionY(), go->GetPositionZ(), go->GetOrientation(), TEMPSUMMON_TIMED_DESPAWN, despawntime);
                    else
                        go->SummonGameObject(entryValue, go->GetPositionX(), go->GetPositionY(), go->GetPositionZ(), go->GetOrientation(), 0, 0, 0, 0, despawntime);
                    break;
                }
                default:
                    break;
            }

            return true;
        }

        return false;
    }
};

// ==================================================================================================
// 生物表驱动事件 AI
// ==================================================================================================

class ZhCustomCreatureScript : public AllCreatureScript
{
public:
    ZhCustomCreatureScript() : AllCreatureScript("ZhCustomCreatureScript") { }

    CreatureAI* GetCreatureAI(Creature* creature) const override
    {
        // 仅对 `_自定义AI_生物` 表有记录的 entry 挂载自定义 AI, 其余生物交给默认 AI 流程
        if (!sCustomScript->HasCreatureScript(creature->GetEntry()))
            return nullptr;

        return new ZhCustomCreatureScriptAI(creature);
    }

    struct ZhCustomCreatureScriptAI : public ScriptedAI
    {
        ZhCustomCreatureScriptAI(Creature* creature) : ScriptedAI(creature) { }

        std::vector<ActionTemplate> ActionView;
        bool hp_90_active;
        bool hp_75_active;
        bool hp_50_active;
        bool hp_25_active;
        bool hp_10_active;

        void Reset() override
        {
            events.Reset();

            hp_90_active = false;
            hp_75_active = false;
            hp_50_active = false;
            hp_25_active = false;
            hp_10_active = false;

            ActionView.clear();

            uint32 actionId = 2;

            for (CreatureScriptTemplate const& tmpl : sCustomScript->GetCreatureScripts())
            {
                if (tmpl.entry != me->GetEntry())
                    continue;

                ActionTemplate temp;
                temp.eventID         = actionId;
                temp.eventType       = tmpl.eventType;
                temp.eventPhase      = tmpl.eventPhase;
                temp.delayTime       = tmpl.delayTime;
                temp.repeatMinTime   = tmpl.repeatMinTime;
                temp.repeatMaxTime   = tmpl.repeatMaxTime;
                temp.actionType      = tmpl.actionType;
                temp.actionParam1    = tmpl.actionParam1;
                temp.actionParam2    = tmpl.actionParam2;
                temp.actionFlags     = tmpl.actionFlags;
                temp.actionParam3    = tmpl.actionParam3;
                ActionView.push_back(temp);

                ++actionId;
            }

            SetPhase(0);
            TriggerEvent(EVENT_TYPE_RESET, me);
        }

        void JustEngagedWith(Unit* /*victim*/) override
        {
            AddEvent(EVENT_TYPE_COMBAT);
            events.ScheduleEvent(EVENT_HP_CHECK, Milliseconds(1000));
        }

        void KilledUnit(Unit* /*victim*/) override
        {
            AddEvent(EVENT_TYPE_KILL);
        }

        void JustDied(Unit* killer) override
        {
            TriggerEvent(EVENT_TYPE_DIED, killer);
        }

        void EnterEvadeMode(EvadeReason why) override
        {
            ScriptedAI::EnterEvadeMode(why);
            Reset();
        }

        void UpdateAI(uint32 diff) override
        {
            if (!UpdateVictim())
                return;

            events.Update(diff);

            if (me->HasUnitState(UNIT_STATE_CASTING))
                return;

            while (uint32 eventId = events.ExecuteEvent())
            {
                if (eventId == EVENT_HP_CHECK)
                    HandleHpCheck(eventId);

                TriggerEvent(eventId);
            }

            DoMeleeAttackIfReady();
        }

        void AddEvent(CreatureEventTypes eventType)
        {
            for (ActionTemplate const& t : ActionView)
                if (t.eventType == eventType)
                    events.ScheduleEvent(t.eventID, Milliseconds(t.delayTime));
        }

        void HandleHpCheck(uint32 eventId)
        {
            if (!hp_90_active && me->HealthBelowPct(90)) { hp_90_active = true; TriggerEvent(EVENT_TYPE_HP_90, me); }
            if (!hp_75_active && me->HealthBelowPct(75)) { hp_75_active = true; TriggerEvent(EVENT_TYPE_HP_75, me); }
            if (!hp_50_active && me->HealthBelowPct(50)) { hp_50_active = true; TriggerEvent(EVENT_TYPE_HP_50, me); }
            if (!hp_25_active && me->HealthBelowPct(25)) { hp_25_active = true; TriggerEvent(EVENT_TYPE_HP_25, me); }
            if (!hp_10_active && me->HealthBelowPct(10)) { hp_10_active = true; TriggerEvent(EVENT_TYPE_HP_10, me); }

            events.ScheduleEvent(EVENT_HP_CHECK, Milliseconds(1000));
        }

        void TriggerEvent(uint32 eventId)
        {
            for (ActionTemplate const& t : ActionView)
            {
                if (t.eventID != eventId)
                    continue;

                if (t.repeatMinTime > 0)
                {
                    uint32 repeat = (t.repeatMaxTime > t.repeatMinTime) ? urand(t.repeatMinTime, t.repeatMaxTime) : t.repeatMinTime;
                    events.ScheduleEvent(t.eventID, Milliseconds(repeat));
                }

                if (t.eventPhase == 0 || t.eventPhase == GetPhase())
                    ExecuteAction(t);
            }
        }

        void TriggerEvent(CreatureEventTypes eventType, Unit* unit)
        {
            for (ActionTemplate const& t : ActionView)
                if (t.eventType == eventType && t.eventPhase == GetPhase())
                    ExecuteAction(t);
        }

        void ExecuteAction(ActionTemplate const& t)
        {
            switch (t.actionType)
            {
                case ACTION_TYPE_CAST_SPELL:
                {
                    if (!me->IsAlive())
                        break;

                    uint32 spellId1 = uint32(atoi(t.actionParam1.c_str()));
                    uint32 spellId2 = uint32(t.actionParam2);

                    if (spellId1 != 0 && spellId2 != 0)
                    {
                        if (urand(0, 1) == 0)
                            DoCast(spellId1);
                        else
                            DoCast(spellId2);
                    }
                    else if (spellId1 != 0)
                        DoCast(spellId1);
                    else if (spellId2 != 0)
                        DoCast(spellId2);
                    break;
                }
                case ACTION_TYPE_TALK:
                {
                    std::string text = t.actionParam1;

                    switch (t.actionParam2)
                    {
                        case 1:
                            me->Say(text, LANG_UNIVERSAL, nullptr);
                            break;
                        case 2:
                            me->Yell(text, LANG_UNIVERSAL, nullptr);
                            break;
                        case 3:
                            if (Unit* victim = me->GetVictim())
                                if (Player* v = victim->ToPlayer())
                                    me->Whisper(text, LANG_UNIVERSAL, v);
                            break;
                        case 4:
                            me->GetMap()->SendZoneText(me->GetZoneId(), text.c_str(), nullptr);
                            break;
                        case 5:
                        case 6:
                        {
                            const auto visitPlayer = [&](Player* p)
                            {
                                if (p && p->GetZoneId() == me->GetZoneId())
                                    p->GetSession()->SendAreaTriggerMessage(text.c_str());
                            };
                            me->GetMap()->DoForAllPlayers(visitPlayer);
                            if (t.actionParam2 == 6)
                                me->GetMap()->SendZoneText(me->GetZoneId(), text.c_str(), nullptr);
                            break;
                        }
                        case 7:
                            sWorldSessionMgr->SendServerMessage(SERVER_MSG_STRING, text);
                            break;
                        default:
                            break;
                    }
                    break;
                }
                case ACTION_TYPE_ACTIVE_OR_DEACTIVE_OBJECT:
                {
                    int32  param1     = atoi(t.actionParam1.c_str());
                    bool   active     = param1 > 0;
                    bool   isCreature = t.actionParam2 == 0;
                    uint32 lowGuid    = uint32(std::abs(param1));

                    if (t.actionParam3 < 0)
                    {
                        // 移除范围内对象
                        if (isCreature)
                        {
                            if (Creature* c = me->FindNearestCreature(lowGuid, 500.0f))
                                c->DespawnOrUnsummon();
                        }
                        else
                        {
                            if (GameObject* go = me->FindNearestGameObject(lowGuid, 500.0f))
                                go->RemoveFromWorld();
                        }
                    }
                    else if (isCreature)
                    {
                        Map::CreatureBySpawnIdContainer& store = me->GetMap()->GetCreatureBySpawnIdStore();
                        for (auto itr = store.find(lowGuid); itr != store.end() && itr->first == lowGuid; ++itr)
                            if (Creature* target = itr->second)
                                active ? target->SetUnitFlag(UnitFlags::UNIT_FLAG_NONE) : target->SetUnitFlag(UnitFlags::UNIT_FLAG_NON_ATTACKABLE | UnitFlags::UNIT_FLAG_NOT_SELECTABLE);
                    }
                    else
                    {
                        Map::GameObjectBySpawnIdContainer& store = me->GetMap()->GetGameObjectBySpawnIdStore();
                        for (auto itr = store.find(lowGuid); itr != store.end() && itr->first == lowGuid; ++itr)
                            if (GameObject* target = itr->second)
                                active ? target->ReplaceAllGameObjectFlags(GameObjectFlags(0)) : target->SetGameObjectFlag(GO_FLAG_NOT_SELECTABLE);
                    }
                    break;
                }
                case ACTION_TYPE_SUMMON:
                {
                    int32 entryValue = atoi(t.actionParam1.c_str());

                    CoordTemplate coord;
                    if (!sCustomScript->GetCoord(uint32(t.actionParam3), coord))
                        return;

                    Position pos{ coord.X, coord.Y, coord.Z, coord.O };

                    if (entryValue > 0)
                        me->SummonCreature(uint32(entryValue), pos, TEMPSUMMON_TIMED_DESPAWN, uint32(t.actionParam2) * IN_MILLISECONDS);
                    else
                        me->SummonGameObject(uint32(std::abs(entryValue)), pos.GetPositionX(), pos.GetPositionY(), pos.GetPositionZ(), pos.GetOrientation(), 0, 0, 0, 0, uint32(t.actionParam2) * IN_MILLISECONDS);
                    break;
                }
                case ACTION_TYPE_ALT_GOB:
                {
                    if (GameObject* gob = me->FindNearestGameObject(uint32(std::abs(atoi(t.actionParam1.c_str()))), float(t.actionParam2)))
                        gob->SetGoState(GO_STATE_ACTIVE_ALTERNATIVE);
                    break;
                }
                case ACTION_TYPE_ALT_PHASE:
                    SetPhase(uint32(atoi(t.actionParam1.c_str())));
                    break;
                case ACTION_TYPE_MOVE_RANDOM:
                    me->GetMotionMaster()->MoveRandom(float(atoi(t.actionParam1.c_str())));
                    break;
                default:
                    break;
            }
        }

        void SetPhase(uint32 phase) { m_phase = phase; }
        uint32 GetPhase() const { return m_phase; }

    private:
        EventMap events;
        uint32 m_phase = 0;
    };
};

void AddSC_zh_framework_script()
{
    new ZhFrameworkCustomGameObjectScript();
    new ZhCustomCreatureScript();
}