#include "MapMod.h"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <list>
#include <random>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "Chat.h"
#include "DBCEnums.h"
#include "DBCStores.h"
#include "DatabaseEnv.h"
#include "InstanceSaveMgr.h"
#include "Item.h"
#include "ItemTemplate.h"
#include "Log.h"
#include "Mail.h"
#include "Map.h"
#include "MapMgr.h"
#include "ObjectMgr.h"
#include "Player.h"
#include "QueryResult.h"
#include "Requirement.h"
#include "SharedDefines.h"
#include "SpellInfo.h"
#include "SpellMgr.h"
#include "WorldSession.h"

// ==================================================================================================
// 地图控制 (MapMod) —— 序位 43, 数据层 + 业务层
//
// 旧核心: xiaohuaiazcore/src/server/scripts/Custom/MapMod/MapMod.cpp(539 行)
//
// 与旧实现的差异(逐条对应 MapMod.h 文件头的 [已知差异] 与"跨批次待办"):
//   1) 生物属性不再写 Creature 的 `C_xxx` 字段, 改为填 `CreatureExtraModData` 交注册表;
//   2) 表名只保留中文分支(`_属性调整_地图`; 旧英文名 `_map` 不迁移);
//   3) `副本挑战等级` 由 **base 的中立注册表**提供(`sCF->GetMapChallengeLevel`, 序位 46 注册);
//      未注册时返回 0 ⇒ 关掉 Challenge 与迁移前行为一致(见 MapMod.h [已知差异 1]);
//   4) `是否加载原掉落` 不生效([已知差异 2]);
//   5) 进入地图的"确认弹窗"折叠为即时校验([已知差异 3]);
//   6) 本文件只管"业务", 钩子接线全在 MapModHooks.cpp。
// ==================================================================================================

namespace
{
    // 取 DBC 本地化名字。与序位 42 的 ResetInstance.cpp 同款加固:
    // 旧核心直接 `mapEntry->name[4]`(槽位 4 = zhCN), 而 DBCStorage 只填充**当前客户端语言**
    // 那一号槽位, 其余是 nullptr ⇒ 在 enUS 数据上开服时 `std::string(nullptr)` 是 UB(必崩)。
    char const* LocaleName(MapEntry const* entry)
    {
        if (!entry)
            return "";

        if (entry->name[4])
            return entry->name[4];

        return entry->name[0] ? entry->name[0] : "";
    }

    // 旧核心 `abs(*itr)` / `abs(atoi(*itr))`: 对 INT_MIN 是 UB。这里收窄到 int32 安全范围
    // (光环 ID 在线上都是几万以内的小正数, 收窄不可能改变任何可写入的合法值)。
    int32 SafeAbs(int32 v)
    {
        return v == INT32_MIN ? INT32_MAX : (v < 0 ? -v : v);
    }
}

// --------------------------------------------------------------------------------------------------
// 装载
// --------------------------------------------------------------------------------------------------
void MapMod::Load()
{
    std::lock_guard<std::mutex> guard(_dataMutex);
    LoadMapItems();
    LoadMapMods();
    LoadPlayerMods();
}

// `_地图装备控制`(地图装备控制表): 一行 = 一张地图 + 19 个装备部位的"可穿戴"布尔位
//
// ⚠️ 旧核心的 SELECT 里 `戒指` 与 `饰品` 各出现**两次**(用于 FINGER1/FINGER2、TRINKET1/TRINKET2),
//    即线上表只有一列 `戒指` 与一列 `饰品`, 被取出两遍。逐字保留(改列名会读不到线上表)。
//    也正因为列名重复, 这张表**不能**由本模块 `CREATE TABLE`(MySQL 不允许重名列)
//    ⇒ 登记在 sql/base/verify_exempt.txt 里, 沿用线上表、零迁移。
void MapMod::LoadMapItems()
{
    _mapItems.clear();

    if (QueryResult result = WorldDatabase.Query(
            "SELECT 头部,颈部,肩部,衬衣,胸部,腰部,腿部,靴子,手腕,手部,戒指,戒指,饰品,饰品,背部,主手,副手,远程,战袍,地图ID"
            " FROM `_地图装备控制`"))
    {
        do
        {
            Field* fields = result->Fetch();

            std::unordered_map<uint8, bool> slots;

            for (uint8 i = EQUIPMENT_SLOT_START; i < EQUIPMENT_SLOT_END; ++i)
                slots.insert(std::make_pair(i, fields[i].Get<bool>()));

            _mapItems.insert(std::make_pair(fields[19].Get<uint32>(), std::move(slots)));
        } while (result->NextRow());
    }
    else
    {
        // ⚠️ 更正(2026-09-22): 本分支**只在"表存在但 0 行"时才会走到**。
        //   表**不存在**时根本到不了这里 —— `MySQLConnection::_Query` 在 `mysql_query` 失败后调
        //   `_HandleMySQLErrno`, `ER_NO_SUCH_TABLE` 落到 `case ER_NO_SUCH_TABLE`
        //   (src/server/database/Database/MySQLConnection.cpp:628-635)
        //   ⇒ **LOG_FATAL + ABORT() 直接终止进程** ⇒ **worldserver 起不来**。
        //   ⇒ 本表**必须存在**(DDL 已于 2026-09-22 并入 `mod_zh_instance_world.sql`)。
        //   ★ 旧文案写的是"未找到 `_地图装备控制`", 会让人误以为"缺表也能开服" —— 那是错的:
        //     2026-09-22 实测就是缺这张表 ⇒ `[1146]` ⇒ ABORT ⇒ worldserver 起不来
        //     ⇒ 连带 authserver 报 `No valid realms specified`。
        LOG_INFO("server.loading", ">> `_地图装备控制` 表内无数据, 序位 43 的地图装备控制不生效。");
    }
}

