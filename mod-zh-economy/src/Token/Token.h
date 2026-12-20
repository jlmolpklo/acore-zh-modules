#ifndef MODZH_ECONOMY_TOKEN_H__
#define MODZH_ECONOMY_TOKEN_H__

#include <cstdint>
#include <mutex>
#include <string>
#include <unordered_map>

#include "Define.h"

class Player;

// ==================================================================================================
// mod-zh-economy —— 积分(Token)基础设施
//
// ★ 为什么它不是"某个序位", 而是本域的基础设施
// --------------------------------------------------------------------------------------------------
// 旧核心把积分做在 **CommonFunc** 里(旧 `CommonFunc.cpp:55/66/77` 的
// `GetTokenAmount` / `GetTotalTokenAmount` / `UpdateTokenAmount`), 值存在**内核表 `account` 的
// 两个自定义列** `tokenAmount` / `totalTokenAmount` 上。迁移时:
//   * `mod-zh-base/features.txt:151` 明确把这三个函数**划给经济域**(base 不迁);
//   * `mod-zh-framework` 则把"消费侧"与"发奖侧"两个注入口预留好了:
//       `sReq->RegisterTokenReader(读值, 扣值)`      (Requirement.h:95)
//       `sRew->RegisterTokenRewarder(在线增减)`      (Reward.h:83)
//       `sRew->RegisterTokenRewarderOffline(按账号)` (Reward.h:84)
//       `sGCAddon->RegisterTokenDataSender(...)`     (GCAddon.h:51)
//   * `mod-zh-instance` 的 ArenaDuel 下注子系统因此**整块停用**, 并在代码里留了恢复路径
//     (见 `ArenaDuel.cpp` [不可表达 1] / `ArenaDuelHooks.cpp` ★ 2)。
// ⇒ 本文件是**全经济域共用的地基**: 先把它落地, 49/50/51/56 等序位才有积分可用,
//   其它域(instance 的擂台赛下注等)也才能接回。
//
// ★ 数据存哪: 为什么不用 `account.tokenAmount`
// --------------------------------------------------------------------------------------------------
// 与 B4 序位 39(军衔 `account.hrLevel` → `_军衔_账号`)、序位 41(VIP `account.vipLevel` →
// `_会员_账号`)**完全同类**: 那两列是**旧核心的核心改动**(改 `account` 表), 与"核心零改动"
// 硬目标冲突; `CONVENTIONS.md` §4.7 也把 `account` 列入"内核自有表(模块不建、不要碰)"。
// ⇒ 改存登录库**模块自管表** `_积分_账号`(`账号ID` / `积分` / `累计积分`), 并配一段
//   "从内核表搬列"的幂等迁移块(见 `sql/base/mod_zh_economy_auth.sql`)。
//   旧的 `account.tokenAmount` 列**保留不 DROP** —— 将来若要回滚到旧核心, 可反向搬一次。
//
// ★ 流水表沿用旧表名(不是笔误)
// --------------------------------------------------------------------------------------------------
// 旧核心 `UpdateTokenAmount` 会往角色库写一条"积分变动流水", 目标表是
// `chatacters_token_monitor`(**少一个 r**, 旧 `CharacterDatabase.cpp:596` 的
// `CHAR_INS_TOKEN`)。它与 `chatacters_anticheat` 同类: 是旧核心线上库里**真实存在**的内部
// 日志表, 一旦"顺手改正"表名, 历史流水就全部读不到、新流水也会写进另一张空表。
// ⇒ 逐字沿用旧表名与旧列名(`time`/`name`/`guid`/`account`/`action`/`amount`),
//   与 `mod-zh-combat/sql/base/mod_zh_combat_characters.sql:8-13` 的处理**同款**,
//   并在该 SQL 文件头就地注明"与 CONVENTIONS §1 的中文表名约定冲突时以注释为准"。
//
// ★ 已修复的旧核心缺陷
// --------------------------------------------------------------------------------------------------
// (1) **每次读取都打一次登录库同步查询**。旧 `GetTokenAmount` 体内就是
//     `LoginDatabase.PQuery("SELECT tokenAmount FROM account WHERE id = '%u'")`, 而它的调用点
//     在**高频路径**上(需求校验 `Requirement.cpp:600`、商人购买 `Player.cpp:23147`、
//     gossip 展示 `MainFunc.cpp:449`、客户端全量刷新 `GCAddon.cpp:1084`)。
//     ⇒ 修复: 账号级**内存缓存 + 读穿**(登录时装载一次, 未命中才查库, 变更即写回)。
//       影响面: 只影响读性能与"外部直接改库后本进程是否立刻看到"这一点(见 [已知差异] (a))。
//       回退: 删掉缓存, `GetTokenAmount` 改回每次查库。
// (2) **扣减没有余额守卫, 可扣成负数**。旧 `UpdateTokenAmount(..., ins=false)` 无条件执行
//     `UPDATE account SET tokenAmount = tokenAmount - '%u'`, 而 `account.tokenAmount` 列在线上
//     是**有符号**的 ⇒ 只要有一条调用路径漏了前置 `Check`, 玩家积分就会变成负数, 之后所有
//     "积分 >= N" 的校验都失效。
//     ⇒ 修复: 扣减**钳到 0**, 并 `LOG_WARN` 记录(扣款额与余额都打出来, 便于定位漏 Check 的调用点)。
//       影响面: 仅在"本来会扣成负数"的场景下不同 —— 那是明确的错误状态。回退: 去掉钳位。
// (3) **返回类型 `uint32` 与列的有符号性不匹配**: 旧 `GetTokenAmount` 声明返回 `uint32` 却把
//     `GetInt32()` 的结果直接返回 ⇒ 一旦库里是负数, 玩家会看到 42 亿积分。
//     ⇒ 修复: 内部一律 `int64`; 只有 framework 的注入口签名是 `int32`(见 §4.2 的适配)。
//
// ★ [已知差异]
//   (a) **读走缓存** ⇒ 若运营**在库外**(网页商城 / 另一台 worldserver)改了同一个账号的积分,
//       本进程要等该账号**下次登录**才看到新值(旧核心每次查库, 立刻可见)。判据: 线上是单
//       worldserver + 网页商城同库的场景 ⇒ 影响面 = "网页充值后需要重新登录才到账"。
//       若要消除: 把 `GetTokenAmount` 改成"每次查库"(即回到旧行为, 放弃缓存)。
//   (b) **`累计积分` 只读不写**: 旧核心全库 grep `totalTokenAmount` 共 5 处, 分**两组同名但不同物**:
//       ① **DB 列** `account.totalTokenAmount`: 只有 `CommonFunc.cpp:68` 一处**读**,
//          **零写入方**(`UpdateTokenAmount`(`:77-100`)只动 `account.tokenAmount` 一列)。
//       ② **Player 内存字段** `Player.h:1476 uint32 totalTokenAmount`: 全库唯一写点是
//          构造函数 `Player.cpp:844` 置 0 ⇒ **恒为 0**。两处读: `Armory.cpp:76`(`QueryToken`,
//          往角色库 `armory_token` 写榜单)与 `Market.cpp:120`(摆摊余额检查)。
//          ⚠️ `Market.cpp:120` 比的是这个**恒 0 的字段**, 而 `:132` 真正扣款走
//             `UpdateTokenAmount` 动的是**另一列** `account.tokenAmount`
//             ⇒ 这是旧核心自身的一处缺陷, 只因序位 56 Market 本就三层断链未启用而未暴露。
//       ⇒ DB 列 `account.totalTokenAmount` 很可能由**外部网页/商城**维护
//         ⇒ 本模块**不发明写入行为**, 原样只读(见 `GetTotalTokenAmount`)。
//       影响面: 与旧核心逐字一致(该值本来就不由游戏侧增长)。回退: 无(未改行为)。
//       ⚠️ **新架构内零消费者**(2026-09-24 核实): 旧核心的 3 个读点里 —— `Market.cpp:120`
//          (序位 56 定案不迁移)、`Armory.cpp:76`(序位 58 定案不迁移)**在新架构不存在**;
//          唯一会在游戏内**显示**它的 GM 命令 `.token query` 也于同日删除
//          ⇒ 只剩 `GetTotalTokenAmount` / `GetTotalTokenAmountByAccount` 两个公开 getter,
//          **零调用点**。它现在的作用 = "不丢历史数据 + 兼容外部网页/商城仍按旧列读写"。
//   (c) **拍卖行/商店的积分耦合无法表达**。旧核心在**核心文件**里直接读写积分:
//       `AuctionHouseMgr.cpp:178/186/285/289/319/323`、`AuctionHouseHandler.cpp:467/502/…/577`、
//       `Player.cpp:16760/16785/22966/23147`(任务奖励 / 商店购买)。这些是核心改动, 本轮红线
//       "不改 `src/`" ⇒ 整块**不可表达**, 逐条登记在 features.txt 的 [不可表达] 节。
// ==================================================================================================
class Token
{
public:
    static Token* instance()
    {
        static Token instance;
        return &instance;
    }

