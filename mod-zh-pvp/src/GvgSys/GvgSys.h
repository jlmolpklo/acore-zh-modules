#ifndef MODZH_PVP_GVGSYS_H__
#define MODZH_PVP_GVGSYS_H__

#include <atomic>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <unordered_map>

#include "Define.h"
#include "ObjectGuid.h"
// GVG_1xx 那 17 个开关键 —— mod-zh-base 序位 2 已随 Switch 一起迁移, 枚举原样保留
// (`Switch.h:87-103`), 因此旧核心的 `sSwitch->GetValue(GVG_113)` 这类调用可以逐位沿用。
#include "Switch.h"

class Creature;
class Player;
class Unit;

// ==================================================================================================
// mod-zh-pvp / B7 · 序位 62 GvgSys(公会战) —— 业务层
//
// 玩法一句话: 两个公会争一座城。公会会长花一个"攻城申请物品"申请攻打(或直接占领无主之城);
// 由配置在 `__通用配置` 里的那个 GameEvent 触发开战; 开战期间在战场区域(一个 area 集合 +
// 一个矩形)内, 守/攻双方每秒按"区域内是否只有某一方"推拉一个 0..100 的分数; 分数打满 100
// 并倒计时归零 ⇒ 攻城方胜、占领方易主; 否则倒计时走完 ⇒ 守方守住。
// 参战玩家按累计伤害(≥ 阈值)领取胜/败奖励; 占领方公会成员还能在接引 NPC 处领每日收益。
//
// --------------------------------------------------------------------------------------------------
// 旧核心侵入面 -> 新核心落点(逐条对照见 `GvgSysHooks.cpp` 文件头)
// --------------------------------------------------------------------------------------------------
//   旧核心位置                                          | 新落点
//   ----------------------------------------------------|------------------------------------------
//   `DataLoader.cpp:273 sGvgSys->LoadgvgSys()`          | WorldScript::OnLoadCustomDatabaseTable
//                                                        | (+ OnAfterConfigLoad(reload))
//   `World.cpp:2208 sGvgSys->UpdateGvGevent()` (1s 节拍) | WorldScript::OnUpdate + 本模块 1s 累加器
//   `GameEventMgr.cpp:150 sGvgSys->StartEventSys(id)`    | GameEventScript::OnStart
//   `GameEventMgr.cpp:208 sGvgSys->StopEventSys(id)`     | GameEventScript::OnStop
//   `Player.cpp:2400-2419`(在 `Player::Update` 内)       | PlayerScript::OnPlayerUpdate
//   `Player.cpp:8281-8308`(在 `Player::UpdateArea` 内)   | PlayerScript::OnPlayerUpdateArea
//   `Unit.cpp:866-872`(在 `Unit::DealDamage` 内)         | UnitScript::OnDamage
//   `Player.cpp:18758` 读 `_xlchar` 的 2 列              | PlayerScript::OnPlayerLogin(见 OnLogin 注)
//   `ScriptLoader.cpp:920 AddSC_GvgSys()` -> `new GCnpcsay()`(CreatureScript `gvg_npc`)
//                                                        | `AddSC_zh_pvp_gvgsys()` -> `new ZhPvpGvgNpc()`
//
// ★ 核心类扩展 -> 模块自管(零核心改动)
// --------------------------------------------------------------------------------------------------
//   旧核心把 4 个成员函数与 6 个字段**直接加在 `Player` 上**(`Player.h:1336-1346`):
//     方法  `GCPlayerInTeam(bool)` / `GetGcRaceOrRace(bool)` / `IsInDistGCNPC()` / `IsInDistTELENPC()`
//     字段  `goindisc` / `livedisc` / `inguildtime` / `lqguildtime` / `m_playereventdam` / `isfirstingvg`
//   新架构不能给核心类加成员 ⇒ 前者改本类的普通函数(调用点各自的钩子根里调), 后者改本类
//   `m_players`(按 ObjectGuid 索引, 登出清理)。**只存值, 不存裸 `Player*`**。
//
// ★ 已修复的旧核心缺陷(逐条留痕见 `features.txt` 序位 62 节)
// --------------------------------------------------------------------------------------------------
// [1] **空指针崩溃**: `StartEventSys` / `UpdateGvGevent` / `StopEventSys` 三处把 `Findgvg(3)`
//     的结果**不判空**直接解引用 `gcnpc->areaids` ⇒ 只要 `_活动_公会战` 里没有 id = 3 的那一行
//     (配表漏一行, 或整表为空却已配了 GameEvent), 开战/心跳/收工**三条路全部崩服**。
//     `IsInAreaGC` / `IsInDistGC` 两处却判了空 ⇒ 旧核心自身就前后不一致。本实现统一判空 +
//     `LOG_WARN` 并整体跳过(与序位 50 Lottery 的"空配置越界读"同一判据)。
// [2] **无符号下溢 ⇒ 攻城方永远赢不了**: `GVG_111`(每秒分数增量)配成 > 100 时,
//     `uint32(100 - GVG_111)` 下溢成接近 2^32 ⇒ `GCpoint <= 那个巨数` 恒真 ⇒
//     `GCpoint += GVG_111` 直接越过 100 ⇒ 后面的 `GCpoint == 100` 判据**永不成立**。
//     本实现按 `GCpoint = min(100, GCpoint + step)` 收敛(与序位 50 "上限调小下溢"同类)。
// [3] **堆缓冲区溢出**: `GCtijiao` / `GCsy` 用 `new char[800]` + `sprintf` 拼文本, 其中含
//     公会名 / 会长名 / 物品名(玩家可控长度)⇒ 合计超 800 字节即堆溢出(可被利用)。
//     本实现全程 `std::string`。
// [4] **重复解析**: `areaids` 在旧核心存成 `std::string`, 有 **5 处**逐字相同的
//     `Tokenizer(areaids, '#')` + `std::set` 重建(其中 `IsInAreaGC` 在**每一次伤害事件**上跑,
//     见 `Unit.cpp:866`)⇒ 装载期预解析成 `GvgConf::areaIds`, 5 处收敛为一次 O(log n) 查找。
//     顺带修掉 `atol("")` ⇒ 把 **area 0** 塞进集合的隐性脏数据。
// [5] **申请攻城可被并发穿透 ⇒ 白扣物品**: gossip 分发跑在**世界会话线程**(多线程),
//     而"检查 `getGuildId2() == 0` ⇒ 扣物品 ⇒ `setGuildId2()`"是三步非原子操作 ⇒
//     两个公会会长同时点"申请"时双方都能通过检查, 后一个 `setGuildId2` 覆盖前一个,
//     但**两人的申请物品都被扣掉**。本实现把这三步收进同一临界区。
// [6] **攻城方获胜后世界状态条不消失**: 攻方打满 100 并倒计时归零那条路只置 `GCevent = false`,
//     从不发 `SendUpdateWorldState(GVG_112/113, 0)`(只有 `StopEventSys` 发)⇒ 进度条永久留在
//     所有在线玩家屏幕上, 直到下一次收工。本实现在该路径补发隐藏。
//
// ★ 刻意**不**修的旧行为(避免"顺手改掉"没人知道它是有意的)
// --------------------------------------------------------------------------------------------------
//   * `StopEventSys` 的"守方守住"分支 `PExecute` **不写 `data` 列**(另一分支写 `data = time(NULL)`)。
//     不是漏写: `data` 的语义是"当前占领方**取得**这座城的时间", 守方守住时并没有新的占领者
//     ⇒ 不写才是对的。旧核心内存里的 `m_gvgTime` 同样不更新, 一起保留。
//   * `StopEventSys` 里 `setGuildId1(getGuildId1())` 是自赋值(显然是复制粘贴残留), 无害, 照样保留。
//   * `UpdateGvGevent` 末尾的世界状态**发给全体在线玩家**(不限在区域内的人)⇒ 全服都能看到
//     公会战进度条。看着像漏了区域过滤, 但这正是"全服事件"的观感, 逐字保留。
//   * `IsInDistTELENPC` 每个玩家 tick 都掷一次 `urand(4, 10)`, 会扰动全局随机序列。
//     旧核心如此(只有攻城方公会成员站在传送 NPC 旁才会走到), 保留。
//   * `GetGcRaceOrRace` 名叫"取值"却有副作用(加/删 `GVG_178`/`GVG_179` 外观光环)。
//     名字确实是坏的, 但拆开会让"取种族"与"开关光环"的**调用次数**发生变化
//     (`AddAura` 的重复调用次数是旧核心观感的一部分)⇒ 本实现只做重命名, 不拆函数。
//   * "公会成员每日收益" 的发放门槛(`inguildtime && inguildtime < m_gvgTime`)**恒假** ——
//     见下面"★ 已知死路径", 如实复刻, 不做补写。
//
// ★ 已知死路径(如实复刻 + 留痕, **不**发明的两处)
// --------------------------------------------------------------------------------------------------
//   1) **`inguildtime` / `lqguildtime` 在整个旧核心(含 3.3 MB 补丁 `commit-24bdf9e`、
//      含 SQL)里只有"登录时从 `_xlchar` 读出"和"初始化成 0"两种动作, 从来没有任何写入方**
//      ⇒ 两列恒为 0。于是 `GCsy` 的 `if (player->inguildtime && player->inguildtime < m_gvgTime)`
//      恒假 ⇒ **"领取每日奖励"永远只会回一句"公会战之前加入公会的玩家才可以领取"**,
//      发放分支不可达(`lqguildtime = now` 那行因此也永远不执行)。
//      本实现**照读 `_xlchar` 这两列并照写该判据**(而不是把 0 写死) —— 理由: 线上库是否被
//      人工/外部工具写过这两列无法从仓库证实, 写死 0 会引入一个"看不见的差异";
//      照读则与旧核心逐位一致。要让它真正生效, 得先有人给 `_xlchar.inguildtime` 写值,
//      那属于**新功能**, 不在迁移范围(交付面见 features.txt 的"留给后续"一段)。
//      ⚠️ `_xlchar` 的归属 = **序位 63 CharPvpTop**(它读/写 top / toptitle / lasttop 三列)。
//         本序位只读其中 2 列; 序位 63 落地时应把这次查询**合并**进它的统一装载口,
//         避免同一张表在登录路径上被查两遍(见 features.txt 的 [跨序位待办])。
//   2) 伤害累计的**多寡**与旧核心存在一处窄差分, 见 `AddDamage()` 的注释(决斗钳位)。
//      它只影响"是否跨过发奖阈值", 且只在"决斗中打死对手 + 在战场区域内 + 活动进行中"同时
//      成立时才发生。登记为 [已知差异], 不复制核心的决斗逻辑去凑。
//
// ★ 线程安全(并发红线)
// --------------------------------------------------------------------------------------------------
//   本类的状态同时被**四种线程**访问:
//     * 世界线程     —— `Update()`(1s 心跳) / `GameEventScript` 起停;
//     * 地图更新线程 —— `OnPlayerTick` / `OnPlayerAreaChange` / `AddDamage`(MapUpdater 并行);
//     * 世界会话线程 —— `OnLogin` / `OnLogout` / gossip 分发。
//   ⇒ 统一用 `m_mutex` 保护全部可变状态(含 `m_players`); 只有一个例外:
//     `m_eventActive` 用 `std::atomic<bool>`, 让 `AddDamage` 这条**每命中一次伤害就跑一遍**的
//     路径能在"活动未开启"时零加锁直接返回。
//   约定: `XxxLocked()` 后缀 = **要求调用方已持锁**的内部版本(不再加锁, 避免自死锁)。
//   临界区内**不做** DB 查询、不发包、不遍历全服玩家。
// ==================================================================================================

