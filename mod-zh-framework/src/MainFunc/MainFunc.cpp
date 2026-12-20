#include "MainFunc.h"

#include <algorithm>
#include <mutex>
#include <sstream>

#include "ScriptedGossip.h"
#include "Chat.h"
#include "Command.h"
#include "Creature.h"
#include "DBCStores.h"
#include "DatabaseEnv.h"
#include "GameObject.h"
#include "GameTime.h"
#include "GossipDef.h"
#include "Guild.h"
#include "Item.h"
#include "Log.h"
#include "ObjectAccessor.h"
#include "ObjectMgr.h"
#include "Player.h"
#include "QueryResult.h"
#include "Requirement.h"
#include "Reward.h"
#include "ScriptMgr.h"
#include "Scripts.h"
#include "SharedDefines.h"
#include "StringFormat.h"
#include "Switch.h"
#include "Util.h"
#include "WorldSession.h"

std::vector<MainFuncTemplate> MainFuncVec;

// ★ 热重载: 保护 `MainFuncVec`。
//   ⚠️ 用**文件级**锁(而非 `MainFunc` 的私有成员)的原因: `GetPreMenu` / `HasNextMenu` 是
//      本文件的 static 自由函数, 访问不到类的私有成员。
//   ⚠️ 锁序纪律: 本锁**只**保护 MainFuncVec, 且所有"会回调核心"的遍历都在**锁外**
//      (见 `AddGossip` 的快照写法) ⇒ 不与其它模块的锁发生嵌套, 无死锁风险。
//   ⚠️ 本容器虽以 `extern` 声明在 .h, 但实测全项目**只有本文件访问**; 将来新增读者必须走本锁。
namespace
{
    std::mutex g_mainFuncMutex;
}

// 菜单排序: 同一上级菜单下按 菜单ID 升序
static bool SortMainFunc(MainFuncTemplate const& a, MainFuncTemplate const& b)
{
    if (a.PreMenu != b.PreMenu)
        return a.PreMenu < b.PreMenu;
    return a.CurMenu < b.CurMenu;
}

// ==================================================================================================
// 辅助函数(仅文件内使用)
// ==================================================================================================

// 由 Object 推导菜单载体类型 (Item / GameObject / NPC)
static MFAgentTypes GetAgentType(Object* obj)
{
    if (!obj)
        return MF_TYPE_NONE;

    if (obj->IsItem())
        return MF_TYPE_ITEM;
    if (obj->IsCreature())
        return MF_TYPE_CREATURE;
    if (obj->IsGameObject())
        return MF_TYPE_GAMEOBJECT;

    return MF_TYPE_NONE;
}

// 查找某菜单的上级菜单ID (同载体类型/Entry 下, CurMenu == menu 的第一条)
static uint32 GetPreMenu(Object* obj, uint32 menu)
{
    MFAgentTypes agentType = GetAgentType(obj);
    uint32 entry = obj->GetEntry();

    std::lock_guard<std::mutex> guard(g_mainFuncMutex);
    for (MainFuncTemplate const& itr : MainFuncVec)
        if (itr.AgentType == agentType && itr.Entry == entry && itr.CurMenu == menu)
            return itr.PreMenu;

    return 0;
}

// 判断某菜单下是否有下一级子菜单
static bool HasNextMenu(Object* obj, uint32 menu)
{
    MFAgentTypes agentType = GetAgentType(obj);
    uint32 entry = obj->GetEntry();

    std::lock_guard<std::mutex> guard(g_mainFuncMutex);
    for (MainFuncTemplate const& itr : MainFuncVec)
        if (itr.AgentType == agentType && itr.Entry == entry && itr.PreMenu == menu)
            return true;

    return false;
}

// ==================================================================================================
//  加载
// ==================================================================================================