    // ---- 业务口(与旧 `sCF->GetTokenAmount` / `UpdateTokenAmount` 一一对应)----
    // 旧 `CommonFunc::GetTokenAmount`(`CommonFunc.cpp:55`)。查不到行时返回 0(与旧一致)。
    int64 GetTokenAmount(Player* player);
    // 旧 `CommonFunc::GetTotalTokenAmount`(`CommonFunc.cpp:66`)。只读, 见 [已知差异] (b)。
    //   ⚠️ 当前**零调用点**(见 (b) 末段: 游戏侧无消费者, 只为"不丢数据 + 兼容外部读写"保留)。
    int64 GetTotalTokenAmount(Player* player);
    // 旧 `CommonFunc::UpdateTokenAmount`(`CommonFunc.cpp:77`)。
    //   add = true  → 增加; add = false → 扣减(钳到 0, 见缺陷 (2))。
    //   action 是流水表里的备注(旧核心各调用点传的中文串, 逐字保留)。
    //   返回**实际生效的增量**(正常等于 ±amount; 只有"扣减被钳到 0"时小于 amount)。
    //   ⚠️ 返回类型是新增的(旧声明为 void): 业务调用点忽略返回值即可, 无需改动。
    //      ⚠️ 目前**无调用点使用返回值** —— 曾为 GM 命令 `.token` 而加, 该命令已于 2026-09-24
    //         删除; 现在的 GM 命令 `._add token`(mod-zh-framework)走的是 base 接缝的
    //         **void** 写入口 `sCF->UpdatePlayerToken`, 拿不到返回值
    //         ⇒ 那边改用"写前后两次读值相减"求实际增量(钳位时才有差异)。
    int64 UpdateTokenAmount(Player* player, int64 amount, bool add, std::string const& action);
    // 旧 `Reward.cpp:353` 的离线分支: 接收者不在线时按**账号**加积分。
    //   ⚠️ 形参 `add` 是为 GM 命令 `.token del`(离线扣积分)加的, **默认 true** ⇒
    //      framework 的 `RewardTokenOfflineFn`(签名里没有 add)那一路行为与加参数前逐字一致
    //      (该回调的唯一调用点 `Reward.cpp:310` 是招募奖励, 语义恒为增加)。
    //      ⚠️ `.token` 已于 2026-09-24 删除 ⇒ **当前没有任何调用点显式传 false**;
    //         形参保留(默认值保证既有行为不变), 供将来"按账号离线扣积分"复用。
    int64 UpdateTokenAmountOffline(uint32 accountId, int64 amount, std::string const& action, bool add = true);

