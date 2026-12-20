#ifndef MODZH_CHARS_STATPOINTS_H__
#define MODZH_CHARS_STATPOINTS_H__

#include <array>
#include <cstdint>
#include <mutex>
#include <string>
#include <unordered_map>

#include "Define.h"
#include "ObjectGuid.h"

class Creature;
class Player;

// ==================================================================================================
// 序位 38 StatPoints —— 斗气(可分配属性点)
//
// 旧核心规模: StatPoints.h 23 行 + StatPoints.cpp 568 行。
//
// --------------------------------------------------------------------------------------------------
// 旧核心的侵入面(逐条列出, 新架构的落点见下)
// --------------------------------------------------------------------------------------------------
//   1) Player.h:1510    `uint32 stat_points[MAX_STAT_POINTS_TYPE];`
//      Player.cpp:872   构造函数里全部置 0。
//   2) characters 表加 1 列 `stat_points` —— **空格分隔的 13 个数字**(末尾带一个尾随空格),
//      登录读、登出写、加点写、奖励写、离线奖励读写。
//   3) DataLoader.cpp:228  `sStatPoints->Load()`(世界库 `__斗气` 的 12 个倍率)。
//   4) StatPoints.cpp:320  `StatPoints_PlayerScript::OnLogin/OnLogout`。
//   5) StatPoints.cpp:342  `NPCStatPoints`(CreatureScript, creature_template.ScriptName 绑定)。
//   6) GCAddon.cpp:126-137 `GC_C_STATPOINTS` 上行(action 0 = 加点 / 1 = 减点)。
//   7) MainFunc.cpp:556   `case MF_STATPOINTS: OpenPanel + CloseMenu`。
//   8) Reward.cpp:207-222 奖励模板的 `statPoints` 字段(在线, 带 ST_SPS_LIMIT 上限校验)。
//      Reward.cpp:373-375 邮件奖励(在线直接加 / 离线按 guidLow 加)。
//   9) CustomCommand.cpp:~1400 `._add sps`(带上限夹取)与 `._reset sps`(ResetPoints)
//      —— 属**命令批次**, 本序位只提供 public API, 不注册命令(与序位 33 Rune / 36 Talisman 同)。
//
// --------------------------------------------------------------------------------------------------
// 新核心(零核心改动)的替代
// --------------------------------------------------------------------------------------------------
//   Player 的 stat_points 数组 -> 类内私有 `_states`(ObjectGuid -> std::array<uint32, 13>),
//                                  登录写入、登出落库后 erase;
//   characters.stat_points 列   -> 模块自管角色库表 `_斗气`(`角色GUID` + `点数数据`),
//                                  **沿用旧核心的"空格分隔 13 个数字"串格式**(见下"存储格式"),
//                                  + 1 段"搬运式"迁移块;
//   DataLoader 的 Load()         -> WorldScript::OnLoadCustomDatabaseTable(只查库, 不碰物品模板);
//   GCAddon 的硬编码分支         -> `RegisterToGCAddon()`;
//   MainFunc 的 case             -> `RegisterToMainFunc()`;
//   Reward 的两处直调            -> `RegisterToReward()`(framework 的 sRew 斗气点回调,
//                                  接口 `RegisterStatPointsRewarder{,Offline}` 早在 B1 就备好了);
//   NPCStatPoints                -> CreatureScript("NPCStatPoints") 照旧注册(见 .h 末尾说明);
//   世界库配置表                 -> 旧核心双分支的**中文分支** `__斗气`(12 个 `每点增加*` 列)
//                                  = 线上真实表名(CONVENTIONS.md §4.5: `__斗气` | `_stat_points`),
//                                  沿用, 零迁移。
//
// --------------------------------------------------------------------------------------------------
// ★ 存储格式: 为什么角色库 `_斗气` 用"空格分隔的数字串"而不是 13 个数值列
// --------------------------------------------------------------------------------------------------
//   旧核心把 13 个数拍成一个字符串存进 `characters.stat_points`。改成列式表**不是不行**,
//   但迁移只能靠 `SUBSTRING_INDEX` 逐个切, 一旦线上某行是双空格 / 前导空格 / 不足 13 段,
//   切出来的列就会串位 —— 而这是**玩家资产**, 错了没法回滚。
//   沿用旧串的好处: 迁移退化成一句 `INSERT ... SELECT guid, stat_points FROM characters`,
//   逐字节等价、零解析、可反向核对(`SELECT` 两边比一下就知道对没对)。
//   代价只是读的时候要 split 一次 —— 旧核心本来就是这么做的, 不是新增复杂度。
//
// --------------------------------------------------------------------------------------------------
// ★ 线程安全: std::recursive_mutex(不是 std::mutex)
// --------------------------------------------------------------------------------------------------
//   这些状态会被**不同线程**触碰:
//     - PlayerScript::OnPlayerLogin / OnPlayerLogout、gossip 选择、GCAddon 上行、MainFunc handler、
//       GM 命令、邮件奖励          -> 世界会话线程;
//     - `sRew->Rew()`(奖励模板里的斗气点)也可能由 **地图更新线程** 驱动
//       (击杀奖励 / 副本结算等在 MapUpdater 多线程并行下跑) ⇒ 一并按"可能并发"处理。
//
//   选 recursive 而不是普通锁的判据是"**有多少条『加锁方法 -> 另一个加锁方法』的边**"
//   (判据是"数边", 不是"有没有环"):
//     OnLogin       -> LoadPlayerData, Apply
//     OnLogout      -> UpdateDB
//     AddPoints     -> Apply, UpdateDB
//     ResetPoints   -> Apply, UpdateDB
//     Ins           -> Apply, UpdateDB, OpenPanel
//     Des           -> Apply, UpdateDB, OpenPanel
//     AddStatPoints -> UpdateDB
//   共 12 条边 ⇒ 普通 `std::mutex` **必然**同线程死锁(例: Ins 持锁 -> Apply 再取锁)。
//   故用 `std::recursive_mutex` + `mutable`(const 查询方法也要能加锁)。
//
//   仍遵守两条纪律:
//     1) 锁粒度收紧 —— 能在一个临界区里做完的不要拆开;
//     2) 耗时的外部调用(发封包 / 落库)**尽量放到锁外**, 见 .cpp 里的分段写法。
//
// --------------------------------------------------------------------------------------------------
// ★ 刻意偏离旧核心的地方(共 4 处, 全部是**修复**, 逐条见 features.txt 的三段式留痕)
// --------------------------------------------------------------------------------------------------
//   (a) `LoadPlayerData` / `UpdateDB(guid, statPoint)` 解析点数串时
//       `for (i = 0; i < v.size(); i++) stat_points[i] = atoi(...)` —— `v` 来自**数据库串**,
//       一旦段数 > 13(运营手工改过 / 旧版本多写了一段)就是**越界写**(数组只有 13 项)。
//       已加 `i < MAX_STAT_POINTS_TYPE` 夹取。
//   (b) `UpdateDB(uint32 guid, uint32 statPoint)`(离线邮件奖励)在**查不到行**时直接 `return`
//       ⇒ 斗气点静默丢失。旧核心的源表 `characters` 对每个角色必有行, 所以这条 `return`
//       在线上只在"列为空串"时命中(那也是丢); 本模块改用模块自管表后, **从未登录过的角色
//       根本没有行** ⇒ 照搬就会让离线邮件奖励永久丢失。已改为"读不到就按全 0 起步并 INSERT"。
//   (c) `ResetPoints` 的循环从 `SPT_TOTLAL`(= 0)开始 ⇒ 第一轮执行
//       `points[0] += points[0]`(翻倍)紧接着 `points[0] = 0` ⇒ **未分配的剩余点数被清零**。
//       语义上"重置"= 把已分配的点数还回池子, 不可能有意没收未分配的点; 且"先翻倍再清零"
//       是典型的 i 起始值写漏。已改为从 `SPT_TOTLAL + 1` 开始。
//   (d) addon 面板 id 与 `Ins` / `Des` 的映射在 **8~12 五项上错位** —— 详见下面
//       "★ id → 属性 的映射表"一节。已按"gossip 菜单 + OpenPanel 两处一致的那张表"统一。
//
// --------------------------------------------------------------------------------------------------
// ★ id → 属性 的映射表(缺陷 (d) 的证据)
// --------------------------------------------------------------------------------------------------
//   旧核心三处各写了一遍 id(1..12)到属性的映射, 其中**两处一致、一处不同**:
//
//     | id | AddGosip 的菜单文本 | AddPoints 加到的枚举 | OpenPanel 的文本 | Ins/Des 加到的枚举 |
//     |----|--------------------|---------------------|------------------|--------------------|
//     | 1..7 | 耐力/敏捷/力量/智力/精神/命中/暴击 | 同左(SPT_1..7)      | 同左              | 同左(SPT_1..7)     |
//     | 8    | 急速等级            | **SPT_HASTE**        | 急速等级          | **SPT_AP**   ✗     |
//     | 9    | 攻击强度            | **SPT_AP**           | 攻击强度          | **SPT_APE**  ✗     |
//     | 10   | 护甲穿透            | **SPT_APE**          | 护甲穿透          | **SPT_SP**   ✗     |
//     | 11   | 法术强度            | **SPT_SP**           | 法术强度          | **SPT_SPE**  ✗     |
//     | 12   | 法术穿透            | **SPT_SPE**          | 法术穿透          | **SPT_HASTE** ✗    |
//
//   ⇒ 只有 `Ins` / `Des` 用了"裸枚举值当 id", 另外两处(gossip 菜单 + addon 面板)互相吻合。
//   后果: 在斗气面板里点"急速"实际加的是攻强, 面板刷新后急速那一栏仍是 0, 攻强那一栏却在涨。
//   判据同 §8.2 第 6 条"意图明确": 面板**自己**在 id=8 处发的是 `stat_muil[SPT_HASTE] *
//   stat_points[SPT_HASTE]` 并标名"急速等级", 作者显然认为 id 8 = 急速; 错的只是 Ins/Des
//   顺手拿枚举值当了 id。已统一为"面板 id → STAT_POINTS_ID_TO_TYPE"。
//
// --------------------------------------------------------------------------------------------------
// ★ 已知差异(无法在零核心改动下复刻, 记在 features.txt)
// --------------------------------------------------------------------------------------------------
//   [已知差异 A] 旧 `ApplyStatBuffMod(STAT_X, val, apply)` 是**累加**到
//       `UNIT_FIELD_POSSTAT0 + X`(角色面板的绿色 "+N")。新核心该接口已被属性系统重做
//       移除, 全项目级替换表(§4.2)指定的替代是 `UpdateStatBuffMod(STAT_X)` —— 它是
//       **按 BASE_VALUE + 光环重算**再 `SetFloatValue`, **不含 TOTAL_VALUE 的自定义加成**
//       ⇒ 斗气点加出来的属性**不会**显示成面板绿字(实际属性值是生效的, 只是绿字不显示)。
//       照 §4.2 的统一替换执行, 不另造写法(否则与 Talisman 序位 36 的口径不一致)。
//   [已知差异 B] 达到 `ST_SPS_LIMIT` 上限时, framework 的 `Reward::Rew` 仍会发
//       "获得[斗气点] X N" 的飘字(框架把提示放在回调**外面**, 回调无法否决);
//       旧核心该提示在 `total < limit` 分支**内部** ⇒ 顶满时旧核心不提示。
//   [已知差异 C] 邮件奖励(`MailRew`)旧核心**不做**上限校验, 新架构下"在线收件人"走的是
//       与 `Rew()` 同一个 `m_statPointsRewarder` 回调 ⇒ 邮件路径也会受 `ST_SPS_LIMIT` 约束。
//       (离线收件人走的 `UpdateDB(guidLow, ...)`, 与旧核心一致, 无上限校验。)
//
// --------------------------------------------------------------------------------------------------
// ★ 死代码(原样记录, 不搬)
// --------------------------------------------------------------------------------------------------
//   - 旧 `AddGosip` 里 `oss_stamina` / `oss_agility` / … 共 12 个"确定 + N …"串 —— 它们是
//     `ADD_GOSSIP_ITEM` 的**确认框实参**, 旧核心自己就把那两个实参注释掉了
//     (`// , oss_stamina.str(), 0, false;`) ⇒ 纯死代码, 本模块不搬。
//   - 旧 `StatPoints_PlayerScript::OnCreatureKill` —— 函数体整段被注释(击杀给点数的想法
//     没做完) ⇒ 本模块**不注册** `PLAYERHOOK_ON_CREATURE_KILL`。
//   - 旧 `NPCStatPoints::OnGossipHello` 里 `return true;` **之后**的 `ClearMenus() + AddGosip()`
//     —— 不可达, 不搬(见 StatPointsHooks.cpp)。
//   - 旧 `Load()` 的英文分支 `_stat_points` —— 线上跑中文分支, 不迁移。
// ==================================================================================================

