#include "Command.h"

#include "Chat.h"
#include "CommandScript.h"
#include "CommonFunc.h"
#include "Creature.h"
#include "DataLoader.h"
#include "DBCStores.h"
#include "GameTime.h"
#include "GridTerrainData.h"
#include "Group.h"
#include "GroupReference.h"
#include "Item.h"
#include "Language.h"
#include "MapMgr.h"
#include "MyString.h"
#include "ObjectMgr.h"
#include "Pet.h"
#include "Player.h"
#include "Requirement.h"
#include "Reward.h"
#include "ScriptMgr.h"
#include "Scripts.h"
#include "SharedDefines.h"
#include "SpellInfo.h"
#include "SpellMgr.h"
#include "Switch.h"
#include "Unit.h"
#include "Util.h"
#include "World.h"
#include "WorldSession.h"
#include "WorldSessionMgr.h"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

using namespace Acore::ChatCommands;

// ==================================================================================================
// 表驱动命令引擎 (`__命令` 表)
// ==================================================================================================

void CustomCommand::Load()
{
    std::lock_guard<std::mutex> guard(_commandMutex);

    m_commands.clear();

    QueryResult result = WorldDatabase.Query("SELECT `id`, `命令内容` FROM `__命令`");
    if (!result)
    {
        LOG_INFO("module.zhcommand", ">> 世界库表 `__命令` 为空或不存在, 表驱动命令引擎跳过加载");
        return;
    }

    do
    {
        Field* fields = result->Fetch();
        CommandTemplate temp;
        temp.ID      = fields[0].Get<uint32>();
        temp.command = fields[1].Get<std::string>();
        m_commands.push_back(temp);
    } while (result->NextRow());

    LOG_INFO("module.zhcommand", ">> 表驱动命令加载完成, 共 {} 条", m_commands.size());
}

void CustomCommand::DoCommandByID(Player* player, uint32 ID)
{
    // ★ 锁内只"查 ID + 拷一条命令字符串", 锁外执行 —— 见 .h 的线程安全说明。
    std::string command;
    {
        std::lock_guard<std::mutex> guard(_commandMutex);
        for (CommandTemplate const& cmd : m_commands)
        {
            if (cmd.ID == ID)
            {
                command = cmd.command;
                break;
            }
        }
    }

    // 行为与旧写法等价: 旧代码把空串也交给 DoCommand, 由其内部 `if (command.empty()) return;`
    // 兜住 —— 这里提前 return, 效果相同。
    if (command.empty())
        return;

    DoCommand(player, std::move(command));
}

void CustomCommand::DoCommand(Player* player, std::string command)
{
    if (command.empty())
        return;

    player->CastStop();

    ObjectGuid oriTarget = player->GetTarget();

    std::vector<std::string> commandsVec = SplitStr(command, "#");

    if (!player->GetSession())
        return;

    AccountTypes security = player->GetSession()->GetSecurity();

    player->GetSession()->SetSecurity(SEC_CONSOLE);

    for (std::string const& cur : commandsVec)
    {
        std::string cmd = cur;

        std::string::size_type p = cmd.find("&");

        if (p == std::string::npos)
            player->SetSelection(player->GetGUID());
        else
        {
            // `AA&命令` 格式: `&` 后为命令, 此时保留原始选中目标
            cmd = SplitStr(cmd, "&")[1];
            player->SetSelection(oriTarget);
        }

        // ParseCommands 需要 `.` 或 `!` 前缀
        if (!cmd.empty() && cmd[0] != '.' && cmd[0] != '!')
            cmd = "." + cmd;

        if (!ChatHandler(player->GetSession()).ParseCommands(cmd))
        {
            std::ostringstream oss;
            oss << "命令配置出错:" << cur;
            ChatHandler(player->GetSession()).SendNotification(oss.str());
        }
    }

    player->SetSelection(oriTarget);

    player->GetSession()->SetSecurity(security);
}

