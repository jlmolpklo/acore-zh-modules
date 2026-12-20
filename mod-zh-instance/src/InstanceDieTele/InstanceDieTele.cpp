#include "InstanceDieTele.h"

#include "DatabaseEnv.h"
#include "Log.h"
#include "Map.h"
#include "Player.h"
#include "QueryResult.h"
#include "Scripts.h"        // sCustomScript->GetCoord(): framework 序位 12 已迁移的 `_模板_坐标`
#include "SharedDefines.h"  // TEAM_ALLIANCE

// ==================================================================================================
// 副本死亡传送 (InstanceDieTele) —— 序位 45, 数据层 + 业务层
//
// 旧核心: xiaohuaiazcore/src/server/scripts/Custom/Instance/InstanceDieTele.cpp(57 行)
//
// 与旧实现的差异(逐条对应 InstanceDieTele.h 文件头):
//   1) 坐标不再读全局 `PosMap`, 改走 framework 序位 12 的 `sCustomScript->GetCoord()`
//      —— 同一张 `_模板_坐标`, 只是装载方换成了它(见文件头 ★ 落点 2);
//   2) 表名只保留中文分支(`_副本_死亡传送`; 旧英文名 `_instance` 不迁移);
//   3) `是否唯一` 只有"装载 + 告警", 没有消费点(见文件头 [已知差异 1]);
//   4) 钩子接线全在 InstanceDieTeleHooks.cpp, 本文件只实现业务。
// ==================================================================================================

// --------------------------------------------------------------------------------------------------
// 装载(旧 DataLoader.cpp:241 sInstanceDieTele->Load())
//
// 旧核心:
//     InstanceDieTeleMap.clear();
//     QueryResult result = WorldDatabase.PQuery(sWorld->getBoolConfig(CONFIG_ZHCN_DB) ?
//         "SELECT 地图ID,联盟死亡传送坐标ID,部落死亡传送坐标ID,是否唯一 FROM _副本_死亡传送" :
//         "SELECT MapId,DieTelePos_A,DieTelePos_H,IsUnique FROM _instance");
//     if (!result) return;
//     ... InstanceDieTeleMap.insert(std::make_pair(MapId, Temp));
//
// 线上库跑在 CONFIG_ZHCN_DB = true 下 ⇒ 真实表名是中文那个, 本模块**只按中文名读写**
// (`_instance` 不迁移)。列序即"位置契约", 与 sql/base 的建表逐字一致
// (apps/verify_module.py 第 [6] 项双向核对)。
// --------------------------------------------------------------------------------------------------
void InstanceDieTele::Load()
{
    std::unordered_map<uint32, InstanceDieTeleTemplate> loaded;

    if (QueryResult result = WorldDatabase.Query(
            "SELECT 地图ID,联盟死亡传送坐标ID,部落死亡传送坐标ID,是否唯一 FROM `_副本_死亡传送`"))
    {
        do
        {
            Field* fields = result->Fetch();

            InstanceDieTeleTemplate temp;
            temp.DieTelePos_A = fields[1].Get<uint32>();
            temp.DieTelePos_H = fields[2].Get<uint32>();
            temp.Unique       = fields[3].Get<bool>();

            // 旧核心用 `insert`(而不是 `operator[]`)⇒ 同一地图ID重复时**第一行胜出**。逐字保留。
            loaded.insert(std::make_pair(fields[0].Get<uint32>(), temp));
        } while (result->NextRow());

        // ★ 见文件头 [已知差异 1]: `是否唯一` 在新核心**没有**消费点(旧核心的 5 个调用点全在
        //   核心函数里, 新核心既没有对应钩子也无法子类化 InstanceMap) ⇒ 主动打告警, 让这个
        //   功能缺口在开服日志里可见, 而不是静默地"配了等于没配"。
        for (auto const& entry : loaded)
            if (entry.second.Unique)
                LOG_WARN("server.loading",
                         ">> `_副本_死亡传送`.`是否唯一`=1 的地图 {} 在新核心**不生效**: "
                         "旧核心靠它跳过副本人数/队伍/进度检查并复用同一实例, 而新核心这几处"
                         "都在核心函数内、无可用钩子(见 features.txt 序位 45 [已知差异 1])。",
                         entry.first);

        LOG_INFO("server.loading", ">> 已装载副本死亡传送(序位 45): {} 条。", loaded.size());
    }
    else
        // ⚠️ 本分支**只在"表存在但 0 行"时**才会走到 —— 表**不存在**时 `MySQLConnection::_HandleMySQLErrno`
        //   对 `ER_NO_SUCH_TABLE` 会 `LOG_FATAL + ABORT()` **直接终止进程**(2026-09-22 定案) ⇒ worldserver 起不来。
        LOG_INFO("server.loading",
                 ">> `_副本_死亡传送` 表内无数据, 序位 45 的副本死亡传送不生效(维持核心默认墓地行为)。");

    // 与旧核心的 `clear() + 装入` 等价: 查不到表时也把旧内容换掉(旧核心 `clear()` 后直接 return)。
    // 真正的换入放在锁内, 装载(可能多次 DB 往返)放在锁外 —— 临界区只做一次 swap。
    std::lock_guard<std::mutex> guard(_dataMutex);
    _teleMap.swap(loaded);
}

