// ==================================================================================================
// mod-zh-economy / B6 · 序位 57 BlackMarket(黑市) —— 脚本层
//
// 业务层在 `BlackMarket.{h,cpp}`; 本文件只负责"旧核心侵入点 → 新核心钩子/注册表"的接线。
//
// 旧核心侵入面 → 新核心落点(逐条)
// --------------------------------------------------------------------------------------------------
//   旧核心位置                                              | 新落点                              | 级别
//   --------------------------------------------------------|-------------------------------------|-----
//   `DataLoader.cpp:... sBlackMarket->Load()`               | WorldScript::                       | (A)
//                                                           |   OnLoadCustomDatabaseTable         |
//   `DataLoader.cpp:281 OnAfterConfigLoad`                  | WorldScript::                       | (A)★
//                                                           |   OnAfterConfigLoad(reload)         |
//   `GCAddon.cpp:177-181 GC_C_BUY_BLACKMARKET`              | sGCAddon->RegisterHandler           | (A)
//   `GCAddon.cpp:715 SendDBData 里 sBlackMarket->SendData`   | sGCAddon->RegisterDataSender        | (A)
//   `CustomCommand.cpp:223 ._blackmarket`(on|off)           | 本模块自带的 `CommandScript`         | (B)
//
//   (A)  = 语义完全等价。
//   (A)★ = 同上, 但**只挂 `reload == true` 分支**(启动时 `OnAfterConfigLoad(false)`(World.cpp:297)
//          早于 `OnLoadCustomDatabaseTable`(:376), 不加守卫会白跑一次)。与 49–54 同一形态。
//   (B)  = 命令语义等价, 但**入参校验方式改了**(改走新核心的类型化参数解析) —— 见下方
//          `HandleBlackMarketCommand` 的注释。
//
// --------------------------------------------------------------------------------------------------
// ★ 本序位**没有**任何 PlayerScript / CreatureScript(与 56/58/59 正相反)
// --------------------------------------------------------------------------------------------------
//   黑市的三个入口(GM 命令 / GC 上行协议 / GC 数据段)**都不需要**脚本类注册 —— 这正是它在旧核心
//   活下来的原因: 相邻的 56 Market(脚本注册行被注释)、58 Armory / 59 LeaderReward(PlayerScript
//   未注册)恰恰死在这一步上。详见 MIGRATION_PROGRESS.md §11.15 的 B6 尾部普查表。
//
// --------------------------------------------------------------------------------------------------
// 可重放性逐个入口审(addon 包默认"可重放", 见 MIGRATION_PROGRESS.md §5.6)
// --------------------------------------------------------------------------------------------------
//   入口                                 | 重放会怎样?                                        | 处置
//   -------------------------------------|---------------------------------------------------|---------
//   `GC_C_BUY_BLACKMARKET`(购买)          | 首次购买后 `enable = false` ⇒ 重放被"你不能购买此物   | 无需处理
//                                        | 品！"挡下, **不会**重复发物品                       |
//   `._blackmarket on`(GM 开市)           | 会 `Load()` 并**复活**已售条目(旧核心同款)          | 逐字保留
//   `GC_C_RELOAD` -> SendData            | 纯下发, 无副作用                                    | 无需处理
//
//   ⚠️ **不需要**一次性令牌: 购买口自带 `enable` 幂等(售出即 false), 重复执行被挡在发物品之前。
//
// --------------------------------------------------------------------------------------------------
// 注册表键分配(改本文件前先读 `ScriptLoader.cpp` 头部的"注册表键分配"表)
// --------------------------------------------------------------------------------------------------
//   GCAddon opcode : "GC_C_BUY_BLACKMARKET" —— `ScriptLoader.cpp` 的键表里**已为序位 57 预留**。
//   GCAddon 数据段 : "BLACKMARKET"(framework 内置占 "REQ"/"REW"; economy 已占 "TOKEN"/"LUCKDRAW";
//                    chars 占 "SPIRITPOWER"/"RUNE"/"TALISMAN_VALUE")
//   ⚠️ 两个键都是**全局唯一**的注册表键, 后注册覆盖先注册 ⇒ 别处不许再注册同名键。
//
// --------------------------------------------------------------------------------------------------
// enabledHooks 说明(红线, 见 ScriptLoader.cpp 头部)
// --------------------------------------------------------------------------------------------------
//   下面的 WorldScript **显式列出**了用到的钩子 ⇒ 必须列全, 漏一个 = 该钩子静默失效(无编译期报错)。
// ==================================================================================================

#include <cstdlib>
#include <string>

#include "BlackMarket.h"
#include "Chat.h"
#include "ChatCommand.h"
#include "GCAddon.h"
#include "Player.h"
#include "ScriptMgr.h"

using namespace Acore::ChatCommands;

namespace
{
// 旧 `DataLoader.cpp` 的 `LoadAll() -> sBlackMarket->Load()`。
//
// ⚠️ **启动**必须挂 `OnLoadCustomDatabaseTable` 而不是更早的 `OnAfterConfigLoad`: 本函数读世界库
//    `_ui_blackmarket`, 而 `OnLoadCustomDatabaseTable`(`World.cpp:376`)晚于 `OnAfterConfigLoad`
//    (`:297`)、早于 `LoadItemTemplates`(`:525`) ⇒ 与 49–54 同款。
class ZhEconomyBlackMarket_WorldScript : public WorldScript
{
public:
    ZhEconomyBlackMarket_WorldScript() : WorldScript("ZhEconomyBlackMarket_WorldScript", {
        WORLDHOOK_ON_LOAD_CUSTOM_DATABASE_TABLE,
        WORLDHOOK_ON_AFTER_CONFIG_LOAD
    }) { }

