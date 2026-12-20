// ==================================================================================================
// mod-zh-economy / B6 · 序位 53 CDK(兑换码) —— 脚本层
//
// 业务层在 `CDK.{h,cpp}`; 本文件只负责"旧核心侵入点 → 新核心钩子 / 注册表 / GM 命令"的接线。
//
// 旧核心侵入面 → 新核心落点(逐条)
// --------------------------------------------------------------------------------------------------
//   旧核心位置                                             | 新落点                               | 级别
//   -------------------------------------------------------|--------------------------------------|-----
//   `DataLoader.cpp:271 sCDK->Load()`                       | WorldScript::                        | (A)
//                                                           |   OnLoadCustomDatabaseTable          |
//   `DataLoader.cpp:281 OnAfterConfigLoad -> LoadAll()`     | WorldScript::OnAfterConfigLoad       | (A)★
//                                                           |   (只走 reload 分支, 见注 ①)          |
//   `MainFunc.cpp:508 sCDK->AddGossip(pl, obj)`             | sMF->RegisterHandler(MF_CDK, ...)    | (A)
//   `MainFunc.cpp:639/680/719 三个载体的输入框分支`           | sMF->RegisterCodeSender(             | (A)
//                                                           |     SENDER_CDK, ...)                 |
//   `CustomCommand.cpp:126/127 .cdk create / out`           | 本模块自带的 `CommandScript`          | (B)
//   `CustomCommand.cpp:222 .cdk`(纯分类名 + 子表)            | ChatCommandTable 嵌套(无 handler)     | (A)
//
//   (A) = 语义完全等价。
//   (B) = 命令语义等价, 但**入参校验方式改了**(改走新核心的类型化参数解析) —— 见 `features.txt`
//         序位 53 的"已修复缺陷 (d)"(旧核心用 `atoi`, 负数/非法串会被静默回绕)。
//
// --------------------------------------------------------------------------------------------------
// 注 ①: 为什么**两个** WorldScript 钩子都挂(而不像序位 37 Recruit 那样只挂 OnAfterConfigLoad)
// --------------------------------------------------------------------------------------------------
//   旧核心的装载入口是 `DataLoaderWorldScript::OnAfterConfigLoad(bool)`(`DataLoader.cpp:281`) ——
//   它**忽略** reload 参数、每次都跑 `LoadAll()`(其中 `:271` 就是 `sCDK->Load()`)。
//   而新核心的 `OnAfterConfigLoad` 是"启动 + `.reload config`"**都会**跑的钩子
//   (`World.cpp:297`, 由 `SetInitialWorldSettings` 里的 `LoadConfigSettings()` 驱动)
//   ⇒ 旧核心那一处钩子实际承担了**两件事**: 启动装载 + 手工重载。
//   新架构把这两件事分给了两个钩子, 因此本序位**两个都挂**:
//     * `OnLoadCustomDatabaseTable`(`World.cpp:376`) —— 启动装载。这是新核心为"装载自定义表"
//       提供的专用钩子, 也是域内 49–53 的统一落点(49–52 于 2026-09-20 跨批清账时补齐了另一半)。
//     * `OnAfterConfigLoad(bool reload)` + `if (reload)` —— 保留旧核心的**手工重载路径**
//       (旧核心每次 `.reload config` 都会 `LoadAll()`)。模块内没有别的重载入口, 去掉它运维
//       就只能重启进程才能让"手工 INSERT 进 `__兑换码` 的码"生效(`.cdk create` 自己会 `Load()`,
//       但手工 SQL 不会)。
//       ⚠️ 必须加 `if (reload)`: 启动时 `OnAfterConfigLoad(false)`(:297) 早于
//       `OnLoadCustomDatabaseTable`(:376) ⇒ 不加守卫会在启动时白跑一趟 DB(幂等, 但没必要)。
//
//   为什么本序位**可以**挂在更早的 `OnAfterConfigLoad`(而序位 50 Lottery 不行):
//     50 的 `Load()` 要读 `__通用配置` 的开关(`Lottery.cpp:53 sSwitch->GetOnOff(ST_LOTTERY)`),
//     而 base 的 `Switch::Load` 挂在 `OnLoadCustomDatabaseTable` ⇒ 挂 `OnAfterConfigLoad`
//     会读到**还没装载的开关**(恒假 / 空串 ⇒ 功能静默全死, 无报错无崩溃)。
//     ⚠️ 序位 51 LuckDraw **不属于**这一类: 它的 `Load()` **不读** Switch ——
//     `sSwitch->GetFlagByIndex(ST_LUCKDRAW, ...)` 全部出现在**运行时路径**(`:221/:329/:376/:441`)。
//     `CDK::Load()` **只查自己那张 `__兑换码`**, 不读 Switch、不碰 ItemTemplate/DBC; 数据库在
//     `OnAfterConfigLoad` 之前就已就绪(`Main.cpp:278 StartDB()` 早于 `Main.cpp:308
//     SetInitialWorldSettings()`) ⇒ 没有这个时机陷阱。同一判据的完整论证见序位 37 Recruit 的注 ①。
//
//   ⚠️ 2026-09-20 跨批清账: 49–52 原本**只挂** `OnLoadCustomDatabaseTable` ⇒ 相对旧核心丢了
//      `.reload config` 重载能力。现已全部按**同一形态**补齐(`OnLoadCustomDatabaseTable` 管启动 +
//      `OnAfterConfigLoad` 的 `if (reload)` 分支管手工重载), 因此上面的说明对 49–53 统一成立。
//
// --------------------------------------------------------------------------------------------------
// 注册表键分配(改本文件前先读 `ScriptLoader.cpp` 头部的"注册表键分配"表)
// --------------------------------------------------------------------------------------------------
//   * MainFunc : `MF_CDK`          —— 全项目**只允许本序位**注册(键唯一, 后注册覆盖先注册)。
//   * MainFunc : codeSender `9991` —— 同上。取值 = `CDK.h` 的 `SENDER_CDK`, **与旧核心逐字一致**。
//   * 本序位**不**注册 GCAddon / Req / Rew 的任何键 —— 旧核心 `Custom/CDK/` 的侵入面只有上表这些。
//
// ⚠️ 可重放性(见 §4.2 的"gossip/addon 包默认可重放"红线) —— 逐入口看:
//   * 输入框(code)分支: 每提交一次都会 `Redeem`。但**同一个码第二次必然失败** —— 第一次就已经
//     把它从内存表摘掉、并删了库 ⇒ 重放最多多打一行"兑换码错误", **不会重复发奖**。
//     幂等由"码已不存在"保证 ⇒ 无需一次性令牌。
//     ⚠️ 这正是与序位 50 Lottery 的**关键区别**: 那个是**赌博型**(重放 = 多下注, 靠总量上限兜底),
//        这里是**一码一用**型。
//   * `AddGossip`(发出输入框条目): 只发菜单 + 一条提示, 无副作用 ⇒ 无需令牌。
//   * `.cdk create` / `.cdk out`: `SEC_CONSOLE` ⇒ 只有控制台能敲, 玩家不可达。
// ==================================================================================================

