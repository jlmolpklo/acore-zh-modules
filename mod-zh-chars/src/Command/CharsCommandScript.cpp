/*
 * mod-zh-chars / GM 命令批次: 本领域自管的 `._add` / `._set` / `._reset` 子命令
 * (2026-09-26 补回 —— 旧 `xiaohuaiazcore/.../Custom/Command/CustomCommand.cpp`)
 *
 * ==================================================================================================
 * 一、为什么这些命令**由本模块自己注册**, 而不是塞进 framework 的 `Command.cpp`
 * ==================================================================================================
 *
 * 旧核心把全部 GM 命令放在**一个**编译单元里, 业务侧直接 `sStatPoints->…` / `sTalisman->…`。
 * 新架构下这条捷径不成立:
 *
 *   * `modules/` 禁止"领域 → 领域"include(见 MIGRATION_FINAL §8.2 的禁用矩阵), 而
 *     `mod-zh-framework` 是**比各领域更低的层**(证据: 本模块 `StatPoints.cpp:16` /
 *     `Talisman.cpp:23` / `VIP.cpp:25` 等都 `#include "Reward.h"` / `"Requirement.h"`,
 *     方向恒为 领域 → framework) ⇒ framework 的 `Command.cpp` **不能** include
 *     `StatPoints.h` / `Talisman.h` / …。
 *   * base(`CommonFunc`)只为**被跨模块读写的旧自定义字段**开了接缝(积分 / 掉落 / 挑战等级…),
 *     `sps` / `rankvalue` / `talismanvalue` / `rune` / `spiritpower` / `viplevel` 这些
 *     **值只被自己一个模块碰** ⇒ 给它们各开一条 base 接缝属于净增 API 面, 没有收益。
 *   * 铁律"函数要跟着**数据**走": 这些 handler 读写的全是本模块的私有状态
 *     (`StatPoints::_states` / `Talisman` / `Rune` / `VIP::_states` …) ⇒ 落点就是数据持有者。
 *
 * ⇒ 采用与 `mod-zh-economy` 的 `.cdk` / `._blackmarket`、`mod-zh-misc` 的 `.qd`
 *   完全同款的做法: **模块私有命令由模块自己注册**(framework `features.txt` 序位 11 亦如此记载)。
 *
 * ==================================================================================================
 * 二、★ 关键前提: `._add` / `._set` / `._reset` 是**可多模块贡献的共享分类表**
 * ==================================================================================================
 *
 * framework 已经在自己的 `GetCommands()` 里注册了 `{ "_add", addCommandTable }` 等**分类节点**。
 * 本文件再注册一个同名的 `{ "_add", … }` 会不会把 framework 那张表**覆盖**掉?
 * —— **不会**。逐行核对核心 `ChatCommand.cpp:47-67 ChatCommandNode::LoadCommandsIntoMap()`:
 *
 *     std::vector<std::string_view> const tokens = Acore::Tokenize(builder._name, '.', false);
 *     ChatSubCommandMap* subMap = &map;
 *     for (std::size_t i = 0, n = (tokens.size() - 1); i < n; ++i)
 *         subMap = &((*subMap)[tokens[i]]._subCommands);
 *     ((*subMap)[tokens.back()]).LoadFromBuilder(builder);      // ← std::map 的 operator[]
 *
 * `ScriptMgr::GetChatCommands()`(`ScriptDefines/CommandScript.cpp:22-33`)把所有 CommandScript 的
 * 表**顺序拼成一个 vector** 再交给它, 而这里用的是 `std::map::operator[]` —— 节点**已存在就复用**,
 * 于是第二个 `{ "_add", … }` 只是把子表**并进**已有节点, framework 的 `token/xp/aura/gob` 原样保留。
 * (命令表是 `std::map`, 按名字排序 ⇒ 注册顺序无关。)
 *
 * ⚠️ 唯一的硬约束: **同一个键只能有一处注册**。`LoadFromBuilder()` 对叶子节点有
 *    `ASSERT(!_invoker, "Duplicate blank sub-command.")` ⇒ 两个模块注册同名叶子会直接断言失败。
 *    本文件用到的键(见下面 `GetCommands()`)与 framework / items 的**互不重叠**,
 *    新增子命令前先 grep 全仓的 `ChatCommandTable`。
 *
 * ==================================================================================================
 * 三、本文件承载的命令(旧 handler 行号 → 落点)
 * ==================================================================================================
 *
 *   `._add sps`            CustomCommand.cpp:1388  → StatPoints::AddStatPointsCapped + GetOwnedPoints
 *   `._add rankvalue`      CustomCommand.cpp:1221  → Rank::Update(target, value, true)
 *   `._add spiritpower`    CustomCommand.cpp:1244  → SpiritPower::Update(target, value, ins)
 *   `._add maxspiritpower` CustomCommand.cpp:1269  → SpiritPower::UpdateMax
 *   `._add talismanvalue`  CustomCommand.cpp:1054  → Talisman::AddTalismanValue + SaveTalisManValue
 *   `._add rune`           CustomCommand.cpp:1006  → Rune::Add
 *   `._add skill`          CustomCommand.cpp:976   → CustomSkill::LearnSkill
 *   `._add viptps`         CustomCommand.cpp:1855  → VIP::GetVipLevel 分档 + 核心原生天赋点
 *   `._set viplevel`       CustomCommand.cpp:1998  → VIP::SetVipLevel(两步写) + 升级三件套
 *   `._set maxspiritpower` CustomCommand.cpp:1785  → SpiritPower::UpdateMax
 *   `._reset sps`          CustomCommand.cpp:1435  → StatPoints::ResetPoints
 *
 * 不属于本文件的(落点已定, 见各模块 features.txt):
 *   `._add tps` / `._add cps` / `._set acc` / `._add pos` / `._add inerpos` / `_tele`
 *       → framework(值在核心原生字段 / base / framework 自己的 `_模板_坐标` 上)
 *   `._add items` → mod-zh-items(`ItemMod::AddCategoryItem`)
 *
 * ==================================================================================================
 * 四、两条落地纪律(与全仓一致)
 * ==================================================================================================
 *
 * 1. **提示文案的占位符是 `{}` 不是 `%s`**。旧核心是 `PSendSysMessage("... %u ...", v)`,
 *    新核心的 `ChatHandler::PSendSysMessage(char const* fmt, Args&&...)` 走 `Acore::StringFormat`
 *    (fmt 风格, 见 `Chat.h:139-144`) ⇒ 逐条改写, 不要照抄 `%s`/`%u`。
 *    ⚠️ 例外: `sString->GetText()` 取出的**字符串表**文案仍是 `%s`(那是 `CoreString::Format`
 *    的 varargs 口径), 见 `._set viplevel` 里的 `STR_VIP_UP`。
 *
 * 2. **"先给目标发、操作者不同再发一次"的两行播报照抄**(旧核心全篇同款),
 *    收敛成本文件的 `SendToTargetAndSelf()`。
 */