// 旧 Player.h:1246-1263 的 `enum StatPointsTypes` + `#define MAX_STAT_POINTS_TYPE 13`。
// 这里把 MAX 收进枚举(值仍然是 13), 避免再留一个宏。
// ⚠️ 枚举**顺序**对应 `__斗气` 表的 12 个列(耐力/敏捷/力量/智力/精神/命中/爆击/攻强/甲穿/
//    法强/法穿/急速) —— 旧 `Load()` 是 `stat_muil[i] = fields[i - 1]`, 顺序不能动。
enum StatPointsTypes : uint8_t
{
    SPT_TOTLAL,      // 0 剩余可分配点数
    SPT_STMAMINA,    // 1 耐力
    SPT_AGILITY,     // 2 敏捷
    SPT_STRENGTH,    // 3 力量
    SPT_INTELLECT,   // 4 智力
    SPT_SPIRIT,      // 5 精神
    SPT_HIT,         // 6 命中等级
    SPT_CRIT,        // 7 暴击等级
    SPT_AP,          // 8 攻击强度
    SPT_APE,         // 9 护甲穿透
    SPT_SP,          // 10 法术强度
    SPT_SPE,         // 11 法术穿透
    SPT_HASTE,       // 12 急速等级

    MAX_STAT_POINTS_TYPE
};