    // ---- 按账号读写(不要求角色在线)----
    //   ⚠️ 这两个 getter 原为 GM 命令 `.token`(按**角色名**反查账号后读写)而加, 该命令已于
    //      2026-09-24 删除 ⇒ **当前零调用点**(保留为公开 API; 离线**写**口
    //      `UpdateTokenAmountOffline` 不依赖它们)。
    // 与 `GetTokenAmount(Player*)` 同源(同一份账号级缓存 + 读穿), 只是入口换成账号ID。
    int64 GetTokenAmountByAccount(uint32 accountId);
    // 同上, 读 `累计积分`(只读直查, 见 [已知差异] (b))。
    int64 GetTotalTokenAmountByAccount(uint32 accountId) const;

    // ---- GC 下发(旧 `GCAddon::SendTokenData`, 协议 `GC_S_TOKEN`)----
    void SendTokenData(Player* player);

    // ---- 注册到各枢纽 ----
    // framework: Req 的读值/扣值 + Reward 的在线/离线发奖口 + GCAddon 的积分数据段。
    void RegisterToFramework();
    // GCAddon: 注册 `GC_S_TOKEN` 的**主动下发**口(旧 `GCAddon.cpp` 里的 TOKEN 数据段)。
    //   ⚠️ 与 `RegisterToFramework()` 里的 `RegisterTokenDataSender` **不是同一件事**:
    //     - 前者注册到 framework 的 `GCAddon::RegisterTokenDataSender`(全量刷新 SendAllData 用);
    //     - 本函数注册到 `GCAddon::RegisterDataSender("TOKEN", ...)`, 因为新框架的
    //       `SendAllData` 只遍历 `m_dataSenders`(见 Token.cpp 内的详细说明)。
    //   两者缺一不可 —— 本函数此前**漏了头文件声明**(只有 .cpp 里的定义与调用),
    //   属"第 [5] 项单向检查抓不到"的类型(2026-09-20 由反向检查 `defs - decl` 抓出)。
    void RegisterToGCAddon();

