#ifndef MODZH_PVP_FACTION_H__
#define MODZH_PVP_FACTION_H__

#include <map>
#include <mutex>
#include <string>
#include <unordered_map>

#include "Define.h"
#include "ObjectGuid.h"
// `GOSSIP_ACTION_INFO_DEF`(= 1000, 旧核心同值) —— gossip action 空间的基点, 见下方两个常量。
// 两个核心的取值一致, 因此旧核心的 action 编码可以逐位沿用(不需要重新编号)。
#include "ScriptedGossip.h"

class Object;
class Player;

// 旧 `FunctionCollection.h:16` `#define SENDER_FACTION 9002`(全项目唯一的 9002 使用者)。
constexpr uint32 SENDER_FACTION = 9002;

// 旧 `Faction.h:1-8` `struct FactionTemplate` —— 一行 `__自定义阵营` 的配置。
struct FactionInfo
{
    std::string name;        // 自定义阵营名称
    std::string gossipText;  // 菜单文本
    uint32      rewId;       // 加入阵营奖励模板 ID(`_模板_奖励`)
    std::string suffix;      // 名字后缀(**照读不显示**: 序位 73 CharNameMod 已定案不可表达)
    uint32      quitReqId;   // 退出阵营需求模板 ID(`_模板_需求`)
};