// `_属性调整_地图`(35 列) —— 列序即"位置契约", 与 sql/base 的建表逐字一致
// (apps/verify_module.py 第 [6] 项双向核对)。
void MapMod::LoadMapMods()
{
    _mapMods.clear();

    if (QueryResult result = WorldDatabase.Query(
            //     0        1        2        3                4            5
            "SELECT 地图ID,地域ID,区域ID,进入需求模板ID,副本难度,怪物类型,"
            //     6      7        8                    9                10               11
            "等级,生命值,物理伤害值或倍率,法术伤害倍率,治疗效果倍率,减伤百分比,"
            //     12       13               14                15                16
            "抗性值,击杀奖励模板ID,击杀奖励几率,击杀是否全服提示,护甲值,"
            //     17               18          19                20
            "副本挑战等级,攻击间隔,击杀奖励法宝值,击杀奖励自定义等级值,"
            //     21                    22        23        24        25        26
            "离开副本后是否重置,掉落ID1,掉落ID2,掉落ID3,掉落ID4,掉落ID5,"
            //     27      28              29            30                    31
            "光环组,随机光环数,生命值倍率,队伍击杀奖励模板ID,队伍击杀奖励倍率,"
            //     32                33              34
            "击杀召唤物体ID,是否加载原掉落,随机技能组模板ID FROM `_属性调整_地图`"))
    {
        do
        {
            Field* fields = result->Fetch();

            MapModTemplate row;
            row.map             = fields[0].Get<uint32>();
            row.area            = fields[1].Get<uint32>();  // 地域ID(见头文件: 旧核心命名与 WoW 相反)
            row.zone            = fields[2].Get<uint32>();  // 区域ID(同上)
            row.reqId           = fields[3].Get<uint32>();
            row.diff            = fields[4].Get<uint32>();
            row.modType         = fields[5].Get<uint32>();
            row.level           = fields[6].Get<uint8>();
            row.health          = fields[7].Get<uint32>();
            row.meleeDmg        = fields[8].Get<float>();
            row.spellDmgMod     = fields[9].Get<float>();
            row.healMod         = fields[10].Get<float>();
            row.reduceDmgPct    = fields[11].Get<float>();
            row.resistance      = fields[12].Get<int32>();
            row.killRewId       = fields[13].Get<uint32>();
            row.killRewChance   = fields[14].Get<float>();
            row.killAnnounce    = fields[15].Get<bool>();
            row.armor           = fields[16].Get<int32>();
            row.challengeLv     = fields[17].Get<uint32>();
            row.attackTime      = fields[18].Get<uint32>();
            row.addTalismanValue = fields[19].Get<int32>();
            row.addRankValue    = fields[20].Get<int32>();
            row.resetOnLeave    = fields[21].Get<bool>();

            for (uint8 i = 0; i < MAP_MOD_LOOT_COUNT; ++i)
                row.lootId[i] = fields[22 + i].Get<uint32>();

            // 光环组: `#` 分隔; 正数 = 固定光环, 负数 = 随机池成员(旧 SetMod 里按符号分流)。
            // 旧核心只用 `#` 分隔后立即 `abs(atoi(...))` 校验"这个 ID 在 DBC 里存在", 不存在就丢;
            // 但**丢弃的是 abs 值**, 负号信息靠 `atoi` 的原始结果保留在 push_back 里 —— 逐字保留。
            // ⚠️ 新核心没有旧 fork 的 `Tokenizer` 类(mod-zh-base features.txt 里 Switch.cpp 有同款替换)
            //    ⇒ 用 mod-zh-base 的 `SplitStr`; 两者都跳过空段, 语义一致。
            for (std::string const& token : SplitStr(fields[27].Get<std::string>(), "#"))
            {
                int32 const auraId = int32(atoi(token.c_str()));

                if (sSpellMgr->GetSpellInfo(uint32(SafeAbs(auraId))))
                    row.auraVec.push_back(auraId);
            }

            row.randomAuraCount  = fields[28].Get<uint32>();
            row.hpMod            = fields[29].Get<float>();
            row.killGroupRewId   = fields[30].Get<uint32>();
            row.killGroupRewChance = fields[31].Get<float>();
            row.killRewGameObject = fields[32].Get<uint32>();
            row.srcLoot          = fields[33].Get<bool>();
            row.randSpellGroupId = fields[34].Get<uint32>();

            _mapMods.push_back(std::move(row));
        } while (result->NextRow());
    }
    else
        // ⚠️ 同 `LoadMapItems` 上方那段更正: 本分支**只在"表存在但 0 行"时**才会走到 —— 表不存在 ⇒
        //   `ER_NO_SUCH_TABLE` ⇒ `LOG_FATAL + ABORT()`(2026-09-22 定案) ⇒ **worldserver 起不来**。
        LOG_INFO("server.loading", ">> `_属性调整_地图` 表内无数据, 序位 43 MapMod 不生效。");

    LOG_INFO("server.loading", ">> 已装载 {} 条地图属性调整(序位 43)。", _mapMods.size());
}

