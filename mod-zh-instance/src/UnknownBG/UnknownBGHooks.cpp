// ==================================================================================================
// mod-zh-instance / B5 · 序位 47b-2 UnknownBG(死亡寻宝 / 大逃杀) —— 钩子接线层
//
// 旧核心对应: 旧 `UnknownBG.cpp:199-399`
//   - `UkBGPlayer`(PlayerScript, 脚本名 "UkBGPlayer")        → 见下 ★ 1
//   - `UkBGTrigger`(CreatureScript, 脚本名 "UkBGTrigger")     → 见下 ★ 2
//   - `AddSC_UkBG()`(旧 `UnknownBG.cpp:395-399`)
//
// 旧核心侵入面 → 新核心落点(逐条)
// --------------------------------------------------------------------------------------------------
//   旧核心位置                                       | 新落点                          | 级别
//   -------------------------------------------------|---------------------------------|------
//   Player.cpp:6214 sUkBG->InUkBG(this) && Zone==400 | PlayerScript::                  | (B)
//     (在 `Player::RepopAtGraveyard` 中段, 命中即    |   OnPlayerCanRepopAtGraveyard   |
//      传送 homebind + 3 个 CastSpell + Resurrect)   |   ★ 返回值必须取反, 见 ★ 1     |
//   Event.cpp:877  sUkBG->AddPlayer(player)          | CustomEvent::AcceptInvitation() | (A)
//     (UKBG_EVENT_ID 分支, 47a 留的 [47b 待接])      |   本次已回填(不可达, 见该处注释) |
//   Event.cpp 里对 `sUkBG->Start()` 的转发           | **不存在** —— 旧核心就没有      |  —
//     (见 .h 文件头: 唯一调用点是注释)               | (唯一调用点在注释掉的废弃文件里) |
//
//   (A) = 语义完全等价;  (B) = 钩子粒度不同(最顶部 + 否决语义)⇒ 逐句核对见 UnknownBG.cpp
//         的 `HandleRepopAtGraveyard` 注释块。
//
// --------------------------------------------------------------------------------------------------
// ★ 1) 本脚本**含一个布尔否决型钩子** ⇒ 与 47a / 45 存在**注册顺序**约束
//
//   旧核心 `Player::RepopAtGraveyard` 的插入顺序固定:
//       sEvent->DiedTele(this)(:6208) → sInstanceDieTele->Tele(this)(:6211) → UkBG 分支(:6214)
//   三者在新架构里**都**落在 `PLAYERHOOK_CAN_REPOP_AT_GRAVEYARD` 上, 而
//   `CALL_ENABLED_BOOLEAN_HOOKS`(ScriptMgrMacros.h:76-80)是"按 EnabledHooks 顺序遍历, 遇到
//   返回 false 的立刻 `return false`" ⇒ **先注册者胜**, 注册在后的根本不会被执行。
//   ⇒ `ScriptLoader.cpp` 里 `AddSC_zh_instance_unknownbg()` **必须排在**
//     `AddSC_zh_instance_customevent()` 与 `AddSC_zh_instance_instancedietele()` **之后**。
//
//   其余 4 个钩子(ON_PVP_KILL / ON_PLAYER_KILLED_BY_CREATURE / ON_LOGOUT / ON_UPDATE_ZONE)
//   都是事件型, 走 `CALL_ENABLED_HOOKS` ⇒ **没有**顺序依赖。
//
//   ⚠️ 写反返回值的后果(与 47a / 45 同一个坑): 没参加死亡寻宝的玩家释放尸体后什么都不发生,
//      既不复活也不送墓地, 卡在尸体状态。
//
// --------------------------------------------------------------------------------------------------
// ★ 2) `UkBGTrigger` 的脚本名 "UkBGTrigger" 必须**逐字**保留
//
//   它是线上 `creature_template.ScriptName` 的值, 改名 = 静默解绑(生物变成普通生物, 无任何报错)。
//   新核心虽然推荐 `RegisterCreatureAI(X)`(脚本名 = `#X`), 但那样类名就必须叫 `UkBGTrigger`,
//   会与旧核心的"外层 CreatureScript + 内层 AI"结构对不上; 本模块沿用**项目既有惯例**
//   (见 mod-zh-items 的 `Creature_Transmogrify` / mod-zh-instance 的 `StageNPC` /
//   `ResetInsNPC` / `NPCStatPoints`): `CreatureScript("UkBGTrigger")` + `GetAI()`。
//
//   ⚠️⚠️ 这是本组件**唯一**在线上会真正执行的部分:
//     `UkBGTriggerAI` 的**构造函数**与 `Reset()` **不看** `sUkBG->Active`(见 UnknownBG.h 文件头),
//     所以只要线上有 `ScriptName = 'UkBGTrigger'` 的生物, 它们就会:
//       · 构造: `me->m_SightDistance = 1000` + `me->GetMap()->SetVisibilityRange(420)` + 设 `UKBG_R`;
//       · `Reset()`: 无条件 `Summon()`(250 × 2 个游戏物体)+ `Spawn()`(i_max/10 个物体/生物)。
//     而 `Reset()` 会被核心在 `Creature::Respawn()`(Creature.cpp:2111 `AI()->Reset()`)与
//     `CreatureAI::EnterEvadeMode()`(CreatureAI.cpp:263)里调用 ⇒ **必须逐字保留**。
// ==================================================================================================

