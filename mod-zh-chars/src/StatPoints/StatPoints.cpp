#include "StatPoints.h"

#include <cstdlib>
#include <sstream>
#include <string>
#include <vector>

#include "Chat.h"
#include "CommonFunc.h"
#include "DatabaseEnv.h"
#include "GCAddon.h"
#include "Log.h"
#include "MainFunc.h"
#include "Player.h"
#include "QueryResult.h"
#include "Reward.h"
#include "ScriptedGossip.h"
#include "SharedDefines.h"
#include "StringFormat.h"
#include "Switch.h"
#include "Unit.h"

// ==================================================================================================
// 序位 38 StatPoints —— 数据层 + 业务层
//
// 与旧核心 Custom/StatPoints/StatPoints.cpp 逐函数对应。替换只有以下几类(其余逐字照抄):
//
//   [API] 旧核心 -> 新核心
//     WorldDatabase.PQuery(sql)                  -> WorldDatabase.Query(sql)
//     CharacterDatabase.PQuery(sql, ...)         -> CharacterDatabase.Query(sql, ...) ({} 占位)
//     CharacterDatabase.PExecute(sql, ...)       -> CharacterDatabase.Execute(sql, ...) ({} 占位)
//     fields[i].GetUInt32()                      -> fields[i].Get<uint32>()
//     fields[i].GetString()                      -> fields[i].Get<std::string>()
//     player->GetGUIDLow()                       -> player->GetGUID().GetCounter()
//     sCF->SplitStr(str, " ")                    -> SplitStr(str, " ")             (CommonFunc.h:113)
//     player->GetSession()->SendNotification(s)  -> ChatHandler(...).SendNotification(std::string_view)
//     HandleStatModifier(UNIT_MOD_X, TOTAL_VALUE, v, apply)
//                                                -> HandleStatFlatModifier(...)     (Unit.h:1076)
//     ApplyStatBuffMod(STAT_X, v, apply)         -> UpdateStatBuffMod(STAT_X)       (Unit.h:1101)
//     player->ADD_GOSSIP_ITEM(...)               -> AddGossipItemFor(...)           (ScriptedGossip.h)
//     player->SEND_GOSSIP_MENU(entry, guid)      -> SendGossipMenuFor(...)
//     player->PlayerTalkClass->ClearMenus()      -> ClearGossipMenuFor(player)
//     player->CLOSE_GOSSIP_MENU()                -> CloseGossipMenuFor(player)
//     sLog->outString("...%u...", n)             -> LOG_INFO("server.loading", "...{}...", n)
//
//   [状态] 旧核心的 Player 字段 + characters 列 -> 类内私有成员 + 模块自管表:
//     player->stat_points[]  -> _states(ObjectGuid -> std::array<uint32, 13>)
//     characters.stat_points -> 角色库 `_斗气`.`点数数据`(**沿用旧串格式**, 见 .h)
//
//   [侵入] GCAddon 的硬编码分支 -> RegisterToGCAddon(); MainFunc 的 case -> RegisterToMainFunc();
//          Reward 的两处直调 -> RegisterToReward()。
//
//   [刻意偏离] 4 处(全是修复)+ [已知差异] 3 条 + 死代码清单 —— 全部写在 StatPoints.h 文件头。
//          本文件内对应位置都有 `★ 已修复的旧核心缺陷 (x):` 标记, 便于逐条回读。
// ==================================================================================================

// 面板 / 协议 id(1..12) -> 属性枚举。映射依据见 StatPoints.h 的"★ id → 属性 的映射表"。
StatPointsTypes const STAT_POINTS_ID_TO_TYPE[MAX_STAT_POINTS_TYPE] =
{
    SPT_TOTLAL,     // 0 未使用
    SPT_STMAMINA,   // 1 耐力
    SPT_AGILITY,    // 2 敏捷
    SPT_STRENGTH,   // 3 力量
    SPT_INTELLECT,  // 4 智力
    SPT_SPIRIT,     // 5 精神
    SPT_HIT,        // 6 命中等级
    SPT_CRIT,       // 7 暴击等级
    SPT_HASTE,      // 8 急速等级
    SPT_AP,         // 9 攻击强度
    SPT_APE,        // 10 护甲穿透
    SPT_SP,         // 11 法术强度
    SPT_SPE         // 12 法术穿透
};