#include <cstring>
#include <sstream>
#include <string>

#include "Chat.h"          // ChatHandler + ChatCommand.h(内含 ChatCommandTable / Console) + Player.h
#include "CommandScript.h" // CommandScript
#include "CommonFunc.h"    // sCF->GetNameLink / BroadcastScreenMessage
#include "Language.h"      // LANG_PLAYER_NOT_FOUND
#include "MyString.h"      // sString + CORE_STR_TYPES / STR_VIP_UP
#include "Rank.h"          // sRank
#include "Rune.h"          // sRune
#include "Skill.h"         // sCustomSkill
#include "SpiritPower.h"   // sSpiritPower
#include "StatPoints.h"    // sStatPoints
#include "Switch.h"        // sSwitch + ST_SPS_LIMIT
#include "Talisman.h"      // sTalisman
#include "VIP.h"           // sVIP

using namespace Acore::ChatCommands;

namespace
{
// --------------------------------------------------------------------------------------------------
// 旧核心全篇同款的两行播报(例: `CustomCommand.cpp:1323-1327`):
//     先给**目标**发一条;
//     操作者与目标不是同一个角色时, 再给**操作者**发一条。
// --------------------------------------------------------------------------------------------------
void SendToTargetAndSelf(ChatHandler* handler, Player* target, std::string const& text)
{
    if (target && target->GetSession())
        ChatHandler(target->GetSession()).PSendSysMessage(text);

    Player* self = handler->GetSession() ? handler->GetSession()->GetPlayer() : nullptr;
    if (self && (!target || self->GetGUID() != target->GetGUID()))
        handler->PSendSysMessage(text);
}

class ZhCharsCommandScript : public CommandScript
{
public:
    ZhCharsCommandScript() : CommandScript("ZhCharsCommandScript") { }