// `_属性调整_地图_玩家`(4 列): 按 地图+难度 给玩家挂光环
void MapMod::LoadPlayerMods()
{
    _playerMods.clear();

    if (QueryResult result = WorldDatabase.Query(
            "SELECT 地图ID, 副本难度, 副本挑战等级, 获得光环组 FROM `_属性调整_地图_玩家`"))
    {
        do
        {
            Field* fields = result->Fetch();

            MapModPlayerTemplate row;
            row.map         = fields[0].Get<uint32>();
            row.diff        = fields[1].Get<uint8>();
            row.challengeLv = fields[2].Get<uint32>();

            for (std::string const& token : SplitStr(fields[3].Get<std::string>(), " "))
                row.auraVec.push_back(uint32(atol(token.c_str())));

            _playerMods.push_back(std::move(row));
        } while (result->NextRow());
    }
    else
        // ⚠️ 同 `LoadMapItems` 上方那段更正: 本分支**只在"表存在但 0 行"时**才会走到 —— 表不存在 ⇒
        //   `ER_NO_SUCH_TABLE` ⇒ `LOG_FATAL + ABORT()`(2026-09-22 定案) ⇒ **worldserver 起不来**。
        LOG_INFO("server.loading", ">> `_属性调整_地图_玩家` 表内无数据, 序位 43 的地图光环不生效。");
}

// --------------------------------------------------------------------------------------------------
// 跨模块接缝注册(旧核心是"直接写 Creature 字段 / 直接调 sMapMod"), 详见 MapMod.h 文件头
// --------------------------------------------------------------------------------------------------
void MapMod::RegisterProviders()
{
    // (1) 地图级生物属性 —— combat 序位 26 CreatureMod 在"生物级配置没命中"时来问
    sCF->RegisterCreatureExtraModProvider([](Creature* creature, CreatureExtraModData& out) -> bool
    {
        return sMapMod->SetMod(creature, out);
    });

    // (3) 地图进入资格复检 —— chars 序位 40 Rank 在"升级后 / 登录装载后"来调
    sCF->RegisterMapEnterChecker([](Player* player)
    {
        sMapMod->OnEnterMap(player);
    });

    // (2) AreaTriggerHandler 是**给别人抢占用的**槽位(见 MapMod.h [已知差异 4]):
    //     本模块自己是兜底方, 不注册。
}

