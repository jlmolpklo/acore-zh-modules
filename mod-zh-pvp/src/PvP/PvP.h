#ifndef MODZH_PVP_PVP_H__
#define MODZH_PVP_PVP_H__

#include <cstdint>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "Define.h"
#include "ObjectGuid.h"

class Group;
class Player;

// ==================================================================================================
// mod-zh-pvp / B7 · 序位 64 PvP(区域 PVP) —— 业务层
//
// 玩法一句话: 运营在**世界库** `_属性调整_区域` 里按"区域(zone)/地域(area)"配置若干条 PVP 规则
// (安全区 / 自由PVP / 自由PVP-禁止组队 / 自定义阵营 / 公会PVP)。玩家进入被配置的区域时:
//   * 发一条**进入提示**给玩家, 并把"决斗队伍号"(`PLAYER_DUEL_TEAM`)写成"门派号/公会号";
//   * 该区域被标记成 FFA(自由 PVP)时, 玩家之间可以互相攻击(由核心的 FFA 状态驱动);
//   * "禁止组队"区域: 进入时立刻退组, 且**别人邀请你**会被拦下;
//   * 可选的"生命值下限/上限": 在该区域里玩家的最大生命被夹到区间内;
//   * 可选的"进入自动满血": 每次区域刷新把玩家补满;
//   * "击杀/被杀奖励模板": 击杀时按 `_模板_奖励` 发奖(唯一触发方见下"跨序位")。
//
// --------------------------------------------------------------------------------------------------
// 本序位是**核心侵入型**: 旧核心在 7 处直接调用 `sPvP->*`(全部在核心文件里, 不是脚本里),
// 也是 B7 里"核心调用点最多"的一个序位。逐条对照(详见 PvPHooks.cpp 文件头):
// --------------------------------------------------------------------------------------------------
//   | 旧核心调用点                                    | 新核心落点                          | 级别 |
//   |-------------------------------------------------|-------------------------------------|------|
//   | `DataLoader.cpp:255 sPvP->Load()`                | WorldScript::OnLoadCustomDatabaseTable | (A) |
//   | `DataLoader.cpp:281/283 OnAfterConfigLoad`       | WorldScript::OnAfterConfigLoad(守卫)  | (A) |
//   | `MiscHandler.cpp:475`(自定义安全区的**即时登出**)| **无钩子 ⇒ 不可表达** [已知差异 2]   | (C) |
//   | `GroupHandler.cpp:149/155 EnableGroup`           | PlayerScript::OnPlayerCanGroupInvite  | (A) |
//   | `StatSystem.cpp:320-327`(minHp/maxHp 夹取)        | PlayerScript::OnPlayerAfterUpdateMaxHealth | (A) |
//   | `Player.cpp:8192 GetType`(在 `UpdateArea` 内)     | PlayerScript::OnPlayerUpdateArea(打脏标) | (B)②|
//   | `Player.cpp:8365 PvP::Update`(在 `UpdateZone` 内) | PlayerScript::OnPlayerUpdate(见下注) | (B)③|
//   | `killstreak.cpp:182 RewOnKill`                   | 本类的公开出口 `RewOnKill`(见"跨序位") | (A) |
//
//   (A) = 语义等价, 仅落点从"核心硬编码直调"改为"钩子"。
//   (B) = 落点位置/时序与旧核心不同, 需要补偿(本序位有 3 处, 是本域最集中的一处)。
//   (C) = 不可表达(钩子缺失), 登记为已知差异。
//
// --------------------------------------------------------------------------------------------------
// ★ 注 ① 本序位的三处 (B) 落点差(为什么不能"照抄旧核心的两句")
// --------------------------------------------------------------------------------------------------
//   旧核心把 序位 64 的逻辑**劈成两半**, 分别塞进 `Player::UpdateZone` 与 `Player::UpdateArea`:
//
//     旧 `Player::UpdateZone(newZone, newArea)`:                       ← 半 1
//         if (m_areaUpdateId != newArea) sPvP->Update(this, GetZoneId(), newArea);
//         m_zoneUpdateId = newZone;
//         UpdateArea(newArea);
//     旧 `Player::UpdateArea(newArea)`:                                ← 半 2
//         PvPTypes pvpType = sPvP->GetType(GetZoneId(), newArea);
//         ... sScriptMgr->OnPlayerUpdateArea(this, m_areaUpdateId, newArea); m_areaUpdateId = newArea;
//         pvpInfo.IsInFFAPvPArea = area && (area->flags & AREA_FLAG_ARENA)
//                                  || (pvpType == FFA || NO_GROUP_FFA || CUSTOM_FACTION);
//         UpdatePvPState(true);                     ← `true` = **只更新 FFA 段**(旧签名 `bool onlyFFA`)
//         if (area->IsSanctuary() || pvpType == PVP_TYPE_SANCTUARY) { 圣域字节 + IsInNoPvPArea + CombatStopWithPets }
//
//   新核心的同一段代码**不认识**自定义 `pvpType`, 而且钩子 `OnPlayerUpdateArea` 被调在
//   `UpdateArea` 的**最开头**(`PlayerUpdates.cpp:1221`), 之后核心还会无条件覆盖
//   `pvpInfo.IsInFFAPvPArea`(`:1228`)与圣域字节(`:1234-1242`)⇒ **在 `OnPlayerUpdateArea`
//   里写自定义状态会被紧接着覆盖掉**, 等于没写。这是本序位最主要的适配难点。三处落点差:
//
//   ① **[半 2 的时序]** 自定义 FFA/圣域状态不能在 `OnPlayerUpdateArea` 里写(会被覆盖)。
//      ⇒ 本实现把 `OnPlayerUpdateArea` 降级为**打脏标**(`m_players[*].areaDirty = true`),
//        真正的重断言放在**紧随其后**的 `OnPlayerUpdate`(`PlayerUpdates.cpp:309`, 与
//        `UpdateArea` 同一帧、同一线程)里做。绝大多数路径(地图线程的定时区域更新:
//        `PlayerUpdates.cpp:294-302`, `UpdateZone` 与"仅换 area"两条)都在**同一帧**完成;
//        只有"世界会话线程驱动的传送"(`MovementHandler` → `UpdateZone`)会晚 ≤1 个地图 tick。
//        ⇒ 登记为 [已知差异 4](时序差, 终态一致)。
//
//   ② **[半 2 的调用面]** `Player::UpdateArea` 有 **3 个**调用点(`PlayerUpdates.cpp:301`
//      "同 zone 换 area"、`:1286`(在 `UpdateZone` 内)、`Player.cpp:2298`(在 `SetGameMaster`
//      里, 参数是**当前** area ⇒ 冗余调用))。旧核心的自定义状态在**每次** `UpdateArea` 里重算
//      (包括冗余那次, 会再跑一遍 `CombatStopWithPets()`)。本实现的脏标由 `OnPlayerUpdateArea`
//      设置、每次 `UpdateArea` 都设 ⇒ 三次调用点全部覆盖, 冗余那次也照旧重跑 ✔。
//
//   ③ **[半 1 的 zone 实参]** 旧核心 `sPvP->Update(this, GetZoneId(), newArea)` 里
//      `GetZoneId()` 读的是 `m_zoneUpdateId`, 而 `m_zoneUpdateId = newZone` 那行**在它之后**
//      ⇒ **旧核心传进去的是"上一个 zone"**, 不是当前 zone。这是旧核心的一处真 bug(作者本意
//      显然是当前 zone), 但它是**可观测的**: 若旧 zone 配的是**整区生效行**(`区域ID=旧zone,
//      地域ID=0`), 那么"从旧 zone 踏入新 zone"这一拍会用**旧 zone 的规则**——多发一次旧的
//      进入提示、并按旧 zone 的"进入自动满血"补一次满血。本实现**逐位保留**这一行为
//      (见 `m_players[*].lastZone`), 理由见"★ 刻意不修的旧行为"。
//
// --------------------------------------------------------------------------------------------------
// ★ 本序位的"提升可读性 / 可维护性"落点
// --------------------------------------------------------------------------------------------------
// (1) 旧核心有 **7 份逐字相同的匹配循环**(`GetType` / `GetMinHp` / `GetMaxHp` / `AutoMaxHP` /
//     `EnableGroup` / `RewOnKill` / `Update` 各一份, 每份 4~6 行, 判据都是同一串
//     `zone == zone && area == 0 || zone == zone && area == area`)⇒ 收敛为**一个**
//     `FindConfLocked()`。"先到先得"(结果集顺序里第一条命中行胜出)这一关键语义只在一处实现。
// (2) 旧核心那串判据**没有括号**, 靠 `&&` 优先于 `||` 才成立; 本实现补上括号并加注 ——
//     读错一次就会变成"任意 zone 只要 area 命中就生效"。
// (3) 旧核心 7 个调用点里 5 个是"取一个字段"(`Get*`), 只有 2 个是"取整行"
//     (`Update` / `RewOnKill`)⇒ 拆成两个出口: 热路径 `FindHpClamp()` 只拷 2 个标量,
//     冷路径 `FindAreaRule()` 拷整行(含字符串/事件组)。热路径每次属性重算都会跑。
// (4) 旧 `PvP::Update` 把"补满血 / 改 `PLAYER_DUEL_TEAM` / 发提示 / 退组"四件事压在一个
//     40 行函数里, 并且用 `exsit` 标志在函数尾部收口 ⇒ 拆成 `ApplyAreaEnterBusiness()` 里
//     顺序清晰的三段(补血 → 发提示 → 队伍号/退组)。
// (5) 配置行整表装载时**不建索引**(保留 `std::vector` 的**结果集顺序**): 旧核心的"先到先得"
//     完全由装载顺序决定, 换成 `map`/`unordered_map` 会静默改变"重复 (zone,area) 时谁生效"。
//
// --------------------------------------------------------------------------------------------------
// ★ 已修复的旧核心缺陷(逐条留痕三段式见 `features.txt` 序位 64 节)
// --------------------------------------------------------------------------------------------------
// [1] **英文分支越界读(UB)**: 旧 `PvP::Load()` 的三元表达式两条 SQL 列数不同 ——
//     中文分支 11 列、英文分支 10 列(`_pvp` 没有 `进入自动满血`), 但循环体无条件读
//     `fields[10].GetBool()` ⇒ 走英文分支时是**越界读**(Field* 只有 10 个元素)。
//     本实现只保留中文分支(线上 `CONFIG_ZHCN_DB = true`, 英文表属未使用分支, 与
//     序位 37/60/61 的判据一致)⇒ 该 UB 的触发路径整体消失。
// [2] **"禁止组队"区域的邀请拦截只做了一半**: 旧核心只在**邀请方**那侧判(两人各判一次),
//     玩家**自己主动**去接受一个已经躺在收件箱里的邀请时不再判 —— 但因为旧核心在
//     "进入区域"时已经 `UninviteFromGroup()` + `RemoveFromGroup()`, 实际观感一致。
//     本实现保持旧语义(**不**补 `OnPlayerCanGroupAccept`), 见"★ 刻意不修的旧行为"。
// [3] **`EnableGroup` 的分支冗余**: 旧核心 5 个 `Get*` 口都是"命中即返回该字段", 而
//     `EnableGroup` 是"命中即判类型", 且**只**在命中行是 `NO_GROUP_FFA` 时返回 false ——
//     同一 `(zone,area)` 若配了两行(先 安全区 后 禁止组队), 旧核心取**第一行**⇒ 取到安全区
//     ⇒ 允许组队。本实现用同一个 `FindConfLocked()` ⇒ 语义逐位一致(这条不是 bug, 是"容易被
//     误读成 bug"的点, 故在此显式写明)。
//
// --------------------------------------------------------------------------------------------------
// ★ 刻意**不**修的旧行为(避免"顺手改掉"没人知道它是有意的)
// --------------------------------------------------------------------------------------------------
//   * **`Update` 用的是"上一个 zone"**(上面注 ①-③)。看着像 bug, 改掉却会**改变线上观感**
//     (少一次进入提示 / 少一次满血 / 队伍号不再"残留一拍")。本实现用 `lastZone` 影子字段
//     逐位复刻 ⇒ 与旧核心不可区分。若要"修正", 需先与运营确认"整区生效行"是否真的存在。
//   * **不补 `OnPlayerCanGroupAccept`**: 旧核心没有这个判据(见缺陷 [2]), 补上会变成"新行为"。
//   * **`区域属性` 文本比较大小写/空格敏感**: 旧核心是 `strcmp` 精确比较(`安全区` / `自由PVP` /
//     `自由PVP - 禁止组队` / `自定义阵营` / `公会PVP`), 多一个空格、用半角括号都会静默降级成
//     `PVP_AREA_NONE`(= 保持原状)。本实现保持精确比较, 并在装载期对"非空但无法识别"的行
//     打 `LOG_WARN`(旧核心是静默的) —— 只加日志, 不改行为。
//
// --------------------------------------------------------------------------------------------------
// ★ 已知差异(全部登记不修; 逐条论证见 `features.txt` 序位 64 节 (4))
// --------------------------------------------------------------------------------------------------
//   [1] **"进入获得名字前缀"不显示**(不可表达): 旧 `Update` 用
//       `sWorld->UpdateNamePrefixSuffix(player, prefix + player->namePrefix, player->nameSuffix)`
//       给进入该区域的玩家挂名字前缀。新核心**整体没有** `UpdateNamePrefixSuffix` /
//       `Player::namePrefix` / `Player::nameSuffix` 这套东西(与序位 63 [已知差异 2] 同源)
//       ⇒ 该列**照读但不生效**(列位保留, 不改名、不删列)。
//       ✅ 2026-09-21 收口: 该机制的持有者 B8 序位 73 `CharNameMod` 已**定案不迁移** ⇒
//          本差异**终结**, 不会再有后续序位来接这条接缝。
//   [2] **自定义"安全区"不再提供即时登出**(不可表达): 旧 `MiscHandler.cpp:475` 的
//       `instantLogout` 判据里有一条 `sPvP->GetType(...) == PVP_TYPE_SANCTUARY`。
//       新核心的 `HandleLogoutRequestOpcode`(`MiscHandler.cpp:423`)没有对应钩子;
//       唯一可用的杠杆是 `PLAYER_FLAGS_RESTING`, 但它同时是"战斗中允许登出"的判据、且由
//       核心的 `SetRestFlag/RemoveRestFlag`(`Player.cpp:1142/1149`)统一维护 ⇒ 手工置位会
//       连带改动"休息图标"与"战斗中可登出"两处语义 ⇒ **不采用**(不发明机制)。
//   [3] **自定义阵营 / 公会PVP 的实际效果不生效**(部分不可表达): 旧核心把门派号/公会号写进
//       `PLAYER_DUEL_TEAM`(`FACTION_DUEL + faction` / `GUILD_DUEL + guildId`), 其**唯一消费方**
//       是 `Object.cpp:1603-1645`(`CanSeeOrDetect` 里的"非同队互相隐身"盲打对阵)。
//       新核心**没有**可见性钩子(与序位 63 [已知差异 1] 同源)⇒ 本实现**照旧写入**该字段
//       (字段本身存在, 且 PUBLIC 可见), 但**无人读取** ⇒ "不同门派/不同公会的玩家互相隐身"
//       这一效果在新核心不可表达。两处同源, 处置一致(不发明机制、不用相位/隐身光环顶替)。
//   [4] **自定义 FFA/安全区状态的重断言晚 ≤1 个地图 tick**(时序差, 终态一致): 见注 ①-①。
//   [5] **HP 夹取与 `p_hpLimit` 的先后顺序不可控**(不可表达): 旧 `UpdateMaxHealth` 的顺序是
//       `sPvP` 夹取 → `p_hpLimit` 夹取(已迁到 mod-zh-combat CharMod 的
//       `OnPlayerAfterUpdateMaxHealth`)→ 通知钩子。新核心两段夹取都在**同一个**钩子里,
//       执行顺序 = **模块注册顺序**(不可控)。差异仅在 `0 < p_hpLimit < minHp` 且 value < minHp
//       时可观测(p_hpLimit 本应胜出, 若本模块后跑则变成 minHp 胜出)。
//   [6] (边界)**`newZone == 0`**: 新核心 `UpdateZone` 首行 `if (!newZone) return;`(旧核心无此守卫)
//       ⇒ 该拍不跑 `UpdateArea`/自定义状态。因配置行不可能以 `区域ID = 0` 命中
//       (判据要求 `zone == 配置行.zone`)⇒ **无观测差异**, 仅登记备查。
//
// --------------------------------------------------------------------------------------------------
// ★ 跨序位(本序位**兑现**一处、**留下一处**)
// --------------------------------------------------------------------------------------------------
//   [兑现] 序位 61 Faction 留下的"跨批次待办": 旧 `PvP.cpp:185` 的
//          `PLAYER_DUEL_TEAM = FACTION_DUEL + player->faction` 读的是**核心字段** `Player::faction`
//          (序位 61 已把它搬进模块自管容器)。本实现改读**序位 61 的出口**
//          `sReq->GetFaction(player)`(`Req::GetFaction`, framework 层注册的读取器)——
//          不直接 include `Faction.h`, 因此**不新增领域模块间依赖**, 且未注册时返回 0
//          (= 未加入任何门派 ⇒ 队伍号 `FACTION_DUEL + 0`, 与"faction 字段恒 0"的新装等价)。
//   [留下] 旧 `Other/killstreak.cpp:182` 的 `sPvP->RewOnKill(pKiller, pVictim)` —— killstreak
//          属 **B8 mod-zh-misc**(`Custom/Other/`), 尚未迁移 ⇒ 本序位把 `RewOnKill` 做成
//          本类的**公开出口**, B8 落地时直接 `sPvP->RewOnKill(...)` 即可(同序位 62 的
//          `sGvgSys->SetGuildTimes` 是同类接缝)。本文件不注册任何注册表键。
//
// --------------------------------------------------------------------------------------------------
// ★ 线程安全
// --------------------------------------------------------------------------------------------------
//   `Load()` 跑在**世界线程**(启动/`.reload config`); `OnLogin` / `OnLogout` /
//   `CanGroupInvite` 跑在**世界会话线程**; `OnPlayerTick` / `OnAreaUpdate` /
//   `ClampMaxHealth` / `RewOnKill` 跑在**地图更新线程**(MapUpdater 并行)⇒ 全部可变状态
//   由 `m_mutex` 保护, 对外入口一律"取锁 → 取值 → 放锁", 临界区内**不做** DB、发包、发奖、
//   回调核心(见 §`FindConfLocked` 的注释: 返回值一律**拷出**锁外消费, 绝不把裸指针/引用
//   带出锁 —— `.reload config` 会整体重建配置表)。
//   约定: `XxxLocked()` 后缀 = **要求调用方已持锁**的内部版本(不加锁, 避免自死锁)。
// ==================================================================================================

