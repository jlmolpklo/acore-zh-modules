#ifndef MODZH_FRAMEWORK_COMMAND_H__
#define MODZH_FRAMEWORK_COMMAND_H__

#include <mutex>
#include <string>
#include <vector>

#include "Define.h"

class Player;

// 命令模板:由世界库表 `__命令` 数据驱动 (对应旧核心 `_command` 表, 见 sql/base 里的迁移块)
struct CommandTemplate
{
    uint32 ID;
    std::string command;
};

// 表驱动命令引擎:任何 `.命令` (玩家触发自定义命令/菜单联动) 经由本模块执行
class CustomCommand
{
public:
    static CustomCommand* instance()
    {
        static CustomCommand instance;
        return &instance;
    }

    void Load();
    void DoCommandByID(Player* player, uint32 ID);
    void DoCommand(Player* player, std::string command);

private:
    CustomCommand() = default;
    ~CustomCommand() = default;
    CustomCommand(CustomCommand const&) = delete;
    CustomCommand& operator=(CustomCommand const&) = delete;

    std::vector<CommandTemplate> m_commands;

    // ★ 热重载: 保护 `m_commands` —— `Load()`(含手工 `.reload config`) 与 `DoCommandByID`
    //   可能来自不同线程。
    // ⚠️ 临界区只做"查 ID + 拷一条命令字符串", **绝不持锁执行命令**: `DoCommand` 会回调核心
    //    (CastStop / 聊天派发 / 掉落), 持锁执行会把 reload 与整条命令链串在一起。
    std::mutex _commandMutex;
};

#define sCustomCommand CustomCommand::instance()

#endif