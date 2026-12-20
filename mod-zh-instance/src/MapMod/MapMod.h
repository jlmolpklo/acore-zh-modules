// ==================================================================================================
// mod-zh-instance / B5 · 序位 43 MapMod(地图控制)—— 头文件
//
// 旧核心位置: xiaohuaiazcore/src/server/scripts/Custom/MapMod/MapMod.{h(95),cpp(539)} + DataLoader 一行
//
// 玩法(6 个独立能力, 全部由同一张 `_属性调整_地图` 驱动):
//   1) 地图级生物属性 —— 按 地图/地域/区域 + 难度 覆写该图内生物的一整套属性(等级/血量/伤害/
//      护甲/抗性/攻击间隔/光环)并附加额外掉落、击杀奖励、击杀公告;
//   2) 进入需求     —— 进 地图/地域/区域 时校验需求, 不满足则提示并送回炉石点;
//   3) 地图装备控制 —— 某些地图禁止穿戴某些部位的装备(进图时把违禁装备邮寄回去);
//   4) 地图光环     —— 按 地图+难度 给玩家挂/摘光环;
//   5) 区域触发器   —— 目标地图配了需求时, 走弹窗/传送的进入流程;
//   6) 离开副本重置 —— `离开副本后是否重置` 为真的副本, 离开时自动解绑。
//
// --------------------------------------------------------------------------------------------------
// 旧核心侵入面(逐条 -> 新落点, 详见 MapModHooks.cpp 文件头与 features.txt 序位 43)
//
//   旧调用点                                          | 新落点
//   --------------------------------------------------|------------------------------------------------
//   DataLoader.cpp:219        sMapMod->Load()         | WorldScript::OnLoadCustomDatabaseTable
//   Creature.cpp:484/1690     sMapMod->SetMod(c)      | **CreatureExtraModProvider 注册表**
//     (UpdateEntry / Respawn 各一处)                  |   (由 combat 序位 26 CreatureMod 消费, 见下)
//   Player.cpp:8357           OnEnterZone(this,zone) | PlayerScript::OnPlayerUpdateZone
//   Player.cpp:8363           OnEnterArea(this,area) | PlayerScript::OnPlayerUpdateArea
//   Player.cpp:12861          CanEquipItem(...)      | PlayerScript::OnPlayerCanEquipItem
//   MiscHandler.cpp:1029      PopOrTele(this,trig)   | AreaTriggerScript::OnTrigger
//   Rank.cpp:120 / 242        OnEnterMap(this)       | **MapEnterChecker 注册表**
//                                                      (由 chars 序位 40 Rank 到点回调)
//   MapMod.cpp:487 MapModPlayerScript::OnMapChanged  | PlayerScript::OnPlayerMapChanged
//   MapMod.cpp:529 MapModPlayerScript::OnUpdateZone  | PlayerScript::OnPlayerUpdateZone
//
// --------------------------------------------------------------------------------------------------
// ★ 为什么生物属性要走"注册表"而不是自己往 Creature 上写
//
//   旧核心把 20 个 `C_xxx` 字段挂在 Creature 上, 有**两个写入方**:
//     `_属性调整_生物`(生物级) → combat 序位 26 CreatureMod 已改为按 GUID 缓存命中的配置行;
//     `_属性调整_地图`(地图级) → 本序位。
//   新核心没有这些字段, 且领域模块之间禁止互相 #include ⇒ 由 mod-zh-base 的 CommonFunc 提供
//   中立数据块 `CreatureExtraModData` + 注册点, 本模块 `RegisterProviders()` 里注册提供器,
//   combat 的 CreatureMod 在"生物级配置没命中"时消费它。
//   **优先级与旧核心一致**: 旧核心先 `sMapMod->SetMod`(地图级) 后 `sCreatureMod->SetMod`(生物级),
//   后者无条件覆写全部字段 ⇒ 两级都命中时生物级整行覆盖地图级整行。
//
// --------------------------------------------------------------------------------------------------
// ★ 已知差异(无法在"核心零改动"下等价实现, 逐条注明)
//
//   [1] ~~`副本挑战等级`(旧 `Map::challengeLv`) 是旧核心给 Map 加的自定义字段, 新核心没有。~~
//       → ✅ **2026-09-19 已闭环**: 新核心仍然没有这个字段, 但值已由 **mod-zh-base 的中立注册表**
//       接回来 —— `sCF->GetMapChallengeLevel(Map*)`(序位 46 Challenge 注册, 未注册时返回 0)。
//       本模块的 6 个消费点已全部改读它(见 MapMod.cpp 的注释), 其中"离开副本后重置"那一处
//       需要**上一张图**的挑战等级, 而那张图的 `Map*` 可能已销毁 ⇒ 由 `LastMapInfo` 在快照时捕获。
//       ⚠️ 关掉 Challenge 模块(`-DDISABLED_AC_MODULES`)⇒ 提供器未注册 ⇒ 恒返回 0 ⇒
//          行为与迁移前完全一致(表里 `副本挑战等级 != 0` 的行不命中)。
//   [2] `是否加载原掉落`(SrcLoot = false) 需要"阻止原掉落表加载", 而新核心的掉落钩子是 After
//       (加载完成后才触发), 无法阻止 ⇒ **本模块不实现该列**(与序位 26 同款结论)。
//   [3] 区域触发器的"进入确认弹窗"被折叠为一次即时校验(迁移铁律 4: 不复用旧
//       `CommonFunc::SendAcceptOrCancel` 的假 gossip 面板 + menuId 核心分派)。
//       旧路径: 踩触发器 -> 弹框 -> 玩家确认 -> 校验 -> 扣需求 -> 传送;
//       新路径: 踩触发器 -> 校验 -> 达标则扣需求并传送 / 不达标则聊天提示。
//       ⚠️ 玩家可感知差异: 不再有"确认"这一步。
//   [4] `areatrigger_scripts` 每个触发器只能绑**一个**脚本(ScriptMgr 查表取单条), 而旧核心是在
//       HandleAreaTriggerOpcode 末尾对**所有**触发器无条件兜底调 PopOrTele。新核心只能覆盖
//       "被显式绑到本模块脚本名"的触发器 ⇒ 本模块的 SQL 用 `areatrigger_teleport` JOIN
//       `_属性调整_地图` 把"目标地图配了进入需求"的触发器绑上(见 sql/base 的说明)。
//       序位 46 Challenge 落地时**不要**去抢这个绑定, 改为 `sCF->RegisterAreaTriggerHandler(...)`
//       注册抢占处理器(本模块的脚本会先问它们)。
//   [5] 离开副本后的重置判定: 旧核心读 `player->LastMap`(自定义字段, 在 `Player::TeleportTo`
//       的两个分支里赋值); 新核心没有该字段 ⇒ 本模块自管"上一次所在的地图"(_lastMap)。
//       语义等价(见 .cpp 里 OnPlayerMapChanged 的注释)。
//
// --------------------------------------------------------------------------------------------------
// ★ 跨批次待办(本序位刻意不实现, 不要误当成漏掉)
//
//   * 旧 `MapModPlayerScript::OnMapChanged` 里还有两句:
//         `player->InitMapTempItems(player->GetMapId())` 与 `sEM->Update(player, 0)`;
//     以及 `OnUpdateZone` 里的 `player->InitAreaTempItems(newArea)`。
//     这三个都属 **EquipmentManager(B6 序位 55)**。
//
//     ✅ **已定案(2026-09-20): 不补调, 本 TODO 关闭(不是"漏了")**。理由(详见
//     MIGRATION_PROGRESS.md §11.14 与 mod-zh-economy/features.txt 序位 55 定案):
//       ① 旧核心 `EquipmentManager::Load()` 里唯一的 `EquipmentVec.push_back(Temp)` 是
//          **注释掉的**(工作区 EquipmentManager.cpp:196; 2021-05-27 补丁 commit-24bdf9e:56180
//          同样是注释的) ⇒ `EquipmentVec` **恒空**, 这三个调用全部遍历空容器 = 零行为;
//       ② 配套的 `_equipment` 表在旧核心 SQL 里**根本不存在**, 即便打开 Load 也读不到数据;
//       ③ 该模块唯一还活着的是 `InKeyings`(判槽位 99..117)在 `ItemHandler.cpp` 的 5 处拦截,
//          而新核心 **没有任何物品移动/交换/销毁类 PlayerScript 钩子** ⇒ 零核心改动下不可复现。
//     ⇒ 补调这三条只会引入"每次切地图/切区域遍历一个永远为空的容器"的死代码, 故**刻意不做**。
//     将来若真要恢复"地图/地域临时装备"功能, 属**新功能**(需改核心约 10 处),
//     不属迁移范围, 应另开议题。
//
// --------------------------------------------------------------------------------------------------
// 线程安全: 三张配置表由 Load() 在世界初始化时写入, 之后只读, 读写都用 `_dataMutex` 保护
//   (house style 同 mod-zh-chars 的 Rank / mod-zh-instance 序位 42)。
//   本序位**有**逐角色内存状态(`_lastZone` / `_lastMap`, 见上 [5] 与 OnEnterZone 注释),
//   用独立的 `_stateMutex` 保护, 并在 OnPlayerLogout 里清理, 不留悬空的 ObjectGuid 键。
//   取锁顺序固定为 **先 `_stateMutex` 后 `_dataMutex`**(绝不反向), 临界区都只做拷贝。
// ==================================================================================================