void MainFunc::Load()
{
    std::lock_guard<std::mutex> guard(g_mainFuncMutex);

    MainFuncVec.clear();

    // 列序(与线上 `__主功能配置` 一致; 列名逐字取自旧核心 MainFunc.cpp:44-48 的 CONFIG_ZHCN_DB 中文分支):
    // 0 生物物品或物体ID  1 菜单ID  2 上级菜单ID  3 GM命令组  4 需求模板ID  5 奖励模板ID
    // 6 小图标ID  7 大图标  8 菜单文本  9 联盟传送坐标ID  10 部落传送坐标ID
    // 11 类型   12 阵营   13 功能选择  14 弹窗文本
    // ★ 2026-09-18 修正: 此前这里写的是 `载体ID`/`命令组`/`小图标`/`联盟坐标ID`/`部落坐标ID`,
    //   与线上真实列名不符 ⇒ 线上表已存在时 CREATE 是空操作、列名不会变, SELECT 直接
    //   `Unknown column '载体ID'` ⇒ **整个菜单体系加载失败**。详见 features.txt 修复 (b)。
    QueryResult result = WorldDatabase.Query("SELECT `生物物品或物体ID`,`菜单ID`,`上级菜单ID`,`GM命令组`,`需求模板ID`,`奖励模板ID`,"
        "`小图标ID`,`大图标`,`菜单文本`,`联盟传送坐标ID`,`部落传送坐标ID`,`类型`,`阵营`,`功能选择`,`弹窗文本` FROM `__主功能配置`");

    if (!result)
    {
        LOG_INFO("module.zhframework", "MainFunc: `__主功能配置` 表不存在或为空, 跳过加载");
        return;
    }

    do
    {
        Field* fields = result->Fetch();
        MainFuncTemplate temp;

        temp.Entry    = fields[0].Get<uint32>();
        temp.CurMenu  = fields[1].Get<uint32>();
        temp.PreMenu  = fields[2].Get<uint32>();
        temp.Command  = fields[3].Get<std::string>();
        temp.ReqId    = fields[4].Get<uint32>();
        temp.RewId    = fields[5].Get<uint32>();
        temp.SmallIcon = fields[6].Get<uint8>();
        temp.BigIcon  = fields[7].Get<std::string>();
        temp.Text     = fields[8].Get<std::string>();
        temp.PosA     = fields[9].Get<uint32>();
        temp.PosH     = fields[10].Get<uint32>();

        // 载体类型
        std::string const& agentType = fields[11].Get<std::string>();
        if (agentType == "Item")
            temp.AgentType = MF_TYPE_ITEM;
        else if (agentType == "NPC")
            temp.AgentType = MF_TYPE_CREATURE;
        else if (agentType == "GameObject")
            temp.AgentType = MF_TYPE_GAMEOBJECT;
        else
            temp.AgentType = MF_TYPE_NONE;

        // 阵营
        std::string const& team = fields[12].Get<std::string>();
        if (team == "联盟")
            temp.team = TEAM_ALLIANCE;
        else if (team == "部落")
            temp.team = TEAM_HORDE;
        else
            temp.team = TEAM_NEUTRAL;

        // 功能选择 -> MFTypes
        std::string const& func = fields[13].Get<std::string>();
        if (func == "返回主菜单")
            temp.FuncType = MF_MAIN_MENU;
        else if (func == "返回上级菜单")
            temp.FuncType = MF_BACK_MENU;
        else if (func == "角色修改名字")
            temp.FuncType = MF_MOD_CHAR_NAME;
        else if (func == "角色修改种族")
            temp.FuncType = MF_MOD_CHAR_RACE;
        else if (func == "角色修改阵营")
            temp.FuncType = MF_MOD_CHAR_FACTION;
        else if (func == "角色修改外观")
            temp.FuncType = MF_MOD_CHAR_CUSTOMIZE;
        else if (func == "角色重置天赋")
            temp.FuncType = MF_RESET_TALENTS;
        else if (func == "角色武器技能全满")
            temp.FuncType = MF_UPGRADE_WEAPON_SKILLS;
        else if (func == "积分查询")
            temp.FuncType = MF_QUERY_TOKEN;
        else if (func == "脱离战斗")
            temp.FuncType = MF_COMBATE_STOP;
        else if (func == "泡点")
            temp.FuncType = MF_ABTAIN_TIME_REWARD;
        else if (func == "彩票")
            temp.FuncType = MF_BUY_LOTTERY;
        else if (func == "活动列表")
            temp.FuncType = MF_SHOW_ACTIVE_EVENTS;
        else if (func == "军衔")
            temp.FuncType = MF_UPGRADE_HR;
        else if (func == "招募")
            temp.FuncType = MF_RECRUIT;
        else if (func == "任务传送")
            temp.FuncType = MF_QUEST_TELE;
        else if (func == "会员")
            temp.FuncType = MF_UPGRADE_VIP;
        else if (func == "转生")
            temp.FuncType = MF_REINCARNATION;
        else if (func == "重置特定副本")
            temp.FuncType = MF_RESET_INSTANCE;
        else if (func == "自定义商业技能")
            temp.FuncType = MF_CUSTOM_SKILL;
        else if (func == "自定义等级")
            temp.FuncType = MF_RANK;
        // ⚠️ 2026-09-20(B7 序位 61 Faction 落地时)补: 本行此前**缺失** ——
        //    旧 `MainFunc.cpp:142-143` 有 `strcmp("自定义阵营", str) == 0 -> MF_FACTION`,
        //    而这里的名字映射表(与旧表逐条比对: 旧 36 条 / 新 35 条)唯独漏了这一条。
        //    后果是**静默**的: `__主功能配置` 里 `功能选择 = 自定义阵营` 的那一行会落进
        //    末位的 `else -> MF_NONE`, 点它既不进子菜单也不报错(走 MF_NONE 的"回上级菜单"分支),
        //    看起来就像"这个功能没做"。⇒ 这是钩子红线(§5.1.1)同类的"漏注册"缺陷, 已补。
        else if (func == "自定义阵营")
            temp.FuncType = MF_FACTION;
        else if (func == "重置日常任务")
            temp.FuncType = MF_RESET_DAILY_QUEST;
        else if (func == "抽奖")
            temp.FuncType = MF_LUCKDRAW;
        else if (func == "物品回收")
            temp.FuncType = MF_RECOVERY;
        else if (func == "法宝")
            temp.FuncType = MF_TALISMAN;
        else if (func == "斗气")
            temp.FuncType = MF_STATPOINTS;
        else if (func == "随机任务")
            temp.FuncType = MF_RANDOM_QUEST;
        else if (func == "重置所有副本")
            temp.FuncType = MF_RESET_INSTANCE_ALL;
        else if (func == "绑定炉石点")
            temp.FuncType = MF_HOME_BIND;
        else if (func == "传送炉石点")
            temp.FuncType = MF_HOME_TELE;
        else if (func == "修理")
            temp.FuncType = MF_REPAIR;
        else if (func == "银行")
            temp.FuncType = MF_BANK;
        else if (func == "邮箱")
            temp.FuncType = MF_MAIL;
        else if (func == "转职")
            temp.FuncType = MF_ALT_CLASS;
        else if (func == "兑换码")
            temp.FuncType = MF_CDK;
        else
            temp.FuncType = MF_NONE;

        temp.PopText = fields[14].Get<std::string>();

        MainFuncVec.push_back(std::move(temp));
    } while (result->NextRow());

    std::sort(MainFuncVec.begin(), MainFuncVec.end(), SortMainFunc);

    LOG_INFO("module.zhframework", "MainFunc: 已加载 {} 条菜单配置", MainFuncVec.size());
}