// ==================================================================================================
// 命令脚本: GM 辅助命令
// ==================================================================================================
//
// 迁移状态说明 (对应 features.txt Command 序位 11):
//   已迁移且可编译: _add xp/aura/gob/token/tps/cps/pos/inerpos,
//                 _set faction/scale/duel/skill/display/npcflag/name/subname/acc,
//                 _reset daily/weekly, _rew rewId/ip, _go, _group, _heal, _level, _summon, _morpet,
//                 jk, emote, clearbag, _reward, pl, _tele
//
//   ★ 2026-09-26: inactive 清单里的 GM 命令**已全部处置完毕**, 逐条判定如下 ——
//     清单原先写的理由是"依赖未迁移模块, 待其迁移后回归", 而 B1~B7 收官后该前提已失效;
//     真正的判据是"**值/数据的持有者在哪一层**":
//
//     (a) 落在**本文件**(值在核心原生字段 / base / framework 自己手里, 不需要任何新接缝):
//           `._add tps`   —— 核心原生 `m_extraBonusTalentCount`(`SetBonusTalentCount` /
//                            `AddBonusTalent` / `CalculateTalentsPoints`, 落 `characters` 列);
//                            旧核心的自加列 `account/characters.extraTalentPoints` 在新核心**零命中**。
//           `._add cps`   —— 核心原生 `PLAYER_CHARACTER_POINTS2`(`GetFreePrimaryProfessionPoints` /
//                            `SetFreePrimaryProfessions`); 旧核心的自加列 `extraPrimaryTradeSkills`
//                            与自加字段 `maxPrimaryTradeSkills` 在新核心**零命中**。
//           `._add pos` / `._add inerpos` / `_tele`
//                         —— 数据表 `_模板_坐标` 由 **framework 自己**持有
//                            (`Scripts.cpp:179 CustomScript::LoadCoordinates` / `GetCoord` /
//                            `TelePlayer` 都在本模块)⇒ 本文件直接调 `sCustomScript->`。
//           `._set acc`   —— 爆率: `sDataLoader->AddLootPl`(base) + `sCF->SetLootRate`(base)。
//
//     (b) 落在**各领域模块自己新注册的 CommandScript**(值持有者是那个领域 ⇒ framework 不能
//         include 它, base 又没有对应接缝, 而铁律要求"函数跟着**数据**走"):
//           `._add sps` / `._reset sps`   → mod-zh-chars `StatPoints`
//           `._add rankvalue`             → mod-zh-chars `Rank`
//           `._add spiritpower` / `._add maxspiritpower` / `._set maxspiritpower` → `SpiritPower`
//           `._add talismanvalue`         → mod-zh-chars `Talisman`
//           `._add rune`                  → mod-zh-chars `Rune`
//           `._add skill`                 → mod-zh-chars `Skill`(⚠️ 旧清单**漏登记**了它)
//           `._add viptps` / `._set viplevel` → mod-zh-chars `VIP`
//           `._add items`                 → mod-zh-items `ItemMod`
//         落点文件: `mod-zh-chars/src/Command/CharsCommandScript.cpp` /
//                   `mod-zh-items/src/Command/ItemsCommandScript.cpp`。
//         ⚠️ 它们注册的是**同名分类节点** `{ "_add", … }` —— 这不是覆盖:
//            `ChatCommand.cpp:47-67 LoadCommandsIntoMap()` 用 `std::map::operator[]` 建节点,
//            已存在就复用, 子表是**并进去**的; 唯一硬约束是"同一个**叶子**键只能有一处注册"
//            (`LoadFromBuilder` 对叶子有 `ASSERT(!_invoker, …)`)。
//            机制与键位分工的完整说明见 `CharsCommandScript.cpp` 文件头。
//
//     (c) **不补回**(逐条给了不可表达的理由, 不是"忘了"):
//           `._add faker`        —— 假人系统(序位 76)尚未迁移, 用户明确指示跳过。
//           `._set prefix/suffix`—— 名字前后缀一族已整体定案"**数据照读保留, 永不显示**";
//                                    base 声称的 `RegisterNameDecorator` 是**零注册方**的假命题
//                                    (`CommonFunc.cpp:851` 只有定义), 没有可用通道。
//           `dbc` / `sql`        —— 旧核心的**两套离线生成工具**, 都不是运行时功能:
//                                    `dbc`(8 子命令, 表项 `CustomCommand.cpp:182-191`)调
//                                    `sDBCCreate->Generate*DBC()` 直接写客户端 `.dbc` 二进制;
//                                    `sql`(7 子命令, 表项 `:194-204`)调 `sDBCCreate->Generate*Sql()`。
//                                    属 `MIGRATION_FINAL.md` §6.4 的决策点, 且 `sDBCCreate`
//                                    本身不在本批范围。⚠️ 旧清单把它写成"`._dbc`"是**笔误**:
//                                    真实顶层键是 `dbc`(无下划线前缀)。
//           `_db_clear`          —— 旧实现(`CustomCommand.cpp:665-751`)= `AccountMgr::DeleteAccount`
//                                    遍历删光**全部账号** + **24 条 `TRUNCATE`**(2 张登录库表
//                                    `account_rank` / `account_spells`, 22 张角色库表: `challenge` /
//                                    `character_talisman` / `character_recruit` / `character_lottery` /
//                                    `guild*` 等, 含**归属尚未在新架构定案**的表)。
//                                    既不可表达、也不该做成一条能被误触的命令。
//                                    ⚠️ 旧清单写成"`_dbc_clear`"是**笔误**: 真实键是 `_db_clear`
//                                    (handler 名才叫 `HandleDBClearCommand`)。
//           `_loot`              —— 依赖旧核心私有自由函数 `AoeLoot(player, 1000.0f)`(远距离拾取)。
//           `_vendor`            —— 依赖旧核心自加的 `WorldSession::SendCommandListInventory`
//                                    (新核心 `grep -rn SendCommandListInventory src/` **零命中**)。
//           `outpos`             —— 依赖 base 已删除的 `OutPos()`(写 `data.txt` 的调试函数,
//                                    base `features.txt:169` 已定案改用 `LOG_*`)。
//           `._set morph`        —— 旧实现里 `sMorph->SetMorphId/SetMorphDuration` **本来就是注释**,
//                                    剩下的 `RemoveAura/CastSpell(MORPH_SPELLID)` 只有"移除+重施"，
//                                    真正的变形逻辑归 `mod-zh-misc`(序位 67)自己那套。
//           `._enchantlua`       —— ⚠️ **更正**: 旧核心这条命令**是实现了的、表项也是启用的**
//                                    (`CustomCommand.cpp:299-326`, 表项 `:230` 未注释)。
//                                    功能 = 把 `SpellItemEnchantment` **全表**导出成客户端插件
//                                    `GhostPanel` 用的 `GhostEnchantData.lua`(写核心根目录,
//                                    取 `info->description[4]` 即中文描述列)。
//                                    属**离线数据导出工具**(与 `dbc` / `sql` 同类), 不是运行时功能,
//                                    产物是**客户端插件文件** ⇒ 本批不补。
//                                    ⚠️ 本文件下面表里那句"HandleEnchantLuaCommand 未实现"是
//                                    **迁移期留下的错误判断**(旧核心既有函数体、也有启用表项);
//                                    保留该行注释仅为"本批不动它", 不代表旧核心没有它。
//
//   ✅ 2026-09-20: `_blackmarket`(on|off)**已随序位 57 落地**, 由 `mod-zh-economy` 的
//     `BlackMarket/BlackMarketHooks.cpp` 在自己的 CommandScript 里注册(与 `.cdk create/out`
//     同款做法: 模块私有命令由模块自己注册)⇒ **本文件不要再注册它**, 否则同名键互相覆盖。
//
//   ✅ 2026-09-24: `_add token`(积分)**已补回**(旧 `CustomCommand.cpp:1297-1329`, 表项 :133)。
//     为什么是**本文件**补而不是 economy 补: 积分的值持有者是 `mod-zh-economy`, 但本命令的语义是
//     "对**选中目标**增减"、且 framework 早已持有 base 的中立接缝(`sCF->` 三个方法) ⇒ 无需
//     "领域→领域" include。
//     ⛔ 同日(2026-09-24)又删掉了 economy 侧那套 `.token add|del|sub|set|query`
//     (`TokenCommands.cpp`, 原因见 `mod-zh-economy/features.txt` 的删除留痕: 它按**角色名**反查
//     账号, 而积分是账号级数据 ⇒ 名字逐字节对不上就恒报"找不到角色", 且没有角色的账号改不了)
//     ⇒ **`._add token` 现在是改积分的唯一入口**, 不再有"两个键并存"的关系。
//     ⚠️ 注意 `_add` 是**纯分类名**(无 handler) ⇒ 未注册的子命令不会报错, 只会打出
//     "### USAGE: ._add ..." + 现有子命令列表(见 ChatCommand.cpp:191 SendCommandHelp)。
class zh_framework_commandscript : public CommandScript
{
public:
    zh_framework_commandscript() : CommandScript("zh_framework_commandscript") { }

    ChatCommandTable GetCommands() const override
    {
        // ⚠️ `._add` / `._set` / `._reset` 是**可多模块贡献的共享分类表**: mod-zh-chars 与
        //    mod-zh-items 各自注册同名分类节点, 由核心 `ChatCommand.cpp:47-67 LoadCommandsIntoMap()`
        //    的 `std::map::operator[]` **并进来**(不是覆盖)。机制与键位分工见
        //    `mod-zh-chars/src/Command/CharsCommandScript.cpp` 文件头第二节。
        //    唯一硬约束: 同一个**叶子**键只能有一处注册(叶子有 `ASSERT(!_invoker, …)`)。
        static ChatCommandTable addCommandTable =
        {
            { "token",    HandleAddTokenCommand,      SEC_GAMEMASTER, Console::No },
            { "xp",       HandleAddXPCommand,         SEC_GAMEMASTER, Console::No },
            { "aura",     HandleAddAuraCommand,       SEC_GAMEMASTER, Console::No },
            { "gob",      HandleAddGameObjectCommand, SEC_GAMEMASTER, Console::No },
            // 2026-09-26 补回(旧 CustomCommand.cpp 表项 :135 / :137 / :138 / :139)
            { "tps",      HandleAddTalentPointCommand,   SEC_GAMEMASTER, Console::No },
            { "cps",      HandleAddCommercePointCommand, SEC_GAMEMASTER, Console::No },
            { "pos",      HandleAddPosCommand,           SEC_GAMEMASTER, Console::No },
            { "inerpos",  HandleAddInerPosCommand,       SEC_GAMEMASTER, Console::No }
        };

        static ChatCommandTable rewCommandTable =
        {
            { "rewId", HandleRewardCommand,      SEC_GAMEMASTER, Console::No },
            { "ip",    HandleRewardIpCommand,    SEC_GAMEMASTER, Console::No }
        };

        static ChatCommandTable setCommandTable =
        {
            { "faction", HandleSetFactionCommand, SEC_GAMEMASTER, Console::No },
            { "scale",   HandleSetScaleCommand,   SEC_GAMEMASTER, Console::No },
            { "duel",    HandleSetDuelCommand,    SEC_GAMEMASTER, Console::No },
            { "skill",   HandleSetSkillCommand,   SEC_GAMEMASTER, Console::No },
            { "display", HandleSetDisplayCommand, SEC_GAMEMASTER, Console::No },
            { "npcflag", HandleSetNpcFlagCommand, SEC_GAMEMASTER, Console::No },
            { "name",    HandleSetNameCommand,    SEC_GAMEMASTER, Console::No },
            { "subname", HandleSetSubNameCommand, SEC_GAMEMASTER, Console::No },
            // 2026-09-26 补回(旧 CustomCommand.cpp 表项 :161 `{ "acc", …, &HandleSetCCCommand }`)
            { "acc",     HandleSetLootRateCommand, SEC_GAMEMASTER, Console::No }
        };

        static ChatCommandTable resetCommandTable =
        {
            { "daily",  HandleResetDailyQuestCommand,  SEC_GAMEMASTER, Console::No },
            { "weekly", HandleResetWeeklyQuestCommand, SEC_GAMEMASTER, Console::No }
        };

        static ChatCommandTable commandTable =
        {
            { "_add",      addCommandTable },
            { "_set",      setCommandTable },
            { "_reset",    resetCommandTable },
            { "_rew",      rewCommandTable },
            { "_go",       HandleGoCommand,          SEC_GAMEMASTER, Console::Yes },
            { "_group",    HandleGroupCommand,       SEC_GAMEMASTER, Console::No },
            { "_heal",     HandleHealCommand,        SEC_GAMEMASTER, Console::No },
            { "_level",    HandleLevelCommand,       SEC_GAMEMASTER, Console::No },
            { "_summon",   HandleSummonCommand,      SEC_GAMEMASTER, Console::No },
            { "_morpet",   HandlePetMorphCommand,    SEC_GAMEMASTER, Console::No },
            // 2026-09-26 补回(旧 CustomCommand.cpp 表项 :213 `{ "_tele", …, &HandleTeleCommand }`)
            { "_tele",     HandleTeleCommand,        SEC_GAMEMASTER, Console::No },
            // ⚠️ 2026-09-27 更正: 下面这句"未实现"是**错的** —— 旧核心
            //    `CustomCommand.cpp:299-326` 有完整实现(导出 GhostEnchantData.lua 给客户端插件),
            //    且旧表项(`:230`)**是启用的**。本批不补的真实理由是"**离线数据导出工具**,
            //    产物是客户端插件文件", 不是"没实现"。详见上方 (c) 段。
            // { "_enchantlua", HandleEnchantLuaCommand, SEC_CONSOLE, Console::Yes },  // 不补: 离线导出工具, 见上方 (c)
            { "jk",        HandleJKCommand,          SEC_PLAYER,     Console::No },
            { "emote",     HandleEmoteCommand,       SEC_GAMEMASTER, Console::No },
            { "clearbag",  HandleClearBagCommand,    SEC_GAMEMASTER, Console::No },
            { "_reward",   HandleRewardCommand,      SEC_GAMEMASTER, Console::No },
            { "pl",        HandlePlayerDataCommand,  SEC_CONSOLE,    Console::Yes }
        };

        return commandTable;
    }

