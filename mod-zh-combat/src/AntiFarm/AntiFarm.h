#ifndef MODZH_COMBAT_ANTIFARM_H__
#define MODZH_COMBAT_ANTIFARM_H__

#include <mutex>
#include <unordered_map>

#include "Define.h"
#include "ObjectGuid.h"

class Player;

// ==================================================================================================
// 人机验证 / 防挂机 (AntiFarm) —— 序位 23
//
// 旧核心位置: xiaohuaiazcore/src/server/scripts/Custom/AntiFarm/ (AntiFarm.h 39 + AntiFarm.cpp 157)
//
// 玩法: 玩家在线每隔一段"检查间隔"收到一次人机验证(客户端弹 9 宫格数字, 要求点出指定数字):
//   * 首次到点            -> SendCheck(): 生成 1~9 的随机排列 + 一个目标数字发给客户端
//   * 已发出但未应答      -> 超过"超时"未答: 直接 Ban 并重新发一次
//   * 应答数字正确        -> 解禁 + 发奖励(奖励模板 ID 取自开关配置)
//   * 应答错误且次数 < 3  -> 提示 + 重新发一次
//   * 应答错误且次数 >= 3 -> Ban(定身 + 坐下 + 禁用全部近战能力), 需重新登录
//   * 未在验证中却上报应答 -> 视为非法(AF_CHECK_KILL), 直接 Ban
//
// 开关来源: mod-zh-base 的 `__通用配置` 表, 类型 `ST_ANTFARM`(49), 参数位:
//   1 = 检查间隔(秒, <=0 时取默认 1800)   2 = 应答超时(秒, <=0 时取默认 30)
//   3 = 验证成功发放的奖励模板 ID          onoff = 该功能的总开关
//
// --------------------------------------------------------------------------------------------------
// 玩家状态自管 (旧核心是给 Player 加了 4 个字段)
//
//   旧核心 Player.h:1384-1387: `AntiFarmCount / AntiFarmNum / AntiFarmTimer / AntiFarmBaned`
//   本模块改为 `std::unordered_map<ObjectGuid, AntiFarmState>`, 玩家登出时 erase, 不存裸指针
//   (见 MIGRATION_PROGRESS.md §5.5)。
//
// --------------------------------------------------------------------------------------------------
// ★ 线程安全(2026-09-20 跨批清账补 —— 原文写着"无需加锁", 那个判断不成立)
//
//   原文理由: "全部入口(OnPlayerUpdate / OnPlayerLogin / OnPlayerLogout / GC 协议回调)
//   都跑在世界主线程"。**错在 `OnPlayerUpdate`** —— 它由 `Map::Update` 在**地图线程**
//   (`MapUpdater` 多线程)调用(见 Gift.h / LuckDraw.h 的同类说明), 而 `OnPlayerLogin` /
//   `OnPlayerLogout` / GC 协议回调 / GM 命令跑在**世界更新线程**(`World::Update` ->
//   `UpdateSessions`)。⇒ 两处并发访问同一张 `unordered_map` = 扩容期读取 = 崩溃(UB)。
//   `AllSpellScript::CanPrepare` -> `DisableCombat` 同样在**地图线程**且是"每次施法一次"的热路径。
//
//   选 `std::mutex`(不是 `recursive_mutex`)的依据 —— **0 条边**:
//   所有公开入口各自加锁, 内部只调用 `GetStateLocked`(假定调用方已持锁)。
//   ⚠️ 关键是 `Action()` **本身不加锁** —— 它只取一次快照(锁内: `count` + `_rewId`), 再把副作用交给
//   `Ban` / `UnBan` / `SendCheck` 这些**各自加锁**的方法。这样既没有嵌套取锁, 也让
//   "发奖励(`sRew->Rew`)/ 发提示"这些慢操作落在锁外(它们可能做 DB 与物品操作)。
//
//   ★★ 2026-09-28 追加: 4 个**参数标量**(`_interval` / `_timeout` / `_rewId` / `_onOff`)也纳入
//   本 `_mutex`。原先它们的无锁前提是"唯一写点 `SetParams()` 挂在启动期钩子, 之后只读";
//   本序位补回 `OnAfterConfigLoad` 钩子后该前提失效 ⇒ 统一纳入 `_mutex`(详见私有段成员注释)。
//   ⇒ 本类现在只有**一个**同步原语、**一张**锁序表, 不存在"哪几个字段要单独原子化"的隐式约定。
//
// --------------------------------------------------------------------------------------------------
// 与旧核心的差异 (核心零改动下的等价替代, 逐条见 AntiFarmHooks.cpp 文件头)
//
//   旧核心 4 处侵入: Player::Update 里跑计时器 / Spell::prepare 里拦施法 / Player.h 加字段 /
//   cs_cast.cpp 里的一句调试触发。新核心分别用 PlayerScript::OnPlayerUpdate、
//   AllSpellScript::CanPrepare、模块自管状态、模块内 GM 命令替代。
// ==================================================================================================

