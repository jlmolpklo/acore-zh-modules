#ifndef MODZH_ECONOMY_LUCKDRAW_H__
#define MODZH_ECONOMY_LUCKDRAW_H__

#include <mutex>
#include <string>
#include <unordered_map>

#include "Define.h"
#include "ObjectGuid.h"

class Player;

// ==================================================================================================
// 幸运抽奖 (LuckDraw) —— B6 经济域, 序位 51
//
// 旧核心位置: xiaohuaiazcore/src/server/scripts/Custom/LuckDraw/ (LuckDraw.h 33 + LuckDraw.cpp 193)
//             外加**核心文件里的两段心跳**与 8 个 Player 字段(见下"侵入面")
//
// 玩法: 玩家花掉一个"需求模板"(framework 的 Requirement, 积分/物品/等级等)换一次抽奖。
//   概率表来自世界库 `__抽奖`(物品ID / 几率 / 物品数量), 按几率区间加权摇号。
//   * 单抽  -> 客户端发 `GC_C_LUCKDRAW_V3` action=1  -> 1 秒后摇 1 次
//   * 十连  -> 客户端发 `GC_C_LUCKDRAW_V3` action=10 -> 每 1 秒摇 1 次, 共 10 次;
//              10 次跑完再额外补一个"保底物品"(配置在 ST_LUCKDRAW 参数位 3)
//   * UI 抽 -> 客户端发 `GC_C_BUY_LUCKDRAW` count=1|10 -> 纯**客户端动画**节奏:
//              服务端每 100ms 通知一次刷新, 每 16 次(≈1.6 秒)真发一个奖, 共 count 个
//
//   ⚠️ 上面两条路径(`timer/totalCount/count` 与 `ui*`)**互不相干、可同时进行** ——
//      旧核心就是两套独立状态, 迁移时不要合并。
//
// --------------------------------------------------------------------------------------------------
// 旧核心侵入面 (7 处) -> 新架构落点
// --------------------------------------------------------------------------------------------------
//   1) Player.h:1321-1328  8 个字段(LuckDrawTimer / LuckDrawTotalCount / LuckDrawCount /
//                          UI_LuckDrawUpdateTimer / UI_LuckDrawUpdateCount /
//                          UI_LuckDrawRewCount / UI_LuckDrawCount)
//                          -> 本模块自管 `std::unordered_map<ObjectGuid, LuckDrawState>`,
//                             登出 erase, 不存裸指针(见 MIGRATION_PROGRESS.md §5.5)
//   2) Player.cpp:752-760  构造函数把这 8 个字段置 0
//                          -> LuckDrawState 的 NSDMI 默认值(等价)
//   3) Player.cpp:2347-2376 抽奖心跳(1 秒节拍 + 十连保底 MIDITEM)
//   4) Player.cpp:2378-2398 十连 UI 动画心跳(100ms 节拍)      -> PlayerScript::OnPlayerUpdate
//   5) GCAddon.cpp:64-114   `GC_C_LUCKDRAW_V3` 上行 handler
//   6) GCAddon.cpp:183-211  `GC_C_BUY_LUCKDRAW` 上行 handler   -> `sGCAddon->RegisterHandler`
//   7) GCAddon.cpp:699-716  SendDBData 里下发开关 + SendData   -> `sGCAddon->RegisterDataSender`
//   +) MainFunc.cpp:147/544 菜单项 + `case MF_LUCKDRAW`        -> `sMF->RegisterHandler(MF_LUCKDRAW)`
//   +) DataLoader.cpp:253   `sLuckDraw->Load()`                -> WorldScript::OnLoadCustomDatabaseTable
//   +) Switch.h:58          `ST_LUCKDRAW = 48`                 -> base 的 Switch.h 已沿用同值同义
//
// --------------------------------------------------------------------------------------------------
// 可维护性落点
// --------------------------------------------------------------------------------------------------
//   (1) 旧核心 `Stop()`(LuckDraw.cpp:78-126) 与 `Rew()`(:147-193) 有 **45 行逐字重复**的
//       "按几率加权摇号 + 发奖 + 负数公告"代码(两处都是: 拷进 vtMap -> sort -> 求和 -> frand
//       -> 累加命中 -> GetCount -> AddItem -> if (count < 0) 公告)。收敛为私有
//       `RollItemLocked()`(只摇号) + `SettleLocked()`(摇号+发奖+公告), 两处共用。
//   (2) 旧核心 8 个 `Player` 字段平铺在核心头文件里, 与抽奖逻辑相隔 1500 行
//       (字段在 Player.h, 逻辑在 Player.cpp:2347, 业务在 Custom/LuckDraw/)。迁移后
//       状态与逻辑同文件、同结构体, 心跳的两段代码也合成一个函数。
//   (3) 心跳里 `sGCAddon->SendPacketTo` 的协议串原本散落三处硬编码字面量, 统一收进
//       `SendV3Packet()` 一个出口。
//
// --------------------------------------------------------------------------------------------------
// 锁的选型 (判据: 数"加锁方法 -> 另一个加锁方法"的边, 见 MIGRATION_PROGRESS.md §5.5)
// --------------------------------------------------------------------------------------------------
//   本模块的状态**确实会被两个线程触碰**, 因此必须加锁:
//     * `OnPlayerUpdate`  <- `Map::Update()` 的 **地图线程**(`Map.cpp:451/486` -> `Player::Update`);
//     * `StartDraw` / `StartUiDraw` <- GCAddon 上行。`CMSG_MESSAGECHAT` 在
//       `Opcodes.cpp:280` 标的是 **PROCESS_THREADUNSAFE** ⇒ 被 `MapSessionFilter` 排除,
//       落到 `WorldSession::Update` 的 **世界会话线程** 处理。
//     * `ClearPlayer` <- `PlayerScript::OnPlayerLogout`。
//   ⇒ 地图线程 与 会话线程 并发访问同一张 map, 不加锁 = `unordered_map` 扩容期读取 = 崩溃。
//
//   选 `std::mutex`(不是 `recursive_mutex`)的依据 —— **0 条边**:
//     公共方法一律"先加锁, 再调**不加锁**的私有实现", 因此不存在
//     "加锁方法 -> 另一个加锁方法"的调用边。私有实现的命名以 `Locked` 结尾。
//   ⚠️ 这条判据是**设计约束**: 以后往公共方法里加代码时, 只能调 `*Locked` 私有实现,
//      不能调另一个公共方法 —— 否则就会死锁(`std::mutex` 不可重入)。
//
// --------------------------------------------------------------------------------------------------
// 线程安全注记: `m_map` 是**启动期写一次、之后只读**
// --------------------------------------------------------------------------------------------------
//   `Load()` 挂在 `WorldScript::OnLoadCustomDatabaseTable`(世界初始化期, 此时不可能有玩家在线),
//   之后只有读 ⇒ 与 `m_states` 共用同一把锁只是顺手(反正 `RollItemLocked` 的调用方已持锁),
//   并不额外增加开销。**不要**把 `Load()` 改挂到能重载的钩子上, 那会变成真并发写。
// ==================================================================================================