// 按 StatPointsTypes 索引的属性名(旧 AddGosip / OpenPanel 的文案, 一字未改)。
char const* const STAT_POINTS_TYPE_NAME[MAX_STAT_POINTS_TYPE] =
{
    "斗气点数",     // SPT_TOTLAL
    "耐力",         // SPT_STMAMINA
    "敏捷",         // SPT_AGILITY
    "力量",         // SPT_STRENGTH
    "智力",         // SPT_INTELLECT
    "精神",         // SPT_SPIRIT
    "命中等级",     // SPT_HIT
    "暴击等级",     // SPT_CRIT
    "攻击强度",     // SPT_AP
    "护甲穿透",     // SPT_APE
    "法术强度",     // SPT_SP
    "法术穿透",     // SPT_SPE
    "急速等级"      // SPT_HASTE
};

// --------------------------------------------------------------------------------------------------
// 无锁助手(调用者必须已持有 _mutex)
// --------------------------------------------------------------------------------------------------
// ⚠️ 返回类型**不能**写成 `StatPoints::StatPointsArray` —— `StatPointsArray` 是**命名空间级**的
//    `using` 别名(`StatPoints.h:193`, 在 `class StatPoints` 之前), 不是它的嵌套成员
//    ⇒ 加限定反而报 C2039"不是 StatPoints 的成员"。裸写 `StatPointsArray` 才对。
StatPointsArray& StatPoints::EnsurePoints(ObjectGuid guid)
{
    return _states[guid];
}

// 13 个数拍成 "n0 n1 ... n12 "(末项后**带**尾随空格 —— 旧核心 `oss << x << " "` 逐字如此)。
std::string StatPoints::Pack(StatPointsArray const& points)
{
    std::ostringstream oss;

    for (uint32 point : points)
        oss << point << " ";

    return oss.str();
}

void StatPoints::Unpack(std::string const& data, StatPointsArray& points)
{
    points.fill(0);

    std::vector<std::string> const tokens = SplitStr(data, " ");

    // ★ 已修复的旧核心缺陷 (a): 旧写法是 `for (i = 0; i < v.size(); i++) stat_points[i] = ...`
    //   —— `v` 来自数据库串, 段数 > 13 时就是**越界写**(数组只有 13 项)。这里夹取到 13。
    for (size_t i = 0; i < tokens.size() && i < MAX_STAT_POINTS_TYPE; ++i)
        points[i] = uint32(atoi(tokens[i].c_str()));
}

// --------------------------------------------------------------------------------------------------
// 数据加载(旧 DataLoader.cpp:228)
// --------------------------------------------------------------------------------------------------
void StatPoints::Load()
{
    std::array<uint32, MAX_STAT_POINTS_TYPE> muil{};

    // 旧核心双分支: 中文 `__斗气`(12 个 `每点增加*` 列) / 英文 `_stat_points`。
    // 线上跑 CONFIG_ZHCN_DB = true ⇒ 中文分支是线上真实表名(CONVENTIONS.md §4.5), 沿用。
    // 旧核心只 `Fetch()` 一行(不循环) ⇒ 照抄: 表配了多行也只有第一行生效。
    if (QueryResult result = WorldDatabase.Query(
            "SELECT `每点增加耐力`,`每点增加敏捷`,`每点增加力量`,`每点增加智力`,`每点增加精神`,"
            "`每点增加命中等级`,`每点增加爆击等级`,`每点增加攻击强度`,`每点增加护甲穿透`,"
            "`每点增加法术强度`,`每点增加法术穿透`,`每点增加急速等级` FROM `__斗气`"))
    {
        Field* fields = result->Fetch();

        // 旧核心: `for (i = 1; i < MAX; i++) stat_muil[i] = fields[i - 1].GetUInt32();`
        //   ⇒ 列序必须与 StatPointsTypes 的 1..12 一一对应(耐力/敏捷/力量/智力/精神/命中/
        //     爆击/攻强/甲穿/法强/法穿/急速), stat_muil[0] 恒为 0。
        for (uint32 i = 1; i < STAT_POINTS_TYPE_COUNT; ++i)
            muil[i] = fields[i - 1].Get<uint32>();
    }

    uint32 configured = 0;
    {
        std::lock_guard<std::recursive_mutex> guard(_mutex);
        _muil = muil;

        for (uint32 i = 1; i < STAT_POINTS_TYPE_COUNT; ++i)
        {
            if (_muil[i] > 0)
                ++configured;
        }
    }

    LOG_INFO("server.loading", ">> 已装载斗气配置: {} / {} 项属性倍率生效(其余为 0, 菜单里不显示)。",
             configured, uint32(STAT_POINTS_TYPE_COUNT - 1));
}