#include "UnknownBG.h"

#include <cmath>
#include <string>

#include "Chat.h"
#include "Creature.h"
#include "GameObject.h"
#include "Map.h"
#include "Object.h"
#include "Player.h"
#include "Random.h"
#include "ScriptMgr.h"
#include "ScriptedCreature.h"
#include "Unit.h"

// `UKBG_LENGTH`(= 18000)来自 47a 落在 CustomEvent.h 的旧 `Event.h:10-27` 常量组。
#include "../CustomEvent/CustomEvent.h"

// --------------------------------------------------------------------------------------------------
// 旧 `UkBGPlayer`(旧 `UnknownBG.cpp:199-233`)
//
// ⚠️ 本脚本的 4 个事件钩子首句都是 `if (!sUkBG->InUkBG(...)) return;`, 而 `_vec` 恒空
//    (见 .h 文件头)⇒ 它们在线上全是空操作。逐字保留。
//
// ★ 脚本名: `UkBGPlayer` 只用于日志(不是数据库绑定), 按本模块惯例改名为
//   `ZhInstanceUkBG_PlayerScript`; 真正必须逐字保留的是下面 `UkBGTrigger` 那个。
// --------------------------------------------------------------------------------------------------
class ZhInstanceUkBG_PlayerScript : public PlayerScript
{
public:
    // 钩子必须**列全**: 漏列 = 那个钩子静默失效(无编译错误、无运行时报错)。
    ZhInstanceUkBG_PlayerScript() : PlayerScript("ZhInstanceUkBG_PlayerScript", {
        PLAYERHOOK_ON_PVP_KILL,
        PLAYERHOOK_ON_PLAYER_KILLED_BY_CREATURE,
        PLAYERHOOK_ON_LOGOUT,
        PLAYERHOOK_ON_UPDATE_ZONE,
        PLAYERHOOK_CAN_REPOP_AT_GRAVEYARD
    }) { }

    // 旧 `UkBGPlayer::OnPVPKill`(旧 :203-210)
    void OnPlayerPVPKill(Player* killer, Player* killed) override
    {
        if (!sUkBG->InUkBG(killer) || !sUkBG->InUkBG(killed))
            return;

        sUkBG->SetKillCount(killer);
        sUkBG->SetKilledSequence(killer, killed);
    }

    // 旧 `UkBGPlayer::OnPlayerKilledByCreature`(旧 :212-218)
    void OnPlayerKilledByCreature(Creature* killer, Player* killed) override
    {
        if (!sUkBG->InUkBG(killed))
            return;

        sUkBG->SetKilledSequence(killer, killed);
    }

