#include "ZhMiscScriptLoader.h"

#include "ScriptMgr.h"

// 各功能注册函数(在各自 .cpp 内实现, 与 mod-zh-base / mod-zh-framework / mod-zh-items /
// mod-zh-combat / mod-zh-chars / mod-zh-instance / mod-zh-economy / mod-zh-pvp 的惯例一致)
//
// 红线: 此处只允许调用 features.txt 中状态为 active 的注册函数。
//       未落地的功能必须保持注释, 否则会产生未定义符号导致链接失败。
//
// 另注(易踩的坑): 脚本类若 override 了钩子, 又**显式列出**了 enabledHooks 集合, 就必须把
// 用到的钩子枚举列全 —— 显式列了却漏掉某个 = 那个钩子静默失效(无编译期报错, 运行时行为全无)。
// 详见 MIGRATION_PROGRESS.md §5.1.1 与 apps/verify_module.py 第 [4] 项。
void AddSC_zh_misc_serverannounce(); // ServerAnnounce/ServerAnnounce.cpp + ServerAnnounceHooks.cpp (序位 67)
void AddSC_zh_misc_quickresponse();  // QuickResponse/QuickResponse.cpp + QuickResponseHooks.cpp (序位 69)
void AddSC_zh_misc_quest();          // Quest/QuestMod.cpp + QuestScripts.cpp + QuestHooks.cpp (序位 72)
void AddSC_zh_misc_loginannounce();  // Login/LoginAnnounce.cpp + LoginAnnounceHooks.cpp (序位 80)

// ⚠️ 注册表键分配(改本函数顺序前先读 features.txt 的"B8 总纲"):
//   序位 67 ServerAnnounce **不注册** MainFunc / GCAddon / codeSender / Req / Rew 的任何键 ——
//   侵入面是"启动装载 + 手工 `.reload config` 重载 + 2 个玩家钩子(打开拾取界面 / 获得物品)"
//   共 4 处事件型钩子, 见 ServerAnnounceHooks.cpp 文件头的逐条对照。
//   ⚠️ 旧核心的第 4 个侵入面(`GameEventMgr.cpp:1362` 的"生物刷新"播报, flag 3)在新核心
//      **没有等价触发点** ⇒ 定案不迁移。逐条留证见 ServerAnnounce.cpp 文件头 (5) 与
//      features.txt 序位 67 节 (5)。**不要**为了"补全"而把它挂到 `OnCreatureAddWorld` 上 ——
//      那个钩子在网格加载路径也会触发(等于全服刷屏), 理由同上。
//
//   序位 69 QuickResponse 同样**不注册**任何键 —— 侵入面是"启动装载 + 手工 `.reload config`
//   重载 + GameEventScript(事件 70 开/停) + 自带 `.qd` 命令" 共 4 处, 见
//   QuickResponseHooks.cpp 文件头的逐条对照。**不需要**在 base 侧登记任何接缝:
//   它读的是 base 的 `Switch`(ST_QUICK_RESPONSE) 与 framework 的 `Reward`(sRew->Rew),
//   这两个都是**已存在的**跨域接缝, 直接调用即可。
//   ⚠️ 事件 id 70 是**运营在世界库 `game_event` 表里配好的**, 与 `CustomEvent` 域共享
//      ⇒ 分发权由 B5 序位 47a 的接缝转交(见 mod-zh-instance/src/CustomEvent/CustomEvent.cpp:1050),
//      本模块**自带一份常量** `QUICK_RESPONSE_EVENT_ID`, 不跨模块 #include。
//
//   序位 72 Quest 注册 3 个键(见 QuestHooks.cpp 文件头的"注册表键分配"):
//     `MF_QUEST_TELE`   —— framework `MFTypes` 里**已存在**的枚举值(MainFunc.h:44), 旧核心有 case;
//                          ⚠️ 本序位落地**之前全仓零 handler 注册** ⇒ 它一直是死的
//                          (判据 12 第四种形态: "消费者存在但订阅方不存在")。
//     `MF_RANDOM_QUEST` —— 同上(MainFunc.h:56)。
//     `sender 7000`     —— 旧 `FunctionCollection.h:5 #define SENDER_QUEST_TELE 7000`, **值不可改**。
//                          全仓 sender 键占用: 1 / 4001 / 7777 / 7991-7992 / 8000-8001 / 8888 /
//                          9001 / 9008-9009 / 9980-9982 / 9991 / 106000+ ⇒ **7000 空闲, 无撞键**。
//   ⚠️ Quest **不**注册 GCAddon / codeSender / Req / Rew 的任何键 —— 两个内容脚本
//      (`NPC_Quest` / `npc_remulus`)是纯 `CreatureScript`, 走 `creature_template.ScriptName` 绑定,
//      不经 MainFunc。⚠️ 那两条绑定值在本仓 SQL 里**零命中**(旧核心 `data/sql` 是上游 AC base
//      快照, 不带 `creature_template` 数据) ⇒ 证据强度**弱**, 已列入运营待确认项
//      (同序位 70/71 的"该问就问"清单), 见 QuestScripts.cpp 文件头 (1)。
//
//   序位 80 LoginAnnounce(登录广播) 同样**不注册**任何键 —— 侵入面只有**一个**
//   玩家钩子(登录), 见 LoginAnnounceHooks.cpp 文件头的逐条对照。
//   ★ 本序位**不是** §7.1 的 67-79 之一, 而是"序位 66 `Other(拆分)`"待分配池里
//     `World_chat.cpp` 的一部分 —— 本次**只落** `LoginAnnounce` 类(登录广播);
//     同一个文件里的 `World_Chat` 类(世界频道, 按门派分频道)**仍在待分配池**,
//     将来落地时另补序位号(池内说明见 features.txt 的"序位 66 待分配池"表)。
//   ★ 它读的是 base 的 `Switch`(ST_LOG_IN) / `MyString`(STR_LOGIN) 与
//     base 的 `sCF->GetPlayerTotalName` —— 三个都是**已存在的**跨域接缝, 直接调用即可,
//     **不需要**在 base 侧登记任何新接缝。
//   ⚠️ 唯一"自己复刻"的东西是 `sWorld->SendGlobalText` 的等价实现 —— 因为新核心**没有**
//     这个 API(上游已删), 而 base 现成的 `SendMsGToAll` / `BroadcastScreenMessage`
//     **呈现方式都不同**(前者是飘字, 后者是屏幕中央大字, 本功能要的是聊天框系统消息)。
//     逐条判据见 LoginAnnounce.cpp 文件头 (3) 第 1 条。
void Addmod_zh_miscScripts()
{
    AddSC_zh_misc_serverannounce();
    AddSC_zh_misc_quickresponse();
    AddSC_zh_misc_quest();
    AddSC_zh_misc_loginannounce();
}