// --------------------------------------------------------------------------------------------------
// 玩家数据(旧 StatPoints::LoadPlayerData)
// --------------------------------------------------------------------------------------------------
void StatPoints::LoadPlayerData(Player* player)
{
    if (!player)
        return;

    StatPointsArray points{};
    points.fill(0);

    if (QueryResult result = CharacterDatabase.Query(
            "SELECT `点数数据` FROM `_斗气` WHERE `角色GUID` = {}", player->GetGUID().GetCounter()))
    {
        std::string const data = result->Fetch()[0].Get<std::string>();

        // 旧核心: `if (str.empty()) return;` —— 空串时保持"全 0"的默认状态。
        if (!data.empty())
            Unpack(data, points);
    }

    {
        std::lock_guard<std::recursive_mutex> guard(_mutex);
        EnsurePoints(player->GetGUID()) = points;
    }
}

// --------------------------------------------------------------------------------------------------
// 落库(旧 StatPoints::UpdateDB(Player*))
// --------------------------------------------------------------------------------------------------
void StatPoints::UpdateDB(Player* player)
{
    if (!player)
        return;

    std::string data;
    {
        std::lock_guard<std::recursive_mutex> guard(_mutex);
        data = Pack(EnsurePoints(player->GetGUID()));
    }

    // 旧核心是 `UPDATE characters SET stat_points = '%s' WHERE guid = %d`;
    // 新表 `_斗气` 主键 = 角色GUID ⇒ 用 REPLACE INTO 一步 upsert(与序位 36 的两张表同款)。
    // ⚠️ `点数数据` 是本模块自己 `Pack()` 出来的"数字 + 空格"串, 不含任何外部输入,
    //    故这里直接拼进 SQL 是安全的(CharacterDatabase.Execute 不做转义)。
    CharacterDatabase.Execute("REPLACE INTO `_斗气` (`角色GUID`, `点数数据`) VALUES ({}, '{}')",
                              player->GetGUID().GetCounter(), data);
}

// --------------------------------------------------------------------------------------------------
// 离线落库(旧 StatPoints::UpdateDB(uint32 guid, uint32 statPoint))
// --------------------------------------------------------------------------------------------------
void StatPoints::UpdateDB(uint32 guid, uint32 statPoint)
{
    StatPointsArray points{};
    points.fill(0);

    // ★ 已修复的旧核心缺陷 (b): 旧写法在"查不到行 / 列为空串"时直接 `return`
    //   ⇒ 斗气点**静默丢失**。旧核心的源表 `characters` 对每个角色必有行, 所以这条 `return`
    //   在线上只在"列为空串"时命中(那也是丢); 本模块改用模块自管表后, 从未登录过的角色
    //   **根本没有行** ⇒ 照搬就会让离线邮件奖励永久丢失。改为"读不到就按全 0 起步并 INSERT"。
    if (QueryResult result = CharacterDatabase.Query(
            "SELECT `点数数据` FROM `_斗气` WHERE `角色GUID` = {}", guid))
    {
        std::string const data = result->Fetch()[0].Get<std::string>();

        if (!data.empty())
            Unpack(data, points);
    }

    points[SPT_TOTLAL] += statPoint;

    CharacterDatabase.Execute("REPLACE INTO `_斗气` (`角色GUID`, `点数数据`) VALUES ({}, '{}')",
                              guid, Pack(points));
}