    void OnLoadCustomDatabaseTable() override
    {
        sBlackMarket->Load();
    }

    // 手工 `.reload config`。⚠️ `if (reload)` 守卫**必需**: 启动时本钩子(实参 `false`)早于
    // `OnLoadCustomDatabaseTable`, 不加守卫会把整表白读一遍。
    void OnAfterConfigLoad(bool reload) override
    {
        if (reload)
            sBlackMarket->Load();
    }
};

// 旧 `CustomCommand.cpp:223`:
//     { "_blackmarket", SEC_GAMEMASTER, false, &HandleBlackMarketCommand, "" }
// 顶层命令名**带下划线前缀**(与 `_level` / `_heal` 等旧核心自定义命令同款) ⇒ 逐字保留 `_blackmarket`,
// 不要"顺手"改成 `blackmarket`(GM 手里的宏/习惯会失效)。
//
// 注: framework 的 `Command/Command.cpp:141` 曾把 `_blackmarket` 列在"依赖未迁移模块, 待其迁移后
// 回归"的清单里 —— 本序位落地后由**本模块**注册该命令, 那边不应再注册(同名键重复注册会覆盖)。
class ZhEconomyBlackMarket_CommandScript : public CommandScript
{
public:
    ZhEconomyBlackMarket_CommandScript() : CommandScript("ZhEconomyBlackMarket_CommandScript") { }

    ChatCommandTable GetCommands() const override
    {
        // 旧核心是 `SEC_GAMEMASTER` + `false`(不允许控制台执行) ⇒ 新语法 `SEC_GAMEMASTER, Console::No`。
        static ChatCommandTable commandTable =
        {
            { "_blackmarket", HandleBlackMarketCommand, SEC_GAMEMASTER, Console::No }
        };

        return commandTable;
    }

    // 旧 `CustomCommand.cpp:431-454 HandleBlackMarketCommand`。
    //
    // ★ 与旧核心的**唯一**差别在入参解析: 旧核心是 `if (!*args) return false;` 手判空 +
    //   `std::string param = (char*)args;`, 新核心用类型化参数 `std::string`
    //   ⇒ 缺参时由新核心统一报"缺少参数"(旧核心是静默 `return false`), 其余语义一致。
    //   (与序位 53 CDK 的"已修复缺陷 (d)"同一类改动: 都是为了消掉 `atoi` / 手写分词的隐患。)
    //
    // ⚠️ `LANG_USE_BOL`(`Language.h:311` = 259)就是这条命令的**专用**提示
    //    (`acore_string` 259 = "错误值, 请用 on 或 off") ⇒ 原样沿用, 不另造文案。
    static bool HandleBlackMarketCommand(ChatHandler* handler, std::string param)
    {
        if (param == "on")
        {
            sBlackMarket->Start();
            return true;
        }

        if (param == "off")
        {
            sBlackMarket->Stop();
            return true;
        }

        handler->PSendSysMessage(LANG_USE_BOL);
        handler->SetSentErrorMessage(true);
        return false;
    }
};

// 旧 `GCAddon.cpp:177-181` 的 `GC_C_BUY_BLACKMARKET` 分支。
void RegisterBlackMarketToGCAddon()
{
    // 协议: `GC_C_BUY_BLACKMARKET <id>`, id = `_ui_blackmarket.id`。
    sGCAddon->RegisterHandler("GC_C_BUY_BLACKMARKET", [](Player* player, std::string const& msg) -> bool
    {
        // 旧核心用 `atoi(SplitStr(msg, 1).c_str())` 取第 2 个词。客户端可控 ⇒ 段数不足时
        // `SplitStr` 返回空串、`atoi("") = 0`; 表中若无 `id = 0` 的行则循环空转、无任何副作用
        // ⇒ 与旧核心一致, 无需额外加固。
        uint32 const id = uint32(atoi(sGCAddon->SplitStr(msg, 1).c_str()));

        sBlackMarket->Update(player, id);
        return true;
    }, "黑市");

    // 旧 `GCAddon.cpp:715 sBlackMarket->SendData(player)`(在 `SendDBData()` 里)。
    // 新框架把"登录补发"与"客户端 GC_C_RELOAD 请求全量"统一成 `SendAllData()` 依次调各数据段
    // ⇒ 与 LuckDraw(51) 的 "LUCKDRAW"、Token 的 "TOKEN" 同款, 注册成一个数据段。
    sGCAddon->RegisterDataSender("BLACKMARKET", [](Player* player)
    {
        sBlackMarket->SendData(player);
    });
}
} // namespace

void AddSC_zh_economy_blackmarket()
{
    new ZhEconomyBlackMarket_WorldScript();
    new ZhEconomyBlackMarket_CommandScript();

    // 与 49–54 同款: 注册表写入放在 `AddSC_*()` 里(脚本装载早于世界初始化)。
    RegisterBlackMarketToGCAddon();
}
