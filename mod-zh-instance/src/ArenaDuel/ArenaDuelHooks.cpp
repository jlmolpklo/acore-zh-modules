// ==================================================================================================
// mod-zh-instance / B5 · 序位 47b-3 ArenaDuel(竞技场擂台赛) —— 钩子接线层
//
// 旧核心对应: 旧 `ArenaDuel.cpp:658-756`
//   - `ArenaDuelPlayerScript`(PlayerScript, 旧脚本名 "ArenaDuelPlayerScript")   → 见 ★ 1 / ★ 2
//   - `ArenaDuelCreatureScript`(CreatureScript, 旧脚本名 "ArenaDuelCreatureScript") → 见 ★ 3
//   - `AddSC_ArenaDuel()`(旧 :752-756)                                        → 本文件末尾
//   - 旧 `DataLoader.cpp:285` `sArenaDuel->Load()`                            → 见 ★ 4
//
// 旧核心侵入面 → 新核心落点(逐条)
// --------------------------------------------------------------------------------------------------
//   旧核心位置                                        | 新落点                                | 级别
//   --------------------------------------------------|---------------------------------------|-----
//   Player.cpp:6619 `sScriptMgr->OnDuelEnd(...)`       | PlayerScript::OnPlayerDuelEnd         | (A)
//     (在 `Player::DuelComplete` 中段)                  |   (旧 :663-672)                       |
//   MiscHandler.cpp:147 下注回执分发                    | PlayerScript::OnPlayerGossipSelectCode| (A)
//     (菜单号 == `GetGossipMenu().GetMenuId()`)        |   (旧 :674-700) ★ 不可达, 见 ★ 2      |
//   NPC gossip(菜单号 7779 / 报名菜单)                  | CreatureScript("ArenaDuelCreatureScript")| (A)
//     → 旧 `...::OnGossipHello` / `OnGossipSelect`     |   (旧 :709-749)                       |
//   DataLoader.cpp:285 `sArenaDuel->Load()`            | WorldScript::OnLoadCustomDatabaseTable| (A)
//     (旧 `DataLoaderWorldScript::OnAfterConfigLoad`)  |   ★ 挂载时机见 ★ 4                    |
//
//   (A) = 语义完全等价(含守卫逐字保留)。本组件**没有** (B) 级落点。
//
// --------------------------------------------------------------------------------------------------
// ★ 1) `OnDuelEnd` 的两道守卫必须**逐字**保留, 顺序也不能换
//
//   旧 `ArenaDuel.cpp:663-672`:
//       void OnDuelEnd(Player* winner, Player* loser, DuelCompleteType /*type*/)
//       {
//           if (!sGameEventMgr->IsActiveEvent(ARENA_DUEL_START_EVENT_ID)) return;   // 守卫 1
//           if (winner->GetAreaId() != ARENA_DUEL_AREA_IN) return;                  // 守卫 2
//           sArenaDuel->EndDuel(winner, loser);
//       }
//
//   守卫 1 是**必需**的, 不是可选优化: `OnPlayerDuelEnd` 对**每一场**决斗都会触发
//     (玩家对玩家的普通 `/决斗` 也算)。`ARENA_DUEL_START_EVENT_ID(101)` 不在跑
//     ⇒ 这局不是擂台赛 ⇒ 放过。
//     ⚠️ 省掉它的后果: 任何人在区域 2177 里赢下一场**普通**决斗都会被 `EndDuel()` 当成
//        擂台赛冠军处理 —— 直接发 `ARENA_DUEL_CHAMPION_SPELL`、把双方传走、把活动置 END。
//   守卫 2 把接管范围限制在擂台赛场地内(`ARENA_DUEL_AREA_IN == 2177`)。
//     ⚠️ 只判 `winner` 不判 `loser` 是旧核心原文, **逐字保留**。理论上存在"胜者还在场内、
//        败者已被打出场外"的边界(实际上擂台赛判负是把人打到 1 HP 而不是打死, 双方都还在
//        2177 内 ⇒ 走不到) ⇒ 万一走到, 本局按普通决斗结算(擂台赛不接管), 后果只是
//        "这一局不算数", 不会崩、不会卡状态 ⇒ 判定为**不需要修**。
//
// --------------------------------------------------------------------------------------------------
// ★ 2) 下注回执(`OnPlayerGossipSelectCode`)在线上**不可达**, 且含 1 条 [不可表达]
//
//   [不可达的证据链] —— 与 47b-2 的"关闭态"不同, 这里是"**组件在跑、但其中一个子系统关着**":
//     旧 `ArenaDuel.h:26` `#define ARENA_DUEL_GAMBLE_ENABLE false`(编译期常量)
//       ⇒ `Update()` 的 `ARENA_DUEL_STATE_SELECT` 分支永远走 `else SetState(DUEL)`
//         (见 ArenaDuel.cpp 该分支)
//       ⇒ `ARENA_DUEL_STATE_GAMBLE` 永不进入
//       ⇒ `PopGamble()` 永不执行 ⇒ `menuId == ARENA_DUEL_GAMBLE_MENU_ID(7779)` 的面板
//         永远不会被发出
//       ⇒ 本函数的首行守卫 `if (menu_id != 7779) return;` **恒真** ⇒ 整个函数体不可达。
//   本序位**保持** `ARENA_DUEL_GAMBLE_ENABLE == false`(理由见 ArenaDuel.h 文件头)。
//
//   [不可表达 1] 旧 :683-689 的两道积分操作:
//       if (sCF->GetTokenAmount(pl) < count) { SendNotification("[积分]不足"); return; }
//       sCF->UpdateTokenAmount(pl, count, false, "竞技场决斗赌博压注");
//     积分属**经济域**(`mod-zh-framework/features.txt:99` / `mod-zh-base/features.txt:151`),
//     本序位落地时经济域仍 inactive ⇒ `mod-zh-instance` 侧没有可用的积分读写口
//     (框架只提供消费侧的 `sReq->RegisterTokenReader` 与发奖侧的 `sReq->RegisterTokenRewarder`,
//     都不是"给指定玩家加任意数量积分"的直接调用)。
//     ⇒ **不发明临时接口**; 就地标 [不可表达 1] + `LOG_WARN`, 并采用**安全失败**写法:
//       直接 `return`(而不是"跳过扣款继续登记下注")。
//     ⚠️ 为什么必须安全失败: 若跳过扣款继续走, 运营一旦把 `ARENA_DUEL_GAMBLE_ENABLE` 改成 true
//        就得到"下注不扣积分"的**静默经济漏洞**。现在的写法下, 即使开关被打开, 下注也只是
//        **无效**(玩家看到一条"下注被拒绝"的日志, 游戏内无任何反馈), 不会白送积分。
//     ⇒ 恢复路径 = 删掉下面那个 `return` 并补回两行积分调用(注释里已逐字保留原文)。
//
//   ⚠️ 与 `ArenaDuelCreatureScript::OnGossipSelect` 无关: 报名菜单走的是 `GOSSIP_SENDER_MAIN`
//      + `GOSSIP_ACTION_INFO_DEF`, 不经过本函数(本函数只处理 `code` 输入框回执)。
//
// --------------------------------------------------------------------------------------------------
// ★ 3) `CreatureScript("ArenaDuelCreatureScript")` 的脚本名必须**逐字**保留
//
//   它是线上 `creature_template.ScriptName` 的值, 改名 = 静默解绑(那个 NPC 变成普通 NPC,
//   右键不再出报名菜单, **无任何报错**)。
//   新核心虽然推荐 `RegisterCreatureAI(X)`(脚本名 = `#X`), 但那样类名就必须叫
//   `ArenaDuelCreatureScript`, 与旧核心的"外层 CreatureScript"结构对不上; 本模块沿用
//   **项目既有惯例**(见 UnknownBGHooks.cpp 文件头 ★ 2 / StageHooks.cpp ★ 1):
//   `CreatureScript("ArenaDuelCreatureScript")` + 直接写 gossip 逻辑。
//
//   ⚠️ `ArenaDuelPlayerScript` / `ArenaDuelCreatureScript` 这两个**类名**只用于日志
//      (不是数据库绑定), 故按本模块惯例改名为 `ZhInstanceArenaDuel_*`; 真正必须逐字保留的
//      只有传给 `CreatureScript(...)` 的那个字符串。
//
// --------------------------------------------------------------------------------------------------
// ★ 4) `Load()` 挂 `OnLoadCustomDatabaseTable`(与旧核心的挂载点不同, 是本域统一惯例)
//
//   旧核心: `DataLoaderWorldScript::OnAfterConfigLoad`(旧 `DataLoader.cpp:276-288`)。
//   新架构: 每个模块自己挂 `OnLoadCustomDatabaseTable`(World.cpp:376) —— 这是
//     `mod-zh-base/features.txt:217-222` 定下的**全模块统一惯例**(序位 1 起就如此),
//     不是本序位新引入的差异。
//   ⇒ 副作用(全模块共有, 非本序位新增): `.reload config` 不再重新执行 `Load()`。
//   ⚠️ 时机可行性已核对: `OnLoadCustomDatabaseTable` 在 `LoadDBCStores()` **之前**
//      (World.cpp:376 vs :379), 但那时 auth/world/characters 三个库都已就绪
//      ⇒ `Load()` 里的 `CharacterDatabase.Query("SELECT ... FROM characters_arena_duel")` 可用。
//      (本组件**不需要** `GetItemTemplate`/`GetSpellInfo` 那类 DBC 数据 ⇒ 挂在这个时机是安全的;
//       反例见 MEMORY.md 的"Load() 读全局表的钩子时机"红线。)
//
// --------------------------------------------------------------------------------------------------
// 旧实现 → 新实现 的逐条差异(每一条都在代码里就地注明, 这里是索引)
//
//  | # | 旧核心写法 | 新写法 | 性质 |
//  |---|-----------|--------|------|
//  | 1 | PlayerScript("ArenaDuelPlayerScript") | PlayerScript("ZhInstanceArenaDuel_PlayerScript", {钩子}) | 改名 + 列钩子 |
//  | 2 | pl->CLOSE_GOSSIP_MENU() | CloseGossipMenuFor(player) | 宏 → 函数 |
//  | 3 | pl->GetSession()->SendNotification("...") | ChatHandler(session).SendNotification("{}", ...) | API 改名 |
//  | 4 | SendAreaTriggerMessage("...") | 同左(无参用字面量) | 等价 |
//  | 5 | AreaDuelGambleMap.insert(...)(全局表) | **不迁移** | ★ [不可表达 1] |
//  | 6 | sCF->GetTokenAmount / UpdateTokenAmount | **不迁移** | ★ [不可表达 1] |
//  | 7 | GetState() == ARENA_DUEL_STATE_SIGNUP | sArenaDuel->IsSignupOpen()(持锁口) | ★ 线程安全 |
//  | 8 | ArenaDuelMap.find(pl->GetGUIDLow())(全局表) | sArenaDuel->IsSignedUp(pl)(持锁口) | ★ 线程安全 |
//  | 9 | pl->ADD_GOSSIP_ITEM / _EXTENDED | AddGossipItemFor(...) 两个重载 | 宏 → 函数 |
//  | 10 | pl->SEND_GOSSIP_MENU(entry, guid) | SendGossipMenuFor(pl, entry, guid) | 宏 → 函数 |
//
// --------------------------------------------------------------------------------------------------
// [线程安全]
//
//   本文件里的三个脚本类分别跑在: 战斗线程(`OnPlayerDuelEnd`) / 世界会话线程
//   (`OnPlayerGossipSelectCode` / `OnGossipHello` / `OnGossipSelect`) / 启动期单线程(`Load`)。
//   对 `ArenaDuel` 状态的访问**全部**走它的持锁口(`IsSignupOpen` / `IsSignedUp` / `Signup`
//   / `SignupIfAbsent` / `TelePort` / `EndDuel`) —— 本文件**不**直接触碰 `_signupMap`
//   (旧核心正是通过两个文件级全局表绕过封装, 那是跨线程 UB 的根源, 见 ArenaDuel.h 文件头)。
// ==================================================================================================