// --------------------------------------------------------------------------------------------------
// 地图级生物属性(旧 MapMod::SetMod)
// --------------------------------------------------------------------------------------------------
bool MapMod::SetMod(Creature* creature, CreatureExtraModData& out)
{
    if (!creature || !creature->GetMap())
        return false;

    // 旧 SetMod 的排除项, 逐字保留: 1964(旧核心硬编码) / 守卫 / 猎人宠物 / 图腾
    if (creature->GetEntry() == 1964 || creature->IsGuardian() || creature->IsHunterPet() || creature->IsTotem())
        return false;

    uint32 const map  = creature->GetMapId();
    uint32 const zone = creature->GetZoneId();
    uint32 const area = creature->GetAreaId();
    uint32 const diff = uint32(creature->GetMap()->GetDifficulty());

    // 旧核心的 `creature->GetMap()->challengeLv` —— 新核心没有这个自定义字段, 改走 mod-zh-base 的
    // 中立注册表(由序位 46 Challenge 注册; 未注册时返回 0 ⇒ 关掉 Challenge = 回到迁移前行为)。
    // ⚠️ 取值必须在 `_dataMutex` **之外**: Challenge 内部还要取它自己的 `_stateMutex`,
    //    在锁内取就变成"两把锁嵌套"(house style: 绝不嵌套)。
    uint32 const challengeLv = sCF->GetMapChallengeLevel(creature->GetMap());

    uint32 modType = 0;
    if (creature->IsDungeonBoss() || creature->isWorldBoss())
        modType = 1;

    // 先取一份"命中的行"的拷贝, 再放锁 —— 临界区只做拷贝, 光环洗牌放到锁外。
    MapModTemplate hit;
    bool found = false;

    {
        std::lock_guard<std::mutex> guard(_dataMutex);

        for (MapModTemplate const& row : _mapMods)
        {
            // 旧核心那条又长又绕的复合条件, 按 `&&` 优先级拆成三个备选(逐项等价):
            //   (a) 整图命中   map == row.map && row.zone == 0 && row.area == 0
            //   (b) 区域命中   map == row.map && zone == row.zone && row.area == 0
            //   (c) 地域命中   map == row.map && zone == row.zone && area == row.area
            bool const hitRow = (map == row.map && row.zone == 0 && row.area == 0)
                             || (map == row.map && zone == row.zone && row.area == 0)
                             || (map == row.map && zone == row.zone && area == row.area);

            if (challengeLv != row.challengeLv || diff != row.diff || !hitRow)
                continue;

            // 普通怪物只吃 modType 0/2 的行; BOSS 只吃 1/2 的行(旧核心的两条 continue)
            if (modType == 0 && row.modType != 0 && row.modType != 2)
                continue;
            if (modType == 1 && row.modType != 1 && row.modType != 2)
                continue;

            hit = row;   // 整行覆盖: 旧核心命中即写满全部字段并 break
            found = true;
            break;
        }
    }

    if (!found)
        return false;

    out.level            = hit.level;
    out.health           = hit.health;
    out.hpMod            = hit.hpMod;
    out.meleeDmg         = hit.meleeDmg;
    out.spellDmgMod      = hit.spellDmgMod;
    out.healMod          = hit.healMod;
    out.reduceDmgPct     = hit.reduceDmgPct;
    out.resistance       = hit.resistance;
    out.armor            = hit.armor;
    out.srcLoot          = hit.srcLoot;
    out.killRewId        = hit.killRewId;
    out.killRewChance    = hit.killRewChance;
    out.killGroupRewId   = hit.killGroupRewId;
    out.killGroupRewChance = hit.killGroupRewChance;
    out.killAnnounce     = hit.killAnnounce;
    out.attackTime       = hit.attackTime;
    out.addTalismanValue = hit.addTalismanValue;
    out.addRankValue     = hit.addRankValue;
    out.killRewGameObject = hit.killRewGameObject;
    out.randSpellGroupId = hit.randSpellGroupId;
    out.randomAuraCount  = hit.randomAuraCount;

    for (uint8 i = 0; i < MAP_MOD_LOOT_COUNT; ++i)
        out.lootId[i] = hit.lootId[i];

    // 光环: 正数固定进, 负数进随机池; 随机池只保留 `随机光环数` 个(旧核心: 洗牌后从头 erase)
    std::vector<int32> randomPool;

    for (int32 const auraId : hit.auraVec)
        if (auraId > 0)
            out.auraVec.push_back(auraId);
        else
            randomPool.push_back(SafeAbs(auraId));

    if (!randomPool.empty())
    {
        int32 const delCount = int32(randomPool.size()) - int32(hit.randomAuraCount);

        // 旧核心在循环内**反复构造** generator(每次重新播种), 属噪音, 不影响"随机挑几个"的语义
        // ⇒ 这里统一用一个 mt19937(见 .cpp 顶部注释: 行为等价, 仅去掉重复播种)。
        std::mt19937 rng(std::random_device{}());

        for (int32 i = 0; i < delCount; ++i)
        {
            if (randomPool.empty())
                break;

            std::shuffle(randomPool.begin(), randomPool.end(), rng);
            randomPool.erase(randomPool.begin());
        }
    }

    for (int32 const auraId : randomPool)
        out.auraVec.push_back(auraId);

    return true;
}