// ==================================================================================================
//  注册表
// ==================================================================================================

void MainFunc::RegisterHandler(MFTypes type, MFHandler handler, std::string name)
{
    if (!handler)
        return;

    HandlerEntry& entry = m_handlers[type];
    entry.handler = std::move(handler);
    entry.name    = std::move(name);

    LOG_DEBUG("module.zhframework", "MainFunc: 注册功能处理 [{}] -> {}", uint32(type), name.empty() ? "匿名" : name);
}

void MainFunc::RegisterSender(uint32 sender, MFSenderHandler handler, std::string name)
{
    if (!handler)
        return;

    SenderEntry& entry = m_senders[sender];
    entry.handler = std::move(handler);
    entry.name    = std::move(name);

    LOG_DEBUG("module.zhframework", "MainFunc: 注册 sender[{}] -> {}", sender, name.empty() ? "匿名" : name);
}

void MainFunc::RegisterCodeSender(uint32 sender, MFCodeHandler handler, std::string name)
{
    if (!handler)
        return;

    CodeEntry& entry = m_codeSenders[sender];
    entry.handler = std::move(handler);
    entry.name    = std::move(name);

    LOG_DEBUG("module.zhframework", "MainFunc: 注册 code sender[{}] -> {}", sender, name.empty() ? "匿名" : name);
}

