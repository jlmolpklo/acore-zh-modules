// ==================================================================================================
// mod-zh-instance / B5 · 序位 45 InstanceDieTele(副本死亡传送)—— 头文件
//
// 旧核心位置: xiaohuaiazcore/src/server/scripts/Custom/Instance/InstanceDieTele.{h(21),cpp(57)}
//             + DataLoader.cpp:241 一行 `sInstanceDieTele->Load()`
//             + 5 处**内核分支**(MapManager.cpp:111 / Map.cpp:2663 / :2674 / :2699 / :2705)
//
// 玩法(一个可用能力 + 一个在新核心无法表达的能力, 都由 `_副本_死亡传送` 的 4 列驱动):
//   1) 副本死亡传送(可用): 玩家在**副本图**内释放尸体时, 若该图在表里有行, 就传送到本阵营配的
//      坐标点 + 复活 + 把尸体转成骨头(跳过跑尸与墓地传送); 没配 ⇒ 维持核心默认行为。
//      坐标点本身来自框架 B1 已迁移的共享坐标表 `_模板_坐标`(见下面的 ★ 落点 2)。
//   2) `是否唯一`(新核心无法表达): 旧核心拿它去**改内核**的副本进入检查, 见 [已知差异 1]。
//
// --------------------------------------------------------------------------------------------------
// 旧核心侵入面(逐条 -> 新落点)
//
//   旧调用点                                              | 新落点
//   ------------------------------------------------------|-----------------------------------------
//   DataLoader.cpp:241   sInstanceDieTele->Load()          | WorldScript::OnLoadCustomDatabaseTable
//   Player.cpp:6211      sInstanceDieTele->Tele(this)      | PlayerScript::OnPlayerCanRepopAtGraveyard
//     (在 Player::RepopAtGraveyard 里, 紧跟              |   ⚠️ 钩子在整个函数的**最顶部**, 且语义
//      sEvent->DiedTele(this) 之后)                       |     是"否决" ⇒ 靠"Tele 成功则返回 false
//                                                         |     拦下整条路"来等效旧核心的 `return`,
//                                                         |     逐句等价核对见下 ★ 1
//   MapManager.cpp:111   Unique(id) ⇒ 复用同一副本实例    | ✗ 不可表达([已知差异 1])
//   Map.cpp:2663         Unique(id) ⇒ 跳过"人数已满"      | ✗ 不可表达([已知差异 1])
//   Map.cpp:2674         Unique(id) ⇒ 跳过"进度中(raid)"  | ✗ 不可表达([已知差异 1])
//   Map.cpp:2699         Unique(id) ⇒ 跳过"无队伍拒入"    | ✗ 不可表达([已知差异 1])
//   Map.cpp:2705         Unique(id) ⇒ 跳过"队伍不匹配"    | ✗ 不可表达([已知差异 1])
//
//   ★ 落点 2(坐标来源): 旧核心读全局 `PosMap` —— 定义在旧 `CustomEvent/Event.cpp:462`, 由
//     `Event::LoadPos()`(旧 Event.cpp:464)从 `_模板_坐标` / `_position` 装满, 装载调用点是
//     `DataLoader.cpp:251 sEvent->LoadPos()`, 启动时**无条件**执行。
//     新架构里同一张表已由 **B1 mod-zh-framework 序位 12** 迁移
//     (`CustomScript::LoadCoordinates()`, 读 `坐标ID,地图ID,X坐标,Y坐标,Z坐标,O坐标`),
//     对外接口是 `sCustomScript->GetCoord(coordId, CoordTemplate&)`。
//     ⇒ 本模块**直接复用它**, 不再自己读一遍 `_模板_坐标`
//       (这正是 MIGRATION_PROGRESS §4.2 那条"不要重写第二份语义不同的版本"的要求)。
//     两侧都是启动时无条件装载 ⇒ 语义等价, 不算差异。
//     ⚠️ 唯一副作用: 本模块对 framework 产生了一条编译期依赖(见 features.txt 的依赖列),
//        且必须保证 `sCustomScript->LoadCoordinates()` 在本模块读到坐标**之前**跑完 ——
//        由于坐标只在"玩家死亡"时才读, 而装载发生在服务器启动阶段 ⇒ 天然满足。
//
// --------------------------------------------------------------------------------------------------
// ★ 1) `OnPlayerCanRepopAtGraveyard` 的粒度差异 + 逐句等价核对
//
//   新核心 `Player::RepopAtGraveyard()`(src/server/game/Entities/Player/Player.cpp:4994)
//   给了唯一一个插手点:
//       :4999   AreaTableEntry const* zone = sAreaTableStore.LookupEntry(GetAreaId());
//       :5001   if (!sScriptMgr->OnPlayerCanRepopAtGraveyard(this)) return;   ← 钩子(最顶部)
//       :5006   AREA_FLAG_NEED_FLY / 掉出地图 ⇒ ResurrectPlayer(0.5) + SpawnCorpseBones
//       :5012   GetClosestGraveyard(...)                                      ← 找墓地
//       :5026   m_deathTimer = 0;
//       :5030   if (ClosestGrave) TeleportTo(ClosestGrave...)                 ← 送墓地
//       :5046   RemovePlayerFlag(PLAYER_FLAGS_IS_OUT_OF_BOUNDS);
//
//   旧核心的插入点(旧 Player.cpp:6205-6212)在 `m_deathTimer = 0` **之后**、送墓地之前:
//       m_deathTimer = 0;
//       if (sEvent->DiedTele(this))        return;      // CustomEvent(序位 47)
//       if (sInstanceDieTele->Tele(this))  return;      // ← 本序位
//   ⇒ 新钩子在**更早**的位置, 靠"Tele 成功 ⇒ 返回 false"等效旧核心那个 `return`。
//   被跳过的语句逐句核对(**只有 Tele 成功时才会跳过**):
//     a) `AREA_FLAG_NEED_FLY` / 掉出地图 的 `ResurrectPlayer(0.5)` + `SpawnCorpseBones()`
//        —— 旧核心这一步在 Tele **之前**就执行了, 而 Tele 自己也会 `ResurrectPlayer(1.0)` +
//        `SpawnCorpseBones()` ⇒ 前者被后者整体覆写, 最终状态一致(旧核心相当于多复活了一次)。
//     b) `m_deathTimer = 0` —— Tele 内的 `ResurrectPlayer()` 自己就会把它置 0
//        (Player.cpp:4569); 且该计时器的自动复活分支要求**非副本图**
//        (PlayerUpdates.cpp:359 `if (m_deathTimer > 0 && !GetMap()->Instanceable() && ...)`)
//        而本路径只在副本图触发 ⇒ 双重无关。
//     c) `GetClosestGraveyard` / `TeleportTo(ClosestGrave)` / `SMSG_DEATH_RELEASE_LOC`
//        —— 正是本功能要**取代**的默认行为 ⇒ 必须跳过。
//     d) `RemovePlayerFlag(PLAYER_FLAGS_IS_OUT_OF_BOUNDS)` —— 旧核心那条 `return` 也在它之前
//        ⇒ 一致(不是"多跳了一步")。
//   ⚠️ Tele **失败**(该图没配行 / 坐标不存在)时必须返回 true 放行 ⇒ 与旧核心"继续往下走"一致。
//   ⚠️ Tele 内部**不判"是否存活"**(旧核心也没有): 只要在副本图内且坐标存在就传送 + 复活。
//      `RepopAtGraveyard` 允许在玩家存活时被调用(见 Player.cpp:4996 的注释) ⇒ 保留该语义。
//
// ★ 2) 与序位 47 CustomEvent 的**先后顺序**必须保住
//
//   旧核心的顺序固定: `sEvent->DiedTele(this)` 先, 本序位后(命中即 return, 后者不再执行)。
//   新架构两个钩子都挂在 `PLAYERHOOK_CAN_REPOP_AT_GRAVEYARD` 上, 而
//   `CALL_ENABLED_BOOLEAN_HOOKS`(ScriptMgrMacros.h:76-80)是**按 EnabledHooks 顺序遍历,
//   遇到返回 false 的立刻 return false** ⇒ 注册在先的跑完并拦下, 注册在后的**根本不会被执行**。
//   而 `EnabledHooks[v].emplace_back(script)`(ScriptMgr.h:791)是按 `new XxxScript()` 的顺序
//   追加 ⇒ **顺序 = ScriptLoader.cpp 里 `AddSC_zh_instance_*()` 的调用顺序**, 完全可控。
//   ⇒ 序位 47 落地后, `Addmod_zh_instanceScripts()` 里 **CustomEvent 必须排在 InstanceDieTele
//     之前**(本序位已在 ScriptLoader.cpp 那里写好注释与 TODO, 并在 features.txt 留了回归点)。
//
// --------------------------------------------------------------------------------------------------
// ★ 已知差异(无法在"核心零改动"下等价实现)
//
//   [1] `是否唯一`(旧 `Unique()`)的两组内核效果**无法表达**。旧核心把判断直接插进了 5 处核心
//       代码里, 而新核心对应位置都没有可插入的钩子:
//         * `MapMgr::CreateMap`(新核 MapMgr.cpp:114-121)只有 `CreateInstanceForPlayer` 一条路,
//           没有"复用已有实例"的分支, 也没有回调;
//         * `InstanceMap::CannotEnter`(新核 Map.cpp:1932 起, 是 `Map::CannotEnter` 的虚函数
//           override)在模块侧**无法子类化**(`InstanceMap` 由核心 `CreateInstanceForPlayer`
//           直接 new, 没有任何替换点);
//         * 唯一相邻的 `PlayerScript::OnPlayerCanEnterMap` 在 `MapMgr::PlayerCannotEnter` 里被
//           调用的位置**早于**上述检查(MapMgr.cpp:164), 且语义是**否决**(返回 false ⇒
//           `CANNOT_ENTER_UNSPECIFIED_REASON` 直接拒入), **不能用来放行**。
//       ⇒ 本模块照常装载 `是否唯一` 列、保留 `Unique()` 取值口(便于逐字对照旧核心, 将来上游若
//         提供钩子可直接接), 但**本模块内没有消费点**; `Load()` 对 `是否唯一 = 1` 的行打
//         `LOG_WARN`, 让这个功能缺口在开服日志里可见, 不被静默遗忘。
//       ⚠️ 上线核对(见 features.txt 序位 45 的回归点):
//          `是否唯一 = 1` 的那些地图 id 在新核心 `MapEntry` 里**是不是 dungeon**?
//          * 若**不是** dungeon ⇒ `MapMgr::PlayerCannotEnter` 会在
//            `if (!entry->IsDungeon()) return Map::CAN_ENTER;`(MapMgr.cpp:130)直接放行, 且
//            `MapMgr::CreateMap` 也不会走 `CreateInstanceForPlayer` ⇒ 旧 `Unique` 的两组效果
//            **天然成立**, 这条差异自动消失(连这个配置都不需要)。
//          * 只有"既是 dungeon、又配了 `是否唯一 = 1`"的图才真正受影响 ⇒ 需人工决策
//            (改 DBC 让该图非 dungeon, 或接受"人数/队伍/进度检查仍然生效")。
//
//   [2] `posId = 0` 时仍去查坐标(旧核心原样, 见 .cpp 的注释): 若线上 `_模板_坐标` 里存在
//       `坐标ID = 0` 的行, 则**所有**副本图的死亡都会被重定位到那一行(不论该图有没有配
//       `_副本_死亡传送`)。看着像隐患, 但不是"必然不工作" ⇒ 不"顺手修正", 逐字保留并给出
//       上线核查语句(见 .cpp)。
//
// --------------------------------------------------------------------------------------------------
// 线程安全
//   配置表 `_teleMap`: `Load()` 在世界初始化(单线程)时写入, 之后只读; 读写都用 `_dataMutex`
//   保护(house style 同本模块序位 42/43/44)。临界区只做一次哈希查找 + POD 拷贝,
//   `TeleportTo` / `ResurrectPlayer` / `SpawnCorpseBones`(会回调脚本、发包)**一律在锁外**。
//   本序位**没有**逐角色/逐地图内存状态 ⇒ 不需要 OnPlayerLogout / OnDestroyMap 清理。
// ==================================================================================================

