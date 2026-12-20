#include "MapMod.h"

#include "CommonFunc.h"
#include "Item.h"
#include "Player.h"
#include "ScriptMgr.h"

// ==================================================================================================
// 序位 43 MapMod —— 核心钩子接入
//
// 旧调用点 -> 新钩子 对照表
// --------------------------------------------------------------------------------------------------
//   旧核心位置                                          | 新核心落点                          | 级别
//   ----------------------------------------------------|------------------------------------|------
//   DataLoader.cpp:219      sMapMod->Load()              | WorldScript::                      | (A)
//                                                        |  OnLoadCustomDatabaseTable         |
//   Creature.cpp:484/1690   sMapMod->SetMod(creature)    | **CreatureExtraModProvider 注册表** | (B)
//     (UpdateEntry / Respawn)                            |  -> combat 序位 26 CreatureMod     |
//                                                        |     OnCreatureSelectLevel 里消费    |
//   Player.cpp:8357         OnEnterZone(this, newZone)   | PlayerScript::OnPlayerUpdateZone   | (C)
//   Player.cpp:8363         OnEnterArea(this, newArea)   | PlayerScript::OnPlayerUpdateArea   | (A)
//   Player.cpp:12861        CanEquipItem(...)            | PlayerScript::OnPlayerCanEquipItem | (D)
//   MiscHandler.cpp:1029    PopOrTele(this, triggerId)   | AreaTriggerScript::OnTrigger       | (E)
//   Rank.cpp:120/242        OnEnterMap(this)             | **MapEnterChecker 注册表**          | (B)
//                                                        |  -> chars 序位 40 Rank 调用         |
//   MapMod.cpp:492          MapModPlayerScript::          | PlayerScript::OnPlayerMapChanged   | (C)
//                            OnMapChanged                 |                                    |
//   MapMod.cpp:529          MapModPlayerScript::          | PlayerScript::OnPlayerUpdateZone   | (C)
//                            OnUpdateZone                 |                                    |
//
//   (A) = 语义完全等价(钩子的参数/时机与旧调用点一一对应);
//   (B) = 跨模块调用改为 base 的中立注册表(领域模块之间禁止互相 #include);
//   (C) = 语义等价, 但"旧值"需本模块自管(见下);
//   (D) = 效果等价, 错误码不同(见下);
//   (E) = 位置与旧核心略有差异, 用返回值接管(见下)。
//
// --------------------------------------------------------------------------------------------------
// ★ (C) 两处"旧值"的自管
//
//   1) `OnPlayerUpdateZone`(核心 PlayerUpdates.cpp:1297) **不给旧 zone**, 而它在核心里的调用点是
//      无条件的(同 zone 的强制刷新也会走到, 例如 MovementHandler.cpp:276 的传送落地)
//      ⇒ 旧核心那句 `if (m_zoneUpdateId != newZone)` 的守卫必须自己记
//      (MapMod::OnPlayerZoneChanged 里的 `_lastZone`)。
//      **不补这个守卫会重复扣需求**: 每跳一次 tick 就 `sReq->Check` + `sReq->Des` 一次。
//   2) `OnPlayerMapChanged` 里的"离开副本后重置"需要知道**离开的是哪张图**。旧核心读
//      `player->LastMap`(自定义字段, 在 `Player::TeleportTo` 的两个分支里赋值); 新核心没有
//      ⇒ 本模块自管 `_lastMap`(进图时记下当前图, 下次进图时它就是"上一张图")。见 MapMod.cpp。
//
//   ⚠️ 与 `OnPlayerUpdateArea` 的差异: 那个钩子**给了** oldArea(`Player::UpdateArea` 内部、
//      在 `m_areaUpdateId = newArea` 之前触发) ⇒ 旧守卫 `m_areaUpdateId != newArea` 直接写成
//      `oldArea == newArea → return` 即可, 不需要任何状态。两个钩子解法的差异是核心给的
//      参数不同造成的, 不是笔误。
//
// --------------------------------------------------------------------------------------------------
// ★ (D) CanEquipItem 的返回语义
//
//   旧核心: `if (!sMapMod->CanEquipItem(...)) return EQUIP_ERR_ITEM_CANT_BE_EQUIPPED;`
//   新核心: 钩子返回 false ⇒ `Player::CanEquipItem` 返回 `EQUIP_ERR_CANT_DO_RIGHT_NOW`
//           (PlayerStorage.cpp:1886-1887)。
//   ⇒ **可不可以穿**这件事完全一致, 只有客户端看到的失败原因码不同(旧: 不能装备该物品;
//     新: 现在不能这么做)。这属于"核心零改动下不可表达"的部分, 如实记录。
//
// --------------------------------------------------------------------------------------------------
// ★ (E) 区域触发器的接管位置与 `areatrigger_scripts` 的单绑定限制
//
//   旧核心(MiscHandler.cpp)把 `sMapMod->PopOrTele` 放在**最后**、tavern / 战场 / OutdoorPvP
//   全部提前 return 之后, 且对**所有**触发器无条件兜底。新核心唯一的区域触发器钩子是
//   `sScriptMgr->OnAreaTrigger`(MiscHandler.cpp:727), 位置**更早**, 而且
//   `areatrigger_scripts` 每条触发器只能绑**一个**脚本(ScriptMgr 查表取单条)。
//   因此:
//     * 本模块的脚本 `ZhInstanceMapModAreaTrigger` 只能覆盖"被显式绑到它"的触发器
//       (sql/base 的 SQL 用 `areatrigger_teleport` JOIN `_属性调整_地图` 挑出"目标地图配了
//        进入需求"的那些, 只绑这一小撮 —— 其余触发器不受影响, 旧核心对它们本来也不做事);
//     * 只对"目标地图配了 reqId"的触发器返回 true; 其余一律返回 false, 交回核心原生流程
//       (那条流程与旧 PopOrTele 的 reqId==0 分支逐字等价, 且更完整)。
//     * 序位 46 Challenge 落地时**不要**去抢这个绑定, 改为 `sCF->RegisterAreaTriggerHandler(...)`
//       注册抢占处理器 —— 本脚本会先问它们(旧核心的顺序就是"挑战模式先, 地图需求兜底")。
//
// --------------------------------------------------------------------------------------------------
// ★ 跨批次待办(本序位刻意不实现, 见 MapMod.h 说明)
//
//   旧 `MapModPlayerScript::OnMapChanged` 里的 `player->InitMapTempItems(...)` / `sEM->Update(...)`
//   与 `OnUpdateZone` 里的 `player->InitAreaTempItems(...)` 都属 EquipmentManager(B6 序位 55)。
//   落地后补调的位置在 MapMod.cpp 的 `MapMod::OnPlayerMapChanged`(已留注释)与下面的
//   `OnPlayerUpdateZone`(已留注释)。
// ==================================================================================================