    // ------------------------------------------
    // _go x y z [mapid] [diff] [challengelv] — 坐标传送
    //   ⚠️ 第 5/6 个参数(难度 / 挑战等级)与旧核心 `CustomCommand.cpp` 的 `_go` 逐字对齐;
    //      第 6 个参数 2026-09-19 补回(见下方 `sCF->SetPlayerChallengeLevel`)。
    // ------------------------------------------
    static bool HandleGoCommand(ChatHandler* handler, char const* args)
    {
        if (!*args)
            return false;

        Player* player = handler->GetPlayer();
        if (!player)
            return false;

        char* goX   = strtok(const_cast<char*>(args), " ");
        char* goY   = strtok(nullptr, " ");
        char* goZ   = strtok(nullptr, " ");
        char* s_map = strtok(nullptr, " ");
        char* s_diff = strtok(nullptr, " ");
        char* s_challengelv = strtok(nullptr, " ");

        if (!goX || !goY)
            return false;

        float x      = (float)atof(goX);
        float y      = (float)atof(goY);
        float z;
        float ort    = player->GetOrientation();
        uint32 mapId = s_map ? (uint32)atoi(s_map) : player->GetMapId();

        if (goZ)
        {
            z = (float)atof(goZ);

            if (!MapMgr::IsValidMapCoord(mapId, x, y, z))
            {
                handler->PSendSysMessage(handler->PGetParseString(LANG_INVALID_TARGET_COORD, x, y, mapId));
                handler->SetSentErrorMessage(true);
                return false;
            }
        }
        else
        {
            if (!MapMgr::IsValidMapCoord(mapId, x, y))
            {
                handler->PSendSysMessage(handler->PGetParseString(LANG_INVALID_TARGET_COORD, x, y, mapId));
                return false;
            }

            Map const* map = sMapMgr->CreateBaseMap(mapId);
            z = std::max(map->GetHeight(x, y, MAX_HEIGHT), map->GetWaterLevel(x, y));
        }

        if (player->IsInFlight())
        {
            player->GetMotionMaster()->MovementExpired();
            player->CleanupAfterTaxiFlight();
        }
        else
            player->SaveRecallPosition();

        if (s_diff)
            player->SetDungeonDifficulty(Difficulty(atoi(s_diff)));

        // 旧 `CustomCommand.cpp:292 player->ChallengeLv = atoi(s_challengelv);`(第 6 个参数)
        //   —— 2026-09-19 补回。⚠️ 旧核心不判空(第 6 参不给就 `atoi(nullptr)`, 是 UB);
        //   这里按本函数既有的 `s_diff` 风格加空值守卫: 少写一个参数 = "不改挑战等级",
        //   与旧核心的**意图**一致(旧核心那行在 `args` 里没有第 6 段时同样读不到有意义的值)。
        // 值由 mod-zh-instance 的 Challenge 持有 ⇒ 走 mod-zh-base 的中立写入口;
        // 未注册(instance 域被关)时静默跳过 —— 旧核心此时也是"写进一个没人读的字段"。
        if (s_challengelv)
            sCF->SetPlayerChallengeLevel(player, uint32(atoi(s_challengelv)));

        player->TeleportTo(mapId, x, y, z, ort);
        return true;
    }

    // ----------------------------------------------------------
    // 玩家组命令: _group summon / _group revive
    // ----------------------------------------------------------
    static bool HandleGroupCommand(ChatHandler* handler, char const* args)
    {
        Player* player = handler->GetPlayer();
        if (!player)
            return false;

        if (!*args)
        {
            handler->PSendSysMessage("命令格式:._group summon/revive");
            return false;
        }

        Group* group = player->GetGroup();
        if (!group)
            return true;

        std::string param = args;

        if (param == "summon")
        {
            for (GroupReference* itr = group->GetFirstMember(); itr != nullptr; itr = itr->next())
                if (Player* member = itr->GetSource())
                    if (member->IsInWorld() && member->GetGUID() != player->GetGUID())
                        member->TeleportTo(player->GetMapId(), player->GetPositionX(), player->GetPositionY(), player->GetPositionZ(), player->GetOrientation());
            return true;
        }

        if (param == "revive")
        {
            for (GroupReference* itr = group->GetFirstMember(); itr != nullptr; itr = itr->next())
                if (Player* member = itr->GetSource())
                    if (member->IsInWorld() && !member->IsAlive())
                    {
                        member->ResurrectPlayer(1.0f);
                        member->SpawnCorpseBones();
                    }
            return true;
        }

        handler->PSendSysMessage("命令格式:._group summon/revive");
        return false;
    }

    // ----------------------------------------------------------
    // 治疗最近生物: _heal 生物编号 血量
    // ----------------------------------------------------------
    static bool HandleHealCommand(ChatHandler* handler, char const* args)
    {
        Player* player = handler->GetPlayer();
        if (!player)
            return false;

        if (!*args)
        {
            handler->PSendSysMessage("语法格式:._heal 生物编号 血量");
            return false;
        }

        char* s_entry  = strtok(const_cast<char*>(args), " ");
        char* s_health = strtok(nullptr, " ");
        if (!s_entry || !s_health)
        {
            handler->PSendSysMessage("语法格式:._heal 生物编号 血量");
            return false;
        }

        uint32 entry  = (uint32)atoi(s_entry);
        uint32 health = (uint32)atoi(s_health);

        if (Creature* c = player->FindNearestCreature(entry, 1000.0f))
            c->ModifyHealth(health);

        return true;
    }

    // ----------------------------------------------------------
    // 提升等级: _level 等级
    // ----------------------------------------------------------
    static bool HandleLevelCommand(ChatHandler* handler, char const* args)
    {
        Player* player = handler->GetPlayer();
        if (!player)
            return false;

        if (!*args)
        {
            handler->PSendSysMessage("语法格式:._level 等级");
            return false;
        }

        uint32 level = (uint32)atoi(args);

        if (player->GetLevel() >= level)
        {
            handler->PSendSysMessage("你当前等级 {} 大于或等于目标等级 {}", player->GetLevel(), level);
            return true;
        }

        player->GiveLevel(level);
        return true;
    }