    ChatCommandTable GetCommands() const override
    {
        // ⚠️ 这三张子表会被**并入** framework 已注册的 `_add` / `_set` / `_reset` 分类节点
        //    (机制见文件头第二节), 键名与 framework / items 的互不重叠。
        static ChatCommandTable addCommandTable =
        {
            { "sps",            HandleAddStatPointCommand,      SEC_GAMEMASTER, Console::No },
            { "rankvalue",      HandleAddRankValueCommand,      SEC_GAMEMASTER, Console::No },
            { "spiritpower",    HandleAddSpiritPowerCommand,    SEC_GAMEMASTER, Console::No },
            { "maxspiritpower", HandleAddMaxSpiritPowerCommand, SEC_GAMEMASTER, Console::No },
            { "talismanvalue",  HandleAddTalismanValueCommand,  SEC_GAMEMASTER, Console::No },
            { "rune",           HandleAddRuneCommand,           SEC_GAMEMASTER, Console::No },
            { "skill",          HandleAddSkillCommand,          SEC_GAMEMASTER, Console::No },
            { "viptps",         HandleAddVIPTalentPointCommand, SEC_GAMEMASTER, Console::No }
        };

        static ChatCommandTable setCommandTable =
        {
            { "viplevel",       HandleSetVIPCommand,            SEC_GAMEMASTER, Console::No },
            { "maxspiritpower", HandleSetMaxSpiritPowerCommand, SEC_GAMEMASTER, Console::No }
        };

        static ChatCommandTable resetCommandTable =
        {
            { "sps", HandleResetStatPointsCommand, SEC_GAMEMASTER, Console::No }
        };

        static ChatCommandTable commandTable =
        {
            { "_add",   addCommandTable },
            { "_set",   setCommandTable },
            { "_reset", resetCommandTable }
        };

        return commandTable;
    }

    // ----------------------------------------------------------------------------------------------
    // ._add sps <点数> — 加斗气点(旧 CustomCommand.cpp:1388-1433 HandleAddStatPointCommand)
    // ----------------------------------------------------------------------------------------------
    static bool HandleAddStatPointCommand(ChatHandler* handler, int32 amount)
    {
        Player* target = handler->getSelectedPlayer();
        if (!target)
        {
            handler->SendErrorMessage(LANG_PLAYER_NOT_FOUND);
            return false;
        }

        // 旧核心只挡 `statpoint < 0`, 于是 `._add sps 0` / `._add sps abc`(atoi -> 0)会走完流程并
        // 打一条"获得[斗气点] X 0"。改用**类型化参数**后非法串由框架报错, 这里只需挡 `<= 0`
        // (与 `._add token` 2026-09-24 的同类修复口径一致)。
        if (amount <= 0)
            return false;

        // ⚠️ 顺序照抄旧核心: **先**判"总数 + 本次 >= 上限"并提示, **再**把数量钳到上限。
        //    (旧核心在这一步就把提示打出去了, 即使随后仍能加进去一部分。)
        uint32 const limit = uint32(sSwitch->GetValue(ST_SPS_LIMIT));
        uint32 const owned = sStatPoints->GetOwnedPoints(target);

        if (owned + uint32(amount) >= limit && target->GetSession())
            ChatHandler(target->GetSession()).PSendSysMessage("斗气点数已达到最大值{}", limit);

        // `AddStatPointsCapped` = 旧命令的"顶到上限为止"语义(与奖励路径的 `AddStatPoints` 不同,
        // 后者是"未达上限就整笔加", 见 StatPoints.h 的说明)。
        uint32 const added = sStatPoints->AddStatPointsCapped(target, amount);
        if (added == 0)
            return false;

        std::ostringstream oss;
        oss << sCF->GetNameLink(target) << "获得[斗气点] X " << added;
        SendToTargetAndSelf(handler, target, oss.str());

        return true;
    }

    // ----------------------------------------------------------------------------------------------
    // ._reset sps — 重置斗气点(旧 CustomCommand.cpp:1435-1452 HandleResetStatPointsCommand)
    // ----------------------------------------------------------------------------------------------
    static bool HandleResetStatPointsCommand(ChatHandler* handler, char const* /*args*/)
    {
        Player* target = handler->getSelectedPlayer();
        if (!target)
        {
            handler->SendErrorMessage(LANG_PLAYER_NOT_FOUND);
            return false;
        }

        sStatPoints->ResetPoints(target);

        std::ostringstream oss;
        oss << sCF->GetNameLink(target) << "[斗气点]已经重置";
        SendToTargetAndSelf(handler, target, oss.str());

        return true;
    }