// ==================================================================================================
//  基础工具方法
// ==================================================================================================

bool MainFunc::Pop(uint32 reqId) const
{
    return sReq->IsExist(reqId);
}

void MainFunc::ClearMenu(Player* pl)
{
    if (!pl)
        return;

    ClearGossipMenuFor(pl);
}

void MainFunc::CloseMenu(Player* pl)
{
    if (!pl)
        return;

    CloseGossipMenuFor(pl);
}

std::string MainFunc::OneIconText(std::string bigIcon, std::string text) const
{
    if (bigIcon.empty())
        return text;

    return "|TInterface/ICONS/" + bigIcon + ":30:30:0:0|t" + text;
}

bool MainFunc::GetExtraData(Object* obj, uint32 curMenu, uint32 preMenu, MainFuncTemplate& data) const
{
    if (!obj)
        return false;

    MFAgentTypes agentType = GetAgentType(obj);
    uint32 entry = obj->GetEntry();

    std::lock_guard<std::mutex> guard(g_mainFuncMutex);
    for (MainFuncTemplate const& itr : MainFuncVec)
    {
        if (itr.AgentType != agentType || itr.Entry != entry)
            continue;

        if (itr.CurMenu == curMenu && itr.PreMenu == preMenu)
        {
            data = itr;
            return true;
        }
    }

    return false;
}

bool MainFunc::HasGossipData(Object* obj) const
{
    if (!obj)
        return false;

    MFAgentTypes agentType = GetAgentType(obj);
    uint32 entry = obj->GetEntry();

    std::lock_guard<std::mutex> guard(g_mainFuncMutex);
    for (MainFuncTemplate const& itr : MainFuncVec)
        if (itr.AgentType == agentType && itr.Entry == entry)
            return true;

    return false;
}

// ==================================================================================================
//  构建菜单
// ==================================================================================================