// --------------------------------------------------------------------------------------------------
// `_活动_公会战` 里几行的语义(旧核心用裸 id 调 `Findgvg(N)`, 含义由调用点反推; 这里命名化)
// --------------------------------------------------------------------------------------------------
constexpr uint32 GVGCONF_DEFENDER_START = 1;   // 占领方(守城方)的传送/出生点
constexpr uint32 GVGCONF_ATTACKER_START = 2;   // 攻城方的传送/出生点
constexpr uint32 GVGCONF_ZONE           = 3;   // 战场定义: areaIds 集合 + min/max 矩形
constexpr uint32 GVGCONF_TELEPORT_MIN   = 4;   // 随机传送点 id 下界(含) —— 旧 `urand(4, 10)`
constexpr uint32 GVGCONF_TELEPORT_MAX   = 10;  // 随机传送点 id 上界(含)

// --------------------------------------------------------------------------------------------------
// gossip 的 sender / action 两列(旧 `GCtijiao` / `GCsy` / `GCnpcsay` 里的裸数字)
// --------------------------------------------------------------------------------------------------
// ⚠️ `ADD_GOSSIP_ITEM(icon, text, sender, action)`: **第 3 参是 sender, 第 4 参是 action**。
//    旧核心的展示行故意写成 `sender = 1000/1002, action = 1`(action 是空动作),
//    于是"点展示行"= 回传 sender 1000/1002 ⇒ `OnGossipSelect` 里第一段 if 命中 ⇒ **刷新该菜单**;
//    而真正干活的按钮写成 `sender = 1, action = 1000/1002` ⇒ 落到第二段 if。
//    两段用**不同的参数**做分派键, 这是旧核心的把戏, 逐位保留(见 MIGRATION_PROGRESS.md 判据 8)。
constexpr uint32 GVGSENDER_FREE_ACTION = 1;     // 真动作行的 sender(旧核心写死 1)
constexpr uint32 GVGSENDER_SUBMIT      = 1000;  // "提交攻城"菜单: 进入 / 刷新
constexpr uint32 GVGSENDER_DAILY       = 1002;  // "每日收益"菜单: 进入 / 刷新
constexpr uint32 GVGACTION_NONE        = 1;     // 展示行的空 action
constexpr uint32 GVGACTION_SUBMIT      = 1000;  // 真动作: 申请攻打 / 直接占领
constexpr uint32 GVGACTION_DAILY       = 1002;  // 真动作: 领取每日收益