// --------------------------------------------------------------------------------------------------
// 区域规则的类型(旧 `PvP.h:4-13 enum PvPTypes`; 数值只在本类内部流转, 不落库, 故重新命名)
// --------------------------------------------------------------------------------------------------
enum PvPAreaType : uint32
{
    PVP_AREA_NONE           = 0,   // 保持原状(= 核心自身行为; 表里无法识别的文本也落这里)
    PVP_AREA_SANCTUARY      = 1,   // 安全区            (核心: 圣域字节 + IsInNoPvPArea + 停战)
    PVP_AREA_FFA            = 2,   // 自由PVP           (核心: FFA 区域 + FFA 标志)
    PVP_AREA_NO_GROUP_FFA   = 3,   // 自由PVP - 禁止组队 (FFA + 进入即退组 + 拦邀请)
    PVP_AREA_CUSTOM_FACTION = 4,   // 自定义阵营         (FFA + 队伍号 = 门派号)
    PVP_AREA_GUILD          = 5    // 公会PVP           (队伍号 = 公会号; **不是** FFA)
};

// 配置文本 ⇄ 类型的唯一对照(旧 `PvP::Load` 里的 5 段 `strcmp` 链; 精确匹配、区分大小写与空格)。
// 表里配了别的文本 ⇒ `PVP_AREA_NONE`(= 该行形同不存在, 与旧核心一致)。
constexpr char const* PVP_AREA_TEXT_SANCTUARY      = "安全区";
constexpr char const* PVP_AREA_TEXT_FFA            = "自由PVP";
constexpr char const* PVP_AREA_TEXT_NO_GROUP_FFA   = "自由PVP - 禁止组队";
constexpr char const* PVP_AREA_TEXT_CUSTOM_FACTION = "自定义阵营";
constexpr char const* PVP_AREA_TEXT_GUILD          = "公会PVP";