// 旧核心 `LuckDrawTemplate`(LuckDraw.h:1-5) —— 字段与语义逐字保留。
// ⚠️ `count` 的**符号有含义**: 正数 = 静默发奖; 负数 = 发奖**并全服公告**
//    (旧 `if (count < 0) sWorld->SendScreenMessage(...)`, LuckDraw.cpp:120-125 / :187-192)。
struct LuckDrawTemplate
{
    float chance{0.0f};
    int32 count{0};
};

// 旧核心挂在 `Player` 上的 8 个字段(Player.h:1321-1328)。
// 两组状态**互不相干**(旧核心如此, 不要合并):
//   * `timer / totalCount / count` —— `GC_C_LUCKDRAW_V3` 启动的"快速抽奖"(1 秒 1 抽);
//   * `ui*`                        —— `GC_C_BUY_LUCKDRAW` 启动的"UI 动画抽奖"(100ms 推一格)。
struct LuckDrawState
{
    uint32 timer{0};          // 旧 LuckDrawTimer
    uint32 totalCount{0};     // 旧 LuckDrawTotalCount (0 = 空闲; 1 = 单抽; 10 = 十连)
    uint32 count{0};          // 旧 LuckDrawCount      (剩余抽奖次数)
    uint32 uiUpdateTimer{0};  // 旧 UI_LuckDrawUpdateTimer
    uint32 uiUpdateCount{0};  // 旧 UI_LuckDrawUpdateCount
    uint32 uiRewCount{0};     // 旧 UI_LuckDrawRewCount
    uint32 uiCount{0};        // 旧 UI_LuckDrawCount   (剩余动画奖励数)
};