// 旧 `player->SEND_GOSSIP_MENU(20001, creature->GetGUID())` —— 菜单正文用的 `npc_text` ID。
// 菜单条目全是动态加的, 这个 ID 只决定顶部那段说明文字; 逐字沿用(线上表里有就有, 没有也不崩)。
constexpr uint32 GVGMENU_TEXT_ID = 20001;

// --------------------------------------------------------------------------------------------------
// `__通用配置`(`Switch`)里 GVG 那组键的**语义别名**
// --------------------------------------------------------------------------------------------------
// 旧核心在调用点直接写 `sSwitch->GetValue(GVG_113)` 这样的裸枚举 ⇒ 读代码得来回翻 `Switch.h`
// 才知道 113 是"哪个世界状态槽"。这里给每个键一个用途名: 调用点语义自明, 而行为零变化。
// (⚠️ 不缓存取值 —— `Switch::GetValue` 是线性扫描 + 每次都新建 `vector<string>`
//  (`Switch.cpp:66-156`), 缓存确实更快; 但缓存会把"本模块必须在 base 的 `Switch::Load()`
//  之后装载"变成一条**隐性约束**, 换 `.reload config` 的时序风险 ⇒ 按"不引入顺序赌注"处理。
//  实际热路径只有 `SW_EVENT_ID`, 且它在 `IsInAreaGC && 事件开启` 的守卫**之内**才被读到,
//  因此这一步的扫描开销不落在普通伤害上。)
constexpr SwithTypes SW_EVENT_ID          = GVG_109;  // 攻城 GameEvent 的 ID(同时是伤害累计的键)
constexpr SwithTypes SW_ROUND_SECONDS     = GVG_110;  // 一轮倒计时初值(秒)
constexpr SwithTypes SW_SCORE_STEP        = GVG_111;  // 每秒分数增量
constexpr SwithTypes SW_WS_SHOW           = GVG_112;  // 世界状态槽: 显示/隐藏(1 = 显示)
constexpr SwithTypes SW_WS_TITLE          = GVG_113;  // 世界状态槽: 标题行
constexpr SwithTypes SW_WS_SCORE          = GVG_114;  // 世界状态槽: 分数
constexpr SwithTypes SW_WS_TIME           = GVG_115;  // 世界状态槽: 剩余时间
constexpr SwithTypes SW_NPC_DEFENDER      = GVG_116;  // 占领方接引 NPC entry(靠近 = 传去守方出生点)
constexpr SwithTypes SW_NPC_ATTACKER      = GVG_117;  // 攻城方接引 NPC entry
constexpr SwithTypes SW_NPC_TELEPORT      = GVG_118;  // 攻城方传入场内用的 NPC entry
constexpr SwithTypes SW_APPLY_ITEM        = GVG_119;  // 申请攻城所需物品 ID
constexpr SwithTypes SW_DAILY_COOLDOWN    = GVG_120;  // 每日收益冷却(秒); **同时**是"是否开放该菜单"的开关
constexpr SwithTypes SW_AURA_DEFENDER     = GVG_178;  // 守城方外观光环(变身成联盟)
constexpr SwithTypes SW_AURA_ATTACKER     = GVG_179;  // 攻城方外观光环(变身成部落)
constexpr SwithTypes SW_REWARD_MIN_DAMAGE = GVG_136;  // 发奖所需的最低累计伤害
constexpr SwithTypes SW_REWARD_WINNER     = GVG_137;  // 胜利方奖励物品 ID
constexpr SwithTypes SW_REWARD_LOSER      = GVG_138;  // 败方参与奖励物品 ID

