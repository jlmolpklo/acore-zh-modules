#include "ZhPvpScriptLoader.h"

#include "ScriptMgr.h"

// 各功能注册函数(在各自 .cpp 内实现, 与 mod-zh-base / mod-zh-framework / mod-zh-items /
// mod-zh-combat / mod-zh-chars / mod-zh-instance / mod-zh-economy 的惯例一致)
//
// 红线: 此处只允许调用 features.txt 中状态为 active 的注册函数。
//       未落地的功能必须保持注释, 否则会产生未定义符号导致链接失败。
//
// 另注(易踩的坑): 脚本类若 override 了钩子, 又**显式列出**了 enabledHooks 集合, 就必须把
// 用到的钩子枚举列全 —— 显式列了却漏掉某个 = 那个钩子静默失效(无编译期报错, 运行时行为全无)。
// 详见 MIGRATION_PROGRESS.md §5.1.1 与 apps/verify_module.py 第 [4] 项。
void AddSC_zh_pvp_playerloot(); // PlayerLoot/PlayerLoot.cpp + PlayerLootHooks.cpp (序位 60)
void AddSC_zh_pvp_faction();    // Faction/Faction.cpp + FactionHooks.cpp (序位 61)
void AddSC_zh_pvp_gvgsys();     // GvgSys/GvgSys.cpp + GvgSysHooks.cpp (序位 62)
void AddSC_zh_pvp_charpvptop(); // CharPvpTop/CharPvpTop.cpp + CharPvpTopHooks.cpp (序位 63)
void AddSC_zh_pvp_pvp();        // PvP/PvP.cpp + PvPHooks.cpp (序位 64)
void AddSC_zh_pvp_arena1v1();   // Arena1v1/Arena1v1.cpp + Arena1v1Hooks.cpp (序位 65)
void AddSC_zh_pvp_arenatopteams(); // ArenaTopTeams/ArenaTopTeams.cpp + ArenaTopTeamsHooks.cpp (序位 66)
void AddSC_zh_pvp_worldrank();  // WorldRank/WorldRank.cpp (序位 66)