    // ----------------------------------------------------------
    // 阵营修改: _set faction 阵营ID
    // ----------------------------------------------------------
    static bool HandleSetFactionCommand(ChatHandler* handler, char const* args)
    {
        if (!*args)
            return false;

        Unit* target = handler->getSelectedUnit();
        if (!target)
        {
            handler->SetSentErrorMessage(true);
            return false;
        }

        uint32 faction = (uint32)atoi(args);

        target->SetFaction(faction);

        if (target->IsCreature())
        {
            handler->PSendSysMessage("[{}][Faction]设置为{}", target->GetName(), faction);
            WorldDatabase.Execute("UPDATE creature_template SET faction = {} WHERE entry = {}", faction, target->GetEntry());
        }
        else if (target->IsPlayer())
        {
            Player* pl = target->ToPlayer();
            handler->PSendSysMessage("[{}][阵营]设置为{}", pl->GetName(), faction);
        }

        return true;
    }

    // ----------------------------------------------------------
    // 缩放: _set scale 倍率
    // ----------------------------------------------------------
    static bool HandleSetScaleCommand(ChatHandler* handler, char const* args)
    {
        if (!*args)
            return false;

        float scale = (float)atof(args);
        if (scale > 10.0f || scale < 0.1f)
        {
            handler->SendErrorMessage(LANG_BAD_VALUE);
            return false;
        }

        Unit* target = handler->getSelectedUnit();
        if (!target || !target->IsCreature())
        {
            handler->SendErrorMessage(LANG_SELECT_CREATURE);
            return false;
        }

        target->SetObjectScale(scale);
        WorldDatabase.Execute("UPDATE creature_template SET scale = {} WHERE entry = {}", scale, target->GetEntry());
        handler->PSendSysMessage("[{}][Scale]设置为{}", target->GetName(), scale);
        return true;
    }

    // ----------------------------------------------------------
    // 模型: _set display 模型ID
    // ----------------------------------------------------------
    static bool HandleSetDisplayCommand(ChatHandler* handler, char const* args)
    {
        if (!*args)
            return false;

        uint32 displayId = (uint32)atoi(args);

        Unit* target = handler->getSelectedUnit();
        if (!target || !target->IsCreature())
        {
            handler->SendErrorMessage(LANG_SELECT_CREATURE);
            return false;
        }

        target->SetDisplayId(displayId);
        handler->PSendSysMessage("[{}][DisplayId]设置为{}", target->GetName(), displayId);
        return true;
    }

    // ----------------------------------------------------------
    // NPC 标记: _set npcflag 数值
    // ----------------------------------------------------------
    static bool HandleSetNpcFlagCommand(ChatHandler* handler, char const* args)
    {
        if (!*args)
            return false;

        uint32 npcflag = (uint32)atoi(args);

        Unit* target = handler->getSelectedUnit();
        if (!target || !target->IsCreature())
        {
            handler->SendErrorMessage(LANG_SELECT_CREATURE);
            return false;
        }

        Creature* creature = target->ToCreature();
        creature->ReplaceAllNpcFlags(NPCFlags(npcflag));
        WorldDatabase.Execute("UPDATE creature_template SET npcflag = {} WHERE entry = {}", npcflag, creature->GetEntry());
        handler->PSendSysMessage("[{}][NpcFlag]设置为{}", creature->GetName(), npcflag);
        return true;
    }

    // ----------------------------------------------------------
    // 改名: _set name 名字
    // ----------------------------------------------------------
    static bool HandleSetNameCommand(ChatHandler* handler, char const* args)
    {
        if (!*args)
            return false;

        std::string name = args;

        Unit* target = handler->getSelectedUnit();
        if (!target || !target->IsCreature())
        {
            handler->SendErrorMessage(LANG_SELECT_CREATURE);
            return false;
        }

        handler->PSendSysMessage("[{}][Name]设置为{}", target->GetName(), name);
        target->SetName(name);
        return true;
    }

    // ----------------------------------------------------------
    // 副名: _set subname 名字
    // ----------------------------------------------------------
    static bool HandleSetSubNameCommand(ChatHandler* handler, char const* args)
    {
        if (!*args)
            return false;

        std::string subName = args;

        Unit* target = handler->getSelectedUnit();
        if (!target || !target->IsCreature())
        {
            handler->SendErrorMessage(LANG_SELECT_CREATURE);
            return false;
        }

        CreatureTemplate const* ci = sObjectMgr->GetCreatureTemplate(target->GetEntry());
        if (!ci)
            return false;

        WorldDatabase.Execute("UPDATE creature_template SET subname = '{}' WHERE entry = {}", subName, target->GetEntry());
        handler->PSendSysMessage("[{}][SubName]设置为{}", target->GetName(), subName);
        return true;
    }

    // ----------------------------------------------------------
    // 竞猜 Duel: _set duel 组别
    // ----------------------------------------------------------
    static bool HandleSetDuelCommand(ChatHandler* handler, char const* args)
    {
        if (!*args)
            return false;

        Player* target = handler->getSelectedPlayer();
        if (!target)
        {
            handler->SendErrorMessage(LANG_PLAYER_NOT_FOUND);
            return false;
        }

        int32 duel = (int32)atoi(args);

        target->SetInt32Value(PLAYER_DUEL_TEAM, duel);
        handler->PSendSysMessage("[Duel组别]设置为{}", duel);
        return true;
    }

    // ----------------------------------------------------------
    // 专业技能: _set skill 缩写 数值
    // ----------------------------------------------------------
    static uint32 GetProfessionSkillId(char const* abbr)
    {
        if (strcmp(abbr, "cy") == 0)   return 182;  // 草药学
        if (strcmp(abbr, "ck") == 0)   return 186;  // 采矿
        if (strcmp(abbr, "bp") == 0)   return 393;  // 剥皮
        if (strcmp(abbr, "dz") == 0)   return 164;  // 锻造
        if (strcmp(abbr, "cf") == 0)   return 197;  // 裁缝
        if (strcmp(abbr, "zp") == 0)   return 165;  // 制皮
        if (strcmp(abbr, "gc") == 0)   return 202;  // 工程学
        if (strcmp(abbr, "lj") == 0)   return 171;  // 炼金
        if (strcmp(abbr, "mw") == 0)   return 773;  // 铭文
        if (strcmp(abbr, "fm") == 0)   return 333;  // 附魔
        if (strcmp(abbr, "jj") == 0)   return 333;  // 附魔(同 fm)
        if (strcmp(abbr, "zb") == 0)   return 129;  // 急救
        if (strcmp(abbr, "pr") == 0)   return 185;  // 烹饪
        if (strcmp(abbr, "dy") == 0)   return 356;  // 钓鱼
        return 0;
    }

    static bool HandleSetSkillCommand(ChatHandler* handler, char const* args)
    {
        if (!*args)
        {
            handler->PSendSysMessage("语法格式: ._set skill 缩写 数值, 如 ._set skill cy 450");
            return false;
        }

        Player* target = handler->getSelectedPlayer();
        if (!target)
        {
            handler->SendErrorMessage(LANG_PLAYER_NOT_FOUND);
            return false;
        }

        char* skillAbbr = strtok(const_cast<char*>(args), " ");
        char* s_value   = strtok(nullptr, " ");
        if (!skillAbbr || !s_value)
            return false;

        uint16 skillId = static_cast<uint16>(GetProfessionSkillId(skillAbbr));
        int32  point   = atoi(s_value);

        if (skillId == 0 || point <= 0)
            return false;

        if (target->HasSkill(skillId) && target->GetSkillValue(skillId) < point)
            target->SetSkill(skillId, 1, point, point);

        return true;
    }

    // ----------------------------------------------------------
    // 重置日常 / 周常任务
    // ----------------------------------------------------------
    static bool HandleResetDailyQuestCommand(ChatHandler* handler, char const* /*args*/)
    {
        if (Player* target = handler->getSelectedPlayer())
            target->ResetDailyQuestStatus();
        return true;
    }

    static bool HandleResetWeeklyQuestCommand(ChatHandler* handler, char const* /*args*/)
    {
        if (Player* target = handler->getSelectedPlayer())
            target->ResetWeeklyQuestStatus();
        return true;
    }