// 旧 `Unit.cpp:870` 的伤害累计上限(纯粹防溢出, 语义上等于"足够拿奖")。
constexpr uint32 GVG_DAMAGE_CAP = 1500000000;

// --------------------------------------------------------------------------------------------------
// 世界库 `_活动_公会战` 的一行(旧核心 `GvgSys.h` 里的 `gvgconf`)。
// 列名沿用线上真实列名(`id` / `mapid` / `m_x` … / `areaids` / `itemid`), 一行同时承担三种语义:
//   id = 1 占领方出生点 / id = 2 攻城方出生点 / id = 3 战场定义(矩形 + areaids + 每日收益物品)
//   id = 4..10 攻城方传入场内用的随机传送点。
// `areaIds` 在旧核心是 `std::string`(每次用都现解析), 这里在装载期预解析成集合(见缺陷 [4])。
struct GvgConf
{
    uint32 id    = 0;
    uint32 mapid = 0;
    float  m_x   = 0.0f;
    float  m_y   = 0.0f;
    float  m_z   = 0.0f;
    float  m_o   = 0.0f;
    float  min_x = 0.0f;
    float  max_x = 0.0f;
    float  min_y = 0.0f;
    float  max_y = 0.0f;
    float  min_z = 0.0f;
    float  max_z = 0.0f;
    std::set<uint32> areaIds;   // 预处理后的地域集合
    uint32 itemId = 0;          // 仅 id = 3 有意义: 每日收益物品
};

