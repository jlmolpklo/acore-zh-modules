#include "Stage.h"

#include <sstream>
#include <string>

#include "Creature.h"
#include "MotionMaster.h"
#include "ObjectMgr.h"
#include "Player.h"
#include "ScriptedCreature.h"
#include "ScriptMgr.h"

// ==================================================================================================
// 序位 46 之"闯关模式"半边 —— 核心钩子接入
//
// 旧调用点 -> 新钩子 对照表
// --------------------------------------------------------------------------------------------------
//   旧核心位置                                          | 新核心落点                        | 级别
//   ----------------------------------------------------|----------------------------------|------
//   DataLoader.cpp:226 sStage->Load()                   | WorldScript::                     | (A)
//                                                        |  OnLoadCustomDatabaseTable        |
//   stage.cpp:68  class StageNPC : CreatureScript        | CreatureScript("StageNPC")        | (A)
//     :73  OnGossipHello                                 |  OnGossipHello                    |
//     :97  OnGossipSelect                                |  OnGossipSelect                   |
//     :110 StageNPCAI(SummonList / JustSummoned /        |  同类(StageNPCAI) + GetAI()        |
//          Reset / MoveInLineOfSight /                   |                                   |
//          SummonedCreatureDies)                          |                                   |
//   stage.cpp:159 StagePlayerScript::OnMapChanged       | PlayerScript::OnPlayerMapChanged  | (A)
//   Creature.h:459-460 (两个自定义字段)                  | Stage.cpp 的 `_creatureState`      | (C)
//   —— 新架构新增的清理                                   | AllCreatureScript::               | (C)
//                                                        |  OnCreatureRemoveWorld            |
//
//   (A) = 语义完全等价(钩子的参数/时机与旧调用点一一对应);
//   (C) = 语义等价, 但"旧值"(挂在 Creature 上的自定义字段)需本模块自管 + 一处生命周期差异。
//
// --------------------------------------------------------------------------------------------------
// ★ 1) `CreatureScript("StageNPC")` 的脚本名必须逐字保留
//
//   这个字符串 = 线上 `creature_template.ScriptName` 填的名字。改名会让已配置的关卡台 NPC
//   **静默失去入口**(无报错、点上去没反应) —— 与序位 42 的 `ResetInsNPC` 同一条红线。
//
// --------------------------------------------------------------------------------------------------
// ★ 2) 为什么需要 `AllCreatureScript::OnCreatureRemoveWorld`
//
//   旧核心的 `stage` / `summonsClear` 是 Creature 自己的字段 ⇒ 生物消失就跟着消失。
//   新架构把状态存在 `Stage` 的 `_creatureState`(按 `Creature*` 索引)里, 必须显式清理,
//   否则该地址被新建的生物复用时, 新生物会"继承"上一只的关卡进度。
//   该钩子经 `ExecuteScript<AllCreatureScript>` 分发(AllCreatureScript.cpp:36-39), 不查
//   `EnabledHooks` ⇒ 构造函数的第二参数不存在, 也不会被 apps/verify_module.py 第 [4] 项检查。
//
// --------------------------------------------------------------------------------------------------
// ★ 3) `PLAYERHOOK_ON_MAP_CHANGED` 的已知误报(与序位 43/44 同款)
//
//   核心分发 `PlayerScript::OnPlayerMapChanged` 用的是 AllMapScript.cpp:193 的
//   `ExecuteScript<PlayerScript>(...)`, 它**遍历全部脚本、不查 `EnabledHooks`**
//   ⇒ 显式列这个枚举其实不参与门控。列出来只为与同模块其它序位/上游写法一致
//   (万一将来核心改成 `CALL_ENABLED_HOOKS` 分发, 这里不会静默失效)。
//   apps/verify_module.py 第 [4] 项因此会提示"多列了"(非致命) —— 已知误报。
//
// --------------------------------------------------------------------------------------------------
// ★ 4) `SummonedCreatureDies` 里的三处细节(见 Stage.h [已知差异 2]/[3]/[5])
//
//   a) 旧 `me->MonsterSay(text, LANG_UNIVERSAL, 0)` → 新 `me->Say(text, LANG_UNIVERSAL)`
//      (新核心把 `WorldObject::MonsterSay` 家族并进了 `Unit::Say`)。
//   b) 旧 `killer->GetPositionX()` 在 killer 为空时是空指针解引用 ⇒ 这里退回"尸体自己"的坐标。
//   c) 文案用的是**全角冒号**("挑战等级：")而菜单条目用的是半角("挑战等级:") —— 旧核心原样,
//      两处都不要"顺手统一"。
// ==================================================================================================

