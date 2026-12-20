// ==================================================================================================
// mod-zh-misc / B8 · 序位 67 ServerAnnounce(全服提示) —— 业务层
//
// 旧核心: `xiaohuaiazcore/src/server/scripts/Custom/ServerAnnounce/`
//         (ServerAnnounce.h 24 行 / ServerAnnounce.cpp 152 行; **.cpp 是 GBK 编码**)。
// ==================================================================================================
//
// (1) 旧核心形态与侵入面(共 4 处调用 + 1 处死引用)
// --------------------------------------------------------------------------------------------------
//   `ServerAnnounce` 是单例, 持有一个 `std::vector<ServerAnnounceTemplate>`(entry/flag/
//   announceType/text), 由 `DataLoader.cpp:232 sServerAnnounce->Load()` 从世界库装载
//   (在 `DataLoader::LoadAll()` 内, 而 `LoadAll()` 又被 `DataLoaderWorldScript::OnAfterConfigLoad`
//   调用 ⇒ 旧核心**本来就支持 `.reload config` 重载本表**)。四个调用点:
//     a) `Player.cpp:9918`  `Player::SendLoot()` 的 gameobject 分支 → `Announce(this, go->GetEntry(), 0)`
//     b) `Player.cpp:9964`  `Player::SendLoot()` 的 item 分支       → `Announce(this, item->GetEntry(), 1)`
//     c) `Player.cpp:13407` `Player::StoreNewItem(5 参重载)` 末尾   → `Announce(this, pItem->GetEntry(), 2)`
//     d) `GameEventMgr.cpp:1362` `GameEventMgr::GameEventSpawn()`   → `CreatureRespawn(creature)`(flag 3)
//   ⚠️ `SpellHandler.cpp:34` 也 `#include` 了本头文件, 但该文件**没有任何调用**(逐行 grep 确认)
//      ⇒ 是死引用, 不构成侵入面。
//
// (2) 新核心落点对照
// --------------------------------------------------------------------------------------------------
//   a) + b) → `PlayerScript::OnPlayerBeforeSendLoot`(核心调用点 `Player.cpp:8358`, 钩子枚举
//             `PLAYERHOOK_ON_BEFORE_SEND_LOOT`)。
//             ⚠️ 旧核心是**两个分支各调一次**; 新核心是**一个公共点调一次**(在 `SetLootGUID(guid)`
//                之后、`SMSG_LOOT_RESPONSE` 发包之前) ⇒ 这里用 `lootGuid` 的类型区分:
//                `IsGameObject()` ⇒ flag 0 / `IsItem()` ⇒ flag 1; 其余类型(尸体/生物等)不是
//                本功能的对象 ⇒ 静默跳过。判据: 旧核心的 `IS_GAMEOBJECT_GUID` / `IS_ITEM_GUID`
//                与新核心的 `ObjectGuid::IsGameObject()` / `IsItem()`(`ObjectGuid.h:170-171`)
//                是同一组类型判定(新核心不再用宏, 见 AGENTS.md 的 "typed helpers" 规则)。
//   c)      → `PlayerScript::OnPlayerStoreNewItem`(核心调用点 `PlayerStorage.cpp:2655`)。
//             判据: 新核心的 6 参 `StoreNewItem(..., AllowedLooterSet&, bool refund)` 对应旧核心
//             的 5 参重载(旧 `Player.cpp:13360`), 而 5 参版本(`PlayerStorage.cpp:2612`)转发给它
//             ⇒ 触发面一致(所有"新物品进背包"的路径都经过它)。
//   d)      → **无等价落点** ⇒ 不迁移, 逐条留证见 (5)。
//
// (3) 等价性核对(逐条)
// --------------------------------------------------------------------------------------------------
//   * **物品链接**: 旧 `ServerAnnounce::GetItemLink(uint32)` 与新核心 base 模块的
//     `sCF->GetItemLink(uint32)`(`mod-zh-base/src/CommonFunc/CommonFunc.cpp:168`)**逐字同构**
//     —— 同为 `|c<hex 品质色>|Hitem:entry:0:0:0:0:0:0:0:0:0|h[名字]|h|r`, 同为
//     `GetItemTemplate` 判空返回空串。⇒ **直接复用 base 接缝, 不再抄一份**(纯查表, 按项目
//     约定"纯函数走 base 直调, 不走注册表")。
//   * **触发者显示名**: 旧 `sCF->GetPlayerTotalName(player, sSwitch->GetFlag(ST_SEVER_ANNOUNCE))`
//     —— 调用与开关序号原样保留(`ST_SEVER_ANNOUNCE = 56`, 见 `mod-zh-base/src/Switch/Switch.h:77`;
//     该开关的含义就是"世界公告刷屏配置")。
//   * **左下角提示**(`提示位置 = 0`): 旧 `sWorld->SendServerMessage(SERVER_MSG_STRING, text)` →
//     新 `sWorldSessionMgr->SendServerMessage(SERVER_MSG_STRING, message, nullptr)`
//     (`WorldSessionMgr.cpp:461`; `player == nullptr` 分支 = `SendGlobalMessage` 全服广播,
//     与旧 `World::SendServerMessage` 的 `SendGlobalMessage` 行为一致)。
//   * **屏幕中间提示**(`提示位置 = 1`): 旧 `sWorld->SendScreenMessage(text)` 的内部实现是
//     `ChatHandler::BuildChatPacket(data, CHAT_MSG_RAID_BOSS_EMOTE, LANG_UNIVERSAL, nullptr,
//      nullptr, text)` + `SendGlobalMessage(&data)`(`旧 World.cpp:2451-2462`)。新核心没有
//     现成的 `SendScreenMessage` ⇒ 这里**逐字复刻同样两步**(见 `Announce()`)。
//   * **装载策略**: 先装到局部容器、最后一次换入。观测效果与旧核心的
//     `ServerAnnounceVec.clear()` + 逐行 `push_back` 相同(查不到行 ⇒ 配置为空), 但不会出现
//     "清了一半再失败"的半截状态。
//
// (4) 已修复的旧核心缺陷
// --------------------------------------------------------------------------------------------------
//   (a) **`Format()` 返回局部数组的地址 = 悬垂指针**。
//       旧写法 `const char* Format(const char *format, ...) { char str[2048]; ...; return str; }`
//       —— 返回后栈帧失效, 调用方拿到的是悬垂指针。旧核心恰好每次都"立刻当实参传给下一个
//       函数"才没炸, 属纯运气。本模块改为返回 `std::string`(`SubstitutePlaceholders`)。
//   (b) **把数据库里的文本当 printf 格式串用**。
//       旧写法 `vsnprintf(str, 2048, 配置文案, ...)` 且只提供 2 个 `const char*` 实参
//       ⇒ 文案里出现 `%d` / `%n` 就是未定义行为(读栈垃圾 / 任意地址写), 而这行文案来自
//       运维手填的数据库列。本模块只认 `%s`(见 `SubstitutePlaceholders` 内注): 兼容线上已有的
//       `%s` 文案, 同时消掉格式串风险。
//   (c) **`flag 0` 分支未判空的 `GetGameObjectTemplate(entry)->name`**。
//       旧核心在 gameobject 分支直接解引用, 模板缺失即空指针崩溃。本模块判空后回退空串
//       (`BuildObjectName`)。
//   ⚠️ 以下两条**不计入缺陷数**(属既有基线, 或由 base 接缝承担), 但一并登记:
//       * 旧 `ItemQualityColors[temp->Quality]` 没有上界检查 —— 该实现已由 base 接缝承担,
//         与旧核心逐字同构。
//       * 旧 `Announce()` 的 `switch (flag)` 没有 `default` 内容、`switch (announceType)` 也
//         没有 `default` ⇒ 未配置的取值静默不发。本模块**保持静默**(不发明行为)。
//
// (5) flag 3(生物刷新)**不迁移** —— 逐条留证
// --------------------------------------------------------------------------------------------------
//   1. 旧触发点 `GameEventMgr::GameEventSpawn` 在新核心**已不再调用任何脚本钩子**:
//      上游把 `sServerAnnounce->CreatureRespawn(creature)` 那行删掉了, 现新核心
//      `GameEventMgr.cpp:1434` 的 `GameEventSpawn()` 只做 `AddCreatureToGrid` +
//      `LoadCreatureFromDB`。
//   2. 新核心 `GameEventScript` 只有 `OnStart` / `OnStop` / `OnEventCheck` 三个钩子
//      (`ScriptDefines/GameEventScript.h:27-31`), **没有"事件刷出生物"钩子**。
//   3. 唯一可用的"生物进世界"钩子是 `AllCreatureScript::OnCreatureAddWorld`
//      (核心调用点 `Creature.cpp:333`, 在 `Creature::AddToWorld()` 内), 但它的语义是
//      **每次进世界**而不是"每次刷新": 网格加载路径
//      `GridObjectLoader::AddObjectHelper`(`src/server/game/Grids/GridObjectLoader.cpp:36`)
//      也显式调 `obj->AddToWorld()` ⇒ 玩家走近一次就触发一次。用它播报 = 把"事件公告"变成
//      "全服刷屏", **那是新功能而不是迁移**(与本项目"半个功能比不迁更糟"的判据一致)。
//   4. 若要复刻"只对当前激活游戏事件的生物生效", 只有两条路, 都不干净:
//      a) 在 `OnCreatureAddWorld` 里读 `sGameEventMgr->GetActiveEventList()` /
//         `GameEventCreatureGuids` —— 这两个成员由**世界线程**在事件启停时改写
//         (`GameEventMgr.cpp:146-148 AddActiveEvent/RemoveActiveEvent`), 而本钩子跑在
//         **地图线程** ⇒ 引入数据竞争(本项目刚在 AntiCheat/AntiFarm 上修过同类问题,
//         不应反向引入);
//      b) 改挂 `GameEventScript::OnStart` 再反查活体生物 —— 但 `sScriptMgr->OnGameEventStart`
//         在 `ApplyNewEvent`(= 刷生物)**之后**才触发(`GameEventMgr.cpp:1417/1478`), 且需要
//         `CreatureData` → `MapMgr::FindMap` → `Map::GetCreature` 的深度耦合, 脆弱且本机
//         无编译环境无法验证。
//   5. 线上**无任何数据**: 全仓(含旧核心 `data/sql` 与 3.3 MB 补丁 `commit-24bdf9e`)
//      搜不到 `__全服提示` / `_server_announce` 的 **DDL 或 INSERT** ⇒ 不迁移不会让任何
//      **仓库内**配置失效; 且旧核心的 flag 3 本就只对"游戏事件刷出的生物"生效
//      (普通生物刷新**本来就静默**)。
//
//   ★ 复位判据: 若将来新核心出现"生物刷新 / 事件刷出生物"的钩子(例如 `GameEventScript`
//     增加 `OnSpawn`), 恢复方式 = 在新钩子里按 `creature->GetEntry()` 查 `flag == 3` 的行,
//     文案拼装沿用旧核心的三步 `[区域名] + [生物名] + 文本`(区域名取
//     `sAreaTableStore.LookupEntry(areaId)->area_name[4]`, 注意新核心**没有**
//     `GetAreaEntryByAreaID()`), 播报分支为 `0 = 全服聊天框` / `1 = 每人
//     SendAreaTriggerMessage` / `3 = 两者都发`。
//
// (6) 并发
// --------------------------------------------------------------------------------------------------
//   见 `ServerAnnounce.h` 的"线程模型"。
// ==================================================================================================