// ==================================================================================================
// mod-zh-pvp / B7 · 序位 61 Faction(自定义阵营) —— 业务层
//
// 玩法一句话: 运营在 `__自定义阵营` 里配置若干个"门派"(ID/名称/菜单文本/加入奖励/退出需求/
// 名字后缀); 玩家在**主功能菜单**里点"自定义阵营"进入门派列表, 选一个 → 确认加入(发加入奖励、
// 名字挂后缀); 已在门派里时只能"退出"(先过退出需求并扣除)。
//
// 旧核心侵入面 -> 新核心落点(逐条对照见 `FactionHooks.cpp` 文件头)
// --------------------------------------------------------------------------------------------------
//   `DataLoader.cpp:250 sFaction->Load()`
//     (+ `DataLoader.cpp:281/283 OnAfterConfigLoad` 里 `LoadAll()` 又调一次)   → WorldScript::
//                                                          OnLoadCustomDatabaseTable
//                                                          (+ OnAfterConfigLoad(reload) 保留手工重载)
//   `Faction.cpp:19-41  Faction::Load()`(世界库 `__自定义阵营`)  → 本类 Load()
//   `Faction.cpp:196-206 FactionScript::OnLogin`
//     (`SELECT faction FROM characters WHERE guid = %u`)     → PlayerScript::OnPlayerLogin
//                                                          + 模块自管角色库表 `_阵营`
//                                                          (新核心 `characters` 表没有 `faction` 列,
//                                                           零核心改动 ⇒ 落模块自管表, 见 sql/base)
//   `Faction.cpp:119-120 player->faction = X` +
//     `UPDATE characters SET faction = %u WHERE guid = %u`   → 本类 SetFaction()(内存 + `_阵营` 落库)
//   `Player.h:1411 uint32 faction`(**核心字段**)             → 本类 `m_factions`(按 ObjectGuid 索引)
//   `MainFunc.cpp:538   case MF_FACTION: sFaction->AddGossip` → 本类 RegisterToMainFunc()
//                                                          (`sMF->RegisterHandler(MF_FACTION)`)
//   `MainFunc.cpp:351   case SENDER_FACTION: sFaction->Action`→ 本类 RegisterToMainFunc()
//                                                          (`sMF->RegisterSender(SENDER_FACTION)`)
//   `Requirement.cpp:560 player->faction != meetFaction` +
//     `:270/:825/:962 sFaction->GetName(meetFaction)`        → 本类 RegisterToRequirement()
//                                                          (`sReq->RegisterFactionReader`)
//   `Faction.cpp:96  player->InEvent()`                     → `sEvent->InEvent(player)`
//                                                          (`Player::InEvent()` 属 mod-zh-instance,
//                                                           见下面"★ 跨模块依赖")
//   `Faction.cpp:107/:110 sReq->Check / sReq->Des`           → framework `sReq`(签名已带默认实参)
//   `Faction.cpp:116 sRew->Rew(player, rewId)`              → framework `sRew`
//   `Faction.cpp:121 sCharNameMod->UpdateSuffix(...)`        → ❌ **已定案不迁移**(序位 73, 见 SetFaction)
//
// ★ 本序位的"提升可读性 / 可维护性"落点
// --------------------------------------------------------------------------------------------------
// (1) 旧核心有 **5 份逐字相同的 `std::map::find` + 各写一个默认值**的样板
//     (`GetName` / `GetGosstipText` / `GetRewId` / `GetReqId` / `GetSuffix`,`Faction.cpp:44-91`,
//      每份 7 行 = 35 行) ⇒ 收敛为**一个** `FindLocked()`(找不到返回 nullptr), 5 个取值口
//     各剩一行。默认值语义("找不到 → `[无]` / 空串 / 0")集中在一处声明, 不可能再各改各的。
// (2) 旧 `Faction::Action` 的 gossip action 是**裸算式** `GOSSIP_ACTION_INFO_DEF + x` /
//     `2 * GOSSIP_ACTION_INFO_DEF + y`, 两层分支靠 `>` 比较硬分; 且"确认加入"那支写的是
//     `2 * DEF + action - DEF`(等价于 `2 * DEF + faction`, 但读起来像另一个公式)。
//     ⇒ 命名化为 `FACTION_ACTION_SELECT` / `FACTION_ACTION_CONFIRM` 两个基点 + 唯一的解码器
//       `DecodeAction()`, 两层的判据与取值只此一处。
// (3) 旧 `Faction::AddGossip` 把"自己的阵营"与"其余阵营"写成**两段循环**(第二段用同名变量
//     遮蔽第一段的 `iter`,`Faction.cpp:127-146`)⇒ 合并为**一次有序遍历**, 展示顺序逐条不变。
// (4) 旧 `Faction::Action` 的分支体里混着"取菜单文本 + 建按钮 + 发包", 与"确认/拒绝"两种
//     语义挤在同一个函数里 ⇒ 拆出 `ShowSubMenu()` 与 `Confirm()`。
// (5) gossip 下发**不再放在临界区里**: 锁内只做配置快照, 锁外逐条 `AddGossipItemFor`
//     (并发红线 —— 临界区只放读改写)。
//
// ★ 已修复的旧核心缺陷(逐条留痕三段式见 `features.txt` 序位 61 节)
// --------------------------------------------------------------------------------------------------
// [1] **可伪造的 action ⇒ 跳过退出需求 + 反复刷加入奖励**(安全类, 玩家可感知)
//     旧 `Faction::Action(Faction.cpp:153-168)` 把确认层解成"`faction == player->faction`
//     就退出, 否则一律加入"。菜单本身**从不**提供"已有门派时直接换门派"这条路(有归属时点别的
//     门派只显示说明文字、连按钮都不给), 但 action 由客户端回传、核心不校验 ⇒ 伪造
//     `2 * GOSSIP_ACTION_INFO_DEF + 目标门派` 即可:
//       ① 绕过退出需求(`Join(player, faction)` 走的是 else 分支, 根本不读 quitReqId);
//       ② 每次换门派都重领一次 `加入阵营奖励模板ID` ⇒ 可反复刷奖励。
//     本实现把确认层收紧成**菜单实际提供的那两条路**(退出当前 / 中立时加入),
//     其余一律拒绝并 `LOG_DEBUG` 留痕; 同时要求目标门派**存在于配置表**。
// [2] **误导性的成功提示**: 旧 `Action` 不检查 `Join` 的返回值 —— 活动期间加入会被 `Join` 的
//     首行拦下(先打"事件中不能加入门派！"), 紧接着 `Action` 又打一条"加入XX" ⇒ 两条自相矛盾
//     的消息。本实现让 `Join` 返回 bool, 失败时不再打成功消息。
// [3] **编码修正(非行为变更)**: 旧 `Faction::GetName` 的兜底值是 GBK 字节写死在源码里的
//     `"[无]"`, 在 UTF-8 编译环境下显示为乱码; 本实现改用 UTF-8 字面量, 文本不变。
//
// ★ 刻意**不**修的旧行为(避免"顺手改掉"没人知道它是有意的)
// --------------------------------------------------------------------------------------------------
//   * 子菜单首条 = 该门派的**说明文字**条目(`gossipText`), 但它的 action 也是
//     `GOSSIP_ACTION_INFO_DEF` ⇒ 点它会被 `Action` 归到"其余"分支、弹回主功能菜单。
//     看着像 bug, 但它就是旧核心的观感(整条子菜单只有一个可用按钮), 逐字保留。
//   * `MF_FACTION` 菜单项的 `需求模板ID` / `奖励模板ID` 走 framework 的通用流程
//     (Requirement 校验 + Reward 发放), 与本序位的"门派加入奖励"是两回事, 互不影响。
//
// ★ 跨模块依赖(本序位引入 mod-zh-pvp -> mod-zh-instance)
// --------------------------------------------------------------------------------------------------
//   `Join` 的首行判据 `sEvent->InEvent(player)`(旧 `Player::InEvent()`,新架构归 mod-zh-instance)。
//   ⚠️ 这是**领域模块之间互相 #include 的红线例外**, 与 `mod-zh-chars` VIP/HonorRank 依赖
//      `mod-zh-items` 的 `ItemMod.h` 同类。报 `C1083 无法打开包括文件 CustomEvent.h` 说明
//      **不是**代码问题, 而是 `mod-zh-instance` 不在构建树里:
//      ① `modules/mod-zh-instance/` 缺失 ② 被配成 disabled ③ 新增后没重跑 CMake 配置。
//   依赖方向无环: mod-zh-instance 只依赖 framework(`sReq->GetFaction`), 不反向依赖本模块。
//
// ★ 跨模块出口(本序位一次注册、三处自动生效, 均**不改**对方代码)
// --------------------------------------------------------------------------------------------------
//   `sReq->RegisterFactionReader(读阵营, 门派名)` 注册的是**同一份**注册值, 同时供货给:
//     1) 需求校验 `meetFaction`(旧 `Requirement.cpp:560`)+ 需求文案里的门派名(旧 :270/:825/:962);
//     2) 序位 41 VIP 的 `GC_S_CHAR` 数据段第 3 段(`VIP.cpp:473 sReq->GetFaction(player)`);
//     3) B5 序位 47 CustomEvent 的 `Subgroup()` `C_ET_FACTION` 分支
//        (`CustomEvent.cpp:1818 sReq->GetFaction(pl)`)—— 该模块 features.txt [不可表达项 G]
//        登记的"B7 之前不可用"由此解除。
//
// ★ 线程安全
// --------------------------------------------------------------------------------------------------
//   `m_configs` / `m_factions` 同时被**世界会话线程**(登录/登出钩子、gossip 动作分发)与
//   **地图更新线程**(`sReq` 的需求校验、`sEvent` 的活动查询会反查本模块的读取口)访问
//   ⇒ 统一用 `m_mutex` 保护; 对外入口一律"取锁 -> 取值 -> 放锁", 临界区内**不做** DB 与发包。
//   约定:`XxxLocked()` 后缀 = **要求调用方已持锁**的内部版本(不加锁, 避免自死锁)。
// ==================================================================================================