#include "CDK.h"

#include <string>

#include "Chat.h"
#include "ChatCommand.h"
#include "MainFunc.h"
#include "Object.h"
#include "Player.h"
#include "ScriptMgr.h"

using namespace Acore::ChatCommands;

namespace
{
// 旧 `DataLoader.cpp:271 sCDK->Load()`(在 `LoadAll()` 里, 位于 `sItemMod->InitUIItemEntryData()` 之后、
// `sCharPvpTop->LoadTopSys()` 之前)。见注 ①。
class ZhEconomyCdk_WorldScript : public WorldScript
{
public:
    // ⚠️ 显式列出 `enabledHooks` 就必须把用到的钩子**列全**(漏一个 = 那个钩子静默失效, 无编译期报错)。
    ZhEconomyCdk_WorldScript() : WorldScript("ZhEconomyCdk_WorldScript", {
        WORLDHOOK_ON_LOAD_CUSTOM_DATABASE_TABLE,
        WORLDHOOK_ON_AFTER_CONFIG_LOAD
    }) { }

    // 启动装载。
    void OnLoadCustomDatabaseTable() override
    {
        sCDK->Load();
    }

    // 手工重载(`.reload config`)。`if (reload)` 的理由见注 ① —— 启动时这个钩子也会跑, 要跳过。
    void OnAfterConfigLoad(bool reload) override
    {
        if (reload)
            sCDK->Load();
    }
};

// 旧 `CustomCommand.cpp:117` 的 `custom_commandscript` 里的 `.cdk` 部分。
class ZhEconomyCdk_CommandScript : public CommandScript
{
public:
    ZhEconomyCdk_CommandScript() : CommandScript("ZhEconomyCdk_CommandScript") { }

    ChatCommandTable GetCommands() const override
    {
        // 旧 `CustomCommand.cpp:124-128`:
        //     { "create", SEC_CONSOLE, true, &HandleCreateCDKCommand, "" },
        //     { "out",    SEC_CONSOLE, true, &HandleOutCDKCommand,    "" }
        // 两个子命令都是"只允许控制台 + 允许控制台执行" ⇒ 新语法 `SEC_CONSOLE, Console::Yes`。
        static ChatCommandTable cdkCommandTable =
        {
            { "create", HandleCreateCDKCommand, SEC_CONSOLE, Console::Yes },
            { "out",    HandleOutCDKCommand,    SEC_CONSOLE, Console::Yes }
        };

        // 旧 `CustomCommand.cpp:222`: `{ "cdk", SEC_CONSOLE, true, NULL, "", cdkCommandTable }`
        //   —— 顶层只是一个**分类名**(handler 为 `NULL`), 权限由两个子命令各自承担。
        //   新语法里"纯分类名"就是"只给子表、不给 handler"的那个构造(`ChatCommand.h:245`)。
        static ChatCommandTable commandTable =
        {
            { "cdk", cdkCommandTable }
        };

        return commandTable;
    }