#include "ServerAnnounce.h"

#include <string>
#include <utility>
#include <vector>

#include "Chat.h"            // ChatHandler::BuildChatPacket
#include "CommonFunc.h"      // sCF->GetItemLink / GetPlayerTotalName(mod-zh-base 接缝)
#include "DatabaseEnv.h"     // WorldDatabase
#include "GameObjectData.h"  // GameObjectTemplate::name
#include "IWorld.h"          // SERVER_MSG_STRING
#include "Log.h"             // LOG_INFO
#include "ObjectMgr.h"       // sObjectMgr
#include "Player.h"
#include "QueryResult.h"     // QueryResult / Field(Field 的完整定义在 QueryResult.h 里, 不在 Field.h)
#include "SharedDefines.h"   // CHAT_MSG_RAID_BOSS_EMOTE / LANG_UNIVERSAL
#include "Switch.h"          // sSwitch->GetFlag(ST_SEVER_ANNOUNCE)
#include "WorldPacket.h"
#include "WorldSessionMgr.h" // sWorldSessionMgr

namespace
{
// 世界库 `__全服提示`。列名与列序必须与 `sql/base/mod_zh_misc_world.sql` 的建表**逐字一致**
// (apps/verify_module.py 第 [6] 项双向核对)。
//
// ⚠️ 表名是**中文**。旧核心 `ServerAnnounce.cpp:13` 是
//     `sWorld->getBoolConfig(CONFIG_ZHCN_DB) ? "…FROM __全服提示" : "…FROM _server_announce"`
//     的三元式, 线上跑中文分支 ⇒ 中文名就是线上真实表名(CONVENTIONS.md §4.5 / §4.6)。
//     英文表 `_server_announce` **不迁移**(线上未使用; 与序位 37 `__招募` / 60 `__玩家掉落` /
//     61 `__自定义阵营` 同一判据)。
//
// ⚠️ 这里用**裸 SQL** 而不是 `PreparedStatement`: 语句枚举(`WORLD_SEL_*`)在核心源码里,
//     本模块不许改核心 ⇒ 加不了语句 ID(与 B5 序位 47b-3 ArenaDuel / B7 序位 66 ArenaTopTeams
//     同一判据)。本表是运维手工维护的少量配置行, 且只在启动 / 手工 `.reload config` 时查一次。
char const* const kSelectEntriesSql =
    "SELECT `物品或物体ID`,`动作类型`,`提示位置`,`提示文本` FROM `__全服提示`";
} // namespace