#ifndef MODZH_INSTANCE_MAPMOD_H__
#define MODZH_INSTANCE_MAPMOD_H__

#include <mutex>
#include <unordered_map>
#include <vector>

#include "CommonFunc.h" // CreatureExtraModData(跨模块中立数据块)
#include "Define.h"
#include "ObjectGuid.h"

class AreaTrigger;
class Creature;
class Player;

// 旧 `MAX_CUSTOM_LOOT_COUNT`(= combat 序位 26 的同名常量; base 已用 CREATURE_EXTRA_LOOT_COUNT 表达)
constexpr uint8 MAP_MOD_LOOT_COUNT = 5;
static_assert(MAP_MOD_LOOT_COUNT == CREATURE_EXTRA_LOOT_COUNT,
              "地图级与生物级的掉落列数必须一致");

// --------------------------------------------------------------------------------------------------
// `_属性调整_地图` 的一行
// --------------------------------------------------------------------------------------------------
// ⚠️ 字段名与**旧核心源码**逐字保持一致(包括它把 `地域ID` 叫 Area、把 `区域ID` 叫 Zone 这件事)。
//    旧核心就是这么写的, 而线上库的值是按旧代码的用法填进去的 —— 改名会让语义看起来"更正",
//    却与线上数据对不上。判据: `SetMod` 里 `zone = creature->GetZoneId()` 比的是 `Zone`(字段 3),
//    `area = creature->GetAreaId()` 比的是 `Area`(字段 2) ⇒ 旧核心的 `Zone`=WoW 的 zone,
//    `Area`=WoW 的 sub-area。**照抄, 不要"修"**。
struct MapModTemplate
{
    uint32 map{0};                                     // 地图ID
    uint32 area{0};                                    // 地域ID(见上: 旧核心命名与 WoW 语义相反)
    uint32 zone{0};                                    // 区域ID(同上)
    uint32 reqId{0};                                   // 进入需求模板ID
    uint32 diff{0};                                    // 副本难度
    uint32 modType{0};                                 // 怪物类型(0 普通 / 1 BOSS / 2 两者)
    uint8  level{0};                                   // 等级
    uint32 health{0};                                  // 生命值
    float  meleeDmg{0.0f};                             // 物理伤害值或倍率
    float  spellDmgMod{1.0f};                          // 法术伤害倍率
    float  healMod{1.0f};                              // 治疗效果倍率
    float  reduceDmgPct{0.0f};                         // 减伤百分比
    int32  resistance{-1};                             // 抗性值(-1 = 由 creature_template 决定)
    uint32 killRewId{0};                               // 击杀奖励模板ID
    float  killRewChance{0.0f};                        // 击杀奖励几率
    bool   killAnnounce{false};                        // 击杀是否全服提示
    int32  armor{-1};                                  // 护甲值(-1 = 由 creature_template 决定)
    uint32 challengeLv{0};                             // 副本挑战等级(见文件头 [已知差异 1])
    uint32 attackTime{0};                              // 攻击间隔
    int32  addTalismanValue{0};                        // 击杀奖励法宝值
    int32  addRankValue{0};                            // 击杀奖励自定义等级值
    bool   resetOnLeave{false};                        // 离开副本后是否重置
    uint32 lootId[MAP_MOD_LOOT_COUNT] = { };           // 掉落ID1..5
    std::vector<int32> auraVec;                        // 光环组(正=固定, 负=随机池成员)
    uint32 randomAuraCount{0};                         // 随机光环数
    float  hpMod{1.0f};                                // 生命值倍率
    uint32 killGroupRewId{0};                          // 队伍击杀奖励模板ID
    float  killGroupRewChance{0.0f};                   // 队伍击杀奖励倍率
    uint32 killRewGameObject{0};                       // 击杀召唤物体ID
    bool   srcLoot{true};                              // 是否加载原掉落(见文件头 [已知差异 2])
    uint32 randSpellGroupId{0};                        // 随机技能组模板ID(旧核心全库无读取点)
};