    // ----------------------------------------------------------
    // 召唤生物/物体: _summon id [时间秒]
    // ----------------------------------------------------------
    static bool HandleSummonCommand(ChatHandler* handler, char const* args)
    {
        if (!*args)
            return false;

        char* s_entry = strtok(const_cast<char*>(args), " ");
        if (!s_entry)
            return false;

        int32 entry = (int32)atoi(s_entry);
        uint32 time = 30;
        if (char* s_time = strtok(nullptr, " "))
            time = (uint32)atoi(s_time);

        Player* target = handler->GetPlayer();
        if (!target)
            return false;

        // 正数 -> Creature; 负数 -> GameObject
        if (entry > 0)
            target->SummonCreature(entry, target->GetPositionX(), target->GetPositionY(), target->GetPositionZ(), target->GetOrientation(), TEMPSUMMON_TIMED_DESPAWN, time * IN_MILLISECONDS);
        else if (entry < 0)
            target->SummonGameObject(abs(entry), target->GetPositionX(), target->GetPositionY(), target->GetPositionZ(), target->GetOrientation(), 0, 0, 0, 0, time * IN_MILLISECONDS);

        return true;
    }

    // ----------------------------------------------------------
    // 宠物模型: _morpet 模型ID
    // ----------------------------------------------------------
    static bool HandlePetMorphCommand(ChatHandler* handler, char const* args)
    {
        if (!*args)
            return false;

        Player* target = handler->GetPlayer();
        if (!target)
            return false;

        uint32 displayID = (uint32)atoi(args);

        CreatureModelInfo const* minfo = sObjectMgr->GetCreatureModelInfo(displayID);
        if (!minfo)
        {
            handler->PSendSysMessage("{} 不是一个有效的模型ID", displayID);
            return true;
        }

        if (Pet* pet = target->GetPet())
        {
            pet->SetDisplayId(displayID);
            pet->SetNativeDisplayId(displayID);
            handler->PSendSysMessage("改变宠物模型为 {}", displayID);
        }
        else
        {
            handler->PSendSysMessage("你没有召唤一个宠物");
        }

        return true;
    }

    // ----------------------------------------------------------
    // 死回绑定石: jk
    // ----------------------------------------------------------
    static bool HandleJKCommand(ChatHandler* handler, char const* /*args*/)
    {
        Player* target = handler->GetPlayer();
        if (!target)
            return true;

        if (target->IsAlive())
        {
            ChatHandler(target->GetSession()).SendNotification("死亡状态才可以使用该命令！");
            return true;
        }

        target->TeleportTo(target->m_homebindMapId, target->m_homebindX, target->m_homebindY, target->m_homebindZ, target->GetOrientation());
        return true;
    }

    // ----------------------------------------------------------
    // 表情: emote 表情ID
    // ----------------------------------------------------------
    static bool HandleEmoteCommand(ChatHandler* handler, char const* args)
    {
        if (!*args)
            return false;

        Unit* target = handler->getSelectedUnit();
        if (!target)
            target = handler->GetPlayer();
        if (!target)
            return false;

        target->HandleEmoteCommand((uint32)atoi(args));
        return true;
    }

    // ----------------------------------------------------------
    // 清空背包
    // ----------------------------------------------------------
    static bool HandleClearBagCommand(ChatHandler* handler, char const* /*args*/)
    {
        if (Player* player = handler->GetPlayer())
            for (uint8 i = INVENTORY_SLOT_BAG_START; i < INVENTORY_SLOT_BAG_END; ++i)
                if (Bag* pBag = player->GetBagByPos(i))
                    for (uint32 j = 0; j < pBag->GetBagSize(); ++j)
                        if (Item* item = player->GetItemByPos(i, j))
                            player->DestroyItem(item->GetBagSlot(), item->GetSlot(), true);

        return true;
    }

    // ----------------------------------------------------------
    // 增加经验: _add xp 数量
    // ----------------------------------------------------------
    static bool HandleAddXPCommand(ChatHandler* handler, char const* args)
    {
        if (!*args)
            return false;

        Player* target = handler->getSelectedPlayer();
        if (!target)
        {
            handler->SendErrorMessage(LANG_PLAYER_NOT_FOUND);
            return false;
        }

        uint32 xp = (uint32)atoi(args);
        if (xp == 0)
            return false;

        target->GiveXP(xp, handler->GetPlayer());
        return true;
    }

    // ------------------------------------------------------------------
    // 积分: _add token 数量 —— 对**选中玩家**增减积分(正数加 / 负数扣)
    //   旧核心 `CustomCommand.cpp:1297-1329 HandleAddTokenCommand`(表项在同文件 :133)。
    //
    //   ★ 本命令是**改积分的唯一入口**(2026-09-24 起): economy 侧那套 `.token add|del|sub|set|query`
    //     已删除 —— 它按**角色名**反查账号, 而积分是**账号级**数据(`characters.name` 是
    //     `utf8mb4_bin`, 逐字节比较)⇒ 名字对不上就恒报"找不到角色", 且**没有角色的账号改不了**。
    //     本命令对**选中目标**操作、零名字解析, 天然没有这两个问题(代价: 只能操作**在线**玩家)。
    //
    //   ★ 为什么走 base 的接缝、而不是 include economy 的 `Token.h`:
    //     `modules/` 禁止"领域→领域"include(见 MIGRATION_PROGRESS.md 红线 5)。
    //     积分值的持有者是 mod-zh-economy 的 Token(模块自管表 `_积分_账号`), 它把读写口注册到
    //     `sCF->RegisterTokenProvider`(`CommonFunc.h:319-324`) ⇒ 本文件只用 `sCF->` 的三个方法。
    // ------------------------------------------------------------------
    static bool HandleAddTokenCommand(ChatHandler* handler, int32 amount)
    {
        // ⚠️ 必须先判断接缝有没有注册(economy 域被 `-DDISABLED_AC_MODULES` 关掉时就没有):
        //    否则 `UpdatePlayerToken` 是**空操作**而提示照发 ⇒ 变成"扣不成功但照发"的漏洞
        //    (`CommonFunc.h:136` 明确警告过这一点)。
        if (!sCF->HasTokenProvider())
        {
            handler->PSendSysMessage("积分系统未启用(mod-zh-economy 未加载)，无法增减积分。");
            handler->SetSentErrorMessage(true);
            return false;
        }

        Player* target = handler->getSelectedPlayer();
        if (!target)
        {
            handler->SendErrorMessage(LANG_PLAYER_NOT_FOUND);
            return false;
        }

        // 旧核心是 `atoi(args)` ⇒ 非法串静默得到 0, 于是走 `else` 分支、以 0 的数量写一条
        // "[命令]消耗" 流水(与序位 53 的"已修复缺陷 (d)"同类) ⇒ 这里直接拒绝。
        if (amount == 0)
        {
            handler->PSendSysMessage("语法格式: ._add token <数量>(正数增加, 负数扣减)");
            handler->SetSentErrorMessage(true);
            return false;
        }

        bool const add = (amount > 0);
        int64 const magnitude = add ? int64(amount) : -int64(amount);

        // 流水备注逐字沿用旧核心(`CustomCommand.cpp:1315` / `:1320`)。
        std::string const action = add ? "[命令]获得" : "[命令]消耗";

        // ⚠️ 接缝的 setter 返回 `void`(`CommonFunc.h:141`), 拿不到"实际生效的增量"
        //    ⇒ 用前后两次读值相减得到它。扣减在 economy 侧**钳到 0**(`Token.h` 缺陷 (2))
        //    ⇒ 余额不足时 applied 的绝对值会小于 magnitude, 提示里如实说明。
        int64 const before = sCF->GetPlayerToken(target);
        sCF->UpdatePlayerToken(target, magnitude, add, action);
        int64 const applied = sCF->GetPlayerToken(target) - before;

        // 标签沿用 `__提示文本`(旧 `CustomCommand.cpp:1309` 同源); 未导入数据时退化成空串, 提示会
        // 变成"获得[] X 100"这种看不懂的话 ⇒ 加空串兜底(与 economy 的 `.token` 同款处理)。
        std::string label = sString->GetText(CORE_STR_TYPES(STR_TOKEN));
        if (label.empty())
            label = "积分";

        std::ostringstream oss;
        oss << sCF->GetNameLink(target) << (add ? "获得[" : "扣除[") << label << "] X " << magnitude;

        if (applied != magnitude)
        {
            oss << "，实际" << (add ? "增加 " : "扣除 ")
                << (applied < 0 ? -applied : applied) << "(余额不足，已钳到 0)";
        }

        std::string const text = oss.str();

        // 旧核心的双发行为(`CustomCommand.cpp:1323-1327`): 先给**目标**发一条, 操作者与目标不同
        // 时再给操作者发一条。
        // ⚠️ 必须写成 `PSendSysMessage("{}", text)`, 不能把 text 当**格式串**直接传 —— 格式串里
        //    一旦出现花括号就会抛异常/错位(本项目统一用 `{}` 占位符, 见 AGENTS.md)。
        ChatHandler(target->GetSession()).PSendSysMessage("{}", text);

        Player* self = handler->GetPlayer();
        if (!self || self->GetGUID() != target->GetGUID())
            handler->PSendSysMessage("{}", text);

        return true;
    }