void MainFunc::AddGossip(Player* pl, Object* obj, uint32 preMenu)
{
    if (!pl || !obj)
        return;

    ClearMenu(pl);

    MFAgentTypes agentType = GetAgentType(obj);
    uint32 entry = obj->GetEntry();

    // ★ 锁内只做"筛出本载体本上级菜单的条目"快照, 锁外遍历 ——
    //   循环体会回调核心(`AddGossipItemFor` / `sReq->Notice` / `sReq->Golds`),
    //   持锁遍历会把 reload 与整条菜单构建链串在一起。
    std::vector<MainFuncTemplate> snapshot;
    {
        std::lock_guard<std::mutex> guard(g_mainFuncMutex);
        for (MainFuncTemplate const& itr : MainFuncVec)
        {
            if (itr.AgentType != agentType || itr.Entry != entry || itr.PreMenu != preMenu)
                continue;
            snapshot.push_back(itr);
        }
    }

    // 阵营过滤: 中立全部可见, 否则只显示本方配置
    uint32 menuCount = 0;

    for (MainFuncTemplate const& itr : snapshot)
    {
        if (itr.team != TEAM_NEUTRAL && pl->GetTeamId() != itr.team)
            continue;

        uint32 sender = HL(itr.PreMenu, itr.CurMenu);
        uint32 action = HL(uint32(itr.FuncType), itr.ReqId);

        std::string text = OneIconText(itr.BigIcon, itr.Text);

        // 带需求模板的条目 → 弹窗展示需求与消耗
        if (Pop(itr.ReqId))
        {
            AddGossipItemFor(pl, itr.SmallIcon, text, sender, action,
                sReq->Notice(pl, itr.ReqId, itr.Text, ""), sReq->Golds(itr.ReqId), false);
        }
        else if (!itr.PopText.empty())
        {
            AddGossipItemFor(pl, itr.SmallIcon, text, sender, action, itr.PopText, 0, false);
        }
        else
        {
            AddGossipItemFor(pl, itr.SmallIcon, text, sender, action);
        }

        ++menuCount;
    }

    // 没有任何条目 -> 关闭菜单(避免空白 gossip 面板)
    if (menuCount == 0)
    {
        CloseMenu(pl);
        return;
    }

    // NPC 用生物模板自带的对话文本, 其他载体用默认对话框
    uint32 npcTextId = DEFAULT_GOSSIP_MESSAGE;
    if (obj->IsCreature())
        npcTextId = obj->GetEntry();

    SendGossipMenuFor(pl, npcTextId, obj->GetGUID());
}

// ==================================================================================================
//  动作分发
// ==================================================================================================