// --------------------------------------------------------------------------------------------------
// 施加 / 摘除属性加成(旧 StatPoints::Apply)
// --------------------------------------------------------------------------------------------------
void StatPoints::ApplyBonus(Player* player, StatPointsArray const& points,
                            std::array<uint32, MAX_STAT_POINTS_TYPE> const& muil, bool apply) const
{
    // 旧核心的算法一字未改: 点数 × 倍率(两者都是 uint32, 先做无符号乘法再转 float / int32)。
    // 敏捷
    float const agility = float(points[SPT_AGILITY] * muil[SPT_AGILITY]);
    player->HandleStatFlatModifier(UNIT_MOD_STAT_AGILITY, TOTAL_VALUE, agility, apply);
    player->UpdateStatBuffMod(STAT_AGILITY);
    // 力量
    float const strength = float(points[SPT_STRENGTH] * muil[SPT_STRENGTH]);
    player->HandleStatFlatModifier(UNIT_MOD_STAT_STRENGTH, TOTAL_VALUE, strength, apply);
    player->UpdateStatBuffMod(STAT_STRENGTH);
    // 智力
    float const intellect = float(points[SPT_INTELLECT] * muil[SPT_INTELLECT]);
    player->HandleStatFlatModifier(UNIT_MOD_STAT_INTELLECT, TOTAL_VALUE, intellect, apply);
    player->UpdateStatBuffMod(STAT_INTELLECT);
    // 精神
    float const spirit = float(points[SPT_SPIRIT] * muil[SPT_SPIRIT]);
    player->HandleStatFlatModifier(UNIT_MOD_STAT_SPIRIT, TOTAL_VALUE, spirit, apply);
    player->UpdateStatBuffMod(STAT_SPIRIT);
    // 耐力
    float const stamina = float(points[SPT_STMAMINA] * muil[SPT_STMAMINA]);
    player->HandleStatFlatModifier(UNIT_MOD_STAT_STAMINA, TOTAL_VALUE, stamina, apply);
    player->UpdateStatBuffMod(STAT_STAMINA);
    // 命中
    int32 const hit = int32(points[SPT_HIT] * muil[SPT_HIT]);
    player->ApplyRatingMod(CR_HIT_MELEE, hit, apply);
    player->ApplyRatingMod(CR_HIT_RANGED, hit, apply);
    player->ApplyRatingMod(CR_HIT_SPELL, hit, apply);
    // 暴击
    int32 const crit = int32(points[SPT_CRIT] * muil[SPT_CRIT]);
    player->ApplyRatingMod(CR_CRIT_MELEE, crit, apply);
    player->ApplyRatingMod(CR_CRIT_RANGED, crit, apply);
    player->ApplyRatingMod(CR_CRIT_SPELL, crit, apply);
    // 急速
    int32 const haste = int32(points[SPT_HASTE] * muil[SPT_HASTE]);
    player->ApplyRatingMod(CR_HASTE_MELEE, haste, apply);
    player->ApplyRatingMod(CR_HASTE_RANGED, haste, apply);
    player->ApplyRatingMod(CR_HASTE_SPELL, haste, apply);
    // 攻强
    float const ap = float(points[SPT_AP] * muil[SPT_AP]);
    player->HandleStatFlatModifier(UNIT_MOD_ATTACK_POWER, TOTAL_VALUE, ap, apply);
    player->HandleStatFlatModifier(UNIT_MOD_ATTACK_POWER_RANGED, TOTAL_VALUE, ap, apply);
    // 甲穿
    int32 const ape = int32(points[SPT_APE] * muil[SPT_APE]);
    player->ApplyRatingMod(CR_ARMOR_PENETRATION, ape, apply);
    // 法强
    int32 const sp = int32(points[SPT_SP] * muil[SPT_SP]);
    player->ApplySpellPowerBonus(sp, apply);
    // 法穿
    int32 const spe = int32(points[SPT_SPE] * muil[SPT_SPE]);
    player->ApplySpellPenetrationBonus(spe, apply);

    // 与序位 36 Talisman::AddTalismanValue 同款: 改完统一重算一次。
    player->UpdateAllStats();
}