    // ----------------------------------------------------------
    // 群体光环: _add aura 范围 spell_id
    // ----------------------------------------------------------
    static bool HandleAddAuraCommand(ChatHandler* handler, char const* args)
    {
        if (!*args)
            return false;

        Player* player = handler->GetPlayer();
        if (!player)
            return false;

        char* s_zone  = strtok(const_cast<char*>(args), " ");
        char* s_spell = strtok(nullptr, " ");
        if (!s_zone || !s_spell)
        {
            handler->PSendSysMessage("语法格式: ._add aura mapid/-zoneid/all spell_id (正数-我方, 负数-敌方)");
            return false;
        }

        int32 spellid = (int32)atoi(s_spell);
        int32 zoneid  = (int32)atoi(s_zone);

        SpellInfo const* spellInfo = sSpellMgr->GetSpellInfo(abs(spellid));
        if (!spellInfo)
        {
            handler->PSendSysMessage("光环技能 -{} 不存在", abs(spellid));
            return false;
        }

        WorldSessionMgr::SessionMap const& smap = sWorldSessionMgr->GetAllSessions();
        for (auto const& itr : smap)
        {
            if (Player* pl = itr.second->GetPlayer())
            {
                if (pl->IsSpectator() || pl->isDead())
                    continue;

                if (spellid > 0 && pl->GetTeamId() != player->GetTeamId()) continue;
                if (spellid < 0 && pl->GetTeamId() == player->GetTeamId()) continue;

                bool isAll = (strcmp("all", s_zone) == 0);
                if (isAll)
                {
                    pl->AddAura(abs(spellid), pl);
                    continue;
                }

                if (zoneid >= 0 && pl->GetMapId() == static_cast<uint32>(zoneid))
                {
                    pl->AddAura(abs(spellid), pl);
                    continue;
                }

                if (zoneid < 0 && pl->GetZoneId() == static_cast<uint32>(abs(zoneid)))
                    pl->AddAura(abs(spellid), pl);
            }
        }

        return true;
    }

    // ----------------------------------------------------------
    // 创建临时物体: _add gob 物体ID
    // ----------------------------------------------------------
    static bool HandleAddGameObjectCommand(ChatHandler* handler, char const* args)
    {
        if (!*args)
            return false;

        uint32 entry = (uint32)atoi(args);
        if (entry == 0)
            return false;

        Player* player = handler->GetPlayer();
        if (!player)
            return false;

        player->SummonGameObject(entry, player->GetPositionX(), player->GetPositionY(), player->GetPositionZ(), player->GetOrientation(), 0, 0, 0, 0, 30);
        handler->PSendSysMessage("创建临时物体 GO {}", entry);
        return true;
    }

    // ----------------------------------------------------------
    // 奖励: _reward rewId
    // ----------------------------------------------------------
    static bool HandleRewardCommand(ChatHandler* handler, char const* args)
    {
        if (!*args)
        {
            handler->PSendSysMessage("语法格式: ._reward rewId");
            return false;
        }

        if (Player* target = handler->getSelectedPlayerOrSelf())
            sRew->Rew(target, (uint32)atoi(args));

        return true;
    }

    // ----------------------------------------------------------
    // IP 奖励: _rew ip rewId/item ID — 同 IP 多个账号只发一份
    // ----------------------------------------------------------
    static bool HandleRewardIpCommand(ChatHandler* handler, char const* args)
    {
        if (!*args)
        {
            handler->PSendSysMessage("语法格式: ._rew ip rewId ID 或 ._rew ip item ID");
            return false;
        }

        char* type  = strtok(const_cast<char*>(args), " ");
        char* value = strtok(nullptr, " ");
        if (!type || !value)
        {
            handler->PSendSysMessage("语法格式: ._rew ip rewId ID 或 ._rew ip item ID");
            return false;
        }

        uint32 id  = (uint32)atoi(value);
        uint32 via = 0;
        if (strcmp(type, "rewId") == 0) via = 1;
        else if (strcmp(type, "item") == 0) via = 2;

        if (via == 0)
        {
            handler->PSendSysMessage("语法格式: ._rew ip rewId ID 或 ._rew ip item ID");
            return false;
        }

        std::vector<std::string> ipVec;
        WorldSessionMgr::SessionMap const& smap = sWorldSessionMgr->GetAllSessions();
        for (auto const& itr : smap)
        {
            Player* pl = itr.second->GetPlayer();
            if (!pl)
                continue;

            std::string ip = itr.second->GetRemoteAddress();
            if (std::find(ipVec.begin(), ipVec.end(), ip) != ipVec.end())
                continue;

            ipVec.push_back(ip);

            if (via == 1)
                sRew->Rew(pl, id);
            else if (via == 2)
                pl->AddItem(id, 1);
        }

        handler->PSendSysMessage("IP奖励已发放");
        return true;
    }

    // ----------------------------------------------------------
    // 玩家数据: pl
    // ----------------------------------------------------------
    static bool HandlePlayerDataCommand(ChatHandler* handler, char const* /*args*/)
    {
        uint32 playerCount = 0;
        std::vector<std::string> ipVec;

        WorldSessionMgr::SessionMap const& smap = sWorldSessionMgr->GetAllSessions();
        for (auto const& itr : smap)
        {
            WorldSession* ws = itr.second;
            if (!ws || !ws->GetPlayer() || !ws->GetPlayer()->IsInWorld())
                continue;

            std::string ip = ws->GetRemoteAddress();
            if (std::find(ipVec.begin(), ipVec.end(), ip) == ipVec.end())
                ipVec.push_back(ip);

            ++playerCount;
        }

        uint32 onlineCount = sWorldSessionMgr->GetPlayerCount();
        uint32 fakeCount   = onlineCount > playerCount ? onlineCount - playerCount : 0;
        std::string uptime = secsToTimeString(GameTime::GetUptime().count());

        if (handler->IsConsole())
        {
            LOG_INFO("module.zhcommand", "服务器运行 {} 玩家数量{}, IP数量{}, 假人数量{}",
                uptime, playerCount, ipVec.size(), fakeCount);
        }
        else
        {
            handler->PSendSysMessage("服务器运行时间: {}", uptime);
            handler->PSendSysMessage("玩家数量 {}, IP数量 {}, 假人数量 {}", playerCount, ipVec.size(), fakeCount);
        }

        return true;
    }

    // ==============================================================================================
    // 以下 6 条为 2026-09-26 从 inactive 清单**补回**的命令。
    // 共同点: 值 / 数据的持有者是**本层**(核心原生字段 / base / framework 自己), 因此不需要任何
    // 新的中立接缝, 也不违反"禁止领域 → 领域 include"。
    // 逐条判定与不可补项的完整理由见本文件上方的"迁移状态说明"。
    // ==============================================================================================

