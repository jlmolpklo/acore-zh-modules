// ==================================================================================================
// mod-zh-economy / B6 · 序位 49 Recovery(物品回收) —— 业务层
//
// 旧核心位置: xiaohuaiazcore/src/server/scripts/Custom/Recovery/Recovery.{h,cpp}
//             (33 + 268 = 301 行, 实测活行 **254**: .h 30 + .cpp 224)
// 旧核心注册: 旧 `ScriptLoader.cpp` 里 `AddSC_Recovery()`; 加载在
//             `DataLoader.cpp:254 sRecovery->Load()`(紧挨 `:253 sLuckDraw->Load()` 之后)。
//
// 玩法: 玩家背包里"可回收"的物品(世界库 `_物品_回收` 配置)按分组列在 GC 面板上,
//       点一次就把该分组的物品**全部销毁**, 换算成积分(可叠加) + 逐件发"回收奖励"
//       (`_模板_奖励` 模板) + 可能补发物品, 最后补完成一个固定任务(30002)。
//
// 旧核心侵入面 → 新核心落点(逐条)
// --------------------------------------------------------------------------------------------------
//   旧核心位置                                        | 新落点                                | 级别
//   --------------------------------------------------|---------------------------------------|-----
//   `DataLoader.cpp:254 sRecovery->Load()`            | WorldScript::OnLoadCustomDatabaseTable | (A)
//   `GCAddon.cpp:121 sRecovery->SendCategoryMsg(...)`  | sGCAddon->RegisterHandler(            | (A)
//   `GCAddon.cpp:123 sRecovery->Action(...)`           |     "GC_C_RECOVERY", ...)             |
//   `MainFunc.cpp:553 sRecovery->OpenPanel(pl)`        | sMF->RegisterHandler(MF_RECOVERY, ...) | (A)
//
//   (A) = 语义完全等价(见 `RecoveryHooks.cpp` 的逐条对照)。
//
// 与旧核心的差异(逐条)
// --------------------------------------------------------------------------------------------------
//   [1] ★ **修掉一处 UB: 英文分支的列数比代码读取的少 3 列。**
//       旧 `Load()`:
//           WorldDatabase.PQuery(sWorld->getBoolConfig(CONFIG_ZHCN_DB) ?
//               "SELECT 物品ID,分组ID,奖励积分数量,物品,数量,奖励模板ID FROM _物品_回收" :   // 6 列
//               "SELECT entry,categoryId,rewToken FROM _recovery")                        // 3 列
//           ... Field* fields = result->Fetch();
//               Temp.rewToken = fields[2].GetFloat();
//               Temp.rewitem  = fields[3].GetUInt32();   // ← 越界! 只有 3 列
//               Temp.rewcunt  = fields[4].GetUInt32();   // ← 越界!
//               Temp.rewid    = fields[5].GetUInt32();   // ← 越界!
//       ⇒ 只要部署跑在 `CONFIG_ZHCN_DB = false` 下, 就会读到结果集缓冲区之外的内存(UB):
//         `rewitem` 取到垃圾值后会被 `Action()` 当物品 ID 直接 `AddItem(garbage, ...)`。
//       **修复**: 本模块与其它已迁模块一致,**只按中文名读写**(CONVENTIONS.md §4.5 ——
//       线上跑在 `CONFIG_ZHCN_DB = true` 下, 中文名才是真实表名), 英文分支整段略去。
//       影响面: 线上(中文名)行为**逐字不变**; 只有"英文表部署"这一旧核心从未正常工作的
//       分支被移除(它本来就必然 UB)。回退 = 把三元表达式加回来并补全英文分支的 6 列。
//   [2] `Recovery::GetDes(uint32 entry)` —— **死代码, 不迁移。**
//       它只返回 `"|cFF00FF00「可回收」|r\n"`, 显然给物品 tooltip 用; 但**全工程 grep
//       无任何调用点**(旧核心唯一出现处是 `Recovery.cpp:49` 的定义与 `Recovery.h:22` 的声明)。
//       ⚠️ 注意别与 `ItemMod::GetExDes` 混淆 —— 后者拼物品描述时**没有**调 Recovery。
//   [3] `RecoveryMap` / `RecoveryCategoryMap` 由**全局变量**改为**类私有成员**
//       (旧核心是 `extern std::unordered_map<...>`)。唯一的跨文件消费者是
//       `ItemMod.cpp:2427`(填 UI 汇总表的 `recoveryRewId` 列) ⇒ 通过 `GetRewardId()` 单点暴露,
//       再由 base 的中立接缝转给物品域(见下面 [跨批发现] 的 ✅ 闭环)。
//       ⚠️ 2026-09-20 更正: 原文写"那一列**没有任何可观测消费者** ⇒ 无需对外暴露" ——
//          **已不成立**(消费者 `GC_S_ITEMENTRY` 已补齐), 故现在**确实**要暴露。
//   [4] `OpenPanel()` 里的面板串拼接: 旧核心用 `std::ostringstream`, 新实现用
//       `fmt`/`std::string` 拼接(输出逐字一致)。⚠️ 遍历顺序: 旧核心遍历的是
//       `std::unordered_map`, **顺序本就不确定**; 新实现用同一容器 ⇒ 不确定性同源、不引入新差异。
//
// [跨批发现] `ItemMod` UI 汇总表的 `recoveryRewId` 列 —— ✅ **2026-09-20 已闭环**
// --------------------------------------------------------------------------------------------------
//   ⚠️ 2026-09-20 **已落地**; 下面是闭环后的最终形态与依据留痕。
//
//   (1) 接缝形态: **运行时现查(pull-lazy)**, 不是装载期注入(push)。
//       本模块的 `RecoveryHooks.cpp` 往 base 注册 `RecoveryRewIdGetter`
//       (`sCF->RegisterRecoveryRewIdProvider`, 说明见 `CommonFunc.h` 上方 (9)),
//       物品域在**客户端上行 `GC_C_ITEMENTRY` 时**调 `sCF->GetRecoveryRewId(entry, rewid)`。
//       为什么不照 B2 预留的 `ItemMod::RegisterRecoveryEntries(...)`(push)走 —— 三条理由:
//         a) **顺序依赖**: push 要求本模块的 `OnLoadCustomDatabaseTable` 早于物品域的
//            `InitUIItemEntryData()`, 而两者的先后取决于 `modules/CMakeLists.txt` 的模块列表;
//            运行时现查**完全不依赖装载顺序**(上行包必然发生在全部模块装载完之后)。
//            (同类脆弱性本轮已在 `AntiCheat::SetParams` 处修掉一次 —— 见 §4.2 "静默失效类"。)
//         b) **重载正确**: 本模块 `Load()` 现已挂 `OnAfterConfigLoad(reload)`
//            (见 `RecoveryHooks.cpp`), `.reload config` 后现查能自动跟上; push 的装载期快照会留陈旧值。
//         c) **签名本来就带不了值**: 那个注入口收的是 `std::vector<uint32>`(只有 entry),
//            而本列要的是 `rewid` ⇒ 无论如何都得改签名。
//       ⇒ 因此那个从未被调用的注入口与 `m_recoveryEntries` 成员**已删除**(物品域侧), 避免留下
//         第二套、且是有序依赖的机制。
//
//   (2) ★ **修掉一处旧核心缺陷**: 旧 `ItemMod.cpp:2431/2448` 写的是
//       `temp.recoveryRewId = iter->first` —— 即把**物品 entry 自身**当值(自引用)。四条独立证据
//       指向"本应是 `iter->second.rewid`":
//         ① 字段名 `recoveryRewId` 与同表的 `sellRewId` 同构, 而后者的来源是
//            `ItemSaleTemplate::rewId`(= 奖励模板 ID) ⇒ 该列语义就是"奖励模板 ID";
//         ② 数据源 `RecoveryTemplate` **有** `rewid` 字段(`_物品_回收` 第 6 列), 且确被消费:
//            `Recovery.cpp:227 sRew->Rew(player, iter->second.rewid, count)`;
//         ③ `iter->first` 是**物品 entry 自身**(自引用) —— 客户端发 `GC_C_ITEMENTRY <entry>` 时
//            本来就知道这个值, 存回去**零信息量**;
//         ④ 同函数相邻的 `sellRewId` 块(`ItemMod.cpp:2400-2423`)取的是 `iter->rewId` 而**不是**
//            `iter->entry` —— 同构写法, 反证这里也该取"奖励 ID"。
//       ⇒ 按红线 4("零核心改动 ≠ 行为等价; 旧核心缺陷**直接修**")修掉, 代码标 `★ 已修复的旧核心缺陷`。
//       ⚠️ 这是**行为变更**(相对旧核心), 但旧值恒等于客户端已知的 entry ⇒ 无可观测语义损失;
//          addon 侧源码不在仓库内, 无法进一步验证 ⇒ 仅按结构证据定案并留痕。
//
//   (3) 行插入语义**保留**: 旧核心那两段循环还有 `else` 分支 —— 若某 entry 只在 `RecoveryMap`
//       里、不在 `UIItemEntryMap` 的任何其它数据源里, 它会**插入**一条"其余字段全 0"的行再下发。
//       新实现由物品域在 `SendItemEntryData()` 的**未命中路径**里合成同款模板 ⇒ 逐位等价
//       (详见该函数的注释)。
//
//   (4) ⚠️ 顺带发现并已修的 B2 不实注释: `mod-zh-items/src/ItemMod/ItemMod.cpp` 原写
//       "旧核心该表**只写不读**(全工程无任何读取点), 属保留性死代码" —— 但旧核心
//       `GCAddon.cpp:1029` 就在读它。**正是这句不实注释导致 `SendItemEntryData` 没被列入
//       "未迁清单"**(`mod-zh-framework/features.txt` 待办 ⑥ 曾只列 3 条却写"4 处")。
//       ✅ 该注释已更正; 两个 opcode 已补进 ⑥-b 并**已落地**。
//
//   (5) 线程: `m_recoveryMap` 的**全部**读者与本接缝的写者都在**世界更新线程** ——
//       装载(`OnLoadCustomDatabaseTable` / `.reload config` 的 `OnAfterConfigLoad`)、
//       `GC_C_RECOVERY` 上行、`MF_RECOVERY` 菜单, 以及物品域那条 `GC_C_ITEMENTRY` 上行, 全在
//       `World::Update` 里 ⇒ **无需加锁**。已核实 `sRecovery->` 在全仓只出现在本模块的
//       `RecoveryHooks.cpp`(无其它域的调用者) ⇒ 没有地图线程入口。
//
// 已知差异
// --------------------------------------------------------------------------------------------------
//   [A] `OpenPanel()` 的遍历顺序不确定(继承自旧核心的 `unordered_map`) —— 与旧核心同源, 不算新差异。
//   [B] `Action()` 的积分累加沿用旧核心的 `uint32` 累加 + 逐件 `float` 截断
//       (`tokenAmount += _tokenAmount`, `_tokenAmount` 是 `float`) ⇒ 与旧核心**逐位一致**,
//       但小数量物品(每件不足 1 积分)会被截断成 0 —— **这是旧核心既有行为, 刻意保留**,
//       否则"回收 100 件每件 0.5 积分"的结果会从 0 变成 50, 属行为变更。
// ==================================================================================================

