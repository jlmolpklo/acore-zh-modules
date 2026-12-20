#ifndef MODZH_CHARS_RANK_H__
#define MODZH_CHARS_RANK_H__

#include <cstdint>
#include <map>
#include <mutex>
#include <string>
#include <unordered_map>

#include "Define.h"
#include "ObjectGuid.h"

class Object;
class Player;

// ==================================================================================================
// 序位 40 Rank —— 自定义等级(修炼系统)
//
// 旧核心规模: Rank.h 38 行 + Rank.cpp 254 行。
//
// --------------------------------------------------------------------------------------------------
// 旧核心的侵入面(逐条列出, 新架构的落点见下)
// --------------------------------------------------------------------------------------------------
//   1) DataLoader.cpp:249  `sRank->Load()`(世界库 `__自定义等级` 的 6 列配置)。
//   2) Player.h:1415-1417  `rankValue / rankLevel / maxRankValue` 三个**挂在 Player 上的字段**。
//   3) MainFunc.cpp:535    `case MF_RANK: sRank->AddGossip(pl, obj)`(主功能菜单进入)。
//   4) MainFunc.cpp:348    `case SENDER_RANK: sRank->Action(pl, action, obj)`(等级条目点击)。
//      SENDER_RANK = 9001(FunctionCollection.h:13)。
//   5) GCAddon.cpp:694     `SendAllData` 里 `sRank->SendPacket(player)`(GC_S_RANKVALUE 段)。
//   6) GCAddon.cpp:1071    `SendCharData` 的 GC_S_CHAR 第 4 个字段 = `player->rankLevel`
//      —— 按 features.txt 的分工, 整个 GC_S_CHAR 段由**序位 41 VIP 统一注册**, 本序位只提供
//      公开 API `GetRankLevel()` 供它取用(与序位 39 的 `GetHRTiteId()` 同款安排)。
//   7) Requirement.cpp:514/523 `player->rankLevel` 的需求校验 + :253/:811 `sRank->GetName`
//      —— framework 已预留 `RegisterRankLevelReader(读等级, 读名称)`, 注册即可。
//   8) CreatureMod.cpp:166-177 击杀发放 Rank 值(正数给击杀者 / 负数给 200 码内全队)
//      —— mod-zh-combat 已落地 `sRew->AddKillRankValue(...)` 调用, 本序位注册回调。
//   9) CustomCommand.cpp:1220 `._add rankvalue`(GM 补点) —— 见文件尾"命令欠账"。
//  10) Rank.cpp:238/126     `sCharNameMod->UpdatePrefix(...)`(名字前缀) —— ❌ **已定案不迁移**
//      (2026-09-21, B8 序位 73 CharNameMod): 该机制在新核心**不可表达**(`Player::namePrefix` /
//      `World::UpdateNamePrefixSuffix` / `characters.namePrefix` 列三者全无, 且名字查询无钩子)
//      ⇒ **永不落地, 不要在此处补调**。本序位**保留数据**(`GetPrefix` 照常可用、`__自定义等级`
//      的前缀列照读), 只是名字上永远不显示前缀。
//  11) Rank.cpp:242/120     `sMapMod->OnEnterMap(player)` —— ✅ 已由 B5 序位 43(2026-09-18)接线:
//      改走 mod-zh-base 的中立注册表 `sCF->RunMapEnterChecks(player)`(领域模块之间禁止互相
//      #include; MapMod 在注册时把 OnEnterMap 挂上去)。未装载 mod-zh-instance 时是空操作。
//  12) 旧核心登录库 `account_rank` / 角色库 `character_rank` 两张**存量表**
//      (Rank.cpp:163/:172 读、:101/:103 写, 语句体是 REPLACE INTO, 见 CharacterDatabase.cpp:601 /
//      LoginDatabase.cpp:102) —— 沿用原名、零迁移; DDL 已并入本模块 SQL(见"★ 存量表")。
//
// --------------------------------------------------------------------------------------------------
// 新核心(零核心改动)的替代
// --------------------------------------------------------------------------------------------------
//   Player 三字段            -> 类内 `_states`(ObjectGuid -> RankState), 登录装载 / 登出落库并丢弃;
//   `__自定义等级` Load       -> WorldScript::OnLoadCustomDatabaseTable(只查库, 与 38/39 同);
//   MainFunc 两个 case        -> RegisterToMainFunc()(MF_RANK + SENDER_RANK);
//   GCAddon SendPacket        -> RegisterToGCAddon()(RegisterDataSender("RANKVALUE"));
//   Requirement 直调          -> RegisterToRequirement()(RegisterRankLevelReader);
//   CreatureMod 击杀直调       -> sRew->RegisterKillRankValueFn(接口序位 36 起就预留);
//   account_rank/character_rank -> 沿用英文原名, 零迁移(线上数据原位保留); DDL 见"★ 存量表"。
//
// --------------------------------------------------------------------------------------------------
// ★ 存量表: `account_rank`(登录库) / `character_rank`(角色库) —— 沿用英文原名, DDL 由本模块 SQL 建
// --------------------------------------------------------------------------------------------------
//   与序位 32 `character_custom_skill` / 37 `character_recruit` 完全同类:
//     a) 旧核心对这两张表的读写**不分 CONFIG_ZHCN_DB 中英分支**(Rank.cpp:163/:172 直写英文表名)
//        ⇒ 线上表名本来就是英文, 硬改中文名会建出空表且读不到线上数据(不报错);
//     b) 全仓(含旧核心 data/sql)搜不到任何 DDL ⇒ 不知道线上真实主键与列类型;
//     c) 表里是**玩家修炼进度**, 用错表名 = 数据"丢失"。
//   ⇒ **沿用英文原名**(零迁移, 线上数据原位保留)。DDL 由 `mod_zh_chars_characters.sql`
//      (character_rank) 与 `mod_zh_chars_auth.sql`(account_rank) 提供 —— 2026-09-21 由
//      "登记 verify_exempt 不建表"改判为**建表**(原因: 全新安装登录时必报 [1146])。
//      ⚠️ 那份 DDL **不是权威结构**(列名由代码反推、主键为推测) ⇒ 线上优先用旧核心库 dump 覆盖。
//   写入语句与旧核心逐字一致: `REPLACE INTO account_rank (account, level, value) VALUES (...)',
//   `REPLACE INTO character_rank (guid, level, value) VALUES (...)`(旧核心本来就是 REPLACE,
//   查不到行时会插入, 不存在"UPDATE 落空"的问题)。
//
// --------------------------------------------------------------------------------------------------
// ★ 线程安全
// --------------------------------------------------------------------------------------------------
//   两把锁, 固定取锁顺序 `_stateMutex -> _dataMutex`(绝不反向):
//     - `_stateMutex`(recursive): 每角色状态。Update 从**地图更新线程**(mod-zh-combat 的
//       CreatureMod::OnCreatureKill)与世界线程(菜单/登录/登出)同时进来 ⇒ 必须加锁;
//       用 recursive 是因为升级溢出时要**在持锁状态下递归调 Update**(旧核心原样结构)。
//     - `_dataMutex`: `__自定义等级` 配置表。启动时装载一次, 之后只读 —— 严格说不需要锁,
//       但与序位 39 HonorRank 同款加锁, 防"将来有人热改配置"。
//
// --------------------------------------------------------------------------------------------------
// ★ 已修的旧核心缺陷(共 1 处)
// --------------------------------------------------------------------------------------------------
//   (a) 溢出递归时 `Update(player, 0, updateDB)` 把 updateDB 传了下去 ⇒ 连升两级时
//       UpdateDBValue 会连写两次(两次 REPLACE, 结果一致, 只是浪费一次落库)。
//       本模块递归时固定传 false, 由最外层统一落库 —— 最终落库内容与旧核心完全一致。
//
// --------------------------------------------------------------------------------------------------
// ★ 待办(等对应序位落地后接线, 都已定位到行)
// --------------------------------------------------------------------------------------------------
//   1) ❌ 升级后 `sCharNameMod->UpdatePrefix(player, GetPrefix(...))`(Rank.cpp:126)与登录时
//      的同款调用(:238) —— **已定案不迁移**(2026-09-21 序位 73): 该机制在新核心不可表达
//      ⇒ **永不落地**; `OnLogin` / `Update` 里那两处 [待办] 标记是**终态**, 不要补调。
//   2) ✅ 升级后 `sMapMod->OnEnterMap(player)`(Rank.cpp:120)与登录时的同款调用(:242)
//      —— 已由 B5 序位 43(2026-09-18)落地: 两处都改成 `sCF->RunMapEnterChecks(player)`
//      (mod-zh-base 的中立注册表, 由 MapMod 注册 OnEnterMap)。未装载那模块时是空操作。
//   3) ✅ `GC_S_CHAR` 数据段(带 rankLevel 字段) —— 已由序位 41 VIP 统一注册(2026-09-18),
//      本序位提供 GetRankLevel(); 第 4 段的取值见 VIP.cpp 的 SendCharData()。
//   4) GM 命令 `._add rankvalue`(CustomCommand.cpp:1220) —— 随"GM 命令"批次欠账统一补
//      (与 `._add sps` 同批; 入口 = Update(target, value, true))。
// ==================================================================================================