// --------------------------------------------------------------------------------------------------
// 配置装载(旧 DataLoader.cpp:219)
// --------------------------------------------------------------------------------------------------
class ZhInstanceMapMod_WorldScript : public WorldScript
{
public:
    ZhInstanceMapMod_WorldScript() : WorldScript("ZhInstanceMapMod_WorldScript", {
        WORLDHOOK_ON_LOAD_CUSTOM_DATABASE_TABLE,
        WORLDHOOK_ON_AFTER_CONFIG_LOAD
    }) { }

    void OnLoadCustomDatabaseTable() override
    {
        sMapMod->Load();

        // 装载完再注册跨模块接缝(提供器读的是上面刚装载的表, 顺序上必须在其后)
        sMapMod->RegisterProviders();
    }

    // 旧 `DataLoader.cpp:281 DataLoaderWorldScript::OnAfterConfigLoad(bool)` —— 手工 `.reload config`。
    // ⚠️ `if (reload)` 守卫**必需**: 启动时本钩子(`World.cpp:297`, 实参 `false`)**早于**
    //    `OnLoadCustomDatabaseTable`(`:376`), 不加守卫会在启动时把表白读一遍。
    // ⚠️ 本分支**只**重跑 `Load()`, **不**重跑 `RegisterProviders()` —— 同 ChallengeHooks 的理由:
    //    那是往 base 中立注册表里 `Register*` 的装配动作, 提供器读的是 `sMapMod` 的成员,
    //    而成员已被本次 `Load()` 换新 ⇒ 无需重新注册。
    void OnAfterConfigLoad(bool reload) override
    {
        if (reload)
            sMapMod->Load();
    }
};