// `_属性调整_地图_玩家` 的一行(按 地图+难度 给玩家挂光环)
struct MapModPlayerTemplate
{
    uint32 map{0};                                     // 地图ID
    uint8  diff{0};                                    // 副本难度
    uint32 challengeLv{0};                             // 副本挑战等级(见文件头 [已知差异 1])
    std::vector<uint32> auraVec;                       // 获得光环组(空格分隔)
};

class MapMod
{
public:
    static MapMod* instance()
    {
        static MapMod instance;
        return &instance;
    }

    // ---- 配置装载(旧 DataLoader.cpp:219 sMapMod->Load())----
    void Load();

    // ---- 跨模块接缝: 把本模块的能力注册到 mod-zh-base 的中立注册表 ----
    //   由 MapModHooks.cpp 的 OnLoadCustomDatabaseTable 在 Load() 之后调用(顺序无关, 但放一起更清楚)。
    void RegisterProviders();

    // ---- 地图级生物属性(旧 MapMod::SetMod 的等价物)----
    //   返回 true = 命中了某一行, 且已把整行填进 out(供 CreatureExtraModData 消费)。
    bool SetMod(Creature* creature, CreatureExtraModData& out);

    // ---- 进入需求(旧 OnEnterMap / OnEnterZone / OnEnterArea)----
    //   三个函数都返回"是否放行"(旧语义): false 表示已提示 + 已送回炉石点。
    bool OnEnterMap(Player* player);
    bool OnEnterZone(Player* player, uint32 zone);
    bool OnEnterArea(Player* player, uint32 area);