// --------------------------------------------------------------------------------------------------
// gossip action 空间布局(旧 `Faction.cpp` 里以裸算式出现, 这里命名化)
// --------------------------------------------------------------------------------------------------
//   选择层  action = GOSSIP_ACTION_INFO_DEF     + 门派ID   (点门派条目 -> 展示其子菜单)
//   确认层  action = 2 * GOSSIP_ACTION_INFO_DEF + 门派ID   (子菜单里的"确认加入 / 确认退出")
//   其余(含 action == GOSSIP_ACTION_INFO_DEF 本身) -> 回主功能菜单
// ⚠️ 旧核心的判据是**严格大于**(`action > 2 * DEF` / `action > DEF`), 不是 `>=`
//    ⇒ `action == 2 * DEF` 会被**降一档**当成"选择门派 ID = DEF"解释。本实现保留该口径
//      (与旧核心逐位一致), 但因为两侧都加了"该门派必须存在"的校验, 这个越界值会直接落空。
// ⚠️ 隐含约束(旧核心同样存在, 运维配表时要注意): **门派 ID 必须落在 1 .. DEF-1(= 999)** 内。
//    若配出 ID >= DEF 的门派, 它选择层的 action(`DEF + ID`)会跨进确认层的值域(`2 * DEF + x`),
//    被 `Action` 先当成"确认"分支解释。本实现的 `Exists` + 归属收紧会把这种行拒掉(不再误改归属),
//    但那个门派的条目在设计上就是点不动的 —— 需要修配置, 不是代码能兜住的。
constexpr uint32 FACTION_ACTION_SELECT  = GOSSIP_ACTION_INFO_DEF;
constexpr uint32 FACTION_ACTION_CONFIRM = 2 * GOSSIP_ACTION_INFO_DEF;

class Faction
{
public:
    static Faction* instance()
    {
        static Faction instance;
        return &instance;
    }