    // ----------------------------------------------------------------------------------------------
    // ._add rankvalue <数值> — 加自定义等级值(旧 CustomCommand.cpp:1221-1242)
    // ----------------------------------------------------------------------------------------------
    static bool HandleAddRankValueCommand(ChatHandler* handler, int32 amount)
    {
        Player* target = handler->getSelectedPlayer();
        if (!target)
        {
            handler->SendErrorMessage(LANG_PLAYER_NOT_FOUND);
            return false;
        }

        // 旧核心: `uint32 value = atoi(args); if (value == 0) return false;` —— 负值会被转成巨大的
        // uint32 加进去。这里同样只放行正数(非法串由类型化参数在框架层拦掉)。
        if (amount <= 0)
            return false;

        if (target->GetSession())
            ChatHandler(target->GetSession()).PSendSysMessage("你获得了{}点服务器经验值", amount);

        // 第 3 参 `updateDB = true` —— 旧核心原样。
        sRank->Update(target, uint32(amount), true);

        return true;
    }

    // ----------------------------------------------------------------------------------------------
    // ._add spiritpower <正/负数> — 增/减灵力(旧 CustomCommand.cpp:1244-1267)
    // ----------------------------------------------------------------------------------------------
    static bool HandleAddSpiritPowerCommand(ChatHandler* handler, int32 amount)
    {
        Player* target = handler->getSelectedPlayer();
        if (!target)
        {
            handler->SendErrorMessage(LANG_PLAYER_NOT_FOUND);
            return false;
        }

        if (amount == 0)
            return false;

        // 旧核心: 正数 `Update(target, value, /*ins=*/true)`, 负数 `Update(target, abs(value), false)`。
        // `SpiritPower::Update(Player*, uint32, bool ins = true, bool notice = true)` 的签名
        // 与旧核心**逐字一致**(见 SpiritPower.h:63 与旧 SpiritPower.h:12), 第 4 参取默认值。
        if (amount > 0)
            sSpiritPower->Update(target, uint32(amount), true);
        else
            sSpiritPower->Update(target, uint32(-amount), false);

        return true;
    }

    // ----------------------------------------------------------------------------------------------
    // ._add maxspiritpower <正/负数> — 增/减灵力上限(旧 CustomCommand.cpp:1269-1295)
    // ----------------------------------------------------------------------------------------------
    static bool HandleAddMaxSpiritPowerCommand(ChatHandler* handler, int32 amount)
    {
        Player* target = handler->getSelectedPlayer();
        if (!target)
        {
            handler->SendErrorMessage(LANG_PLAYER_NOT_FOUND);
            return false;
        }

        if (amount == 0)
            return false;

        // 旧核心读的是自定义字段 `player->MaxSpiritPower`; 新架构里它归本模块的 `_states`
        // ⇒ 用公开读取口 `GetMaxValue()` 取当前值(与旧核心同口径)。
        int32 maxValue = int32(sSpiritPower->GetMaxValue(target)) + amount;
        if (maxValue <= 0)
            maxValue = 0;

        sSpiritPower->UpdateMax(target, uint32(maxValue));

        return true;
    }

    // ----------------------------------------------------------------------------------------------
    // ._set maxspiritpower <数值> — 直接设灵力上限(旧 CustomCommand.cpp:1785-1802)
    // ----------------------------------------------------------------------------------------------
    static bool HandleSetMaxSpiritPowerCommand(ChatHandler* handler, int32 amount)
    {
        Player* target = handler->getSelectedPlayer();
        if (!target)
        {
            handler->SendErrorMessage(LANG_PLAYER_NOT_FOUND);
            return false;
        }

        // 旧核心无任何校验, 直接把 `int32` 交给 `UpdateMax(Player*, uint32)` ⇒ 负数变巨大值。照抄该口径。
        sSpiritPower->UpdateMax(target, uint32(amount));

        return true;
    }

    // ----------------------------------------------------------------------------------------------
    // ._add talismanvalue <数值> — 加法宝本命值(旧 CustomCommand.cpp:1054-1074)
    // ----------------------------------------------------------------------------------------------
    static bool HandleAddTalismanValueCommand(ChatHandler* handler, int32 amount)
    {
        Player* target = handler->getSelectedPlayer();
        if (!target)
        {
            handler->SendErrorMessage(LANG_PLAYER_NOT_FOUND);
            return false;
        }

        // 旧核心: `uint32 value = atoi(args);` —— 无 0 值守卫, 0 也会走一遍"加 0 + 落库"。
        // 这里加一条 `<= 0` 的守卫(与同批其它命令一致; 0 值加进去只是白写一次库)。
        if (amount <= 0)
            return false;

        // 第 3 参 `kill = false`(不是击杀奖励路径) + 立即落库 —— 旧核心两行原样。
        sTalisman->AddTalismanValue(target, uint32(amount), false);
        sTalisman->SaveTalisManValue(target);

        return true;
    }