void StatPoints::Apply(Player* player, bool apply)
{
    if (!player)
        return;

    StatPointsArray points{};
    points.fill(0);
    std::array<uint32, MAX_STAT_POINTS_TYPE> muil{};

    {
        std::lock_guard<std::recursive_mutex> guard(_mutex);
        muil = _muil;

        auto const itr = _states.find(player->GetGUID());
        if (itr != _states.end())
            points = itr->second;
    }

    // 旧核心此处的 `player->stat_points[i]` 全为 0 ⇒ 所有加成都是 0 ⇒ 空操作(逐项判 !amount)。
    // 施加属性要在锁外做: HandleStatFlatModifier -> UpdateAllStats 会走一遍完整的属性重算。
    ApplyBonus(player, points, muil, apply);
}

// --------------------------------------------------------------------------------------------------
// 重置(旧 StatPoints::ResetPoints)
// --------------------------------------------------------------------------------------------------
void StatPoints::ResetPoints(Player* player)
{
    if (!player)
        return;

    {
        std::lock_guard<std::recursive_mutex> guard(_mutex);

        StatPointsArray& points = EnsurePoints(player->GetGUID());

        Apply(player, false);

        // ★ 已修复的旧核心缺陷 (c): 旧循环从 `SPT_TOTLAL`(= 0)开始 ⇒ 第一轮执行
        //   `points[0] += points[0]`(翻倍)紧接着 `points[0] = 0` ⇒ **未分配的剩余点数被清零**。
        //   "重置"的语义是把已分配的点数还回池子, 不可能有意没收未分配的点; 且"先翻倍再清零"
        //   是典型的起始下标写漏。改为从 `SPT_TOTLAL + 1` 开始 ⇒ 结束后
        //   `points[0] = 原剩余 + 原已分配之和`(与"洗点"的预期一致)。
        for (uint32 i = SPT_TOTLAL + 1; i < STAT_POINTS_TYPE_COUNT; ++i)
        {
            points[SPT_TOTLAL] += points[i];
            points[i] = 0;
        }

        Apply(player, true);
    }

    UpdateDB(player);
}

// --------------------------------------------------------------------------------------------------
// gossip 菜单(旧 StatPoints::AddGosip)
//
// 旧签名是 `AddGosip(Player* player, Object* obj)`, 函数体里有
//   `if (obj->ToCreature()) SEND_GOSSIP_MENU(obj->GetEntry(), ...) else SEND_GOSSIP_MENU(DEFAULT...)`
// 的两分支。旧核心唯一的两个调用点(NPCStatPoints 的 OnGossipHello / OnGossipSelect)
// 传的都是 `Creature*` ⇒ 这里直接收 `Creature*`, 那条 else 分支是死路径, 不搬。
// --------------------------------------------------------------------------------------------------
void StatPoints::AddGosip(Player* player, Creature* creature)
{
    if (!player || !creature)
        return;

    StatPointsArray points{};
    points.fill(0);
    std::array<uint32, MAX_STAT_POINTS_TYPE> muil{};

    {
        std::lock_guard<std::recursive_mutex> guard(_mutex);
        muil = _muil;

        auto const itr = _states.find(player->GetGUID());
        if (itr != _states.end())
            points = itr->second;
    }

    // 剩余点数(旧核心第 0 条, 固定 sender = GOSSIP_SENDER_MAIN, 点击即重新刷菜单)
    AddGossipItemFor(player, GOSSIP_ICON_CHAT,
                     Acore::StringFormat("- {} 点数", points[SPT_TOTLAL]),
                     GOSSIP_SENDER_MAIN, GOSSIP_ACTION_INFO_DEF);

    // 12 条属性: sender = GOSSIP_SENDER_MAIN + N, 只显示"每点增加 N > 0"的项(旧核心逐字如此)。
    // ⚠️ 这里的 N 与 `STAT_POINTS_ID_TO_TYPE` 是**同一张表**(见 .h 的映射表), 不能写成裸枚举。
    for (uint32 id = 1; id < STAT_POINTS_TYPE_COUNT; ++id)
    {
        StatPointsTypes const type = STAT_POINTS_ID_TO_TYPE[id];

        if (muil[type] == 0)
            continue;

        AddGossipItemFor(player, GOSSIP_ICON_CHAT,
                         Acore::StringFormat("+ {} {}", points[type], STAT_POINTS_TYPE_NAME[type]),
                         uint32(GOSSIP_SENDER_MAIN) + id, GOSSIP_ACTION_INFO_DEF);
    }

    SendGossipMenuFor(player, creature->GetEntry(), creature->GetGUID());
}