#include "ArenaDuel.h"

#include <cstdlib>
#include <string>

#include "Chat.h"
#include "Creature.h"
#include "GameEventMgr.h"
#include "Log.h"
#include "MainFunc.h"
#include "ObjectGuid.h"
#include "Player.h"
#include "Requirement.h"
#include "ScriptMgr.h"
#include "ScriptedGossip.h"
#include "SharedDefines.h"  // DuelCompleteType
#include "WorldSession.h"

// --------------------------------------------------------------------------------------------------
// 旧 `ArenaDuelPlayerScript`(旧 `ArenaDuel.cpp:658-701`)
//
// ★ 脚本名只用于日志 ⇒ 按本模块惯例改名 `ZhInstanceArenaDuel_PlayerScript`(见文件头 ★ 3)。
// --------------------------------------------------------------------------------------------------
class ZhInstanceArenaDuel_PlayerScript : public PlayerScript
{
public:
    // 钩子必须**列全**: 漏列 = 那个钩子静默失效(无编译错误、无运行时报错)。
    ZhInstanceArenaDuel_PlayerScript() : PlayerScript("ZhInstanceArenaDuel_PlayerScript", {
        PLAYERHOOK_ON_DUEL_END,
        PLAYERHOOK_ON_GOSSIP_SELECT_CODE
    }) { }