    // ----------------------------------------------------------------------------------------------
    // ._add rune <法术ID> — 给玩家开一枚符文(旧 CustomCommand.cpp:1006-1031)
    // ----------------------------------------------------------------------------------------------
    static bool HandleAddRuneCommand(ChatHandler* handler, int32 spellId)
    {
        Player* target = handler->getSelectedPlayer();
        if (!target)
        {
            handler->SendErrorMessage(LANG_PLAYER_NOT_FOUND);
            return false;
        }

        if (spellId <= 0)
            return false;

        sRune->Add(target, uint32(spellId));

        return true;
    }

    // ----------------------------------------------------------------------------------------------
    // ._add skill <技能ID> [unlearn] — 学/忘自定义技能(旧 CustomCommand.cpp:976-998)
    // ----------------------------------------------------------------------------------------------
    // 两个参数 ⇒ 保持 `char const*` 形态(旧核心用 `strtok` 切)。
    static bool HandleAddSkillCommand(ChatHandler* handler, char const* args)
    {
        if (!args || !*args)
        {
            handler->PSendSysMessage("语法格式: ._add skill 技能ID [unlearn]");
            return false;
        }

        Player* target = handler->getSelectedPlayer();
        if (!target)
        {
            handler->SendErrorMessage(LANG_PLAYER_NOT_FOUND);
            return false;
        }

        char* s_skillId = strtok(const_cast<char*>(args), " ");
        char* s_unlearn = strtok(nullptr, " ");

        if (!s_skillId)
            return false;

        uint32 const skillId = uint32(atoi(s_skillId));
        // 旧核心: 第 2 参为 `-1` 时**忘掉**该技能(`LearnSkill(target, skillId, false)`),
        // 其它值(含未填 ⇒ atoi(nullptr) 的 0)都是**学习**。逐字保留该判据。
        int const unlearn = s_unlearn ? atoi(s_unlearn) : 0;

        if (unlearn == -1)
            sCustomSkill->LearnSkill(target, skillId, false);
        else
            sCustomSkill->LearnSkill(target, skillId);

        return true;
    }

    // ----------------------------------------------------------------------------------------------
    // ._add viptps <点数> — 按会员等级分档给"额外天赋点"(旧 CustomCommand.cpp:1855-1915)
    // ----------------------------------------------------------------------------------------------
    static bool HandleAddVIPTalentPointCommand(ChatHandler* handler, int32 amount)
    {
        Player* target = handler->getSelectedPlayer();
        if (!target)
        {
            handler->SendErrorMessage(LANG_PLAYER_NOT_FOUND);
            return false;
        }

        if (amount <= 0)
            return false;

        // 旧核心的分档表(逐字保留): 会员等级 1..6 -> 额外天赋点上限。
        // ⚠️ 旧核心读的是自定义字段 `player->vipLevel`; 新架构归本模块的 VIP(`_states`)
        //    ⇒ 走公开读取口 `sVIP->GetVipLevel()`。
        uint32 maxExTps = 0;
        switch (sVIP->GetVipLevel(target))
        {
            case 1: maxExTps = 3;  break;
            case 2: maxExTps = 8;  break;
            case 3: maxExTps = 15; break;
            case 4: maxExTps = 24; break;
            case 5: maxExTps = 36; break;
            case 6: maxExTps = 50; break;
            default: break;
        }

        // ★ 已修复的旧核心缺陷 (a): `maxExTps == 0`(非会员 / 等级 > 6)时旧核心**不拦截**,
        //   直接算 `uint32(maxExTps - extraTps)` ⇒ `0 - 已有点数` 在无符号下**回绕**成约 42 亿,
        //   再 `SetFreeTalentPoints(free + 那个数)` ⇒ 非会员玩家会拿到一个天文数字的天赋点。
        //   这里改为"非会员直接拒绝"。详见 features.txt 序位 41 的三段式留痕。
        if (maxExTps == 0)
        {
            SendToTargetAndSelf(handler, target, "该玩家没有会员等级, 无法获得会员额外天赋点");
            return false;
        }

        uint32 const cur = target->GetBonusTalentCount();

        // 旧核心的判据是 `extraTps + tp >= maxExTps`(**大于等于**, 不是大于) ⇒ 恰好顶到上限时
        // 也走"钳到上限"分支。逐字保留。
        uint32 add = uint32(amount);
        if (cur + uint32(amount) >= maxExTps)
            add = (maxExTps > cur) ? (maxExTps - cur) : 0;

        if (add == 0)
            return false;

        // ★ 与旧核心的**机制差异**(刻意的, 见 features.txt 序位 41 的三段式留痕):
        //   旧核心是 `SetFreeTalentPoints(GetFreeTalentPoints() + n)` + 直写自加列
        //   `account/characters.extraTalentPoints`。这两个列在新核心里**零命中**
        //   (`grep -rn extraTalentPoints modules/ src/` 无结果), 而 `SetFreeTalentPoints` 设的值
        //   会被下一次 `InitTalentForLevel()`(升级 / 洗点 / 转职)按
        //   `CalculateTalentsPoints() - m_usedTalentCount` **重算覆盖** ⇒ 照抄等于加完就丢。
        //   新核心自带**原生**的"永久额外天赋点": `m_extraBonusTalentCount`
        //   (`characters.extraBonusTalentCount` 列, 读写见 CharacterDatabase.cpp:74/344/351),
        //   且 `Player.cpp:13947 CalculateTalentsPoints()` 会把它算进去 ⇒ 升级/洗点都不丢。
        target->AddBonusTalent(add);
        target->InitTalentForLevel();   // 内含 `SendTalentsInfoData(false)`(旧核心那句的等价物)

        std::ostringstream oss;
        oss << sCF->GetNameLink(target) << "获得额外" << add << "个天赋点";
        SendToTargetAndSelf(handler, target, oss.str());

        return true;
    }