enum AntiFarmActions
{
    AF_CHECK_SUCCESS,     // 验证通过
    AF_CHECK_REPEAT,      // 答错但还有机会(次数 < 3)
    AF_CHECK_FAIL,        // 答错且已用完机会
    AF_CHECK_TIME_OUT,    // 超时未答
    AF_CHECK_KILL         // 未处于验证中却上报应答, 视为非法
};

class AntiFarm
{
public:
    struct AntiFarmState
    {
        uint32 count    = 0;    // 旧 Player::AntiFarmCount —— 本轮已答错的次数(0 表示当前没有待答的验证)
        uint32 num      = 0;    // 旧 Player::AntiFarmNum   —— 本轮要求点出的数字(1~9)
        uint32 timer    = 0;    // 旧 Player::AntiFarmTimer —— 计时器(毫秒)
        bool   banned   = false;// 旧 Player::AntiFarmBaned —— 是否已被禁(定身)
    };

    static AntiFarm* instance()
    {
        static AntiFarm instance;
        return &instance;
    }

    // 从 `__通用配置` 的 ST_ANTFARM 读取参数(旧 AntiFarm::SetParams)
    // 挂载点: `WorldScript::OnLoadCustomDatabaseTable`(启动, `World.cpp:376` —— 因为要读 `sSwitch`)
    //         + `WorldScript::OnAfterConfigLoad(reload=true)`(`.reload config`, `:297`)。
    // ★ 本函数会在地图线程运行期重跑 ⇒ 写 4 个参数标量时必须持 `_mutex`(见 `AntiFarm.cpp`)。
    void SetParams();

    // ---- 参数查询 ----
    // ⚠️ 当前全项目**没有调用点**(旧核心的调用点已由 `UpdateTimer` 内联处理), 保留仅为与旧 API 对齐。
    // ★ 2026-09-28: 改为**持 `_mutex` 读** —— 本序位补回 reload 钩子后, `SetParams()` 可在地图线程
    //   运行期重跑, 这 4 个标量从"启动后不变"变成"运行期可变" ⇒ 必须与写者互斥。
    //   ⚠️ 调用方**不得**在已持 `_mutex` 的路径里调用它们(会自锁); 现状零调用点, 故无此风险。
    uint32 GetInterval() const
    {
        std::lock_guard<std::mutex> guard(_mutex);
        return _interval;
    }
    uint32 GetTimeOut() const
    {
        std::lock_guard<std::mutex> guard(_mutex);
        return _timeout;
    }
    bool GetOnOff() const
    {
        std::lock_guard<std::mutex> guard(_mutex);
        return _onOff;
    }

    // 发一次验证给客户端(旧 AntiFarm::SendCheck)
    void SendCheck(Player* player);

    // 处理客户端上报的数字(旧 AntiFarm::DoCheck)
    void DoCheck(Player* player, uint32 num);