    // 旧 `ArenaDuelPlayerScript::OnDuelEnd`(旧 :663-672)
    // ★ 两道守卫逐字保留, 顺序不可换 —— 见文件头 ★ 1(省掉守卫 1 的后果很重)。
    void OnPlayerDuelEnd(Player* winner, Player* loser, DuelCompleteType /*type*/) override
    {
        if (!sGameEventMgr->IsActiveEvent(ARENA_DUEL_START_EVENT_ID))
            return;

        if (winner->GetAreaId() != ARENA_DUEL_AREA_IN)
            return;

        sArenaDuel->EndDuel(winner, loser);
    }

    // 旧 `ArenaDuelPlayerScript::OnGossipSelectCode`(旧 :674-700)
    //
    // ★ 线上**不可达**: `menu_id` 恒 != 7779, 首行守卫恒真(证据链见文件头 ★ 2)。
    //   逐字保留守卫与结构, 是为了让"打开下注开关"这件事只差 [不可表达 1] 一处。
    void OnPlayerGossipSelectCode(Player* player, uint32 menu_id, uint32 /*sender*/, uint32 /*action*/,
                                  char const* code) override
    {
        if (menu_id != ARENA_DUEL_GAMBLE_MENU_ID)
            return;

        CloseGossipMenuFor(player);

        int64 count = std::abs(std::atoi(code));

        // ★ [不可表达 1] 旧 :683-689 的原文(逐字摘录, 供恢复时对照):
        //     if (sCF->GetTokenAmount(player) < count)
        //     {
        //         player->GetSession()->SendNotification("[积分]不足");
        //         return;
        //     }
        //     sCF->UpdateTokenAmount(player, count, false, "竞技场决斗赌博压注");
        //
        //   积分属经济域且尚未迁移 ⇒ 不发明临时接口, 采用**安全失败**(直接 return,
        //   不登记下注)⇒ 即使运营打开 `ARENA_DUEL_GAMBLE_ENABLE`, 下注也只会无效,
        //   不会出现"下注不扣积分"的白送漏洞。详见文件头 ★ 2 的 [不可表达 1]。
        LOG_WARN("modules.zh-instance",
                 "ArenaDuel 下注[{}]被拒绝: 积分(经济域)尚未迁移(序位 47b-3 [不可表达 1]); "
                 "恢复积分读写后再打开 ARENA_DUEL_GAMBLE_ENABLE。",
                 count);
        return;

        // 旧 :691-699 的剩余部分(恢复上面两行积分调用后即可启用, 逐字保留在注释里):
        //     if (action == 1)
        //         player->GetSession()->SendAreaTriggerMessage("你下注{}[积分][{}]获胜", count, "红队");
        //     else if (action == 2)
        //     {
        //         player->GetSession()->SendAreaTriggerMessage("你下注{}[积分][{}]获胜", count, "蓝队");
        //         count = -count;
        //     }
        //     sArenaDuel->AddGamble(player, count);   // 旧 `AreaDuelGambleMap.insert({pl->GetGUID(), count})`
    }
};