// --------------------------------------------------------------------------------------------------
// 加点(旧 StatPoints::AddPoints)
// --------------------------------------------------------------------------------------------------
void StatPoints::AddPoints(Player* player, uint32 sender)
{
    if (!player)
        return;

    // sender = GOSSIP_SENDER_MAIN + id ⇒ id ∈ [1, 12]; 越界(重放包 / 旧菜单残留)直接忽略。
    // (旧核心靠 switch 的 default 兜住; 这里显式判区间, 语义相同。)
    uint32 const senderMain = uint32(GOSSIP_SENDER_MAIN);

    if (sender <= senderMain || sender >= senderMain + STAT_POINTS_TYPE_COUNT)
        return;

    uint32 const id = sender - senderMain;
    StatPointsTypes const type = STAT_POINTS_ID_TO_TYPE[id];

    bool insufficient = false;

    {
        std::lock_guard<std::recursive_mutex> guard(_mutex);

        StatPointsArray& points = EnsurePoints(player->GetGUID());

        if (points[SPT_TOTLAL] < 1)
            insufficient = true;
        else
        {
            Apply(player, false);
            points[type] += 1;
            points[SPT_TOTLAL] -= 1;
            Apply(player, true);
        }
    }

    // 旧核心: `SendNotification("点数不足！") + CLOSE_GOSSIP_MENU()`, 然后 return。
    // (提示 / 关菜单放到锁外, 与"临界区只放读改写"的纪律一致。)
    if (insufficient)
    {
        ChatHandler(player->GetSession()).SendNotification(std::string_view("点数不足！"));
        CloseGossipMenuFor(player);
        return;
    }

    UpdateDB(player);
    CloseGossipMenuFor(player);
}

// --------------------------------------------------------------------------------------------------
// addon 面板(旧 StatPoints::OpenPanel)
// --------------------------------------------------------------------------------------------------
void StatPoints::OpenPanel(Player* player)
{
    if (!player)
        return;

    StatPointsArray points{};
    points.fill(0);
    std::array<uint32, MAX_STAT_POINTS_TYPE> muil{};

    {
        std::lock_guard<std::recursive_mutex> guard(_mutex);
        muil = _muil;

        auto const itr = _states.find(player->GetGUID());
        if (itr != _states.end())
            points = itr->second;
    }

    // 旧核心: `<剩余点数>-斗气点数#` 然后每项 `<已获得值>:<id>:<名称>-`
    std::ostringstream oss;
    oss << points[SPT_TOTLAL] << "-斗气点数" << "#";

    for (uint32 id = 1; id < STAT_POINTS_TYPE_COUNT; ++id)
    {
        StatPointsTypes const type = STAT_POINTS_ID_TO_TYPE[id];

        if (muil[type] == 0)
            continue;

        oss << muil[type] * points[type] << ":" << id << ":" << STAT_POINTS_TYPE_NAME[type] << "-";
    }

    sGCAddon->SendPacketTo(player, "GC_S_STATPOINTS", oss.str());
}

// --------------------------------------------------------------------------------------------------
// addon 加点 / 减点(旧 StatPoints::Ins / Des)
// --------------------------------------------------------------------------------------------------
void StatPoints::Ins(Player* player, uint32 id)
{
    if (!player || id == 0 || id >= STAT_POINTS_TYPE_COUNT)
        return;

    StatPointsTypes const type = STAT_POINTS_ID_TO_TYPE[id];

    {
        std::lock_guard<std::recursive_mutex> guard(_mutex);

        StatPointsArray& points = EnsurePoints(player->GetGUID());

        if (points[SPT_TOTLAL] < 1)
            return;

        Apply(player, false);
        points[type] += 1;
        points[SPT_TOTLAL] -= 1;
        Apply(player, true);
    }

    UpdateDB(player);
    OpenPanel(player);
}