// --------------------------------------------------------------------------------------------------
// 常量(旧 `PvP.h:1-2` 的两个 `#define`; 只在本序位内使用, 全仓无其它引用)
// --------------------------------------------------------------------------------------------------
//   `PLAYER_DUEL_TEAM` 是"决斗队伍号"。核心自己只用 1/2(决斗双方), 本序位复用同一字段存
//   "门派号 / 公会号", 用**基址错开**避免与核心的 1/2 撞车:
//     自定义阵营: 10000 + 门派ID     公会PVP: 20000 + 公会ID
//   ⚠️ 该值的**唯一消费方**在新核心不可达 ⇒ 见文件头 [已知差异 3]。
constexpr uint32 PVP_DUEL_TEAM_BASE_FACTION = 10000;
constexpr uint32 PVP_DUEL_TEAM_BASE_GUILD   = 20000;

// 拦邀的两条提示(旧 `GroupHandler.cpp:151/157` 的原文, 一字未改)。
constexpr char const* PVP_MSG_TARGET_BLOCKED = "对方处在特殊区域中，无法被邀请！";
constexpr char const* PVP_MSG_SELF_BLOCKED   = "你处在特殊区域中，无法邀请玩家！";

// --------------------------------------------------------------------------------------------------
// 一行配置(旧 `PvP.h:15-28 struct PvPTemplate`, 字段一一对应)
// --------------------------------------------------------------------------------------------------
struct PvPAreaConf
{
    uint32              zone;         // 旧 `区域ID`   —— 列 5(⚠️ 不是列 0, 见 PvP.cpp 装载注释)
    uint32              area;         // 旧 `地域ID`   —— 列 0(⚠️ 二者在表里**名/序是反的**)
    PvPAreaType         type;         // 旧 `区域属性` —— 列 1(中文文本 → 枚举)
    std::string         notice;       // 旧 `进入提示文本`       —— 列 2(回显给进入的玩家)
    std::string         prefix;       // 旧 `进入获得名字前缀`   —— 列 3(⚠️ 新核心不可用, 见已知差异 1)
    uint32              minHp;        // 旧 `生命值下限`         —— 列 4(最大生命下限, 0 = 不限)
    uint32              maxHp;        // 旧 `生命值上限`         —— 列 6(最大生命上限, 0 = 不限)
    uint32              killRewId;    // 旧 `击杀奖励模板ID`     —— 列 7(`_模板_奖励` ID, 0 = 不发)
    uint32              killedRewId;  // 旧 `被杀奖励模板ID`     —— 列 8(同上)
    std::vector<uint32> eventData;    // 旧 `获得奖励时满足的事件组` —— 列 9(空格分隔; 空 = 无条件)
    bool                autoMaxHp;    // 旧 `进入自动满血`       —— 列 10(非 0 = 每次区域刷新补满)
};