    // ------------------------------------------------------------------
    // 额外天赋点: _add tps 数量 —— 给**选中玩家**加"永久额外天赋点"
    //   旧核心 `CustomCommand.cpp:1804-1853 HandleAddTalentPointCommand`(表项 :135)。
    //
    //   ★ 机制是**刻意换过**的(不是逐行照抄):
    //     旧核心 = `SetFreeTalentPoints(GetFreeTalentPoints() + n)` + 直写自加列
    //              `account` / `characters`.`extraTalentPoints`, 上限取开关 `ST_EXTRA_TPS`。
    //     那两个列在新核心里 **零命中**(`grep -rn extraTalentPoints modules/ src/` 无结果),
    //     而 `SetFreeTalentPoints` 设的值会被下一次 `InitTalentForLevel()`(升级 / 洗点 / 转职)
    //     按 `CalculateTalentsPoints() - m_usedTalentCount` **重算覆盖** ⇒ 照抄 = 加完就丢。
    //     改用核心**原生**的永久额外天赋点:
    //       * `AddBonusTalent(n)` -> `m_extraBonusTalentCount`(落 `characters.extraBonusTalentCount`,
    //         读在 `PlayerStorage.cpp:5544`, 写在 `Player.cpp:15214/15354`);
    //       * `Player.cpp:13947 CalculateTalentsPoints()` 把它算进去 ⇒ 升级 / 洗点都不丢;
    //       * `InitTalentForLevel()` 重算 `freeTalentPoints` 并下发客户端(旧 `SendTalentsInfoData` 的等价物)。
    //     上限的**开关口径不变**(仍是 `ST_EXTRA_TPS`)。
    //
    //   ★ 顺带修掉旧核心缺陷 (a): `ST_EXTRA_TPS` 配成 0 时旧代码**不拦截**,
    //     直接算 `uint32(0 - 已有点数)` ⇒ 无符号回绕成约 42 亿 ⇒ 玩家拿到天文数字的天赋点。
    //     这里改为"未配置上限就拒绝"。
    // ------------------------------------------------------------------
    static bool HandleAddTalentPointCommand(ChatHandler* handler, int32 amount)
    {
        if (amount <= 0)
            return false;

        Player* target = handler->getSelectedPlayer();
        if (!target)
        {
            handler->SendErrorMessage(LANG_PLAYER_NOT_FOUND);
            return false;
        }

        uint32 const maxExTps = uint32(sSwitch->GetValue(ST_EXTRA_TPS));
        if (maxExTps == 0)
        {
            handler->PSendSysMessage("未配置额外天赋点上限(ST_EXTRA_TPS = 0), 已拒绝执行。");
            handler->SetSentErrorMessage(true);
            return false;
        }

        uint32 const cur = target->GetBonusTalentCount();

        // 旧核心判据是 `extraTps + tp >= maxExTps`(**大于等于**) ⇒ 恰好顶到上限时也走
        // "钳到上限"分支。逐字保留。
        uint32 add = uint32(amount);
        if (cur + uint32(amount) >= maxExTps)
            add = (maxExTps > cur) ? (maxExTps - cur) : 0;

        if (add == 0)
            return false;

        target->AddBonusTalent(add);
        target->InitTalentForLevel();

        std::ostringstream oss;
        oss << sCF->GetNameLink(target) << "获得额外" << add << "个天赋点";
        SendToTargetAndSelf(handler, target, oss.str());

        return true;
    }

    // ------------------------------------------------------------------
    // 额外商业技能点: _add cps 数量 —— 旧核心 `CustomCommand.cpp:1918-1970`
    //
    //   ★ 机制同样**刻意换过**(旧的自加列在新核心零命中):
    //     旧核心把"已加了多少额外商业点"存在自加列 `characters.extraPrimaryTradeSkills` 里,
    //     另有一个自加字段 `Player::maxPrimaryTradeSkills`。两者在新核心
    //     (`grep -rn extraPrimaryTradeSkills / maxPrimaryTradeSkills modules/ src/`) **零命中**。
    //     改用核心原生口径:
    //       * "最大主专业技能数" == `GetFreePrimaryProfessionPoints()` + 已学主专业数
    //         (`GetCommercePoints()` 就是"已学主专业数"; `InitPrimaryProfessions()` 登录时把
    //          自由专业数设为 `CONFIG_MAX_PRIMARY_TRADE_SKILL`, 每学一个主专业由
    //          `Player.cpp:3346` 减 1 ⇒ 两者之和恒等于"当前上限");
    //       * 于是"已加的额外量" = 当前上限 - 配置上限(`CONFIG_MAX_PRIMARY_TRADE_SKILL`);
    //       * 上限仍然取开关 `ST_EXTRA_CPS_LIMIT`(语义不变), 判据照抄旧核心的 `>`。
    //
    //   ⚠️ [已知差异] 原生字段 `PLAYER_CHARACTER_POINTS2` **不落库**: 核心在**每次登录**都调
    //      `InitPrimaryProfessions()`(`PlayerStorage.cpp:5150`)把它重置回配置值, 全仓对该字段
    //      只有 `Player.h:1793-1794` 两个读写口。⇒ 本命令的效果**只在本次会话内有效, 重登后消失**。
    //      旧核心因为多了一列 `extraPrimaryTradeSkills` 所以能持久化 —— 这是本次唯一一条
    //      "机制不可等价迁移"的命令, 已在 features.txt 序位 11 里登记为 [已知差异]。
    // ------------------------------------------------------------------
    static bool HandleAddCommercePointCommand(ChatHandler* handler, int32 amount)
    {
        if (amount <= 0)
            return false;

        Player* target = handler->getSelectedPlayer();
        if (!target)
        {
            handler->SendErrorMessage(LANG_PLAYER_NOT_FOUND);
            return false;
        }

        uint32 const baseMax = uint32(sWorld->getIntConfig(CONFIG_MAX_PRIMARY_TRADE_SKILL));
        uint32 const curMax  = target->GetFreePrimaryProfessionPoints() + sCF->GetCommercePoints(target);
        uint32 const curExtra = (curMax > baseMax) ? (curMax - baseMax) : 0;

        uint32 const limit = uint32(sSwitch->GetValue(ST_EXTRA_CPS_LIMIT));

        uint32 add = uint32(amount);
        if (curExtra + uint32(amount) > limit)
            add = (limit > curExtra) ? (limit - curExtra) : 0;

        if (add == 0)
        {
            handler->PSendSysMessage("额外商业技能点已达到上限{}。", limit);
            handler->SetSentErrorMessage(true);
            return false;
        }

        target->SetFreePrimaryProfessions(uint16(target->GetFreePrimaryProfessionPoints() + add));

        std::ostringstream oss;
        oss << sCF->GetNameLink(target) << "获得额外" << add << "个商业技能点";
        SendToTargetAndSelf(handler, target, oss.str());

        return true;
    }

    // ------------------------------------------------------------------
    // 新增共享传送点: _add pos 备注
    //   旧核心 `CustomCommand.cpp:924-955 HandleAddPosCommand`(表项 :138)。
    //   数据表 `_模板_坐标` 由**本模块**持有(`Scripts.cpp:179 LoadCoordinates`) ⇒ 直接调 `sCustomScript->`。
    //   旧核心读 `max(坐标ID)` 取下一个 ID; 新架构只有中文表名分支(见 `Scripts.h` 文件头)。
    // ------------------------------------------------------------------
    static bool HandleAddPosCommand(ChatHandler* handler, char const* args)
    {
        if (!args || !*args)
        {
            handler->PSendSysMessage("语法格式: ._add pos 备注, 如 ._add pos 主城");
            return false;
        }

        Player* player = handler->GetPlayer();
        if (!player)
            return false;

        uint32 posId = 1;
        // `MAX()` 在空表上返回 NULL ⇒ `Field::Get<uint32>()` 落到 `GetDefaultValue<uint32>()` = 0
        // (`Field.cpp:199-200`) ⇒ posId = 1, 与旧核心一致。
        if (QueryResult result = WorldDatabase.Query("SELECT MAX(`坐标ID`) FROM `_模板_坐标`"))
            posId = result->Fetch()[0].Get<uint32>() + 1;

        // 备注是**玩家可控文本** ⇒ 转义后再拼(旧核心是 `'%s'` 直接拼, 属潜在注入; 这是本命令
        // 唯一一处主动加强的地方, 不影响正常输入的行为)。
        std::string comment = args;
        WorldDatabase.EscapeString(comment);

        WorldDatabase.Execute("INSERT INTO `_模板_坐标` (`坐标ID`,`地图ID`,`X坐标`,`Y坐标`,`Z坐标`,`O坐标`,`备注`) "
                              "VALUES ({},{},{},{},{},{},'{}')",
                              posId, player->GetMapId(),
                              player->GetPositionX(), player->GetPositionY(),
                              player->GetPositionZ(), player->GetOrientation(), comment);

        std::ostringstream oss;
        oss << "[_模板_坐标]新增ID:" << posId << "备注:" << args;
        handler->PSendSysMessage(oss.str());

        // 旧核心此处是 `sCustomCommand->DoCommand(player, ".rl all")`(重载全部配置)。
        // 新核心的 `.rl all` **不重载模块自管表** ⇒ 改为直接调本模块的装载入口(等价且更精确)。
        sCustomScript->LoadCoordinates();

        return true;
    }