// --------------------------------------------------------------------------------------------------
// 配置装载(旧 DataLoader.cpp:226)
// --------------------------------------------------------------------------------------------------
class ZhInstanceStage_WorldScript : public WorldScript
{
public:
    ZhInstanceStage_WorldScript() : WorldScript("ZhInstanceStage_WorldScript", {
        WORLDHOOK_ON_LOAD_CUSTOM_DATABASE_TABLE,
        WORLDHOOK_ON_AFTER_CONFIG_LOAD
    }) { }

    void OnLoadCustomDatabaseTable() override
    {
        sStage->Load();
    }

    // 旧 `DataLoader.cpp:281 DataLoaderWorldScript::OnAfterConfigLoad(bool)` —— 手工 `.reload config`。
    // ⚠️ `if (reload)` 守卫**必需**: 启动时本钩子(`World.cpp:297`, 实参 `false`)**早于**
    //    `OnLoadCustomDatabaseTable`(`:376`), 不加守卫会在启动时把表白读一遍。
    void OnAfterConfigLoad(bool reload) override
    {
        if (reload)
            sStage->Load();
    }
};

// --------------------------------------------------------------------------------------------------
// 关卡台 AI(旧 stage.cpp:110-151 `StageNPCAI`)
//
// ⚠️ 必须定义在 `ZhInstanceStage_CreatureScript` **之前** —— 后者的 `GetAI()` 要 `new StageNPCAI(...)`。
// --------------------------------------------------------------------------------------------------
struct StageNPCAI : public ScriptedAI
{
    explicit StageNPCAI(Creature* creature) : ScriptedAI(creature), Summons(creature) { }

    SummonList Summons;

    void JustSummoned(Creature* summon) override
    {
        if (!summon)
            return;

        // 旧 stage.cpp:117 `summon->GetMotionMaster()->MoveRandom(5.0f);`
        summon->GetMotionMaster()->MoveRandom(5.0f);
        Summons.Summon(summon);
    }

    // 旧 stage.cpp:121-126:
    //     me->summonsClear = true; me->stage = 1; Summons.DespawnAll();
    //   ⇒ 两个字段改由 `Stage` 自管(见 Stage.h [1]); `Summons.DespawnAll()` 照旧在本类里做。
    //   触发时机: `Creature::Respawn()` 里的 `AI()->Reset()`(Creature.cpp:2111), 以及玩家进图
    //   且场上只剩他一人时 `Stage::OnPlayerMapChanged` 里的显式 `AI()->Reset()`。
    void Reset() override
    {
        sStage->ResetCreatureState(me);
        Summons.DespawnAll();
    }

    // 旧 stage.cpp:128-130 的**空 override** —— 有意为之: 关卡台 NPC 不该主动进战。
    //   ⚠️ 这是"故意为空"而不是漏写, 删掉它 NPC 就会按 creature_template 的 aggro 半径拉人进战。
    void MoveInLineOfSight(Unit* /*who*/) override
    {
    }