void StatPoints::Des(Player* player, uint32 id)
{
    if (!player || id == 0 || id >= STAT_POINTS_TYPE_COUNT)
        return;

    StatPointsTypes const type = STAT_POINTS_ID_TO_TYPE[id];

    {
        std::lock_guard<std::recursive_mutex> guard(_mutex);

        StatPointsArray& points = EnsurePoints(player->GetGUID());

        // 旧核心: 减不动(< 1)就 break, 但后面的 Apply(true) + UpdateDB + OpenPanel 照常执行
        // ⇒ 这里保持同样的"空转"行为。
        Apply(player, false);

        if (points[type] >= 1)
        {
            points[type] -= 1;
            points[SPT_TOTLAL] += 1;
        }

        Apply(player, true);
    }

    UpdateDB(player);
    OpenPanel(player);
}

// --------------------------------------------------------------------------------------------------
// 状态生命周期(新架构新增 —— 旧核心挂在 Player 字段上, 无需显式管理)
// --------------------------------------------------------------------------------------------------
void StatPoints::OnLogin(Player* player)
{
    if (!player)
        return;

    LoadPlayerData(player);
    Apply(player, true);
}

void StatPoints::OnLogout(Player* player)
{
    if (!player)
        return;

    UpdateDB(player);

    {
        std::lock_guard<std::recursive_mutex> guard(_mutex);
        _states.erase(player->GetGUID());
    }
}

uint32 StatPoints::GetTotalPoints(Player* player) const
{
    if (!player)
        return 0;

    std::lock_guard<std::recursive_mutex> guard(_mutex);

    auto const itr = _states.find(player->GetGUID());
    return itr != _states.end() ? itr->second[SPT_TOTLAL] : 0;
}

// 玩家**持有**的斗气点总数 —— 旧 `CustomCommand.cpp:1406-1411` 的 `total`:
//     `for (i = 0; i < MAX_STAT_POINTS_TYPE; i++) total += target->stat_points[i];`
// 即"未分配池 + 已分配到 12 个属性的点数", 与只返回索引 0 的 `GetTotalPoints` 区分开。
uint32 StatPoints::GetOwnedPoints(Player* player) const
{
    if (!player)
        return 0;

    std::lock_guard<std::recursive_mutex> guard(_mutex);

    auto const itr = _states.find(player->GetGUID());
    if (itr == _states.end())
        return 0;

    uint32 total = 0;
    for (uint32 point : itr->second)
        total += point;

    return total;
}

// --------------------------------------------------------------------------------------------------
// GM 命令入口(新架构新增 —— 对应旧 `CustomCommand.cpp:1388-1433 HandleAddStatPointCommand`)
//
// 与上面 `AddStatPoints` 的**语义差别**(旧核心本来就有两条路径, 不要合并):
//   `AddStatPoints`(奖励路径)      : `if (total < ST_SPS_LIMIT) points[TOTLAL] += amount;`
//                                    ⇒ 未达上限时**整笔**加, 可以越过上限;
//   `AddStatPointsCapped`(命令路径): 先把 amount **钳**到"上限 - 当前总数", 再落库
//                                    ⇒ 永不越限; 钳完 <= 0 则一点不加、也不写库。
//
// ⚠️ 上限比较逐字保留旧命令的**无符号**口径: 旧代码是
//      `if (total >= sSwitch->GetValue(ST_SPS_LIMIT))`(uint32 total vs int32 上限)
//    ⇒ 上限配成负数时会被提升成巨大值 = "不设限"。照抄, 不要"顺手"改成有符号比较。
// --------------------------------------------------------------------------------------------------
uint32 StatPoints::AddStatPointsCapped(Player* player, int32 amount)
{
    if (!player || amount <= 0)
        return 0;

    uint32 added = 0;

    {
        std::lock_guard<std::recursive_mutex> guard(_mutex);

        StatPointsArray& points = EnsurePoints(player->GetGUID());

        uint32 total = 0;
        for (uint32 point : points)
            total += point;

        uint32 const limit = uint32(sSwitch->GetValue(ST_SPS_LIMIT));

        // 旧 `CustomCommand.cpp:1413-1417`:
        //     if (total + statpoint >= limit) { 提示"已达到最大值"; statpoint = limit - total; }
        //     if (statpoint <= 0) return false;
        int32 toAdd = amount;
        if (total + uint32(amount) >= limit)
            toAdd = int32(limit) - int32(total);

        if (toAdd <= 0)
            return 0;

        points[SPT_TOTLAL] += uint32(toAdd);
        added = uint32(toAdd);
    }

    // 旧命令在**加成功之后**无条件 `sStatPoints->UpdateDB(target)`。
    UpdateDB(player);

    return added;
}