    // 旧 `UkBGPlayer::OnLogout`(旧 :220-226)
    void OnPlayerLogout(Player* player) override
    {
        if (!sUkBG->InUkBG(player))
            return;

        sUkBG->RemovePlayer(player);
    }

    // 旧 `UkBGPlayer::OnUpdateZone`(旧 :228-232)
    // ⚠️ 旧核心的 `400` 是写死的区域号(与 `HandleRepopAtGraveyard` 里那个是同一个值),
    //    `Event.h` 没有给它起常量名 ⇒ 保留字面量。
    void OnPlayerUpdateZone(Player* player, uint32 newZone, uint32 /*newArea*/) override
    {
        if (newZone != 400 && sUkBG->InUkBG(player))
            sUkBG->RemovePlayer(player);
    }

    // 新架构落点: 旧 `Player::RepopAtGraveyard` 的 UkBG 分支(旧 :6214-6222)
    // ★ 返回值取反: `HandleRepopAtGraveyard` 返回 true = "已接管" ⇒ 钩子返回 false = 拦下核心流程。
    [[nodiscard]] bool OnPlayerCanRepopAtGraveyard(Player* player) override
    {
        return !sUkBG->HandleRepopAtGraveyard(player);
    }
};

// --------------------------------------------------------------------------------------------------
// 旧 `UkBGTrigger::UkBGTriggerAI`(旧 `UnknownBG.cpp:239-387`)
//
// ⚠️ 旧核心的成员写法有两处"声明但全文件从未使用", 一并不迁移(理由见构造函数注释):
//      `SummonList Summons;`(旧 :241)+ 构造初始化 `Summons(me)`(旧 :253)
//      `uint32 map = me->GetMapId();`(旧 :248)
// --------------------------------------------------------------------------------------------------
class UkBGTriggerAI : public ScriptedAI
{
public:
    explicit UkBGTriggerAI(Creature* creature) : ScriptedAI(creature)
    {
        // 旧核心把 `x` / `y` / `z` 写成"引用 `me` 的成员初始化式"(NSDMI):
        //     float x = me->GetPositionX();
        //     float y = me->GetPositionY();
        //     float z = me->GetPositionZ() + 2.0f;
        // NSDMI 在"基类构造之后"求值, 所以旧核心那样写是合法的; 这里放进构造函数体,
        // 求值时机完全相同(基类 `ScriptedAI(me)` 已就绪), 但更不容易被误读。
        _x = me->GetPositionX();
        _y = me->GetPositionY();
        _z = me->GetPositionZ() + 2.0f;

        // 旧核心 `UkBGTriggerAI` 构造函数的三句(旧 :255-257)
        me->m_SightDistance = 1000.0f;
        me->GetMap()->SetVisibilityRange(420.0f);
        sUkBG->SetR(1.5f * _iMax);
    }

    // 旧 `UkBGTriggerAI::Summon()`(旧 :260-296)
    void Summon()
    {
        sUkBG->SetR(1.5f * _iMax);

        for (uint8 i = 0; i < _iMax; i++)
        {
            float x1 = _x + sUkBG->GetR() * std::cos(2 * M_PI * i / _iMax);
            float y1 = _y + sUkBG->GetR() * std::sin(2 * M_PI * i / _iMax);
            float z1 = -59.93f;

            // 旧核心这里还有 5 行被注释掉的备选物体(28253 生物 / 19587 毒雾 / 191302 神圣闪电 /
            // 189330 烟云 / 177671 病木林浓烟), 保持注释状态, 只迁移启用中的两个。
            //
            // ⚠️ `ceil(interval / 1000)` 是旧核心原文: `interval` 是 uint32 ⇒ 这里是**整数除法**
            //    (72000/1000 = 72), 再 `ceil` 一个整数值 = 原值。即 respawnTime = 72 **秒**。
            //    看起来作者本意可能是"每 72 秒换一批", 但那是猜测 ⇒ 逐字保留, 不修。
            me->SummonGameObject(192862, x1, y1, z1, 0, 0, 0, 0, 0, uint32(std::ceil(_interval / 1000)));
            me->SummonGameObject(190745, x1, y1, z1 - 5, 0, 0, 0, 0, 0, uint32(std::ceil(_interval / 1000)));
        }

        _iMax = _iMax - 1;

        // 旧 `sWorld->SendZoneText(me->GetZoneId(), "死亡之息在逼近..")`(旧核心自加方法)。
        // 新核心的等价物是 `Map::SendZoneText`(Map.h:486); 本模块既有写法见
        // mod-zh-framework/src/Scripts/Scripts.cpp:689 `me->GetMap()->SendZoneText(me->GetZoneId(), ...)`。
        me->GetMap()->SendZoneText(me->GetZoneId(), "死亡之息在逼近..");
    }