    // 旧 stage.cpp:132-150
    void SummonedCreatureDies(Creature* summon, Unit* killer) override
    {
        if (!summon)
            return;

        uint32 const stage = sStage->GetCreatureState(me).stage;

        // 旧 `oss << "挑战等级：" << me->stage;`(全角冒号, 见文件头 ★ 4c)
        std::ostringstream oss;
        oss << "挑战等级：" << stage;
        me->Say(oss.str(), LANG_UNIVERSAL);

        Summons.Despawn(summon);

        if (!Summons.empty())
            return;

        // 旧 `uint32 gobEntry = sStage->GetGobId(me->stage);`(此时 stage 还没 ++)
        uint32 const gobEntry = sStage->GetGobId(stage);

        if (sObjectMgr->GetGameObjectTemplate(gobEntry))
        {
            // 旧 `killer->GetPositionX()` —— killer 为空时是空指针解引用(见 Stage.h [3])。
            // 正常路径(玩家/宠物打死)完全一致: 就是在击杀者脚下召唤。
            WorldObject const* anchor = killer ? static_cast<WorldObject const*>(killer) : summon;

            me->SummonGameObject(gobEntry, anchor->GetPositionX(), anchor->GetPositionY(),
                                 anchor->GetPositionZ(), 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0);
        }

        // 旧 stage.cpp:147-148 `me->stage++; me->summonsClear = true;` —— **无条件**执行
        // (不在上面那个 `if` 里), 逐字保留。
        sStage->SetCreatureStage(me, stage + 1);
        sStage->SetCreatureSummonsClear(me, true);
    }
};

// --------------------------------------------------------------------------------------------------
// 关卡台对话 NPC(旧 stage.cpp:68 `class StageNPC : public CreatureScript`)
//
// ⚠️ 脚本名 "StageNPC" 必须与线上 `creature_template.ScriptName` 逐字一致(见文件头 ★ 1)。
// --------------------------------------------------------------------------------------------------
class ZhInstanceStage_CreatureScript : public CreatureScript
{
public:
    ZhInstanceStage_CreatureScript() : CreatureScript("StageNPC") { }

    // 旧 stage.cpp:73-95
    bool OnGossipHello(Player* player, Creature* creature) override
    {
        return sStage->OnGossipHello(player, creature);
    }

    // 旧 stage.cpp:97-108
    bool OnGossipSelect(Player* player, Creature* creature, uint32 sender, uint32 action) override
    {
        return sStage->OnGossipSelect(player, creature, sender, action);
    }

    // 旧 stage.cpp:153-156 `CreatureAI* GetAI(Creature* creature) const override`
    CreatureAI* GetAI(Creature* creature) const override
    {
        return new StageNPCAI(creature);
    }
};

// --------------------------------------------------------------------------------------------------
// 逐生物状态清理(新架构新增; 旧核心状态挂在 Creature 对象上, 随对象一起消失)
// --------------------------------------------------------------------------------------------------
class ZhInstanceStage_CreatureAllScript : public AllCreatureScript
{
public:
    ZhInstanceStage_CreatureAllScript() : AllCreatureScript("ZhInstanceStage_CreatureAllScript") { }

    void OnCreatureRemoveWorld(Creature* creature) override
    {
        sStage->OnCreatureRemoveWorld(creature);
    }
};

// --------------------------------------------------------------------------------------------------
// 进图(旧 stage.cpp:159-191 `StagePlayerScript::OnMapChanged`)
// --------------------------------------------------------------------------------------------------
class ZhInstanceStage_PlayerScript : public PlayerScript
{
public:
    // ⚠️ 见文件头 ★ 3: `PLAYERHOOK_ON_MAP_CHANGED` 不参与门控, 列出来是已知误报。
    ZhInstanceStage_PlayerScript() : PlayerScript("ZhInstanceStage_PlayerScript", {
        PLAYERHOOK_ON_MAP_CHANGED
    }) { }

    void OnPlayerMapChanged(Player* player) override
    {
        sStage->OnPlayerMapChanged(player);
    }
};

void AddSC_zh_instance_stage()
{
    new ZhInstanceStage_WorldScript();
    new ZhInstanceStage_CreatureScript();
    new ZhInstanceStage_CreatureAllScript();
    new ZhInstanceStage_PlayerScript();
}