// --------------------------------------------------------------------------------------------------
// 进入需求(旧 OnEnterMap / OnEnterZone / OnEnterArea)
// --------------------------------------------------------------------------------------------------
bool MapMod::OnEnterMap(Player* player)
{
    if (!player || !player->GetMap())
        return true;

    uint32 const map = player->GetMapId();
    uint32 const diff = uint32(player->GetMap()->GetDifficulty());
    // 旧核心的 `player->GetMap()->challengeLv` —— 改走 base 的中立注册表(说明见 ResolveTemplate)。
    // ⚠️ 取值在 `_dataMutex` **之外**(Challenge 内部要取它自己的 `_stateMutex`, 避免两把锁嵌套)。
    uint32 const challengeLv = sCF->GetMapChallengeLevel(player->GetMap());

    std::lock_guard<std::mutex> guard(_dataMutex);

    for (MapModTemplate const& row : _mapMods)
    {
        // 旧核心: 只认"整图行"(地域与区域都为 0)
        if (row.zone != 0 || row.area != 0)
            continue;
        if (diff != row.diff || challengeLv != row.challengeLv)
            continue;
        if (map != row.map)
            continue;

        if (sReq->Check(player, row.reqId))
        {
            sReq->Des(player, row.reqId);
            return true;
        }

        ChatHandler(player->GetSession()).SendNotification("{}", "你没有资格进入该地图！");
        player->TeleportTo(player->m_homebindMapId, player->m_homebindX, player->m_homebindY,
                           player->m_homebindZ, player->GetOrientation());
        return false;
    }

    return true;
}

bool MapMod::OnEnterZone(Player* player, uint32 zone)
{
    if (!player || !player->GetMap())
        return true;

    uint32 const diff = uint32(player->GetMap()->GetDifficulty());
    // 旧核心的 `player->GetMap()->challengeLv` —— 改走 base 的中立注册表(说明见 ResolveTemplate)。
    // ⚠️ 取值在 `_dataMutex` **之外**(Challenge 内部要取它自己的 `_stateMutex`, 避免两把锁嵌套)。
    uint32 const challengeLv = sCF->GetMapChallengeLevel(player->GetMap());

    std::lock_guard<std::mutex> guard(_dataMutex);

    for (MapModTemplate const& row : _mapMods)
    {
        // 旧核心: 地域必须为 0(即"到区域这一级"), 区域必须等于当前 zone
        if (row.area != 0)
            continue;
        if (diff != row.diff || challengeLv != row.challengeLv)
            continue;
        if (zone != row.zone)
            continue;

        if (sReq->Check(player, row.reqId))
        {
            sReq->Des(player, row.reqId);
            return true;
        }

        ChatHandler(player->GetSession()).SendNotification("{}", "你没有资格进入该地域！");
        player->TeleportTo(player->m_homebindMapId, player->m_homebindX, player->m_homebindY,
                           player->m_homebindZ, player->GetOrientation());
        return false;
    }

    return true;
}

bool MapMod::OnEnterArea(Player* player, uint32 area)
{
    if (!player || !player->GetMap())
        return true;

    uint32 const diff = uint32(player->GetMap()->GetDifficulty());
    // 旧核心的 `player->GetMap()->challengeLv` —— 改走 base 的中立注册表(说明见 ResolveTemplate)。
    // ⚠️ 取值在 `_dataMutex` **之外**(Challenge 内部要取它自己的 `_stateMutex`, 避免两把锁嵌套)。
    uint32 const challengeLv = sCF->GetMapChallengeLevel(player->GetMap());

    std::lock_guard<std::mutex> guard(_dataMutex);

    for (MapModTemplate const& row : _mapMods)
    {
        if (diff != row.diff || challengeLv != row.challengeLv)
            continue;
        if (area != row.area)
            continue;

        if (sReq->Check(player, row.reqId))
        {
            sReq->Des(player, row.reqId);
            return true;
        }

        ChatHandler(player->GetSession()).SendNotification("{}", "你没有资格进入该区域！");
        player->TeleportTo(player->m_homebindMapId, player->m_homebindX, player->m_homebindY,
                           player->m_homebindZ, player->GetOrientation());
        return false;
    }

    return true;
}