    // 各结果的统一出口(旧 AntiFarm::Action)
    // ⚠️ 本方法**不加锁** —— 只在锁内取一次快照, 再把副作用分派给下面三个各自加锁的方法。
    void Action(Player* player, AntiFarmActions action);

    void Ban(Player* player);
    void UnBan(Player* player);

    // 玩家试图施法时调用: 已被禁则返回 true 让施法失败(旧 AntiFarm::DisableCombat)
    // 旧核心顺带在这里重新上一次定身/坐下/禁战, 本模块同样保留(防止被其它逻辑解除)
    // ⚠️ 热路径: 每次施法一次(地图线程)。
    bool DisableCombat(Player* player);

    // ---- 状态访问(给 Hooks 用) ----
    // 玩家每帧更新: 推进计时器并在到点时发验证 / 判超时(旧 Player.cpp:2326-2343)
    void UpdateTimer(Player* player, uint32 diff);

    // 玩家登出/登录时清掉状态(旧 Player 构造处初始化 + AntiFarmPlayerScript::OnLogin 的 UnBan)
    void ResetState(Player* player);

    // 当前"已答错次数"(0 表示没有待答的验证)。旧核心由 GCAddon 直接读 player->AntiFarmCount,
    // 新核心没有该字段, 由 GC 协议回调通过本访问器判断应答是否合法。
    uint32 GetStateCount(Player* player);

private:
    // ⚠️ 假定调用方已持 `_mutex`(不自行加锁) —— 见文件头"★ 线程安全"。
    AntiFarmState& GetStateLocked(ObjectGuid const& guid);

    // ---- 参数(4 个标量) —— ★★ 2026-09-28: 由"启动期写入、之后只读、不加锁"改为**统一纳入 `_mutex`**
    //
    //   触发变更的条件 = 本序位**补回了 `OnAfterConfigLoad(bool reload)` 钩子**
    //   (原"刻意不补"的前提"`Switch` 热重载已被放弃"已作废, 见 `AntiFarmHooks.cpp`)。
    //   于是 `SetParams()` 现在**可在地图线程运行期间重跑**:
    //     * 写者: `SetParams()`(世界更新线程, 锁内一次写完 4 个值)
    //     * 读者: `UpdateTimer()` 读 `_onOff` / `_timeout` / `_interval`(地图线程)
    //             `Action()`    读 `_rewId`(世界更新线程)
    //   ⇒ 全部读写都在 `_mutex` 内 ⇒ **无数据竞争**, 且 4 个值始终是**一致的一组**。
    //
    //   ★ 为什么用 `_mutex` 而**不是**把这 4 个改成 `std::atomic`(两条路原本都在待办里列着):
    //     ① `_onOff` / `_timeout` / `_interval` 的读者 `UpdateTimer()` **本来就已经持锁**
    //        (每玩家每帧一次, 是既有热路径) ⇒ 纳入互斥量是**零新增取锁、零新增争用**;
    //     ② 互斥量顺带保证"参数组一致性"(不会出现"新开关 + 旧间隔"的撕裂), 逐字段原子量做不到;
    //     ③ 少引入 4 个原子类型 ⇒ 少一类"漏改某个读者"的失误面(本仓 2026-09-28 刚栽过一次:
    //        `GCAddon.cpp` 直读已收走的 `ReqMap`, 导致 19 条编译错误)。
    uint32 _interval = 0;   // 检查间隔(毫秒)
    uint32 _timeout  = 0;   // 应答超时(毫秒)
    uint32 _rewId    = 0;   // 验证成功发放的奖励模板 ID
    bool   _onOff    = false;

    // 玩家 GUID -> 验证状态。见文件头"★ 线程安全"。
    std::unordered_map<ObjectGuid, AntiFarmState> _states;

    // 保护 `_states` **与**上面 4 个参数标量(本类的全部跨线程可变状态)。
    mutable std::mutex _mutex;
};

#define sAntiFarm AntiFarm::instance()

#endif // MODZH_COMBAT_ANTIFARM_H__