    // 旧 `UkBGTriggerAI::PlayerPosCheck()`(旧 :298-316)
    //
    // ★ 旧核心用的 `me->GetPlayerListInGrid(playersNearby, 1000, true)` 在新核心**不存在**
    //   (全仓 grep 无匹配)。等价改写 = `Map::GetPlayers()` + 复刻旧搜索器的两个条件:
    //     旧 `WorldObject::GetPlayerListInGrid(list, maxSearchRange, reqAlive)`
    //       → `acore::AnyPlayerInObjectRangeCheck(me, 1000, reqAlive = true)`(GridNotifiers.h:1217-1233),
    //         其 `operator()` 只做两件事: `reqAlive && !u->IsAlive()` ⇒ 跳过; `!IsWithinDistInMap(u, 1000)` ⇒ 跳过。
    //   ⚠️ 距离判定逐字等价: 两侧 `_IsWithinDist` 都是 `maxdist = dist2compare + GetObjectSize() + obj->GetObjectSize()`
    //      (旧 Object.cpp:1105-1108 / 新 Object.cpp:1252-1259), 所以直接用 `IsWithinDistInMap(player, 1000.0f)`。
    void PlayerPosCheck()
    {
        Map::PlayerList const& players = me->GetMap()->GetPlayers();

        for (Map::PlayerList::const_iterator itr = players.begin(); itr != players.end(); ++itr)
        {
            Player* player = itr->GetSource();

            if (!player)
                continue;

            // 旧 `AnyPlayerInObjectRangeCheck` 的条件 1: `reqAlive = true`
            if (!player->IsAlive())
                continue;

            // 旧 `AnyPlayerInObjectRangeCheck` 的条件 2: 1000 码内(3D, 含双方体积半径)
            if (!me->IsWithinDistInMap(player, 1000.0f))
                continue;

            if (sUkBG->InUkBG(player))
            {
                if (sUkBG->GetR() < player->GetExactDist2d(me))
                    sUkBG->SetKilledSequence(me, player);
            }
            else
            {
                ChatHandler(player->GetSession()).SendNotification(std::string_view("你未加入|cFFFF1717[死亡寻宝]|r！"));
                player->TeleportTo(player->m_homebindMapId, player->m_homebindX,
                                   player->m_homebindY, player->m_homebindZ, 0);
            }
        }
    }

    // 旧 `UkBGTriggerAI::Spawn()`(旧 :318-340)
    void Spawn()
    {
        uint32 count = _iMax / 10;

        for (uint32 i = 0; i < count; i++)
        {
            float x1;
            float y1;
            sUkBG->RandPos(x1, y1, _x, _y, sUkBG->GetR());

            // ⚠️ 旧核心这个局部变量叫 `rand`, 遮蔽了 `::rand`。改名 `randVal`(纯改名, 无行为差异)。
            uint32 randVal = urand(0, 4);

            if (randVal == 0)
            {
                me->SummonGameObject(350000, x1, y1, _z, frand(0, 2), 0, 0, 0, 0, 180);
                me->SummonCreature(60010, x1, y1, _z + 3.0f, frand(0, 2), TEMPSUMMON_TIMED_DESPAWN, 180000);
            }
            else if (randVal == 1)
                me->SummonGameObject(350002, x1, y1, _z, 0, 0, 0, 0, 0, 180);
            else
                me->SummonGameObject(350001, x1, y1, _z, 0, 0, 0, 0, 0, 180);
        }
    }