// 旧 Rank.h:1-8。`__自定义等级` 一行 = 一个自定义等级的门槛/名称/菜单文案/奖励/名字前缀。
struct RankTemplate
{
    uint32 meetValue{ 0 };      // 升级需达到的值
    std::string name;           // 名称(如 [炼气]/[筑基])
    std::string gossipText;     // 菜单文本(点开该等级条目时展示)
    uint32 rewId{ 0 };          // 升级奖励模板ID(_模板_奖励)
    std::string prefix;         // 玩家名字前缀(**只保留数据, 永不显示**; 见文件头待办 1)
};

// 旧 FunctionCollection.h:13(旧核心是 `#define`)。
// ⚠️ 数值不能改 —— 线上 gossip 是运行期生成的, 但旧插件/操作习惯可能依赖;
// 且 7991/7992 已被序位 39 军衔占用, 9001 是旧核心的既定值。
constexpr uint32 SENDER_RANK = 9001;

class Rank
{
public:
    static Rank* instance()
    {
        static Rank instance;
        return &instance;
    }

    // ---- 数据加载(旧 DataLoader.cpp:249) ----
    void Load();

    // ---- 旧 Rank.h 的同名接口(逐字保留语义) ----
    // 查不到行时: GetMeetValue/GetRewId 返回 0, GetName 返回 "[无]", GetGosstipText/GetPrefix 返回 ""。
    uint32      GetMeetValue(uint32 level);
    std::string GetName(uint32 level);
    std::string GetGosstipText(uint32 level);
    uint32      GetRewId(uint32 level);
    std::string GetPrefix(uint32 level);
    // 旧核心就是 `RankDataMap.size()`(**不是**最大等级键)。等级键不连续时语义会偏, 原样保留。
    uint32      GetMaxLevel();
    bool        AccountBind();