// 从配置表里**拷出**的一份规则(锁外消费; 见文件头"线程安全")。
// 热路径不用它(避免每次属性重算都拷字符串/事件组), 见 `FindHpClamp`。
struct PvPAreaRule
{
    PvPAreaType         type = PVP_AREA_NONE;
    std::string         notice;
    std::string         prefix;       // 照拷: 数据保留(序位 73 CharNameMod 已定案不可表达, 永不显示)
    bool                autoMaxHp = false;
    uint32              minHp = 0;
    uint32              maxHp = 0;
    std::vector<uint32> eventData;
    uint32              killRewId = 0;
    uint32              killedRewId = 0;
};

// --------------------------------------------------------------------------------------------------
// 按玩家的模块自管状态(替代旧核心加在 `Player` 上的 0 个字段 + 2 个"影子"游标)
// --------------------------------------------------------------------------------------------------
//   ⚠️ 旧核心**没有**给 `Player` 加字段 —— 本序位的两个游标是为了复刻"核心成员变量的取值时机"
//      而引入的影子(见注 ①-③), 它们的初值必须与核心的成员初值一致:
//        `m_zoneUpdateId` / `m_areaUpdateId` 在 `Player::Player()` 里都被置为 `uint32(-1)`
//        (`Player.cpp:191` / `:192`, 新旧核心一致)⇒ 影子初值同为 `uint32(-1)`,
//        于是"登录后第一次区域更新"落到的**上值**也是 `0xFFFFFFFF`(命中不了任何配置行),
//        与旧核心逐位一致。
struct PvPPlayerState
{
    uint32 lastZone = uint32(-1);     // 影子: 上值 = 核心 `m_zoneUpdateId`(`Player.cpp:1283` 赋值前)
    uint32 lastArea = uint32(-1);     // 影子: 上值 = 核心 `m_areaUpdateId`(`PlayerUpdates.cpp:1225` 赋值前)
    bool   areaDirty = false;         // `OnPlayerUpdateArea` 打的脏标(跨线程: 会话线程置、地图线程清)
};