    // ---- 装载(世界库 `__自定义阵营`) ----
    void Load();

    // ---- 玩家生命周期(由 FactionHooks.cpp 的 PlayerScript 调用) ----
    void OnLogin(Player* player);
    void OnLogout(Player* player);

    // ---- 玩家当前门派(跨模块读取口见文件头"跨模块出口"; 未登录/未加入 = 0) ----
    uint32 GetFaction(Player* player) const;

    // ---- 配置读取(供 gossip / Requirement 文案; 找不到时 `[无]` / 空串) ----
    std::string GetName(uint32 faction) const;
    std::string GetGossipText(uint32 faction) const;

    // ❌ [已定案不迁移 · 终态] 旧 `Faction.cpp:121` 的 `sCharNameMod->UpdateSuffix(...)` 消费口。
    // 序位 73 `CharNameMod` 于 2026-09-21 定案**不可表达**(新核心整体没有名字前后缀机制)
    // ⇒ 本口**永远不会有调用方**; 刻意保留的理由是"名字后缀"这项配置不该在迁移里被静默丢掉
    // (数据照读、列位保留, 只是名字上不显示)。见 `SetFaction` 的接缝注释。
    std::string GetSuffix(uint32 faction) const;

    // ---- gossip 菜单(由 FactionHooks.cpp 注册进 MainFunc 的两个键调用) ----
    void AddGossip(Player* player, Object* obj);
    void Action(Player* player, uint32 action, Object* obj);

    // ---- 跨模块接线(在 `AddSC_zh_pvp_faction()` 里各调一次) ----
    void RegisterToMainFunc();     // MF_FACTION(进子菜单) + SENDER_FACTION(条目点击)
    void RegisterToRequirement();  // sReq->RegisterFactionReader(三个消费方共享, 见文件头)

private:
    Faction() = default;
    ~Faction() = default;
    Faction(Faction const&) = delete;
    Faction& operator=(Faction const&) = delete;

    // 配置查找的**唯一**入口(旧核心 5 份重复 find 的收敛点); 要求调用方已持 `m_mutex`。
    FactionInfo const* FindLocked(uint32 faction) const;

    // 配置字段直读(内部用; 各自取锁)。旧 `Faction::GetRewId` / `Faction::GetReqId` —— 旧核心
    // 把它们的默认值(0)也各写了一遍, 这里同样收敛到 `FindLocked`。
    uint32 GetRewId(uint32 faction) const;
    uint32 GetQuitReqId(uint32 faction) const;

    // 该门派是否在配置表里 —— 本序位新增的合法性判据(见文件头缺陷 [1])。
    bool Exists(uint32 faction) const;

    // 门派归属的读/写(均为 Locked 版本, 要求调用方已持锁)。
    uint32 GetFactionLocked(Player* player) const;
    void   SetFactionLocked(Player* player, uint32 faction);

    // 归属变更: 退出(faction == 0, 过退出需求并扣除)/ 加入(发加入奖励)。
    // 返回 false = 被"活动期间"或"退出需求不满足"挡下(调用方据此**不打**成功消息, 见缺陷 [2])。
    bool Join(Player* player, uint32 faction);

    // 落库 + [B8 待办] 后缀接线(旧 `Faction.cpp:119-121`)。
    void Persist(Player* player, uint32 faction);

    // 子菜单(action 为选择层时); 旧 `Faction.cpp:170-191`。
    void ShowSubMenu(Player* player, Object* obj, uint32 faction);

    // 确认层(action 为确认层时); 旧 `Faction.cpp:153-169` + 缺陷 [1] 的收紧。
    void Confirm(Player* player, uint32 faction);

    // action 解码: 值域是 **严格大于** base 的偏移(见文件头"gossip action 空间布局")。
    static bool DecodeAction(uint32 action, uint32 base, uint32& faction);

    mutable std::mutex m_mutex;   // 保护下面两个容器

    // 门派配置: **有序** map —— 旧核心是 `std::map`,`AddGossip` 的展示顺序(按门派 ID 升序)
    // 依赖它; 换成 unordered_map 会让菜单条目顺序随哈希漂移。
    std::map<uint32, FactionInfo> m_configs;

    // 角色 -> 当前门派(0 / 无键 = 未加入)。只存值, **不存裸 Player***。
    std::unordered_map<ObjectGuid, uint32> m_factions;
};

#define sFaction Faction::instance()

#endif // MODZH_PVP_FACTION_H__