#ifndef MODZH_ECONOMY_RECOVERY_H__
#define MODZH_ECONOMY_RECOVERY_H__

#include <string>
#include <unordered_map>

#include "Define.h"

class Player;

// 单条"可回收物品"配置(对应 `_物品_回收` 一行)。
// 旧核心该结构体**没有默认初始化**(`RecoveryTemplate Temp;` 后逐字段赋值) ⇒ 这里补 NSDMI,
// 使默认构造即全 0, 语义一致且不依赖调用方记得清零。
struct RecoveryTemplate
{
    uint32 categoryId{ 0 };  // 分组ID
    float  rewToken{ 0.0f }; // 每件换算的积分(浮点, 累加后再截断 —— 见文件头 [B])
    uint32 rewitem{ 0 };     // 额外补发的物品 ID(0 = 不补发)
    uint32 rewcunt{ 0 };     // 每件补发数量(0 = 不补发)
    uint32 rewid{ 0 };       // 逐件发放的奖励模板 ID(_模板_奖励, 0 = 不发放)
};

class Recovery
{
public:
    static Recovery* instance()
    {
        static Recovery instance;
        return &instance;
    }

    // 世界库配置装载(旧 `DataLoader.cpp:254`)。
    void Load();

    // ---- 面板(旧 `OpenPanel`) ----
    // 下发 "0#<分组ID>-<分组名>:..."(只列**背包里确实有货**的分组)。
    void OpenPanel(Player* player);