// ⚠️ 注册表键分配(改本函数顺序前先读 features.txt 的"B7 总纲"):
//   序位 60 PlayerLoot **不注册** MainFunc / GCAddon / codeSender / Req / Rew 的任何键 ——
//   旧核心 `Custom/PlayerLoot/` 的侵入面只有"装载 + OnPVPKill + 掉落注入"三处, 见
//   PlayerLootHooks.cpp 文件头的逐条对照。
//   序位 61 Faction **占用** MainFunc 的两个键(MF_FACTION 功能处理器 + SENDER_FACTION 发送器)
//   与 Requirement 的一组读写器(sReq->RegisterFactionReader)——
//   ⚠️ 这三个键的"唯一使用者"约定见 Faction.cpp 的 RegisterToMainFunc / RegisterToRequirement
//      内注: 后注册覆盖先注册, 重复注册会**静默**顶掉前一家的处理器。
//   其余钩子均为事件型, 与 B7 后续序位(64+)之间暂无顺序依赖。
//   序位 63 CharPvpTop **不注册**任何注册表键 —— 侵入面是"装载 + 1s 心跳 + GameEvent 起停 +
//   登录读 `_xlchar` + 区域切换 + 决斗开始/结束 + 接引 NPC(`npc_top`)"共 8 处事件型钩子,
//   见 CharPvpTopHooks.cpp。
//   ⚠️ 序位 63 是角色库 `_xlchar` 的**唯一读写方** ⇒ 它**占用该表的全部 5 个列**
//      (top / toptitle / lasttop / inguildtime / lqguildtime)。序位 62 所需的后两列已改为
//      由它**推送**(`sGvgSys->SetGuildTimes`)—— 后落地的序位若还要这两列, 请走 GvgSys 读,
//      **不要**再去查一次 `_xlchar`(会重新在登录路径上把这张表查两遍)。
//   ⚠️ 序位 62 的 UnitScript::OnDamage 是**全服每一次伤害都跑**的热路径 ⇒ 它用
//      `std::atomic<bool>` 做"活动未开启即零加锁返回"的快路径(GvgSys.h "★ 线程安全")。
//   ⚠️ 序位 63 的 `OnPlayerDuelEnd` 落点在核心 `DuelComplete` **中段**(Player.cpp:6619)
//      ⇒ 业务层绝不能碰 `duel`(其后核心还在解引用), 见 CharPvpTopHooks.cpp 文件头注 ④。
//   序位 64 PvP **同样不注册**任何注册表键 —— 侵入面是"装载 + 每帧收敛 + 区域切换脏标 +
//   HP 夹取 + 拦组队邀请"共 5 处事件型钩子(其中"拦邀请"是新核心**新增**的布尔钩子
//   `PLAYERHOOK_CAN_GROUP_INVITE`), 见 PvPHooks.cpp 文件头的对照表。
//   ⚠️ 序位 64 的两处**跨序位接缝**(都不占键、不改对方代码):
//      a) [兑现] 序位 61 的出口: 旧 `PvP.cpp:185` 读核心字段 `Player::faction`,
//         本序位改读 `sReq->GetFaction(player)`(framework 层注册的读取器)——
//         即序位 61 features.txt "跨批次待办"里点名的那处, 已随本序位落地;
//      b) [留下] 旧 `Other/killstreak.cpp:182` 的 `sPvP->RewOnKill(...)` 属 **B8 mod-zh-misc**
//         ⇒ 本序位把它做成 `PvP::RewOnKill` 公开出口, B8 落地时直接调即可。
//   ⚠️ 序位 64 的 `OnPlayerAfterUpdateMaxHealth` 与 **mod-zh-combat CharMod** 的
//      `p_hpLimit` 夹取**共用同一个钩子** ⇒ 两段夹取的先后 = 模块注册顺序(不可控)。
//      差异窗口极窄(`0 < p_hpLimit < minHp` 且 value < minHp), 已登记为
//      PvP.h [已知差异 5] —— 后续序位若也要往这个钩子里塞逻辑, 请一并读该条。
//   ⚠️ 序位 65 1v1arena 是 B7 到目前为止**唯一必须动"核心类型系统"**的序位 —— 但它没有改核心源码:
//      它在 `WorldScript::OnAfterConfigLoad` 里给三张**公有静态表**补行(`ArenaTeam::ArenaSlotByType` /
//      `ArenaReqPlayersForType` / `BattlegroundMgr::queueToBg`), 并用 `ArenaTeamScript` 的三个钩子
//      接上队列映射与点数结算, 见 Arena1v1.h 的"侵入面 vs 落点"对照表。
//      ⇒ 因此本函数是它在内的**注册顺序敏感点**: `RegisterArenaTypesOnce()` 必须早于任何玩家交互。
//      ⇒ 另注: 它**占用队列号 11**(`MAX_BATTLEGROUND_QUEUE_TYPES = 20`, 官方只用到 10)。
//         后续任何要自建队列类型的序位, 请从 12 起编, 不要撞车。
//   ⚠️ 序位 66 `Other(拆分)` —— 旧核心 `Custom/Other/` 目录按领域**拆分**, 只有前三个文件归本模块:
//      `JJC.cpp` → `ArenaTopTeams/`(竞技场天梯榜, gossip NPC `arena_top_teams`)、
//      `WorldRank.cpp` → `WorldRank/`(脚本名 `WorldRank_NPC`; ⚠️ **空实现**, 见该文件头)、
//      `CFBG.cpp/.h` → **不迁移**(跨阵营战场整条链路在新核心无钩子, 与 B5 序位 47b-1
//      `[已知差异 1]` 同一结论; 逐条理由见 features.txt 序位 66 节)。
//      其余 10 个文件(`AutoJoinGuild` / `CampAttack` / `FactionBossBattle` / `Fountain` /
//      `OnLogin` / `Test` / `TimeReward` / `TrainerNPC` / `World_chat` / `killstreak`)
//      归 **B8 `mod-zh-misc`**, **不要**往本模块搬。
//      ⇒ 这两项同样**不占任何注册表键**(纯 NPC 脚本路径 / 纯 AI), 与 60 / 63 / 64 同类。
//      ⚠️ 两个脚本名(`arena_top_teams` / `WorldRank_NPC`)必须与旧核心**逐字一致**(含大小写):
//         新核心按 `creature_template.ScriptName` 做**二分精确匹配**解析脚本 id, 差一个字符
//         就是"脚本静默不生效"(无报错、日志干净)。
void Addmod_zh_pvpScripts()
{
    AddSC_zh_pvp_playerloot();
    AddSC_zh_pvp_faction();
    AddSC_zh_pvp_gvgsys();
    AddSC_zh_pvp_charpvptop();
    AddSC_zh_pvp_pvp();
    AddSC_zh_pvp_arena1v1();
    AddSC_zh_pvp_arenatopteams();
    AddSC_zh_pvp_worldrank();
}