    // ----------------------------------------------------------------------------------------------
    // ._set viplevel <等级> — 直接设置会员等级(旧 CustomCommand.cpp:1998-2044)
    // ----------------------------------------------------------------------------------------------
    static bool HandleSetVIPCommand(ChatHandler* handler, int32 vip)
    {
        Player* target = handler->getSelectedPlayer();
        if (!target)
        {
            handler->SendErrorMessage(LANG_PLAYER_NOT_FOUND);
            return false;
        }

        if (vip < 1)
            return false;

        if (sVIP->GetVipLevel(target) >= uint32(vip))
        {
            handler->PSendSysMessage("{}VIP等级已经大于或者等于这个等级了无法在使用.", sCF->GetNameLink(target));
            return false;
        }

        // 旧核心是**两步写**(`account` 列 + `player->vipLevel`), 新架构收敛到 `SetVipLevel` 一个口,
        // 它内部两步都做(见 VIP.h 的说明)。
        sVIP->SetVipLevel(target, uint32(vip));

        std::ostringstream oss;
        oss << sCF->GetNameLink(target) << "获得VIP等级" << uint32(vip);
        SendToTargetAndSelf(handler, target, oss.str());

        // ---- 升级三件套(旧 CustomCommand.cpp:2036-2041, 顺序逐字保留) ----
        //   ① 取当前等级的称号/图标
        //   ② 施放视觉特效法术 61456
        //   ③ 全服屏幕中央播报 `STR_VIP_UP`
        std::string title;
        std::string icon;
        sVIP->GetVIPTitle(target, title, icon);

        target->CastSpell(target, 61456, true, nullptr, nullptr, target->GetGUID());

        // ⚠️ 两套占位符: 字符串表(`__提示文本` / `sString->GetText`)里的文案仍是 `%s` 口径,
        //    由 `CoreString::Format`(varargs)消费 —— **不要**改成 `{}`。
        std::string const text = sString->Format(sString->GetText(CORE_STR_TYPES(STR_VIP_UP)),
                                                 sCF->GetNameLink(target).c_str(), title.c_str());

        // 旧核心是 `sWorld->SendScreenMessage(msg)`(无 target / 非 GM ⇒ 全服
        // `CHAT_MSG_RAID_BOSS_EMOTE` 广播, 旧 World.cpp:2451-2463)。新核心已删除该方法
        // ⇒ 用 base 的等价实现(CommonFunc.h 说明: **不是** `SendMsGToAll`, 那个发的是
        // `AreaTriggerMessage`, 呈现不同)。
        sCF->BroadcastScreenMessage(text);

        return true;
    }
};
} // namespace

void AddSC_zh_chars_command()
{
    new ZhCharsCommandScript();
}