// --------------------------------------------------------------------------------------------------
// 离开副本后重置(旧 MapMod::ResetInstance)
//
// 与**序位 42** 的 `ResetIns::ResetInstance` 是**两个不同的函数**(那个带需求校验 + gossip 入口),
// 但收尾那段解绑逻辑同源 ⇒ 这里套用同样的两处修复与同一处本地化加固:
//   ★ 已修复的旧核心缺陷 (a): `save` 可能是空指针(旧写法在条件里直接 `save->GetDifficulty()`)。
//   ★ 已修复的旧核心缺陷 (b): 解绑难度传的是**入参 diff**(`-1` 时索引越界写), 改为容器下标 i。
//   ★ 本地化加固: `mapEntry->name[4]` 直取 zhCN, 见 LocaleName()。
// --------------------------------------------------------------------------------------------------
void MapMod::ResetInstance(Player* player, int32 diff, uint32 mapId)
{
    if (!player)
        return;

    MapEntry const* entry = sMapStore.LookupEntry(mapId);

    if (!entry)
        return;

    std::string text = LocaleName(entry);

    switch (diff)
    {
        case 1:
            text += entry->IsRaid() ? "[25]" : "[5H]";
            break;
        case 2:
            text += "[10H]";
            break;
        case 3:
            text += "[25H]";
            break;
        default:   // 0(普通) 与 -1(全难度) 都不加后缀(旧核心 case 0 是空实现)
            break;
    }

    text += " 已被重置";

    for (uint8 i = 0; i < MAX_DIFFICULTY; ++i)
    {
        // 旧核心传 `player->GetGUIDLow()`(uint32); 新签名收 ObjectGuid。
        BoundInstancesMap const& boundInstances =
            sInstanceSaveMgr->PlayerGetBoundInstances(player->GetGUID(), Difficulty(i));

        for (BoundInstancesMap::const_iterator itr = boundInstances.begin();
             itr != boundInstances.end();)
        {
            InstanceSave* save = itr->second.save;
            MapEntry const* mapEntry = sMapStore.LookupEntry(itr->first);

            if (mapEntry && save && itr->first != player->GetMapId() &&
                (!mapId || mapId == itr->first) &&
                (diff < 0 || diff == int32(save->GetDifficulty())))
            {
                ChatHandler(player->GetSession()).PSendSysMessage(text);
                sInstanceSaveMgr->PlayerUnbindInstance(player->GetGUID(), itr->first, Difficulty(i), true,
                                                       player);

                // 删除后从头重扫(unordered_map 迭代器失效, 旧核心靠重置 begin() 兜住)
                itr = boundInstances.begin();
            }
            else
                ++itr;
        }
    }
}

// --------------------------------------------------------------------------------------------------
// 区域触发器(旧 MapMod::PopOrTele)
//
// 新落点与旧核心的差异见 MapMod.h [已知差异 3] / [已知差异 4]。
// 返回值: true = 已接管(核心不要再走它自己的默认传送); false = 交回核心原生流程。
// --------------------------------------------------------------------------------------------------
bool MapMod::PopOrTele(Player* player, uint32 triggerId)
{
    if (!player)
        return false;

    AreaTriggerTeleport const* at = sObjectMgr->GetAreaTriggerTeleport(triggerId);

    if (!at)
        return false;

    // 找目标地图的进入需求。旧核心的判据: 只认"整图行"(地域与区域都为 0), 且取**最后一个**命中行
    // (旧代码在循环里直接覆盖 reqId, 没有 break) —— 逐字保留这个"后命中者胜"的语义。
    uint32 reqId = 0;

    {
        std::lock_guard<std::mutex> guard(_dataMutex);

        for (MapModTemplate const& row : _mapMods)
            if (at->target_mapId == row.map && row.zone == 0 && row.area == 0)
                if (row.reqId > 0)
                    reqId = row.reqId;
    }

    // 没配需求 ⇒ 交回核心原生流程。核心那条默认传送与旧 PopOrTele 的 `TeleportTo(...)` 参数一致
    // (target_mapId/X/Y/Z/Orientation + TELE_TO_NOT_LEAVE_TRANSPORT), 且额外带上了"不能进入时的
    // 复活逻辑", 故这里返回 false 是**严格更好**的等价实现(见文件头 [已知差异 3])。
    if (reqId == 0)
        return false;

    // 目标地图进不去 ⇒ 同样交回核心(核心会走它自己的拒绝分支, 含"尸体在目标图时先复活")。
    if (sMapMgr->PlayerCannotEnter(at->target_mapId, player, false) != Map::CAN_ENTER)
        return false;

    // 旧核心此处 `sCF->SendAcceptOrCancel(player, 994, ...)` 弹确认框并记下
    // `player->enter_map_at/enter_map_req`, 靠 994 分派在"确认后"再做下面这段。
    // 迁移铁律 4: 不复用旧 CommonFunc 的假 gossip 面板 + menuId 核心分派 ⇒ 折叠为一次即时校验。
    if (sReq->Check(player, reqId))
    {
        sReq->Des(player, reqId);
        player->TeleportTo(at->target_mapId, at->target_X, at->target_Y, at->target_Z,
                           at->target_Orientation, TELE_TO_NOT_LEAVE_TRANSPORT);
    }
    else
        ChatHandler(player->GetSession()).SendNotification("{}", "你没有资格进入该地图！");

    return true;
}