void MainFunc::DoAction(Player* pl, Object* obj, uint32 sender, uint32 action)
{
    if (!pl || !obj)
        return;

    // 1. 模块自建子菜单 sender 优先分发 (军衔/会员/转生等模块注册)
    if (auto it = m_senders.find(sender); it != m_senders.end())
    {
        it->second.handler(pl, obj, sender, action);
        return;
    }

    ClearMenu(pl);

    uint32 preMenu = H(sender);
    uint32 curMenu = L(sender);

    // 2. 匹配菜单配置
    MainFuncTemplate info;
    if (!GetExtraData(obj, curMenu, preMenu, info))
    {
        // 找不到配置 -> 回到上级菜单兜底
        AddGossip(pl, obj, preMenu);
        return;
    }

    MFTypes funcType = info.FuncType;
    uint32  reqId    = info.ReqId;

    // 3. 需求检查 + 消耗
    if (reqId != 0 && !sReq->Check(pl, reqId, 1, true))
    {
        AddGossip(pl, obj, preMenu);
        return;
    }

    if (reqId != 0)
        sReq->Des(pl, reqId, 1, 0);

    // 4. 奖励
    if (info.RewId != 0)
        sRew->Rew(pl, info.RewId);

    // 5. 传送 (联盟/部落坐标, 未填时自动取另一方)
    uint32 posId = 0;
    if (pl->GetTeamId() == TEAM_ALLIANCE)
        posId = info.PosA;
    else if (pl->GetTeamId() == TEAM_HORDE)
        posId = info.PosH;

    if (posId == 0)
        posId = (info.PosA != 0) ? info.PosA : info.PosH;

    if (posId != 0)
        sCustomScript->TelePlayer(pl, posId);

    // 6. 先展示下一级菜单 (供功能模块继续开子菜单)
    AddGossip(pl, obj, curMenu);

    // 7. 功能分发
    switch (funcType)
    {
        case MF_NONE:
        {
            // 无子菜单的 MELONLY: 回到上级菜单
            if (!HasNextMenu(obj, curMenu))
                AddGossip(pl, obj, preMenu);
            break;
        }
        case MF_MAIN_MENU:
            AddGossip(pl, obj, 0);
            break;
        case MF_BACK_MENU:
            AddGossip(pl, obj, GetPreMenu(obj, preMenu));
            break;
        case MF_MOD_CHAR_NAME:
        case MF_MOD_CHAR_RACE:
        case MF_MOD_CHAR_FACTION:
        case MF_MOD_CHAR_CUSTOMIZE:
            HandleCharModify(pl, funcType, sender, action);
            break;
        case MF_RESET_TALENTS:
            if (pl->resetTalents(true))
                pl->GetSession()->SendAreaTriggerMessage("已重置天赋");
            CloseMenu(pl);
            break;
        case MF_UPGRADE_WEAPON_SKILLS:
            pl->UpdateSkillsToMaxSkillsForLevel();
            pl->GetSession()->SendAreaTriggerMessage("武器技能已全部升级");
            CloseMenu(pl);
            break;
        case MF_RESET_INSTANCE_ALL:
            sCustomCommand->DoCommand(pl, ".instance unbind all");
            pl->GetSession()->SendAreaTriggerMessage("已解锁全部副本");
            CloseMenu(pl);
            break;
        case MF_RESET_DAILY_QUEST:
            pl->ResetDailyQuestStatus();
            pl->GetSession()->SendAreaTriggerMessage("今日任务状态已重置");
            CloseMenu(pl);
            break;
        case MF_HOME_BIND:
            HandleHomeBind(pl);
            break;
        case MF_HOME_TELE:
            pl->TeleportTo(pl->m_homebindMapId, pl->m_homebindX, pl->m_homebindY, pl->m_homebindZ, pl->GetOrientation());
            CloseMenu(pl);
            break;
        case MF_REPAIR:
            pl->DurabilityRepairAll(false, 0, false);
            pl->GetSession()->SendAreaTriggerMessage("已为你修复全部装备");
            CloseMenu(pl);
            break;
        case MF_BANK:
            pl->GetSession()->SendShowBank(pl->GetGUID());
            CloseMenu(pl);
            break;
        case MF_MAIL:
            pl->GetSession()->SendShowMailBox(pl->GetGUID());
            CloseMenu(pl);
            break;
        case MF_COMBATE_STOP:
            HandleCombatStop(pl);
            break;
        default:
            // 8. 领域模块注册的处理器 (彩票/转职/兑换码/军衔/VIP 等)
            if (auto it = m_handlers.find(funcType); it != m_handlers.end())
            {
                it->second.handler(pl, obj, sender, action);
            }
            else
            {
                pl->GetSession()->SendAreaTriggerMessage("该功能暂未开放");
                CloseMenu(pl);
            }
            break;
    }

    // 9. 执行该条目配置的 GM 命令组 (Command 字段, `#` 分隔多条)
    if (!info.Command.empty())
        sCustomCommand->DoCommand(pl, info.Command);
}

// 输入框(code)分支的分发。与 `DoAction` 是**平级的两条路**:
//   - 客户端在带 box 的 gossip 条目里填了文本 -> 核心走 `code` 分支
//     (MiscHandler.cpp:173 `if (!code.empty())`), 最终落到本函数;
//   - 直接点条目(无文本) -> 走 `DoAction`。
// 旧核心的实现方式是三个载体(item/creature/gameobject)各写一遍
//   `if (sRecruit->RecruitFriend(player, sender, code)) return;`
// 的领域直调; 新架构改为按 sender 查注册表, 领域模块用 `RegisterCodeSender` 接入。
//
// 兜底语义**保持不变**: 未注册的 sender 只清除对话(`ClearGossipMenuFor`), 不处理未知 code
// —— 这是迁移前三个 All*Script 已有的行为(其注释原文: "输入框类子功能 (兑换码/招募/彩票等)
// 由对应领域模块自行注册接管, 此处仅兜底清除对话, 不处理未知 code")。
void MainFunc::DoActionCode(Player* pl, Object* obj, uint32 sender, uint32 action, char const* code)
{
    if (!pl || !obj)
        return;

    // 与 DoAction 同一优先级: 模块自建子菜单 sender 优先分发。
    if (auto it = m_codeSenders.find(sender); it != m_codeSenders.end())
    {
        it->second.handler(pl, obj, sender, action, code);
        return;
    }

    ClearMenu(pl);
}