#ifndef MODZH_INSTANCE_INSTANCEDIETELE_H__
#define MODZH_INSTANCE_INSTANCEDIETELE_H__

#include <mutex>
#include <unordered_map>

#include "Define.h"

class Player;

// --------------------------------------------------------------------------------------------------
// `_副本_死亡传送` 的一行(4 列)
// --------------------------------------------------------------------------------------------------
// ⚠️ 字段名与**旧核心源码**逐字一致(旧 InstanceDieTele.h:1-6 的 `InstanceDieTeleTemplate`)。
//    表是中文表, 但旧代码的结构体成员是英文 —— 照抄, 便于与旧核心对照。
struct InstanceDieTeleTemplate
{
    uint32 DieTelePos_A{0};   // 联盟死亡传送坐标ID(→ `_模板_坐标`.`坐标ID`)
    uint32 DieTelePos_H{0};   // 部落死亡传送坐标ID(→ `_模板_坐标`.`坐标ID`)
    bool   Unique{false};     // 是否唯一(见文件头 [已知差异 1]: 本模块无消费点)
};

class InstanceDieTele
{
public:
    static InstanceDieTele* instance()
    {
        static InstanceDieTele instance;
        return &instance;
    }

    // ---- 配置装载(旧 DataLoader.cpp:241 sInstanceDieTele->Load())----
    void Load();