    // ---- 生命周期 ----
    void OnLogin(Player* player);
    void OnLogout(Player* player);

private:
    Token() = default;
    ~Token() = default;
    Token(Token const&) = delete;
    Token& operator=(Token const&) = delete;

    struct AccountTokenState
    {
        int64 amount{ 0 };   // 旧 `account.tokenAmount`
    };

    // 无锁助手: 取(或建)账号状态, 未命中时**查库一次**。调用者必须已持有 `_mutex`。
    AccountTokenState& EnsureLoaded(uint32 accountId);
    // 无锁助手: 读 `累计积分`(不缓存, 见 [已知差异] (b))。
    int64 ReadTotalFromDb(uint32 accountId) const;
    // 无锁助手: 写回 `_积分_账号`。
    void SaveToDb(uint32 accountId, int64 amount) const;
    // 无锁助手: 写一条流水(角色库, 异步)。
    void InsertMonitor(uint32 accountId, Player* player, std::string const& action, int64 delta) const;
    // 无锁助手: 真正的增减逻辑(在线/离线共用)。返回**实际生效的增量**(见 UpdateTokenAmount)。
    int64 Apply(uint32 accountId, Player* player, int64 amount, bool add, std::string const& action);

    // 账号级积分缓存(旧 `account.tokenAmount` 的替身)。
    // ⚠️ 登录/登出钩子跑在**世界会话线程**, 而 `UpdateTokenAmount` 的调用点既有会话线程
    //    (gossip/命令)也有**地图更新线程**(发奖、副本逻辑) ⇒ 必须加锁。
    std::unordered_map<uint32 /*accountId*/, AccountTokenState> _states;
    mutable std::mutex _mutex;
};

#define sToken Token::instance()

#endif // MODZH_ECONOMY_TOKEN_H__