// --------------------------------------------------------------------------------------------------
// 地图装备控制
// --------------------------------------------------------------------------------------------------
void MapMod::RemoveItem(Player* player)
{
    if (!player)
        return;

    std::unordered_map<uint8, bool> slots;   // 拷贝一份, 放锁再用
    bool hasRow = false;

    {
        std::lock_guard<std::mutex> guard(_dataMutex);

        auto const itr = _mapItems.find(player->GetMapId());

        if (itr != _mapItems.end())
        {
            slots = itr->second;
            hasRow = true;
        }
    }

    if (!hasRow)
        return;

    CharacterDatabaseTransaction trans = CharacterDatabase.BeginTransaction();

    std::list<Item*> mailItems;

    for (uint8 i = EQUIPMENT_SLOT_START; i < EQUIPMENT_SLOT_END; ++i)
    {
        auto const x = slots.find(i);

        if (x == slots.end() || x->second)   // 没配 / 配了"可穿戴" ⇒ 不管
            continue;

        if (Item* pItem = player->GetItemByPos(INVENTORY_SLOT_BAG_0, i))
        {
            ItemPosCountVec dest;
            InventoryResult msg = player->CanStoreItem(NULL_BAG, NULL_SLOT, dest, pItem, false);

            if (msg == EQUIP_ERR_OK)
            {
                player->RemoveItem(INVENTORY_SLOT_BAG_0, i, true);
                player->StoreItem(dest, pItem, true);
            }
            else
            {
                player->MoveItemFromInventory(INVENTORY_SLOT_BAG_0, i, true);

                // ★ 已修复的旧核心缺陷 (c): 旧代码在这里**又声明了一个同名 `trans`**
                //    (`SQLTransaction trans = CharacterDatabase.BeginTransaction();`),
                //    遮蔽了函数开头那个 ⇒ 这两句落进一个**永不提交**的事务里, 靠
                //    `MailDraft::SendMailTo` 内部再存一遍才碰巧没出问题(两条库写入重复)。
                //    修复: 直接用外层 trans, 一次事务到底。回退: 把内层声明加回去。
                pItem->DeleteFromInventoryDB(trans);
                pItem->SaveToDB(trans);
                mailItems.push_back(pItem);
            }
        }
    }

    while (!mailItems.empty())
    {
        MailDraft draft("遗失的物品", "请收好你的物品");

        for (uint8 i = 0; !mailItems.empty() && i < MAX_MAIL_ITEMS; ++i)
        {
            draft.AddItem(mailItems.front());
            mailItems.pop_front();
        }

        // 新签名收 `MailReceiver const&` / `MailSender const&`(旧核心写的是 `player` + MailSender)。
        draft.SendMailTo(trans, MailReceiver(player), MailSender(player, MAIL_STATIONERY_GM),
                         MAIL_CHECK_MASK_COPIED);
    }

    player->UpdateTitansGrip();

    CharacterDatabase.CommitTransaction(trans);
}

bool MapMod::CanEquipItem(Player* player, uint8 slot, uint32 itemId) const
{
    if (!player || slot >= EQUIPMENT_SLOT_END)
        return true;

    // 全程持锁: 临界区只做两次哈希查找, 不回调任何外部代码(不会形成"持锁调别人"的环)
    std::lock_guard<std::mutex> guard(_dataMutex);

    auto const itr = _mapItems.find(player->GetMapId());

    if (itr == _mapItems.end())
        return true;

    // 旧核心: 这件装备自己声明了"属于本图" ⇒ 无条件放行(ItemTemplate::Map 是内核字段)
    if (ItemTemplate const* proto = sObjectMgr->GetItemTemplate(itemId))
        if (proto->Map == player->GetMapId())
            return true;

    auto const x = itr->second.find(slot);

    // ⚠️ 旧核心在此处直接 `x->second`(**没有判 find 失败**)。因为 `slot < EQUIPMENT_SLOT_END`
    //    且装载时 19 个部位都插满了 ⇒ `x` 必有效。这里保留原判据, 只补一个防御性判断
    //    (数据异常时按"可穿戴"处理, 与"这张图没配"同义)。
    return x == itr->second.end() || x->second;
}

// --------------------------------------------------------------------------------------------------
// 地图光环(旧 MapMod::ReApplyMapAura)
// --------------------------------------------------------------------------------------------------
void MapMod::ReApplyMapAura(Player* player)
{
    if (!player || !player->GetMap())
        return;

    std::vector<MapModPlayerTemplate> rows;

    {
        std::lock_guard<std::mutex> guard(_dataMutex);
        rows = _playerMods;
    }

    // 第一步: 把配置里出现过的**所有**光环从玩家身上摘掉(旧核心不看地图, 全摘)
    for (MapModPlayerTemplate const& row : rows)
        for (uint32 const auraId : row.auraVec)
            if (player->HasAura(auraId))
                player->RemoveAurasDueToSpell(auraId);

    // 第二步: 按 地图+难度+挑战等级 命中后重新挂上
    uint32 const mapId = player->GetMapId();
    uint32 const diff = uint32(player->GetMap()->GetDifficulty());
    // 旧核心的 `player->GetMap()->challengeLv` —— 改走 base 的中立注册表(说明见 ResolveTemplate)。
    // ⚠️ 取值在 `_dataMutex` **之外**(Challenge 内部要取它自己的 `_stateMutex`, 避免两把锁嵌套)。
    uint32 const challengeLv = sCF->GetMapChallengeLevel(player->GetMap());

    for (MapModPlayerTemplate const& row : rows)
        if (mapId == row.map && challengeLv == row.challengeLv && diff == uint32(row.diff))
            for (uint32 const auraId : row.auraVec)
                if (!player->HasAura(auraId))
                    player->AddAura(auraId, player);
}