class PvP
{
public:
    static PvP* instance()
    {
        static PvP instance;
        return &instance;
    }

    // ---- 装载(世界库 `_属性调整_区域`) ----
    void Load();

    // ---- 玩家生命周期(由 PvPHooks.cpp 的 PlayerScript 调用) ----
    void OnLogin(Player* player);
    void OnLogout(Player* player);

    // ---- 每帧(地图线程) ----
    // 旧 `Player.cpp:8365 sPvP->Update(this, GetZoneId(), newArea)`(**半 1**, 带旧 zone 语义)
    // + 旧 `Player.cpp:8192` 的自定义 FFA/圣域段(**半 2**, 见文件头注 ①)。
    void OnPlayerTick(Player* player, uint32 diff);

    // 旧 `Player.cpp:8192` 所在函数(`Player::UpdateArea`)被调用的信号 —— 只打脏标, 不写状态
    // (写了也会被核心紧接着覆盖, 见文件头注 ①-①)。`newArea`/`oldArea` 仅用于日志与可读性。
    void OnAreaUpdate(Player* player, uint32 newArea, uint32 oldArea);

    // ---- 最大生命夹取(旧 `StatSystem.cpp:320-327`) ----
    // 由 PlayerScript::OnPlayerAfterUpdateMaxHealth 调用; `value` 是"算完但尚未 SetMaxHealth"的值。
    void ClampMaxHealth(Player* player, float& value);