// 无符号版的长度常量 —— 循环/比较一律用它, 避免 `uint32 < 枚举` 触发 -Wsign-compare
// (本项目 CI 带 -Werror, -Wsign-compare 属于会被抬成错误的那类)。
constexpr uint32 STAT_POINTS_TYPE_COUNT = uint32(MAX_STAT_POINTS_TYPE);

// 面板 / 协议 id(1..12) -> 属性枚举 —— 见文件头"★ id → 属性 的映射表"。
// 索引 0 不用(占位), 与旧核心"id 从 1 开始"一致。
extern StatPointsTypes const STAT_POINTS_ID_TO_TYPE[MAX_STAT_POINTS_TYPE];

// 按 StatPointsTypes 索引的属性名(旧 AddGosip / OpenPanel 里的文案, 一字未改)。
extern char const* const STAT_POINTS_TYPE_NAME[MAX_STAT_POINTS_TYPE];

// 单个玩家的斗气点数(旧 `player->stat_points[]`)
using StatPointsArray = std::array<uint32, MAX_STAT_POINTS_TYPE>;

class StatPoints
{
public:
    static StatPoints* instance()
    {
        static StatPoints instance;
        return &instance;
    }

    // ---- 数据加载(旧 DataLoader.cpp:228 sStatPoints->Load()) ----
    void Load();