// --------------------------------------------------------------------------------------------------
// 旧 MapModPlayerScript::OnMapChanged 的函数体
// --------------------------------------------------------------------------------------------------
void MapMod::OnPlayerMapChanged(Player* player)
{
    if (!player)
        return;

    ReApplyMapAura(player);
    RemoveItem(player);

    // [跨批次待办] 旧代码在这里还有两句, 都属 EquipmentManager(B6 序位 55):
    //     if (player->GetMap()) player->InitMapTempItems(player->GetMapId());
    //     sEM->Update(player, 0);
    // EquipmentManager 落地后在此补调(不要挪到别处 —— 旧核心就是在这个时机)。

    // ---- 离开副本后重置(ResetOnLeave)----
    // 旧核心读 `player->LastMap`(自定义字段, 在 `Player::TeleportTo` 里赋值 = 离开前那张图);
    // 新核心没有该字段 ⇒ 本模块自管"上一次所在的地图"(见 MapMod.h [已知差异 5])。
    //
    // ★ 挑战等级: 旧核心那三句是 `MapId = map->GetId(); Diff = map->GetDifficulty();
    //   ChallengeLv = map->challengeLv;`(旧 :511-513), 而 `map` 是**已经离开的那张图** ——
    //   新架构下它的 `Map*` 可能已销毁(实例卸载)⇒ 不能在循环里现取, 只能在**快照那一刻**
    //   把值抄进 `LastMapInfo`(字段语义见 MapMod.h)。取值在**任何锁之外**。
    Map* cur = player->GetMap();
    uint32 const curChallengeLv = cur ? sCF->GetMapChallengeLevel(cur) : 0;

    LastMapInfo prev;
    bool hasPrev = false;

    {
        std::lock_guard<std::mutex> guard(_stateMutex);

        auto const itr = _lastMap.find(player->GetGUID());

        if (itr != _lastMap.end())
        {
            prev = itr->second;
            hasPrev = true;
        }

        if (cur)
            _lastMap[player->GetGUID()] =
                LastMapInfo{ cur->GetId(), uint32(cur->GetDifficulty()), curChallengeLv, cur->IsDungeon() };
    }

    if (!hasPrev || !prev.isDungeon)
        return;

    bool needReset = false;

    {
        std::lock_guard<std::mutex> guard(_dataMutex);

        for (MapModTemplate const& row : _mapMods)
        {
            // 旧核心 :519 的完整判据 `ChallengeLv == MapModVec[i].ChallengeLv && Diff == ... && MapId == ...`
            // (**不看**地域/区域, 也不看怪物类型)。
            if (prev.challengeLv != row.challengeLv || prev.diff != row.diff || prev.mapId != row.map)
                continue;

            if (row.resetOnLeave)
            {
                needReset = true;
                break;
            }
        }
    }

    if (needReset)
        ResetInstance(player, int32(prev.diff), prev.mapId);
}

// --------------------------------------------------------------------------------------------------
// 旧 Player::UpdateZone 里那段 `if (m_zoneUpdateId != newZone) sMapMod->OnEnterZone(...)` 的等价外壳
//
// 新钩子 `OnPlayerUpdateZone(player, newZone, newArea)` **不给旧 zone**, 而它在核心里的调用点
// (PlayerUpdates.cpp:1297)是无条件的(UpdateZone 也可能被"同 zone 的强制刷新"调到, 例如
// MovementHandler.cpp:276 的传送落地) ⇒ 旧核心那个"真的换区才触发"的守卫必须由本模块自管。
// 否则每跳一次 tick 都会重新 `sReq->Check` + `sReq->Des`, 把需求重复扣掉。
// --------------------------------------------------------------------------------------------------
void MapMod::OnPlayerZoneChanged(Player* player, uint32 newZone)
{
    if (!player)
        return;

    {
        std::lock_guard<std::mutex> guard(_stateMutex);

        uint32& lastZone = _lastZone[player->GetGUID()];

        if (lastZone == newZone)
            return;

        lastZone = newZone;
    }

    OnEnterZone(player, newZone);
}

void MapMod::OnPlayerLogout(Player* player)
{
    if (!player)
        return;

    std::lock_guard<std::mutex> guard(_stateMutex);
    _lastZone.erase(player->GetGUID());
    _lastMap.erase(player->GetGUID());
}