// 每个角色的公会战状态(旧 `Player.h` 上那 6 个字段的合并体)。
struct GvgPlayerState
{
    std::map<uint32, uint32> eventDamage;   // 旧 `m_playereventdam`: GameEvent ID -> 累计伤害
    uint32 guildJoinTime = 0;               // 旧 `inguildtime`: 见"★ 已知死路径 1"
    uint32 lastRewardTime = 0;              // 旧 `lqguildtime`
    bool   firstInGvg = false;              // 旧 `isfirstingvg`: 下次进场时是否要清零伤害
    bool   inArea = false;                  // 旧 `goindisc`: 当前是否在战场矩形内
    bool   leftArea = false;                // 旧 `livedisc`: 是否已提示过"离开战场区域"
};

class GvgSys
{
public:
    static GvgSys* instance()
    {
        static GvgSys instance;
        return &instance;
    }

    // ---- 装载(世界库 `_活动_公会战` + 角色库 `GuildvsGuild` 的唯一一行) ----
    void Load();

    // ---- 玩家生命周期(PlayerScript) ----
    void OnLogin(Player* player);
    void OnLogout(Player* player);

    // ---- [跨序位] 序位 63 CharPvpTop 派发的 `_xlchar` 两列 ----
    // 序位 63 是角色库 `_xlchar` 的唯一读写方(它在登录路径上读全 5 列), 本序位所需的
    // `inguildtime` / `lqguildtime` 由它**推送**过来, 于是同一张表在登录时只被查一次
    // (兑现 features.txt 序位 62 节 (6)a 的跨序位待办)。
    // ⚠️ 推/拉方向的选取: 两边都是 `PlayerScript::OnPlayerLogin`, 谁先跑取决于
    //    `ScriptLoader.cpp` 的注册顺序 ⇒ 若改成"GvgSys 主动去 CharPvpTop 拉", 就会引入
    //    "必须让 CharPvpTop 先注册"的隐性顺序约束。这里改成**推**: CharPvpTop 查完直接塞进来,
    //    `OnLogin` 用 `try_emplace`(只在缺失时创建), 于是**任意注册顺序**结果都一致。
    void SetGuildTimes(ObjectGuid guid, uint32 joinTime, uint32 rewardTime);