    // ---- 拦组队邀请(旧 `GroupHandler.cpp:148-158`) ----
    // 返回 false = 拦下本次邀请(钩子层会让核心直接 return)。`memberName` 是被邀请者的角色名。
    bool CanGroupInvite(Player* inviter, std::string& memberName) const;

    // ---- 击杀奖励(旧 `killstreak.cpp:182`; 见文件头"跨序位 [留下]") ----
    void RewOnKill(Player* killer, Player* victim) const;

    // ---- 该区域是否允许组队(旧 `PvP::EnableGroup`; 只有 `禁止组队` 行返回 false) ----
    bool EnableGroup(uint32 zone, uint32 area) const;

private:
    PvP() = default;
    ~PvP() = default;
    PvP(PvP const&) = delete;
    PvP& operator=(PvP const&) = delete;

    // ------------------------------------------------------------------------------------------
    // 匹配的**唯一**入口(旧核心 7 份重复循环的收敛点); 要求调用方已持 `m_mutex`。
    //
    // ⚠️ 判据(旧核心原文, 本实现补上括号并加注):
    //       (row.zone == zone && row.area == 0)      // 整区生效行
    //    || (row.zone == zone && row.area == area)    // 该地域行
    //    即: **zone 必须相等**; area 要么配 0(整区), 要么精确相等。
    //    旧核心靠 `&&` 优先于 `||` 才成立, 没有括号 —— 读错一次就会变成"任意 zone 都能命中"。
    // ⚠️ "先到先得": 多个行同时命中时, **结果集顺序里最靠前的那条**胜出(旧核心是线性扫描
    //    命中即 return)。因此本类用 `std::vector` 保存配置、**保持装载顺序**, 且**不建索引**。
    // ⚠️ 返回值**不**是裸指针: 调用方取完自己需要的东西后立刻放锁(`.reload config` 会重建整表)。
    // ------------------------------------------------------------------------------------------
    PvPAreaConf const* FindConfLocked(uint32 zone, uint32 area) const;