// --------------------------------------------------------------------------------------------------
// 旧 `ArenaDuelCreatureScript`(旧 `ArenaDuel.cpp:703-750`)
//
// ★★ 脚本名 "ArenaDuelCreatureScript" 必须**逐字**保留(线上 `creature_template.ScriptName`),
//    见文件头 ★ 3。
//
// ⚠️ 本类是 ArenaDuel 里**唯一**保证可达的入口(另外三处依赖事件 100/101 的排期)。
//    线上只要有 `ScriptName = 'ArenaDuelCreatureScript'` 的生物, 它就会出报名/围观菜单。
// --------------------------------------------------------------------------------------------------
class ZhInstanceArenaDuel_CreatureScript : public CreatureScript
{
public:
    ZhInstanceArenaDuel_CreatureScript() : CreatureScript("ArenaDuelCreatureScript") { }

    // 旧 `ArenaDuelCreatureScript::OnGossipHello`(旧 :709-734)
    bool OnGossipHello(Player* player, Creature* creature) override
    {
        player->PlayerTalkClass->ClearMenus();

        // 旧 :713 `sArenaDuel->GetState() == ARENA_DUEL_STATE_SIGNUP`
        //  → 持锁口 `IsSignupOpen()`(旧写法读的是无锁状态, 会与地图线程的 `Update()` 竞争)。
        if (sArenaDuel->IsSignupOpen())
        {
            // 旧 :715-716 `ArenaDuelMap.find(pl->GetGUIDLow()) != end()`
            //  → 持锁口 `IsSignedUp(pl)`(同上, 旧写法直读文件级全局表)。
            if (sArenaDuel->IsSignedUp(player))
            {
                AddGossipItemFor(player, GOSSIP_ICON_CHAT, "你已经报过名了！",
                                 GOSSIP_SENDER_MAIN, GOSSIP_ACTION_INFO_DEF + 2);
            }
            else
            {
                // 旧 `ADD_GOSSIP_ITEM_EXTENDED(icon, text, sender, action, popup, money, coded)`
                //  → `AddGossipItemFor(player, icon, text, sender, action, popupText, popupMoney, coded)`
                //    (ScriptedGossip.h:91, 参数顺序完全一致)。
                if (sMF->Pop(ARENA_DUEL_SIGNUP_REQ_ID))
                    AddGossipItemFor(player, GOSSIP_ICON_CHAT, "我要报名",
                                     GOSSIP_SENDER_MAIN, GOSSIP_ACTION_INFO_DEF,
                                     sReq->Notice(player, ARENA_DUEL_SIGNUP_REQ_ID, "竞技场决斗报名", ""),
                                     sReq->Golds(ARENA_DUEL_SIGNUP_REQ_ID), false);
                else
                    AddGossipItemFor(player, GOSSIP_ICON_CHAT, "我要报名",
                                     GOSSIP_SENDER_MAIN, GOSSIP_ACTION_INFO_DEF);
            }
        }
        else
            AddGossipItemFor(player, GOSSIP_ICON_CHAT, "竞技场报名已经结束，过去围观",
                             GOSSIP_SENDER_MAIN, GOSSIP_ACTION_INFO_DEF + 1);

        // 旧 `pl->SEND_GOSSIP_MENU(c->GetEntry(), c->GetGUID())`
        //  → `SendGossipMenuFor(player, npcTextID, guid)`(ScriptedGossip.h:97)。
        SendGossipMenuFor(player, creature->GetEntry(), creature->GetGUID());

        return true;
    }