// --------------------------------------------------------------------------------------------------
// 副本内死亡重定位(旧 Player.cpp:6211 sInstanceDieTele->Tele(this))
//
// 旧核心逐字:
//     if (!player->GetMap()->Instanceable())
//         return false;
//     uint32 posId = 0;
//     auto itr = InstanceDieTeleMap.find(player->GetMap()->GetId());
//     if (itr != InstanceDieTeleMap.end())
//         posId = player->GetTeamId() == TEAM_ALLIANCE ? itr->second.DieTelePos_A : itr->second.DieTelePos_H;
//     auto it = PosMap.find(posId);
//     if (it != PosMap.end())
//     {
//         player->TeleportTo(it->second.map, it->second.x, it->second.y, it->second.z, it->second.o);
//         player->ResurrectPlayer(1.0);
//         player->SpawnCorpseBones();
//         return true;
//     }
//     return false;
//
// 三处必须说明的点:
//   * 只判 `Instanceable()`, **不判**"该图在表里存在" —— 没命中时 `posId` 保持 0, 仍然去查坐标表
//     (见下 ⚠️)。逐字保留。
//   * 传送目标是**坐标行自己的 `地图ID`**, 不是玩家当前所在图 ⇒ 死亡传送可以跨图(与旧核心一致)。
//   * 三个动作的顺序 TeleportTo -> ResurrectPlayer -> SpawnCorpseBones **不得调换**(旧核心如此)。
// --------------------------------------------------------------------------------------------------
bool InstanceDieTele::Tele(Player* player)
{
    if (!player)
        return false;

    Map* map = player->GetMap();
    if (!map || !map->Instanceable())
        return false;

    uint32 posId = 0;

    {
        std::lock_guard<std::mutex> guard(_dataMutex);

        auto itr = _teleMap.find(map->GetId());
        if (itr != _teleMap.end())
            posId = (player->GetTeamId() == TEAM_ALLIANCE ? itr->second.DieTelePos_A : itr->second.DieTelePos_H);
    }

    // ⚠️ 旧核心在这里**无条件**查坐标表(即使 `posId == 0` 也查, 因为 `posId` 初值就是 0)
    //    —— 逐字保留(见文件头 [已知差异 2])。
    //    后果: 若线上 `_模板_坐标` 里居然存在 `坐标ID = 0` 的行, 则**所有**副本图的死亡都会被
    //    重定位到那一行, 不论该图有没有配 `_副本_死亡传送`。这是旧核心的既成行为, 看着像隐患
    //    但不是"必然不工作", 故不"顺手修正"。
    //    上线核查: `SELECT * FROM _模板_坐标 WHERE 坐标ID = 0;` —— 结果是空集就没有这个问题。
    CoordTemplate coord;
    if (!sCustomScript->GetCoord(posId, coord))
        return false;

    // ---- 以下三行必须在锁外(会回调脚本 / 发包), 且顺序与旧核心逐字一致 ----
    player->TeleportTo(coord.MapId, coord.X, coord.Y, coord.Z, coord.O);
    player->ResurrectPlayer(1.0f);
    player->SpawnCorpseBones();

    return true;
}

// --------------------------------------------------------------------------------------------------
// `是否唯一`(旧 InstanceDieTele.h:20)
//
// ⚠️ 本模块内**没有调用点** —— 旧核心的 5 个调用点(MapManager.cpp:111 与 Map.cpp:2663/2674/
//    2699/2705)全在核心函数里, 新核心没有对应钩子, 也无法子类化 `InstanceMap`
//    (见文件头 [已知差异 1] 的完整论证)。保留此取值口是为了: (a) 与旧核心 API 逐字对照;
//    (b) 将来上游若补上钩子, 这里可以直接接上; (c) 排查"运营配了唯一但没生效"时有据可查。
// --------------------------------------------------------------------------------------------------
bool InstanceDieTele::Unique(uint32 MapId) const
{
    std::lock_guard<std::mutex> guard(_dataMutex);

    auto itr = _teleMap.find(MapId);
    if (itr != _teleMap.end())
        return itr->second.Unique;

    return false;
}