    // ---- 副本内死亡重定位(旧 Player.cpp:6211 sInstanceDieTele->Tele(this))----
    //   返回 true = "已由本功能处理, 不要把玩家送去墓地"; 由 InstanceDieTeleHooks.cpp 的
    //   OnPlayerCanRepopAtGraveyard **取反**写成 `return !Tele(player);`(见文件头 ★ 1)。
    //   ⚠️ 旧核心对 `posId = 0` 也会去查坐标表 —— 逐字保留, 见 .cpp 的注释与 [已知差异 2]。
    bool Tele(Player* player);

    // ---- `是否唯一`(旧 InstanceDieTele.h:20)----
    //   ⚠️ 本模块**没有消费点**: 旧核心的 5 个调用点全在核心函数里, 新核心没有对应钩子
    //   (见文件头 [已知差异 1])。保留此取值口是为了逐字对照旧核心 + 将来若上游提供钩子可直接接。
    bool Unique(uint32 MapId) const;

private:
    InstanceDieTele() = default;

    std::unordered_map<uint32, InstanceDieTeleTemplate> _teleMap;   // 键 = 地图ID
    mutable std::mutex                                  _dataMutex;
};

#define sInstanceDieTele InstanceDieTele::instance()

#endif // MODZH_INSTANCE_INSTANCEDIETELE_H__