    // ---- 每角色状态(旧 Player 三字段的替身) ----
    // 登录: 旧 RankScript::OnLogin 的函数体(默认 1/1, 账号绑定走 account_rank, 否则 character_rank)。
    void OnLogin(Player* player);
    // 登出: 旧 RankScript::OnLogout -> UpdateDBValue, 之后丢弃内存状态。
    void OnLogout(Player* player);
    // 当前自定义等级(供 framework 的 Requirement 读取器与序位 41 的 GC_S_CHAR 段取用)。
    uint32 GetRankLevel(Player* player);

    // ---- 旧 Rank.h 的行为接口 ----
    // 加值 + 升级循环(value=0 时只做溢出消化); updateDB=true 时落库。
    void Update(Player* player, uint32 value = 0, bool updateDB = false);
    // 下发 GC_S_RANKVALUE(旧 GCAddon.cpp:694 登录/重载 + 每次加值后)。
    void SendPacket(Player* player);
    void AddGossip(Player* player, Object* obj);
    void Action(Player* player, uint32 action, Object* obj);

    // ---- 新架构新增: 注册到 framework ----
    void RegisterToMainFunc();     // MF_RANK + SENDER_RANK
    void RegisterToGCAddon();      // GC_S_RANKVALUE 数据段
    void RegisterToRequirement();  // RankLevelReader(等级 + 名称)
    void RegisterToReward();       // 击杀发放(mod-zh-combat 已在调 AddKillRankValue)

private:
    Rank() = default;
    ~Rank() = default;
    Rank(Rank const&) = delete;
    Rank& operator=(Rank const&) = delete;

    struct RankState
    {
        uint32 level{ 0 };      // 旧 Player::rankLevel(ctor 置 0, OnLogin 里才抬到 1)
        uint32 value{ 0 };      // 旧 Player::rankValue
        uint32 maxValue{ 0 };   // 旧 Player::maxRankValue
    };

    // 无锁助手: 取(或建)玩家状态, 调用者必须已持有 _stateMutex。
    RankState& EnsureState(ObjectGuid guid);

    // 旧 Rank::UpdateDBValue / GetDBValue 的函数体(账号绑定开关决定落哪张表)。
    void UpdateDBValue(Player* player);
    void GetDBValue(Player* player, uint32& rankLevel, uint32& rankValue);

    // 旧全局 `std::map<uint32, RankTemplate> RankDataMap`。启动装载, 之后只读。
    std::map<uint32, RankTemplate> _data;
    mutable std::mutex _dataMutex;

    std::unordered_map<ObjectGuid, RankState> _states;
    // recursive: Update 的升级溢出分支要在持锁状态下递归调自己(旧核心原样结构, 见文件头 (a))。
    std::recursive_mutex _stateMutex;
};

#define sRank Rank::instance()

#endif // MODZH_CHARS_RANK_H__