    // ---- 世界 1s 心跳(旧 `World.cpp:2208`) ----
    void Update(uint32 diff);

    // ---- GameEvent 起 / 停(旧 `GameEventMgr.cpp:150/208`) ----
    void StartEvent(uint16 eventId);
    void StopEvent(uint16 eventId);

    // ---- 玩家 tick(旧 `Player.cpp:2400-2419`, 内含 `IsInDistGCNPC` / `IsInDistTELENPC`) ----
    void OnPlayerTick(Player* player);

    // ---- 区域切换(旧 `Player.cpp:8281-8308`) ----
    void OnPlayerAreaChange(Player* player, uint32 newArea, uint32 oldArea);

    // ---- 伤害累计(旧 `Unit.cpp:866-872`) ----
    void AddDamage(Unit* attacker, Unit* victim, uint32 damage);

    // ---- 接引 NPC(`gvg_npc` 的 CreatureScript; 旧 `GCnpcsay`) ----
    bool NpcGossipHello(Player* player, Creature* creature);
    bool NpcGossipSelect(Player* player, Creature* creature, uint32 sender, uint32 action);

    // 活动是否进行中(无锁读, 供 `AddDamage` 的快路径使用)。
    bool IsEventActive() const { return m_eventActive.load(std::memory_order_relaxed); }

private:
    GvgSys() = default;
    ~GvgSys() = default;
    GvgSys(GvgSys const&) = delete;
    GvgSys& operator=(GvgSys const&) = delete;

    // ---- 配置查找 ----
    // 配置行的唯一查找口(旧 `GvgSys.h:39-44 Findgvg`)。**要求调用方已持锁**。
    GvgConf const* FindLocked(uint32 id) const;

    // ---- 开关取值(把 `int32 -> uint32` 的转换收敛到一处; 旧核心在各调用点隐式转换) ----
    static uint32 Sv(SwithTypes type);

    // ---- 场内判定(旧 `IsInAreaGC` / `IsInDistGC`, 只差"是否要求存活"与矩形判定) ----
    // 该角色是否在战场**区域**(areaIds 集合)内 —— 旧 `Unit.cpp:866` 每次伤害都会问一次。
    bool IsInZoneArea(Player* player) const;
    // 该角色是否在战场**矩形**(id = 3 那行的 min/max 盒)内且存活; 顺带维护进出场提示。
    bool IsInZoneBox(Player* player);

    // ---- 旧 `Player::GCPlayerInTeam` + `Player::GetGcRaceOrRace` ----
    // action = true 进场(按公会换阵营外观 + 加光环), false 离场(还原 + 摘光环)。
    void ApplyTeamAppearance(Player* player, bool action);
    // 旧 `GetGcRaceOrRace`: 按公会决定"应该显示成哪个种族"。**有副作用**(见文件头)。
    uint8 ResolveRace(Player* player, bool action);

    // ---- 旧 `Player::IsInDistGCNPC` / `Player::IsInDistTELENPC` ----
    bool IsNearZoneNpc(Player* player) const;
    void TryTeleportFromNpc(Player* player);

    // ---- 旧 `GvgSys::SendGVGItem` ----
    void SendEventReward(Player* player);

    // ---- gossip 三个菜单(旧 `GCnpcsay::OnGossipHello` / `GCtijiao` / `GCsy`) ----
    void ShowSubmitMenu(Player* player, Creature* creature);
    void ShowDailyMenu(Player* player, Creature* creature);
    // 真动作: 申请攻打 / 直接占领(旧 `OnGossipSelect` 的 `action == 1000` 分支)。
    void ApplyForAttack(Player* player, Creature* creature);
    // 真动作: 领取每日收益(旧 `action == 1002` 分支)。
    void ClaimDailyReward(Player* player, Creature* creature);

