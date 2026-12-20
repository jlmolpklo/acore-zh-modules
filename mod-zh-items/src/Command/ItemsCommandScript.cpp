/*
 * mod-zh-items / GM 命令批次: `._add items`(2026-09-26 补回)
 *
 * 旧核心: `xiaohuaiazcore/src/server/scripts/Custom/Command/CustomCommand.cpp:1033-1052`
 *         `HandleAddItemsCommand` —— 表项 `{ "items", SEC_GAMEMASTER, false, … }`(:145)。
 *
 *   static bool HandleAddItemsCommand(ChatHandler* handler, const char* args)
 *   {
 *       if (!*args) return false;
 *       Player* target = handler->getSelectedPlayer();
 *       if (!target) { LANG_PLAYER_NOT_FOUND; return false; }
 *       uint32 categoryId = atoi(args);
 *       sItemMod->AddCategoryItem(handler->GetSession()->GetPlayer(), target, categoryId);
 *       return true;
 *   }
 *
 * 语义: "按**分类**给选中玩家发一批物品", 第 1 参是**操作者**(用于播报"谁给的"), 第 2 参才是收件人。
 * 两个 Player 都由调用方给, 无返回值。
 *
 * ==================================================================================================
 * 为什么这条命令落在 mod-zh-items 自己身上
 * ==================================================================================================
 * 值与配置表(`_物品_分类` 一族)的持有者是 `ItemMod`(mod-zh-items), 而 `mod-zh-framework` 是
 * **比领域更低的层** ⇒ 它不能 `#include "ItemMod.h"`(领域 → 领域 include 属禁用矩阵, 见
 * MIGRATION_FINAL §8.2)。base 也没有对应的中立接缝(这条命令只被自己一个模块用到, 不值得新开)。
 * ⇒ 与 `mod-zh-chars/src/Command/CharsCommandScript.cpp` 同款: **模块私有命令由模块自己注册**,
 *   并把子命令**并入** framework 已注册的 `._add` 分类表。
 *
 * ⚠️ 合并机制与硬约束(同一个键只能有一处注册)详见 CharsCommandScript.cpp 的文件头第二节;
 *    本文件用到的键 `items` 与 framework(`token/xp/aura/gob/tps/cps/pos/inerpos`)、
 *    chars(`sps/rankvalue/spiritpower/maxspiritpower/talismanvalue/rune/skill/viptps`)互不重叠。
 */

#include "Chat.h"          // ChatHandler + ChatCommand.h(ChatCommandTable / Console) + Player.h
#include "CommandScript.h" // CommandScript
#include "ItemMod.h"       // sItemMod
#include "Language.h"      // LANG_PLAYER_NOT_FOUND

using namespace Acore::ChatCommands;

namespace
{
class ZhItemsCommandScript : public CommandScript
{
public:
    ZhItemsCommandScript() : CommandScript("ZhItemsCommandScript") { }

    ChatCommandTable GetCommands() const override
    {
        static ChatCommandTable addCommandTable =
        {
            { "items", HandleAddItemsCommand, SEC_GAMEMASTER, Console::No }
        };

        static ChatCommandTable commandTable =
        {
            { "_add", addCommandTable }
        };

        return commandTable;
    }

    // ----------------------------------------------------------------------------------------------
    // ._add items <分类ID> — 按分类给选中玩家发物品(旧 CustomCommand.cpp:1033-1052)
    // ----------------------------------------------------------------------------------------------
    static bool HandleAddItemsCommand(ChatHandler* handler, int32 categoryId)
    {
        // 旧核心第一句是 `if (!*args) return false;` ⇒ 空参数静默拒绝。类型化参数下"没给参数"
        // 由框架自己报 usage, 这里只需挡 `<= 0`(旧核心的 `atoi` 对非法串给 0 ⇒ 同样落空)。
        if (categoryId <= 0)
            return false;

        Player* target = handler->getSelectedPlayer();
        if (!target)
        {
            handler->SendErrorMessage(LANG_PLAYER_NOT_FOUND);
            return false;
        }

        // ⚠️ 旧核心这里是 `handler->GetSession()->GetPlayer()` **裸解引用**; 本命令是
        //    `Console::No`(控制台进不来), 仍加一条守卫, 与全仓其它命令一致。
        Player* sender = handler->GetSession() ? handler->GetSession()->GetPlayer() : nullptr;
        if (!sender)
            return false;

        // 第 1 参 = 操作者(旧核心原样), 第 2 参 = 收件人。
        sItemMod->AddCategoryItem(sender, target, uint32(categoryId));

        return true;
    }
};
} // namespace

void AddSC_zh_items_command()
{
    new ZhItemsCommandScript();
}