// ==================================================================================================
//  内置功能实现
// ==================================================================================================

void MainFunc::HandleCharModify(Player* pl, MFTypes funcType, uint32 sender, uint32 action)
{
    AtLoginFlags flag = AT_LOGIN_NONE;
    switch (funcType)
    {
        case MF_MOD_CHAR_NAME:       flag = AT_LOGIN_RENAME;          break;
        case MF_MOD_CHAR_RACE:       flag = AT_LOGIN_CHANGE_RACE;     break;
        case MF_MOD_CHAR_FACTION:    flag = AT_LOGIN_CHANGE_FACTION;  break;
        case MF_MOD_CHAR_CUSTOMIZE:  flag = AT_LOGIN_CUSTOMIZE;       break;
        default: break;
    }

    if (flag == AT_LOGIN_NONE)
        return;

    pl->SetAtLoginFlag(flag);

    // 种族 / 阵营 / 形象变更涉及公会归属, 需退出公会
    if (funcType != MF_MOD_CHAR_NAME)
    {
        if (Guild* guild = pl->GetGuild())
            guild->HandleLeaveMember(pl->GetSession());
    }

    pl->GetSession()->SendAreaTriggerMessage("请重新登录以确认变更");
    CloseMenu(pl);
}

void MainFunc::HandleHomeBind(Player* pl)
{
    if (!pl)
        return;

    if (pl->GetMap()->Instanceable())
    {
        pl->GetSession()->SendAreaTriggerMessage("副本内不能绑定炉石, 请先离开副本");
        CloseMenu(pl);
        return;
    }

    uint32 areaId = pl->GetAreaId();
    AreaTableEntry const* areaEntry = sAreaTableStore.LookupEntry(areaId);
    if (!areaEntry)
    {
        CloseMenu(pl);
        return;
    }

    WorldLocation loc(pl->GetMapId(), pl->GetPositionX(), pl->GetPositionY(), pl->GetPositionZ(), pl->GetOrientation());
    pl->SetHomebind(loc, areaId);

    pl->GetSession()->SendAreaTriggerMessage("炉石已绑定到: {}", areaEntry->area_name[pl->GetSession()->GetSessionDbcLocale()]);
    CloseMenu(pl);
}

void MainFunc::HandleCombatStop(Player* pl)
{
    if (!pl)
        return;

    // 脱战冷却 (配置: ST_STOP_COMBAT_CD 单位秒, 0=无冷却)
    uint32 cdSec = uint32(sSwitch->GetValue(ST_STOP_COMBAT_CD));
    if (cdSec != 0)
    {
        uint32 now = uint32(GameTime::GetGameTime().count());
        auto it = m_stopCombatCooldown.find(pl->GetGUID());
        if (it != m_stopCombatCooldown.end() && now < it->second)
        {
            uint32 left = it->second - now;
            pl->GetSession()->SendAreaTriggerMessage("脱战功能冷却剩余 {} 秒", left);
            CloseMenu(pl);
            return;
        }

        m_stopCombatCooldown[pl->GetGUID()] = now + cdSec;
    }

    pl->ClearInCombat();
    pl->GetSession()->SendAreaTriggerMessage("已脱离战斗状态");
    CloseMenu(pl);
}

// ==================================================================================================
//  挂载脚本 (All* 全局钩子, 有菜单配置的实体自动接管对话)
// ==================================================================================================
// 旧核心按实体类型各注册一个具名脚本 (Func_*Script, 需在 DB 填 ScriptName);
// 新核心改为 All* 全局钩子 + HasGossipData() 自动判定, 无需改 DB 即可接管
// 配置过 `__主功能配置` 的 物品/NPC/物体。

class ZhMainFuncItemScript : public AllItemScript
{
public:
    ZhMainFuncItemScript() : AllItemScript("ZhMainFuncItemScript") { }