void ServerAnnounce::Load()
{
    // 先装到局部容器, 最后一次换入(见文件头 (3) 的"装载策略")。
    std::vector<ServerAnnounceEntry> loaded;

    if (QueryResult result = WorldDatabase.Query(kSelectEntriesSql))
    {
        do
        {
            Field* fields = result->Fetch();

            ServerAnnounceEntry entry;
            entry.entry    = fields[0].Get<uint32>();
            entry.flag     = fields[1].Get<uint8>();
            entry.position = fields[2].Get<uint8>();
            entry.text     = fields[3].Get<std::string>();

            loaded.push_back(std::move(entry));
        } while (result->NextRow());
    }

    size_t count = 0;
    {
        std::lock_guard<std::mutex> lock(_mutex);
        _entries.swap(loaded);
        count = _entries.size();
    }

    LOG_INFO("module.mod-zh-misc", ">> 已装载 {} 条全服提示配置(`__全服提示`)。", count);
}

void ServerAnnounce::Announce(Player* announcer, uint32 entry, uint8 flag)
{
    if (!announcer)
        return;

    // 锁内只取快照(见 .h 的"线程模型"), 查表与发包一律在锁外。
    std::vector<ServerAnnounceEntry> const hits = FindLocked(entry, flag);
    if (hits.empty())
        return;

    // 两个替换值都与循环变量无关 ⇒ 提到循环外只算一次(旧核心是在循环体内各算一次,
    // 结果完全相同, 只是省掉重复的查表/拼接)。
    std::string const announcerName = BuildAnnouncerName(announcer);
    std::string const objectName    = BuildObjectName(entry, flag);

    for (ServerAnnounceEntry const& hit : hits)
    {
        std::string const message = SubstitutePlaceholders(hit.text, announcerName, objectName);

        switch (static_cast<ServerAnnouncePosition>(hit.position))
        {
            case SERVER_ANNOUNCE_BOTTOM_LEFT:
                // 旧 `sWorld->SendServerMessage(SERVER_MSG_STRING, ...)` ⇒ 左下角系统消息, 全服广播。
                sWorldSessionMgr->SendServerMessage(SERVER_MSG_STRING, message, nullptr);
                break;
            case SERVER_ANNOUNCE_SCREEN_MID:
            {
                // 旧 `sWorld->SendScreenMessage(...)` 的内部实现, 逐字复刻(见文件头 (3))。
                WorldPacket data;
                ChatHandler::BuildChatPacket(data, CHAT_MSG_RAID_BOSS_EMOTE, LANG_UNIVERSAL,
                    nullptr, nullptr, message);
                sWorldSessionMgr->SendGlobalMessage(&data);
                break;
            }
            default:
                // 旧核心 `switch (announceType)` 没有 `default` ⇒ 其它取值静默不发。
                // 保持静默: 不发明旧核心没有的行为(见文件头 (4) 末注)。
                break;
        }
    }
}