    // 旧 `CustomCommand.cpp:793-835 HandleCreateCDKCommand`。语法 `.cdk create <count> <rewId> <comment>`。
    //
    // ★ 与旧核心的**唯一**差别在入参解析: 旧核心是 `strtok` + `atoi`, 新核心用类型化参数
    //   (`uint32` / `std::string`), 三个参数仍然**逐个按空格分词**(`std::string` 只吃一个 token,
    //   与旧 `strtok(NULL, " ")` 同语义) ⇒ 语法、分词、必填性全部一致。
    //   差别是**非法输入的处理**: 见 `features.txt` 序位 53 的"已修复缺陷 (d)"。
    static bool HandleCreateCDKCommand(ChatHandler* handler, uint32 count, uint32 rewId, std::string comment)
    {
        sCDK->Create(count, rewId, comment);

        // 旧 `CustomCommand.cpp:825-827` 的 `ostringstream` 拼接改成 `PSendSysMessage` 的 `{}` 参数化
        // (项目约定, 见 AGENTS.md)。⚠️ `comment` 是**运营输入**、必须当**参数**传, 不能拼进格式串
        // —— 否则备注里出现 `{}` / `{` 会让格式解析抛异常(与序位 50 Lottery 缺陷 (a) 同一手法)。
        // 旧核心的中英双分支里英文那支(`[_cdk]`)不迁移: 线上跑在 `CONFIG_ZHCN_DB = true` 下,
        // 且本模块**只按中文名读写**(见 `CDK.cpp` 的 `Load()`)。
        handler->PSendSysMessage("[兑换码工具][__兑换码]表新增{}个兑换码，备注名[{}]，奖励模板ID[{}]",
            count, comment, rewId);

        return true;
    }

    // 旧 `CustomCommand.cpp:837-850 HandleOutCDKCommand`。
    // ★ 已修复的旧核心缺陷 (c): 旧核心不看 `OutPut()` 的结果、**无条件**报"导出完成";
    //   现在按返回值分别提示(`OutPut()` 返回 false = `兑换码.txt` 打不开)。
    static bool HandleOutCDKCommand(ChatHandler* handler)
    {
        if (sCDK->OutPut())
            handler->PSendSysMessage("[兑换码工具]兑换码导出完成，保存于核心根目录兑换码.txt");
        else
            handler->PSendSysMessage("[兑换码工具]导出失败: 核心根目录下的 兑换码.txt 无法写入(目录只读 / 磁盘满?)");

        return true;
    }
};
} // namespace

void AddSC_zh_economy_cdk()
{
    new ZhEconomyCdk_WorldScript();
    new ZhEconomyCdk_CommandScript();

    // (A) 打开兑换码输入框: 旧 `MainFunc.cpp:508` 的 `case MF_CDK: sCDK->AddGossip(pl, obj); break;`
    //     —— 旧核心**没有** CloseMenu, 条目发出后菜单要留着(玩家点条目才弹输入框)。
    sMF->RegisterHandler(MF_CDK, [](Player* pl, Object* obj, uint32 /*sender*/, uint32 /*action*/)
    {
        sCDK->AddGossip(pl, obj);
    }, "兑换码");

    // (A) 输入框回执: 旧 `MainFunc.cpp:639/680/719` 三个载体脚本里各写一遍的
    //     `if (sCDK->Redeem(player, sender, action, code)) return;`
    //     —— 新架构按 **sender** 查注册表 ⇒ 三个载体收敛成一处。
    //     ⚠️ 旧核心的 `Redeem` 还判了 `action == 9991`(`CDK.cpp:91`); 新架构下 `action` 由服务端
    //        存储的 gossip 条目原样带回(核心 `MiscHandler.cpp:178`), 客户端**无法自选** ⇒
    //        该判定与 sender 判定恒等价, 因此省掉(判定由注册表完成, 见 `CDK.h` 的 `SENDER_CDK` 注释)。
    sMF->RegisterCodeSender(SENDER_CDK, [](Player* pl, Object* /*obj*/, uint32 /*sender*/,
        uint32 /*action*/, char const* code)
    {
        if (!code)
            return;

        sCDK->Redeem(pl, code);
    }, "兑换码");
}
