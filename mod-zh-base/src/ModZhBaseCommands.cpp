/*
 * This file is part of the AzerothCore Project database integration for mod-zh-base.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT
 * ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or
 * FITNESS FOR A PARTICULAR PURPOSE. See the GNU General Public License for
 * more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program. If not, see <http://www.gnu.org/licenses/>.
 */

#include "Chat.h"
#include "CommandScript.h"
#include "MyString.h"
#include "RBAC.h"

using namespace Acore::ChatCommands;

class mod_zh_base_commandscript : public CommandScript
{
public:
    mod_zh_base_commandscript() : CommandScript("mod_zh_base_commandscript") { }

    ChatCommandTable GetCommands() const override
    {
        static ChatCommandTable commandTable =
        {
            { "text", HandleZhBaseTextCommand, rbac::RBAC_PERM_COMMAND_STRING, Console::No }
        };

        return commandTable;
    }

    // .text <ID> — 显示 __提示文本 表中指定 ID 的文本
    static bool HandleZhBaseTextCommand(ChatHandler* handler, uint32 id)
    {
        std::string text = sString->GetText(static_cast<CORE_STR_TYPES>(id));
        if (text.empty())
        {
            handler->PSendSysMessage("文本 ID {} 未找到。", id);
            return false;
        }

        handler->PSendSysMessage("[{}] {}", id, text);
        return true;
    }
};

void AddSC_mod_zh_base_commands()
{
    new mod_zh_base_commandscript();
}