    // 旧 `UkBGTriggerAI::Reset()`(旧 :342-351)
    // ⚠️ **不看** `Active` ⇒ 核心每次 `Respawn` / `EnterEvadeMode` 都会真的召唤一批物体(见文件头 ★ 2)。
    void Reset() override
    {
        _iMax = 250;
        sUkBG->SetR(1.5f * _iMax);
        _summonTimer = 0;
        _playerTimer = 0;
        _spawnTimer = 0;
        Summon();
        Spawn();
    }

    // 旧 `UkBGTriggerAI::UpdateAI(uint32 diff)`(旧 :353-386)
    void UpdateAI(uint32 diff) override
    {
        if (!sUkBG->IsActive())
            return;

        // 玩家位置检测
        _playerTimer += diff;

        if (_playerTimer > 500)
        {
            _playerTimer = 0;
            PlayerPosCheck();
        }

        // 召唤黑雾
        _summonTimer += diff;

        if (_summonTimer > _interval)
        {
            _summonTimer = 0;

            if (_iMax > 5)
                Summon();
        }

        // 刷新物体、生物
        _spawnTimer += diff;

        if (_spawnTimer > 180000)
        {
            _spawnTimer = 0;
            Spawn();
        }
    }

private:
    // 旧 `uint8 i_max = 250;`(旧 :242)
    uint8 _iMax{250};

    // 旧 `uint32 interval = UKBG_LENGTH * 1000 / i_max;`(旧 :243)
    // ⚠️ 必须用 `=` 而不是 `{}`: `UKBG_LENGTH * 1000 / _iMax` 是 `int` 表达式, 用花括号初始化
    //    uint32 会触发"窄化转换"编译错误(该表达式不是常量表达式)。
    // ⚠️ `Reset()` 把 `_iMax` 恢复成 250 但**不**重算 `_interval` —— 与旧核心一致(旧核心也只在
    //    声明处算一次), 且两者都回到 250, 所以不会漂移。
    uint32 _interval = UKBG_LENGTH * 1000 / _iMax;

    // 旧 `uint32 PlayerTimer / SummonTimer / SpawnTimer = 0;`(旧 :244-246)
    uint32 _playerTimer{0};
    uint32 _summonTimer{0};
    uint32 _spawnTimer{0};

    // 旧 `float x / y / z`(旧 :249-251)。`x`/`y` 用于环形撒点, `z` 用于 `Spawn()`。
    float _x{0.0f};
    float _y{0.0f};
    float _z{0.0f};
};

// --------------------------------------------------------------------------------------------------
// 旧 `UkBGTrigger`(旧 `UnknownBG.cpp:235-393`)
// ⚠️ 脚本名 "UkBGTrigger" 必须逐字保留(线上 `creature_template.ScriptName`), 见文件头 ★ 2。
// --------------------------------------------------------------------------------------------------
class ZhInstanceUkBGTrigger_CreatureScript : public CreatureScript
{
public:
    ZhInstanceUkBGTrigger_CreatureScript() : CreatureScript("UkBGTrigger") { }

    // 旧 `UkBGTrigger::GetAI(Creature*)`(旧 :389-392)
    CreatureAI* GetAI(Creature* creature) const override
    {
        return new UkBGTriggerAI(creature);
    }
};

void AddSC_zh_instance_unknownbg()
{
    // ⚠️ 本函数必须由 ScriptLoader.cpp 在 customevent / instancedietele **之后**调用(见文件头 ★ 1)。
    new ZhInstanceUkBG_PlayerScript();
    new ZhInstanceUkBGTrigger_CreatureScript();
}