    // ---- 离开副本后重置(旧 MapMod::ResetInstance)----
    //   `diff` 用 int32: 旧核心的 `diff == -1`(全难度)语义, 与序位 42 同一处理。
    void ResetInstance(Player* player, int32 diff, uint32 mapId);

    // ---- 区域触发器(旧 MapMod::PopOrTele)----
    //   返回 true = 已接管(核心不要再走它自己的默认传送)。
    bool PopOrTele(Player* player, uint32 triggerId);

    // ---- 地图装备控制 ----
    void RemoveItem(Player* player);
    bool CanEquipItem(Player* player, uint8 slot, uint32 itemId) const;

    // ---- 地图光环 ----
    void ReApplyMapAura(Player* player);

    // ---- 旧 MapModPlayerScript 的两个钩子体 ----
    void OnPlayerMapChanged(Player* player);
    void OnPlayerZoneChanged(Player* player, uint32 newZone); // 旧 OnEnterZone 的"带守卫"外壳
    void OnPlayerLogout(Player* player);

private:
    MapMod() = default;

    // 增删查三张配置表; 调用方负责持 `_dataMutex`(内部不留锁, 便于批量读)
    void LoadMapItems();
    void LoadMapMods();
    void LoadPlayerMods();

    std::vector<MapModTemplate>       _mapMods;        // `_属性调整_地图`
    std::unordered_map<uint32, std::unordered_map<uint8, bool>> _mapItems; // `_地图装备控制`
    std::vector<MapModPlayerTemplate> _playerMods;     // `_属性调整_地图_玩家`
    mutable std::mutex                _dataMutex;

    // 逐角色状态(见文件头 [5] 与 OnEnterZone 注释); 取锁顺序: _stateMutex 先, _dataMutex 后
    struct LastMapInfo
    {
        uint32 mapId{0};
        uint32 diff{0};
        // ★ 旧核心在 `OnMapChanged` 里读的是 `player->LastMap->challengeLv` —— 那张图**已经被离开**,
        //   新架构下它的 `Map*` 可能已销毁(实例卸载)⇒ 不能存指针, 只能在**快照那一刻**把值抄下来。
        //   语义等价: `challengeLv` 是"只在为 0 时才赋值"的一次性字段, 而快照发生在玩家**已在**该图
        //   之后(Challenge 的 `OnPlayerEnterAll` 早于本模块的 `OnPlayerMapChanged`)⇒ 抄到的就是终值。
        uint32 challengeLv{0};
        bool   isDungeon{false};
    };

    std::unordered_map<ObjectGuid, uint32>      _lastZone; // 旧核心的 `m_zoneUpdateId != newZone` 守卫
    std::unordered_map<ObjectGuid, LastMapInfo> _lastMap;  // 旧核心的 `player->LastMap`
    mutable std::mutex                          _stateMutex;
};

#define sMapMod MapMod::instance()

// --------------------------------------------------------------------------------------------------
// 旧 FunctionCollection / CommonFunc 里的进入地图弹窗 menuId(`case 994`)。逐字保留旧值(改值等于改协议)。
// ⚠️ 新架构**不使用**它(见文件头 [已知差异 3]), 仅作留档, 供线上核对旧行为时对照。
// --------------------------------------------------------------------------------------------------
constexpr uint32 MAP_MOD_ENTER_MENU_ID = 994;

#endif // MODZH_INSTANCE_MAPMOD_H__