// --------------------------------------------------------------------------------------------------
// 地图装备控制 + 逐角色状态清理
// --------------------------------------------------------------------------------------------------
class ZhInstanceMapMod_PlayerScript : public PlayerScript
{
public:
    // ⚠️ `PLAYERHOOK_ON_MAP_CHANGED` 在这里其实**不参与门控**: 核心分发
    //    `PlayerScript::OnPlayerMapChanged` 的地方是 AllMapScript.cpp:191 的
    //    `ExecuteScript<PlayerScript>(...)`, 而 `ExecuteScript` 是**遍历全部脚本**、
    //    不查 `EnabledHooks`(见 ScriptMgrMacros.h)。列出来只为与其它模块/上游(mod-ale)写法一致;
    //    apps/verify_module.py 第 [4] 项会因为"它的枚举表只认 CALL_ENABLED_HOOKS"而提示
    //    "多列了 PLAYERHOOK_ON_MAP_CHANGED"(非致命), 属已知误报。
    ZhInstanceMapMod_PlayerScript() : PlayerScript("ZhInstanceMapMod_PlayerScript", {
        PLAYERHOOK_ON_MAP_CHANGED,
        PLAYERHOOK_ON_UPDATE_ZONE,
        PLAYERHOOK_ON_UPDATE_AREA,
        PLAYERHOOK_CAN_EQUIP_ITEM,
        PLAYERHOOK_ON_LOGOUT
    }) { }

    // 旧 MapMod.cpp:492 MapModPlayerScript::OnMapChanged
    void OnPlayerMapChanged(Player* player) override
    {
        sMapMod->OnPlayerMapChanged(player);
    }

    // 旧 Player.cpp:8357 `if (m_zoneUpdateId != newZone) sMapMod->OnEnterZone(this, newZone);`
    // (守卫由本模块自管, 见文件头 (C) 第 1 条)
    void OnPlayerUpdateZone(Player* player, uint32 newZone, uint32 /*newArea*/) override
    {
        sMapMod->OnPlayerZoneChanged(player, newZone);

        // [跨批次待办] 旧 MapModPlayerScript::OnUpdateZone 还调 `player->InitAreaTempItems(newArea)`
        //  —— 属 EquipmentManager(B6 序位 55), 落地后在此补调。
    }

    // 旧 Player.cpp:8363 `if (m_areaUpdateId != newArea) sMapMod->OnEnterArea(this, newArea);`
    // 钩子给的 oldArea 就是 `m_areaUpdateId`(在它被更新之前取的值) ⇒ 守卫直接可写。
    void OnPlayerUpdateArea(Player* player, uint32 oldArea, uint32 newArea) override
    {
        if (oldArea == newArea)
            return;

        sMapMod->OnEnterArea(player, newArea);
    }

    // 旧 Player.cpp:12861 `if (!sMapMod->CanEquipItem(this, eslot, pItem->GetEntry())) ...`
    bool OnPlayerCanEquipItem(Player* player, uint8 slot, uint16& /*dest*/, Item* pItem, bool /*swap*/,
                              bool /*not_loading*/) override
    {
        if (!pItem)
            return true;

        return sMapMod->CanEquipItem(player, slot, pItem->GetEntry());
    }

    // 新架构新增: 丢弃逐角色状态(`_lastZone` / `_lastMap`), 不留悬空的 ObjectGuid 键。
    // 旧核心把这两份状态挂在 Player 自己的字段上, 随对象销毁, 不需要这一步。
    void OnPlayerLogout(Player* player) override
    {
        sMapMod->OnPlayerLogout(player);
    }
};

// --------------------------------------------------------------------------------------------------
// 区域触发器(旧 MiscHandler.cpp:1029 `sMapMod->PopOrTele(player, triggerId)`)
//
// ⚠️ 脚本名必须与 sql/base 里 `areatrigger_scripts`.`ScriptName` 逐字一致 —— 改名等于解绑,
//    而且是**静默解绑**(无报错, 走到触发器上什么都不发生)。
// --------------------------------------------------------------------------------------------------
class ZhInstanceMapMod_AreaTriggerScript : public AreaTriggerScript
{
public:
    ZhInstanceMapMod_AreaTriggerScript() : AreaTriggerScript("ZhInstanceMapModAreaTrigger") { }

    // 返回值: true = 已接管(核心不再走它自己的默认传送), false = 交回核心。
    bool OnTrigger(Player* player, AreaTrigger const* trigger) override
    {
        if (!player || !trigger)
            return false;

        // 旧核心的顺序: `if (!sChallengeMod->AddGossipOrTele(player, triggerId)) sMapMod->PopOrTele(...)`
        // ⇒ 先问别的模块(序位 46 挑战模式等)要不要抢占, 没人抢就由本模块兜底。
        if (sCF->RunAreaTriggerHandlers(player, trigger->entry))
            return true;

        return sMapMod->PopOrTele(player, trigger->entry);
    }
};

void AddSC_zh_instance_mapmod()
{
    new ZhInstanceMapMod_WorldScript();
    new ZhInstanceMapMod_PlayerScript();
    new ZhInstanceMapMod_AreaTriggerScript();
}