    // ------------------------------------------------------------------
    // 内部传送点: _add inerpos posId1 posId2 count
    //   旧核心 `CustomCommand.cpp:957-974 HandleAddInerPosCommand`(表项 :139)。
    //
    //   ⚠️ 旧实现里真正干活的那一行**本来就是注释**:
    //        //sEvent->PrintPos(player, posId1, posId2, count, true);
    //      剩下的只有 `sCustomCommand->DoCommand(player, ".rl all")` —— 即"切三个参数后什么都不做,
    //      只重载配置"。按"旧核心的死代码 / 死功能一律原样保留"登记为等价迁移。
    //      三个参数**不再解析**: 旧代码 `atoi(strtok(NULL, " "))` 在参数不足时是
    //      `atoi(nullptr)`(**UB**), 而结果没有任何消费者 ⇒ 解析纯属风险, 去掉后行为完全一致。
    // ------------------------------------------------------------------
    static bool HandleAddInerPosCommand(ChatHandler* handler, char const* args)
    {
        if (!args || !*args)
        {
            handler->PSendSysMessage("语法格式: ._add inerpos posId1 posId2 count");
            return false;
        }

        Player* player = handler->GetPlayer();
        if (!player)
            return false;

        // 与 `._add pos` 一样: 旧核心靠 `.rl all` 重载, 新核心直接调本模块的装载入口。
        sCustomScript->LoadCoordinates();

        return true;
    }

    // ------------------------------------------------------------------
    // 传送: _tele 坐标ID
    //   旧核心 `CustomCommand.cpp:1557-1574 HandleTeleCommand`(表项 :213)。
    //   旧实现读全局 `PosMap`(由 `Event.cpp:467 LoadPos` 从 `_模板_坐标` 装); 新架构这份数据
    //   同样由**本模块**的 `CustomScript` 持有(`GetCoord` / `TelePlayer`) ⇒ 无接缝。
    // ------------------------------------------------------------------
    static bool HandleTeleCommand(ChatHandler* handler, char const* args)
    {
        if (!*args)
            return false;

        uint32 posId = uint32(atoi(args));

        Player* target = handler->GetPlayer();
        if (!target)
            return false;

        CoordTemplate coord;
        if (sCustomScript->GetCoord(posId, coord))
            target->TeleportTo(coord.MapId, coord.X, coord.Y, coord.Z, coord.O);
        else
            handler->PSendSysMessage("传送点不存在");

        return true;
    }

    // ------------------------------------------------------------------
    // 爆率: _set acc 倍率
    //   旧核心 `CustomCommand.cpp:1972-1996 HandleSetCCCommand`(表项 :161 `{ "acc", … }`)。
    //   两个调用点都在 base: `sDataLoader->AddLootPl`(写 `_属性调整_玩家掉率修改` + 刷新内存表)
    //   与 `sCF->SetLootRate`(刷新倍率缓存) ⇒ 本文件不需要任何新接缝。
    //   旧核心只给**目标**发提示(GM 自己收不到), 这里照抄。
    // ------------------------------------------------------------------
    static bool HandleSetLootRateCommand(ChatHandler* handler, int32 rate)
    {
        Player* target = handler->getSelectedPlayer();
        if (!target)
        {
            handler->SendErrorMessage(LANG_PLAYER_NOT_FOUND);
            return false;
        }

        // 旧核心: `if (vip < 1) { PSendSysMessage("爆率不能低于1倍"); return false; }`
        if (rate < 1)
        {
            handler->PSendSysMessage("爆率不能低于1倍");
            handler->SetSentErrorMessage(true);
            return false;
        }

        sDataLoader->AddLootPl(target, uint32(rate));
        sCF->SetLootRate(target);

        if (target->GetSession())
            ChatHandler(target->GetSession()).PSendSysMessage("{}获得{}倍爆率，小退后在上生效",
                                                              sCF->GetNameLink(target), uint32(rate));

        return true;
    }

private:
    // 旧核心全篇同款的"两行播报"(例: `CustomCommand.cpp:1323-1327`):
    //   先给**目标**发一条; 操作者与目标不是同一个角色时, 再给**操作者**发一条。
    static void SendToTargetAndSelf(ChatHandler* handler, Player* target, std::string const& text)
    {
        if (target && target->GetSession())
            ChatHandler(target->GetSession()).PSendSysMessage(text);

        Player* self = handler->GetSession() ? handler->GetSession()->GetPlayer() : nullptr;
        if (self && (!target || self->GetGUID() != target->GetGUID()))
            handler->PSendSysMessage(text);
    }
};

void AddSC_zh_framework_commandscript()
{
    new zh_framework_commandscript();

    // ----------------------------------------------------------------------------------------------
    // 注册"GM 命令组"执行器 —— `_模板_奖励`.`GM命令组` / `_模板_需求`.`GM命令组` 靠它才能真正执行
    //
    // 旧核心: 业务侧**直调**命令引擎, 无接缝。
    //     `Reward.cpp:261`(在线发奖) / `:454`(邮件奖励) / `Requirement.cpp:700`(需求消费)
    //     都是 `sCustomCommand->DoCommand(player, itr->command);`
    // 新架构: Reward / Requirement 只持有回调口 `m_cmdRunner`, 实现由本模块注入 ——
    //     使用点 `Reward.cpp:227-229` / `:411-413`、`Requirement.cpp:541-543`, 三处都是
    //     `if (!cmd.command.empty() && m_cmdRunner) m_cmdRunner(player, cmd.command);`
    //
    // ⚠️ 此前**全仓无任何注册方** ⇒ `m_cmdRunner` 恒为空 ⇒ 上面三处条件全部短路 ⇒
    //    两张模板表的 `GM命令组` **配了也不执行, 且无日志无提示**(静默缺口)。
    //    `features.txt` 的 Requirement 小节早就写明"`RegisterCmdRunner(执行命令组)` —— Command(序位 11)",
    //    但代码里一直没补 —— 本函数补上这一环。
    //
    // 注册点放在 `AddSC_*()` 里是 B4 起的既定做法(见 `Token.cpp:339-344` / `HonorRankHooks.cpp:81-99`):
    //    脚本装载早于世界初始化 ⇒ 保证任何 `sReq->Check` / `sRew->Rew` 之前执行器已就绪。
    //
    // 两个口的签名一致(`std::function<void(Player*, std::string const&)>`) ⇒ 共用一个 lambda。
    // 注意 `DoCommand` 内部会临时提权到 `SEC_CONSOLE` 并把选中目标锁到玩家自己(执行后均恢复),
    // 见 `Command.cpp:94` / `:103` / `:122-124` —— 这正是"玩家身份执行 GM 命令"能成立的原因。
    // ----------------------------------------------------------------------------------------------
    auto const runCmdGroup = [](Player* player, std::string const& command)
    {
        sCustomCommand->DoCommand(player, command);
    };

    sRew->RegisterCmdRunner(runCmdGroup);
    sReq->RegisterCmdRunner(runCmdGroup);
}