    // 热路径出口: 只要两个夹取值(每次属性重算都会跑, 不拷字符串/事件组)。
    // 返回 false = 该 (zone,area) 没有自定义规则(或规则的两个夹取值都是 0)。
    bool FindHpClamp(uint32 zone, uint32 area, uint32& minHp, uint32& maxHp) const;

    // 冷路径出口: 拷整行(区域进入 / 击杀奖励用)。
    bool FindAreaRule(uint32 zone, uint32 area, PvPAreaRule& out) const;

    // ------------------------------------------------------------------------------------------
    // 半 1: 旧的 `PvP::Update(player, zone, area)`(**含旧 zone 语义**, 见注 ①-③)
    //   补满血 → 发进入提示 → 队伍号(门派/公会) / "禁止组队"退组
    //   ⚠️ `zone` 是"上一个 zone", 不是当前 zone(旧核心如此, 刻意保留)。
    // ------------------------------------------------------------------------------------------
    void ApplyAreaEnterBusiness(Player* player, uint32 zone, uint32 area);

    // ------------------------------------------------------------------------------------------
    // 半 2: 旧 `UpdateArea` 里的自定义 FFA/圣域段(每次 `UpdateArea` 都重算)
    //   ① 自定义 FFA ⇒ `pvpInfo.IsInFFAPvPArea = true` + `UpdateFFAPvPState()`
    //      (旧核心调的是 `UpdatePvPState(true)`, 旧签名 `bool onlyFFA` ⇒ 等价于只更新 FFA 段)
    //   ② 自定义安全区 ⇒ 圣域字节 + `IsInNoPvPArea` + `CombatStopWithPets()`
    // ------------------------------------------------------------------------------------------
    void ReassertAreaPvPState(Player* player);

    // 配置文本 → 类型(唯一对照点, 见文件头常量段)。
    static PvPAreaType TypeFromText(std::string const& text);

    // 取(必要时建)该玩家的模块状态; 要求调用方已持 `m_mutex`。
    PvPPlayerState& StateLocked(ObjectGuid guid);

    mutable std::mutex m_mutex;   // 保护下面两个容器

    // 区域规则表: **有序** vector —— 顺序 = 结果集顺序, "先到先得"依赖它(见 `FindConfLocked`)。
    std::vector<PvPAreaConf> m_confs;

    // 玩家 -> 影子游标 + 脏标。只存值, **不存裸 Player***; 登出 erase。
    std::unordered_map<ObjectGuid, PvPPlayerState> m_players;
};

#define sPvP PvP::instance()

#endif // MODZH_PVP_PVP_H__