    // ---- 旧 StatPoints.h 的同名接口(逐字保留语义) ----
    void LoadPlayerData(Player* player);
    void UpdateDB(Player* player);
    void UpdateDB(uint32 guid, uint32 statPoint);
    void Apply(Player* player, bool apply);
    void AddGosip(Player* player, Creature* creature);
    void AddPoints(Player* player, uint32 sender);
    void ResetPoints(Player* player);

    void OpenPanel(Player* player);
    void Ins(Player* player, uint32 id);
    void Des(Player* player, uint32 id);

    // ---- 新架构新增: 奖励入口(对应旧 Reward.cpp 的两处直调) ----
    // 在线发放: 带 `ST_SPS_LIMIT` 上限校验 + 立即落库(旧 Reward.cpp:207-222)。
    void AddStatPoints(Player* player, int32 amount);

    // ---- 新架构新增: 状态生命周期 ----
    void OnLogin(Player* player);
    void OnLogout(Player* player);

    // 无锁读取助手(供外部查询/将来其它模块调用; 调用者不得持锁)
    uint32 GetTotalPoints(Player* player) const;

    // ---- 新架构新增: GM 命令批次(`._add sps` / `._reset sps`)的入口(2026-09-26) ----
    // ⚠️ 与上面的 `AddStatPoints` **语义不同**, 不要合并成一个:
    //   `AddStatPoints`       = 奖励路径(旧 Reward.cpp:207-222): "总点数 < 上限就**整笔**加"
    //                           ⇒ 未达上限时可能**越过**上限;
    //   `AddStatPointsCapped` = 命令路径(旧 CustomCommand.cpp:1388-1433): "**顶到上限为止**"
    //                           ⇒ 永不越限, 且一点都加不进去时不做任何写库。
    // 返回**实际加进去的点数**(0 = 一点没加)。
    uint32 AddStatPointsCapped(Player* player, int32 amount);