    // ---- 角色状态容器 ----
    GvgPlayerState& StateLocked(ObjectGuid guid);          // 要求已持锁
    GvgPlayerState const* FindStateLocked(ObjectGuid guid) const;

    // ---- 全服广播(旧 `sWorld->SendServerMessage(SERVER_MSG_STRING, ...)`) ----
    static void Broadcast(std::string const& text);

    // ---- 持久化角色库 `GuildvsGuild` 的那唯一一行(旧 `CharacterDatabase.PExecute`) ----
    // `writeTime` 决定要不要一起写 `data`(占领时间)列 —— 只有"某公会**新取得**这座城"时才写:
    //   * 写: 攻城方经申请成为占领方 / 攻城方打满分数易主 / 收工时"攻方胜"分支;
    //   * 不写: 收工时"守方守住"分支 / 申请成为挑战者分支。
    // (`data` 的语义是"当前占领方取得该城的时间", 守方守住时并没有新的占领者 ⇒ 不写才是对的,
    //  见文件头"刻意不修"。)⚠️ 要求调用方已持 `m_mutex`。
    void PersistOccupierLocked(bool writeTime);

    mutable std::mutex m_mutex;   // 保护下面全部成员(见文件头"★ 线程安全")

    // 动作串行化锁(缺陷 [5]): `ApplyForAttack` 必须"检查挑战者位 → 扣申请物品 → 占位"三步
    // 整体不可穿插, 但扣物品**不能**放 `m_mutex` 里(那条锁在活动期间每次伤害事件都要取)。
    // ⇒ 用一个只服务 NPC 动作的锁把整个流程串起来, 内部状态仍由 `m_mutex` 保护。
    // ⚠️ 加锁顺序恒为 `m_applyMutex` -> `m_mutex`, 绝不反向(否则死锁)。
    std::mutex m_applyMutex;

    // 配置: **有序** map —— 旧核心是 `std::map`(`GvgSys.h:37-38`), 且装载用 `insert`
    // ("重复 id 先到先得"); 换 unordered_map 会让 urand 取到的传送点无法按 id 有序对照。
    std::map<uint32, GvgConf> m_configs;

    // 战场区域的 area 集合与矩形(id = 3 那一行的预解析结果; 没有 id = 3 时置为"不可用")。
    // ⚠️ 不做 mapid 判定 —— 旧核心也只看 `GetAreaId()`(area id 本身已隐含地图), 矩形只在
    //    area 命中之后才看(见 IsInZoneBox)。
    std::set<uint32> m_zoneAreas;
    bool   m_zoneValid = false;
    float  m_zoneMinX = 0.0f, m_zoneMaxX = 0.0f;
    float  m_zoneMinY = 0.0f, m_zoneMaxY = 0.0f;
    float  m_zoneMinZ = 0.0f, m_zoneMaxZ = 0.0f;

    // 公会战主体状态(旧 `GvgSys.h:34-56` 的几个成员)。
    uint32 m_occupierGuild  = 0;   // 旧 `m_guildId1`: 当前占领方(守城)
    uint32 m_challengerGuild = 0;  // 旧 `m_guildId2`: 已申请攻城的挑战者
    uint32 m_occupierSince  = 0;   // 旧 `m_gvgtime`: 占领方取得该城的时间戳
    uint32 m_score          = 0;   // 旧 `GCpoint`: 0..100
    uint32 m_roundSeconds   = 0;   // 旧 `GCtime`: 本轮剩余秒数
    std::atomic<bool> m_eventActive{false};   // 旧 `GCevent`(热路径无锁读, 见文件头)

    // 世界 1s 节拍累加器(旧 `World.cpp:2204` 的 `m_timers[WUPDATE_1_SECS]`)。
    uint32 m_updateAccumulator = 0;

    // 每角色状态(旧 `Player.h` 上那 6 个字段)。登出清理, 只存值不存裸指针。
    std::unordered_map<ObjectGuid, GvgPlayerState> m_players;
};

#define sGvgSys GvgSys::instance()

#endif // MODZH_PVP_GVGSYS_H__