// --------------------------------------------------------------------------------------------------
// 奖励入口(新架构新增 —— 对应旧 Reward.cpp:207-222 / :373-375)
// --------------------------------------------------------------------------------------------------
void StatPoints::AddStatPoints(Player* player, int32 amount)
{
    if (!player || amount <= 0)
        return;

    bool applied = false;

    {
        std::lock_guard<std::recursive_mutex> guard(_mutex);

        StatPointsArray& points = EnsurePoints(player->GetGUID());

        // 旧核心 Reward.cpp:209-214: `total = Σ stat_points[0..12]`, 再 `if (total < ST_SPS_LIMIT)`。
        // ⚠️ 旧核心是 **uint32 与 int32 比较** ⇒ int32 被提升为 uint32(负上限会变成巨大值,
        //    等价于"不设限")。照抄该比较, 不要"顺手"改成有符号比较。
        uint32 total = 0;
        for (uint32 point : points)
            total += point;

        if (total < uint32(sSwitch->GetValue(ST_SPS_LIMIT)))
        {
            points[SPT_TOTLAL] += uint32(amount);
            applied = true;
        }
    }

    // 旧核心的 `UpdateDB` 在 `total < limit` 分支**内部** ⇒ 顶满时不写库。照抄。
    if (applied)
        UpdateDB(player);
}

// --------------------------------------------------------------------------------------------------
// 注册到 framework
// --------------------------------------------------------------------------------------------------
void StatPoints::RegisterToGCAddon()
{
    // 旧 GCAddon.cpp:126-137 的 `GC_C_STATPOINTS` 分支, 逐行对应。
    // GCAddon::SplitStr 自带越界保护(`index >= vec.size()` 时回落到 index 0), 段数不足是安全的。
    sGCAddon->RegisterHandler("GC_C_STATPOINTS", [](Player* player, std::string const& msg) -> bool
    {
        uint32 const action = uint32(atoi(sGCAddon->SplitStr(msg, 1).c_str()));
        uint32 const id     = uint32(atoi(sGCAddon->SplitStr(msg, 2).c_str()));

        if (action == 0)
            sStatPoints->Ins(player, id);
        else if (action == 1)
            sStatPoints->Des(player, id);

        return true;
    }, "斗气");
}

void StatPoints::RegisterToMainFunc()
{
    // 旧 MainFunc.cpp:556 `case MF_STATPOINTS: sStatPoints->OpenPanel(pl); CloseMenu(pl); break;`
    //   新 MainFunc::DoAction 的 FuncType 分发走 `default:` -> m_handlers 注册表, 语义一致。
    sMF->RegisterHandler(MF_STATPOINTS,
        [](Player* pl, Object* /*obj*/, uint32 /*sender*/, uint32 /*action*/)
        {
            sStatPoints->OpenPanel(pl);
            sMF->CloseMenu(pl);
        }, "斗气");
}

void StatPoints::RegisterToReward()
{
    // 旧 Reward.cpp:207-222 在线发放(带上限校验 + UpdateDB)与 Reward.cpp:373 在线邮件发放。
    // ⚠️ framework 把两条在线路径合并到同一个 `m_statPointsRewarder` ⇒ 邮件路径也会受
    //    `ST_SPS_LIMIT` 约束(旧核心 MailRew 不做上限校验)—— 见 .h 的 [已知差异 C]。
    sRew->RegisterStatPointsRewarder([](Player* player, int32 amount)
    {
        sStatPoints->AddStatPoints(player, amount);
    });

    // 旧 Reward.cpp:375 `sStatPoints->UpdateDB(receiverGuidLow, statPoints)`(离线收件人)。
    sRew->RegisterStatPointsRewarderOffline([](uint32 guidLow, int32 amount)
    {
        if (amount > 0)
            sStatPoints->UpdateDB(guidLow, uint32(amount));
    });
}