std::vector<ServerAnnounceEntry> ServerAnnounce::FindLocked(uint32 entry, uint8 flag) const
{
    std::lock_guard<std::mutex> lock(_mutex);

    std::vector<ServerAnnounceEntry> hits;
    for (ServerAnnounceEntry const& configured : _entries)
    {
        if (configured.entry == entry && configured.flag == flag)
            hits.push_back(configured);
    }

    return hits;
}

std::string ServerAnnounce::BuildAnnouncerName(Player* player)
{
    // 旧 `ServerAnnounce::GetNameLink` 逐字保留(见文件头 (3)):
    // 显示名受"世界公告刷屏配置"开关影响(`ST_SEVER_ANNOUNCE = 56`)。
    return sCF->GetPlayerTotalName(player, sSwitch->GetFlag(ST_SEVER_ANNOUNCE));
}

std::string ServerAnnounce::BuildObjectName(uint32 entry, uint8 flag)
{
    switch (static_cast<ServerAnnounceFlag>(flag))
    {
        case SERVER_ANNOUNCE_OPEN_GAMEOBJECT:
        {
            // ★ 已修复的旧核心缺陷 (c): 旧写法直接解引用 `GetGameObjectTemplate(entry)->name`,
            //   模板缺失即空指针崩溃。这里判空后回退空串(与"该 entry 没配模板"的观测效果一致)。
            GameObjectTemplate const* goTemplate = sObjectMgr->GetGameObjectTemplate(entry);
            return goTemplate ? goTemplate->name : std::string();
        }
        case SERVER_ANNOUNCE_OPEN_ITEM:
        case SERVER_ANNOUNCE_OBTAIN_ITEM:
            // 物品 ⇒ 带品质色的物品链接。走 base 接缝(纯查表): 与旧核心
            // `ServerAnnounce::GetItemLink` 逐字同构, 不再抄一份(见文件头 (3))。
            return sCF->GetItemLink(entry);
        default:
            // 旧核心 `switch (flag)` 的 `default` 也是空的 ⇒ 名字留空, 文案里第 2 个 `%s`
            // 替换成空串。保持同构。
            return std::string();
    }
}