    // 有菜单配置的物品: 使用即打开主菜单, 拦截默认使用逻辑
    bool CanItemUse(Player* player, Item* item, SpellCastTargets const& /*targets*/) override
    {
        if (!player || !item)
            return false;

        if (!sMF->HasGossipData(item))
            return false;

        sMF->AddGossip(player, item, 0);
        return true;
    }

    void OnItemGossipSelect(Player* player, Item* item, uint32 sender, uint32 action) override
    {
        if (!player || !item)
            return;

        if (!sMF->HasGossipData(item))
            return;

        sMF->DoAction(player, item, sender, action);
    }

    void OnItemGossipSelectCode(Player* player, Item* item, uint32 sender, uint32 action, char const* code) override
    {
        if (!player || !item)
            return;

        if (!sMF->HasGossipData(item))
            return;

        // 顺序位 37 起: 输入框文本交给按 sender 注册的领域模块处理
        // (未注册的 sender 由 DoActionCode 兜底清除对话, 与迁移前行为一致)。
        sMF->DoActionCode(player, item, sender, action, code);
    }
};

class ZhMainFuncCreatureScript : public AllCreatureScript
{
public:
    ZhMainFuncCreatureScript() : AllCreatureScript("ZhMainFuncCreatureScript") { }

    bool CanCreatureGossipHello(Player* player, Creature* creature) override
    {
        if (!player || !creature)
            return false;

        if (!sMF->HasGossipData(creature))
            return false;

        sMF->AddGossip(player, creature, 0);
        return true;
    }

    bool CanCreatureGossipSelect(Player* player, Creature* creature, uint32 sender, uint32 action) override
    {
        if (!player || !creature)
            return false;

        // 仅接管「配置过主功能菜单」的实体, 避免吞掉其他脚本的对话选项
        if (!sMF->HasGossipData(creature))
            return false;

        sMF->DoAction(player, creature, sender, action);
        return true;
    }

    bool CanCreatureGossipSelectCode(Player* player, Creature* creature, uint32 sender, uint32 action, char const* code) override
    {
        if (!player || !creature)
            return false;

        if (!sMF->HasGossipData(creature))
            return false;

        // 顺序位 37 起: 输入框文本交给按 sender 注册的领域模块处理
        // (未注册的 sender 由 DoActionCode 兜底清除对话)。
        sMF->DoActionCode(player, creature, sender, action, code);

        // 返回值语义保持迁移前不变: 有文本才拦截(核心 MiscHandler.cpp:173 只在本分支
        // 调用 `code` 版本, 因此这里等价于恒 true; 保留判断以防上游改判定条件)。
        if (code && *code)
            return true;

        return false;
    }
};

class ZhMainFuncGameObjectScript : public AllGameObjectScript
{
public:
    ZhMainFuncGameObjectScript() : AllGameObjectScript("ZhMainFuncGameObjectScript") { }

    bool CanGameObjectGossipHello(Player* player, GameObject* go) override
    {
        if (!player || !go)
            return false;

        if (!sMF->HasGossipData(go))
            return false;

        sMF->AddGossip(player, go, 0);
        return true;
    }

    bool CanGameObjectGossipSelect(Player* player, GameObject* go, uint32 sender, uint32 action) override
    {
        if (!player || !go)
            return false;

        if (!sMF->HasGossipData(go))
            return false;

        sMF->DoAction(player, go, sender, action);
        return true;
    }

    bool CanGameObjectGossipSelectCode(Player* player, GameObject* go, uint32 sender, uint32 action, char const* code) override
    {
        if (!player || !go)
            return false;

        if (!sMF->HasGossipData(go))
            return false;

        // 顺序位 37 起: 输入框文本交给按 sender 注册的领域模块处理
        // (未注册的 sender 由 DoActionCode 兜底清除对话)。
        sMF->DoActionCode(player, go, sender, action, code);

        if (code && *code)
            return true;

        return false;
    }
};

void AddSC_zh_framework_mainfunc()
{
    new ZhMainFuncItemScript();
    new ZhMainFuncCreatureScript();
    new ZhMainFuncGameObjectScript();
}