    // ---- 分组明细(旧 `SendCategoryMsg`) ----
    // 下发 "1#<本组可换积分总数>#<物品ID>-<数量>:..."。
    void SendCategoryMsg(Player* player, uint32 categoryId);

    // ---- 执行回收(旧 `Action`) ----
    // 销毁该分组全部物品 → 补物品 / 发奖励 → 加积分 → 补完成固定任务。
    void Action(Player* player, uint32 categoryId);

    // ---- 查询 ----
    // 背包(主背包 + 3 个额外背包)里是否还有该分组的物品。
    bool HasCategoryItem(Player* player, uint32 categoryId);
    // 某物品的 (分组ID, 数量×每件积分)。未配置时 categoryId 保持 0、tokenAmount 保持 0。
    void GetItemInfo(uint32 entry, uint32 count, uint32& categoryId, float& tokenAmount);
    // 某物品所属分组(未配置返回 0)。
    uint32 GetCategoryId(uint32 entry);

    // ---- 跨模块接缝的数据源(见文件头 [跨批发现]) ----
    // 某物品的"找回奖励模板 ID"(`_物品_回收` 第 6 列 = `RecoveryTemplate::rewid`)。
    // 命中返回 true 并把 `rewid` 写出; 未命中返回 false 且 `rewid` **不变**。
    // ⚠️ 用 bool 而非"返回 0 表示没有" —— `rewid == 0` 是**合法配置值**(该物品回收时不发奖励),
    //    不能兼作"未命中"哨兵。
    // 调用方 = base 的 `sCF->GetRecoveryRewId(...)`(实现由本模块在 `RecoveryHooks.cpp` 注册);
    // 唯一最终消费者是 mod-zh-items 的 `ItemMod::SendItemEntryData()`(`GC_S_ITEMENTRY` 第 15 段)。
    bool GetRewardId(uint32 entry, uint32& rewid) const;
    // 该分组在当前背包里能换到的积分总数(旧核心口径: 逐件 float 累加后转 uint32)。
    uint32 GetTokenAmount(Player* player, uint32 categoryId);

private:
    Recovery() = default;
    ~Recovery() = default;
    Recovery(Recovery const&) = delete;
    Recovery& operator=(Recovery const&) = delete;

    // 旧核心是全局 `RecoveryMap` / `RecoveryCategoryMap`(见文件头 [3])。
    std::unordered_map<uint32 /*物品ID*/, RecoveryTemplate> m_recoveryMap;
    std::unordered_map<uint32 /*分组ID*/, std::string /*分组名*/> m_categoryMap;
};

#define sRecovery Recovery::instance()

#endif