std::string ServerAnnounce::SubstitutePlaceholders(std::string const& text,
    std::string const& announcerName, std::string const& objectName)
{
    // 替换规则(替代旧核心的 `vsnprintf` —— 见文件头缺陷 (a)(b)):
    //   `%s`  ⇒ 依次取实参(第 1 个 = 触发者显示名, 第 2 个 = 物品/物体名);
    //   `%%`  ⇒ 输出一个字面 `%`;
    //   其它 `%x` / 实参用尽的 `%s` ⇒ **原样保留**。
    //
    // ⚠️ "原样保留"是刻意的、也是与旧核心的**唯一有意差异**: 旧核心把文案当格式串,
    //    实参用尽时越界读栈(未定义行为), 出现 `%d` 时按整数解读一个 `const char*`
    //    (同样是未定义行为)。这里选择"看不懂就不动它" —— 运维能在游戏里直接看到自己写错了,
    //    而不是让进程去读栈垃圾。
    //
    // ⚠️ 实参表与"可用占位符个数"必须**同源**: 这里让个数由数组本身推出来
    //    (`kArgCount`), 而不是另立一个常量 —— 否则将来给本函数加第 3 个实参时,
    //    守卫仍按旧的 2 判, 越界取到 nullptr 解引用(编译期不报错)。
    std::string const* const args[] = { &announcerName, &objectName };
    constexpr size_t kArgCount = sizeof(args) / sizeof(args[0]);
    size_t nextArg = 0;

    std::string out;
    out.reserve(text.size());

    for (size_t i = 0; i < text.size(); ++i)
    {
        if (text[i] != '%' || i + 1 >= text.size())
        {
            out.push_back(text[i]);
            continue;
        }

        switch (text[i + 1])
        {
            case '%':   // `%%` ⇒ 一个字面 `%`
                out.push_back('%');
                ++i;
                break;
            case 's':   // `%s` ⇒ 取下一个实参
                if (nextArg < kArgCount)
                    out.append(*args[nextArg++]);
                else
                    out.append("%s");   // 实参用尽 ⇒ 原样保留(见上注)
                ++i;
                break;
            default:    // 其它 `%x` ⇒ 原样保留(`%` 先落, 下一轮再落那个字符)
                out.push_back('%');
                break;
        }
    }

    return out;
}