    // 玩家**持有**的斗气点总数 = 未分配池(`SPT_TOTLAL`) + 已分配到各属性的点数。
    // ⚠️ 与 `GetTotalPoints` **不是一回事** —— 后者只返回未分配池(索引 0 那一格)。
    //    旧 `CustomCommand.cpp:1406-1411` 的 `total` 用的是"全 13 格之和", 即本函数。
    uint32 GetOwnedPoints(Player* player) const;

    // ---- 新架构新增: 注册到 framework ----
    void RegisterToGCAddon();   // GC_C_STATPOINTS 上行
    void RegisterToMainFunc();  // MF_STATPOINTS
    void RegisterToReward();    // 斗气点奖励(在线 / 离线)

private:
    StatPoints() = default;
    ~StatPoints() = default;
    StatPoints(StatPoints const&) = delete;
    StatPoints& operator=(StatPoints const&) = delete;

    // 旧 `uint32 stat_muil[MAX_STAT_POINTS_TYPE];` —— `__斗气` 表的 12 个"每点增加 N"。
    // 索引 0(SPT_TOTLAL)恒为 0。
    std::array<uint32, MAX_STAT_POINTS_TYPE> _muil{};

    // 旧 `player->stat_points[]`。登录时写入、登出时落库后 erase。
    std::unordered_map<ObjectGuid, StatPointsArray> _states;

    mutable std::recursive_mutex _mutex;

    // 无锁助手: 取玩家点数(不存在则**插入**全 0 后返回)。调用者必须已持有 _mutex。
    // 登录时调一次 ⇒ 登录后该条目一定存在, Ins/Des/AddPoints 不必再判空。
    StatPointsArray& EnsurePoints(ObjectGuid guid);

    // 无锁助手: 13 个数拍成 "n0 n1 ... n12 "(末项后**带**尾随空格, 与旧核心逐字一致)。
    static std::string Pack(StatPointsArray const& points);

    // 无锁助手: 把点数串解析回数组(越界段丢弃 —— 缺陷 (a))。
    static void Unpack(std::string const& data, StatPointsArray& points);

    // 无锁助手: 真正施加/摘除属性加成(旧 StatPoints::Apply 的函数体)。
    // points / muil 由调用方在锁内快照后传入 ⇒ 本函数**不加锁、也不读成员**。
    void ApplyBonus(Player* player, StatPointsArray const& points,
                    std::array<uint32, MAX_STAT_POINTS_TYPE> const& muil, bool apply) const;
};

#define sStatPoints StatPoints::instance()

#endif // MODZH_CHARS_STATPOINTS_H__