class LuckDraw
{
public:
    static LuckDraw* instance()
    {
        static LuckDraw instance;
        return &instance;
    }

    // 装载 `__抽奖`(世界库)。只读第一行以外的全部行(旧核心是 do/while 遍历全表)。
    void Load();

    // ---- 面板与数据 ----
    void SendCheckInfo(Player* player);   // 下发 "CHECK#0|1|2"(有无资格抽 1 次 / 10 次)
    void OpenPanel(Player* player);       // 下发 "SHOW#itemId-icon-count:..."
    void SendData(Player* player);        // 全量数据段(GC_C_RELOAD 时补发)
    void SendUpdateData(Player* player);  // 十连动画的一次"刷新"通知

    // ---- GCAddon 上行 ----
    void StartDraw(Player* player, uint32 action);   // `GC_C_LUCKDRAW_V3`  action ∈ {1, 10}
    void StartUiDraw(Player* player, uint32 count);  // `GC_C_BUY_LUCKDRAW`  count ∈ {1, 10}

    // ---- 心跳(PlayerScript::OnPlayerUpdate) ----
    void OnPlayerUpdate(Player* player, uint32 diff);

    // ---- 生命周期 ----
    void ClearPlayer(ObjectGuid guid);   // 登出: 丢弃该玩家的全部抽奖状态

private:
    LuckDraw() = default;
    ~LuckDraw() = default;
    LuckDraw(LuckDraw const&) = delete;
    LuckDraw& operator=(LuckDraw const&) = delete;

    // ---- 以下均为"调用方已持锁"的私有实现(见文件上方"锁的选型")----

    // 按几率加权摇一次号。**只摇号, 不发包不发奖**。
    // 返回 false 表示概率表为空(此时 `itemId` 保持调用方传入的初值)。
    // 旧核心此时会让 `itemId` 保持 0 并继续 `AddItem(0, n)`, 见 .cpp 尾"★ 已修复的旧核心缺陷 (c)"。
    bool RollItemLocked(uint32& itemId) const;

    // 摇号 -> 发奖 -> 公告(物品数量为负时全服公告)。返回 false 表示"没摇中"或"发奖失败(背包满)"。
    // `count` 出参**仅在返回 true 时有效**。
    bool SettleLocked(Player* player, uint32& itemId, int32& count);

    // 旧核心 `Stop()`(LuckDraw.cpp:78-126): 摇 1 次并结算(含发奖 + 公告)。
    // ⚠️ 刻意**不做成公共方法**: 旧核心里它只有**一个**调用点(Player.cpp:2354 的心跳)。
    //    若做成公共方法就得自己加锁, 而 `OnPlayerUpdate` 是"持锁 -> 调它" ⇒
    //    "加锁方法 -> 另一个加锁方法"的**边 = 1**, 用 `std::mutex` 必死锁。
    //    保持"调用方已持锁"的私有形态, 才能守住文件上方"0 条边"的判据。
    void StopLocked(Player* player);

    // 旧核心 `Rew()`(LuckDraw.cpp:147-193): 十连动画发 1 个(含发奖 + 公告)。
    // 同样只有心跳一个调用点 ⇒ 同上, 私有 + 假定已持锁。
    void RewLocked(Player* player, uint32 rewCount);

    // `__抽奖` 查数量; 未命中返回 1(旧核心 `GetCount` 的兜底值, 逐字保留)。
    int32 GetCountLocked(uint32 itemId) const;

    // 统一的下行出口(旧核心三处硬编码 "GC_S_LUCKDRAW_V3")。
    void SendV3Packet(Player* player, std::string const& payload) const;

    std::unordered_map<uint32, LuckDrawTemplate> m_map;       // 旧全局 `LuckDrawMap`
    std::unordered_map<ObjectGuid, LuckDrawState> m_states;   // 旧 Player 的 8 个字段
    mutable std::mutex m_mutex;
};

#define sLuckDraw LuckDraw::instance()

#endif