    // 旧 `ArenaDuelCreatureScript::OnGossipSelect`(旧 :736-749)
    // ⚠️ 旧核心的 `action == GOSSIP_ACTION_INFO_DEF + 2`("你已经报过名了！")**没有**分支
    //    ⇒ 点到它只会落到末尾的 `CloseGossipMenuFor`(关面板, 什么都不做)。逐字保留:
    //    这是**有意**的提示条目, 不是漏写分支。
    bool OnGossipSelect(Player* player, Creature* /*creature*/, uint32 /*sender*/, uint32 action) override
    {
        if (action == GOSSIP_ACTION_INFO_DEF)
        {
            sArenaDuel->Signup(player);
            player->GetSession()->SendAreaTriggerMessage("报名成功！");
        }
        else if (action == GOSSIP_ACTION_INFO_DEF + 1)
            sArenaDuel->TelePort(player);

        CloseGossipMenuFor(player);

        return true;
    }
};

// --------------------------------------------------------------------------------------------------
// 旧 `DataLoader.cpp:285` `sArenaDuel->Load()` —— 见文件头 ★ 4
// --------------------------------------------------------------------------------------------------
class ZhInstanceArenaDuel_WorldScript : public WorldScript
{
public:
    ZhInstanceArenaDuel_WorldScript() : WorldScript("ZhInstanceArenaDuel_WorldScript", {
        WORLDHOOK_ON_LOAD_CUSTOM_DATABASE_TABLE,
        WORLDHOOK_ON_AFTER_CONFIG_LOAD
    }) { }

    void OnLoadCustomDatabaseTable() override
    {
        sArenaDuel->Load();
    }

    // 旧 `DataLoader.cpp:281 DataLoaderWorldScript::OnAfterConfigLoad(bool)` —— 手工 `.reload config`。
    // ⚠️ `if (reload)` 守卫**必需**: 启动时本钩子(`World.cpp:297`, 实参 `false`)**早于**
    //    `OnLoadCustomDatabaseTable`(`:376`), 不加守卫会在启动时把表白读一遍。
    void OnAfterConfigLoad(bool reload) override
    {
        if (reload)
            sArenaDuel->Load();
    }
};

// --------------------------------------------------------------------------------------------------
// 旧 `AddSC_ArenaDuel()`(旧 :752-756)
// --------------------------------------------------------------------------------------------------
void AddSC_zh_instance_arenaduel()
{
    new ZhInstanceArenaDuel_PlayerScript();
    new ZhInstanceArenaDuel_CreatureScript();
    new ZhInstanceArenaDuel_WorldScript();
}
