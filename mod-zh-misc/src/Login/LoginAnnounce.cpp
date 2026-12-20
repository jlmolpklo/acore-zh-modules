// ==================================================================================================
// mod-zh-misc / B8 · 序位 80 登录广播(LoginAnnounce) —— 业务层
//
// 旧核心: `xiaohuaiazcore/src/server/scripts/Custom/Other/World_chat.cpp:166-193`
//         的 `class LoginAnnounce : PlayerScript`(**GBK 编码**)。
// ==================================================================================================
//
// (1) 旧核心形态与侵入面
// --------------------------------------------------------------------------------------------------
//   `World_chat.cpp`(199 行)里**两个类**: `World_Chat`(世界频道, 按门派分频道)与
//   `LoginAnnounce`(登录广播)。两者都由 `:195-199` 的 `AddSC_cs_world_chat()` 注册:
//       new World_Chat();  new LoginAnnounce();
//
//   `LoginAnnounce` 有三个 override:
//     a) `OnLogin`      (:167-174)  ← **本序位迁移的对象**
//          `if (!sSwitch->GetOnOff(ST_LOG_IN)) return;`
//          `std::string text = sString->Format(sString->GetText(CORE_STR_TYPES(STR_LOGIN)),
//                                              sCF->GetPlayerTotalName(player,
//                                                  sSwitch->GetFlag(ST_LOG_IN)).c_str());`
//          `sWorld->SendGlobalText(text.c_str(), NULL);`
//     b) `OnFirstLogin` (:176-180)  ← **不迁移**(旧实现是死代码, 见 (4))
//     c) `OnLogout`     (:185-192)  ← **本次不做**(用户明确限定"只做登录广播", 见 (4))
//
//   侵入面: **零核心侵入** —— 全部靠 `PlayerScript` 钩子 + 四个核心/框架全局
//   (`sWorld->SendGlobalText` / `sSwitch` / `sString` / `sCF`)。
//   ⚠️ 但"零核心侵入"≠"新核心有等价物": 见 (3) 第 1 条, `SendGlobalText` 在新核心
//      **已被上游删除**, 必须自己复刻一份。
//
// (2) 新核心落点对照
// --------------------------------------------------------------------------------------------------
//   旧核心出处                                新核心落点                                    状态
//   ------------------------------------------------------------------------------------------------
//   PlayerScript::OnLogin                     PlayerScript::OnPlayerLogin                  已迁移
//     (`World_chat.cpp:167`)                    (核心调用点 `CharacterHandler.cpp:1121`,
//                                               钩子枚举 `PLAYERHOOK_ON_LOGIN`;
//                                               旧核心调用点 `CharacterHandler.cpp:1237`)
//   `sWorld->SendGlobalText(text, NULL)`      本文件 `BroadcastGlobalText()`                已复刻
//     (`World.cpp:2580-2595`)                   (新核心**无**该函数, 见 (3) 第 1 条)
//
// (3) 等价性核对(逐条)
// --------------------------------------------------------------------------------------------------
//   1. **`sWorld->SendGlobalText(text, self)` —— 新核心没有等价 API, 逐字复刻**。
//      旧实现(旧 `World/World.cpp:2580-2595`)是:
//          WorldPacket data;
//          char* buf = strdup(text);  char* pos = buf;
//          while (char* line = ChatHandler::LineFromMessage(pos))
//          {
//              ChatHandler::BuildChatPacket(data, CHAT_MSG_SYSTEM, LANG_UNIVERSAL, NULL, NULL, line);
//              SendGlobalMessage(&data, self);
//          }
//          free(buf);
//      即: 按 `\n` **逐行拆**(`LineFromMessage` 内部是 `strtok`), 每行一个
//      `CHAT_MSG_SYSTEM` 包, 全服广播。本文件 `BroadcastGlobalText()` **逐步照做**, 只把
//      `strdup/free` 换成 `std::string`(RAII, 语义相同 —— `strtok` 需要可写的 `\0` 结尾缓冲区)。
//      * `SendGlobalMessage` 的语义: 新 `WorldSessionMgr::SendGlobalMessage`
//        (`WorldSessionMgr.cpp:426-440`)与旧 `World::SendGlobalMessage`(`World.cpp:2435-2449`)
//        **逐字相同**(同为 `GetPlayer() && IsInWorld() && != self && teamId 匹配`);
//        旧核心传 `self = NULL` ⇒ 本实现同样不传 self(默认 nullptr)= 发给**所有**在世界的人。
//        ⇒ **包括刚登录的本人**(`CharacterHandler.cpp:1121` 在本函数之前已完成 AddToMap)。
//      * ⚠️ **为什么不用 base 现成的两个接缝**: `sCF->SendMsGToAll()` 发
//        `AreaTriggerMessage` / `SMSG_NOTIFICATION`、`sCF->BroadcastScreenMessage()` 发
//        `CHAT_MSG_RAID_BOSS_EMOTE`(屏幕中央大字)—— **呈现方式都不是"聊天框系统消息"**。
//        (逐条判据见 `CommonFunc.h:261-273` 的注释。)
//      * ⚠️ **为什么本地复刻而不是加进 base**: 与序位 67 ServerAnnounce 复刻
//        `SendScreenMessage` 同一手法 —— 单消费者时本地复刻; 等**第二个**消费者出现再按
//        2026-09-20 的先例(`CommonFunc.h:269-272`)收敛到 base。候选消费者 =
//        features.txt 序位 66 待分配池里的 `CampAttack`(旧 `CampAttack.cpp` 用 `SendGlobalText`)。
//   2. **开关**: 旧 `sSwitch->GetOnOff(ST_LOG_IN)` / `sSwitch->GetFlag(ST_LOG_IN)` ⇒ 新
//      base 的同名方法(`mod-zh-base/src/Switch/Switch.h:120-121`)。两份实现在
//      `GetFlag` / `GetFlagByIndex` / `GetOnOff` / `GetValue` 上**逐字同构**
//      (旧 `Switch.cpp` 只是把 `sCF->SplitStr` 换成 base 内部的 `SplitStr` 自由函数)。
//      `ST_LOG_IN = 25` 两侧同值(`Switch.h:41`), 枚举名与注释也相同("登录提示配置")。
//   3. **文案**: 旧 `sString->GetText(CORE_STR_TYPES(STR_LOGIN))` ⇒ 新 base 的
//      `sString->GetText()`(`mod-zh-base/src/String/MyString.h:177-178`)。
//      `CORE_STR_TYPES` 枚举**序与旧 `myString.h` 逐字相同** ⇒ `STR_LOGIN = 2`
//      (旧 `MyString.h:19-23`: `STR_WORLD_CHAT=1, STR_LOGIN=2, STR_LOGIN_A=3,
//      STR_LOGIN_H=4, STR_LOGOUT=5`)。
//      ⚠️ `GetText` 未命中返回**空串且不记任何日志**(`MyString.cpp:41-53`)⇒ 见 (7)。
//   4. **显示名**: 旧 `sCF->GetPlayerTotalName(player, flag)` ⇒ 新 base 的
//      `CommonFunc::GetPlayerTotalName()`(`CommonFunc.cpp:560`)。名类型表两侧一致:
//      1 阵营 / 101·110·111 职业 / 201·210·211 种族 / **301·310·311 VIP 称号** /
//      401·410·411 军衔 / 60 名字链接 / 61 带色名字链接(`CommonFunc.cpp:563-566` 注释)。
//      ★ VIP 那三个名类型的**提供器**由 mod-zh-chars 序位 41 注册
//        (`VIP.cpp:652 sCF->RegisterVipTitleProvider(...)`)⇒ 链路已就绪;
//        未注册时(base 单独跑)那三个名类型解析为空串, 与旧核心"VIPVec 为空"等价。
//      ★ `flag` 是**竖线分隔的名类型串**(不是单个数字)—— `GetPlayerTotalName` 会按 `|`
//        切开逐个拼接(`CommonFunc.cpp:581-651`)。例如 `'311|60'` = `[VIP图标][VIP称号]`
//        + `[名字链接]`。⇒ 运维配 `__通用配置` ID=25 时写的就是这串。
//
// (4) 不迁移 / 本次不做的两项 —— 逐条留证
// --------------------------------------------------------------------------------------------------
//   a) `OnFirstLogin`(`World_chat.cpp:176-180`)—— **不迁移**(旧实现是**死代码**)。
//      旧函数体全文(解码后):
//          void OnFirstLogin(Player* player)
//          {
//              std::string text = sString->Format(sString->GetText(CORE_STR_TYPES(STR_LOGIN)), ...);
//              player->GetTeamId() == TEAM_ALLIANCE
//                  ? text = text + "\n" + (std::string)sString->Format(...STR_LOGIN_A..., ...)
//                  : text = text + "\n" + (std::string)sString->Format(...STR_LOGIN_H..., ...);
//          }
//      ★ 逐行核对: 函数体里对 `text` 有 **3 次赋值**, 但**没有任何发送调用** ——
//        既无 `sWorld->SendGlobalText(...)`, 也无 `player->SendNotification(...)` /
//        `SendAreaTriggerMessage(...)` / `PSendSysMessage(...)`。`text` 是局部变量,
//        函数返回即销毁 ⇒ **可观测行为 = 零**(不广播、不提示、不记日志)。
//      ⇒ 按本项目"**不发明旧核心没有的行为**"判据(先例: 序位 67 的 flag 3 生物刷新、
//        序位 74 Boss 的取舍), **不迁移**。迁它等于把一段死代码变成新功能。
//      ★ 复位判据(将来若要恢复): 形态应为**只发给本人**而不是全服广播 ——
//        因为 `OnLogin` 已经广播过一条, 再全服广播一条 = 每次首登两条刷屏;
//        而 `OnFirstLogin` 拼的文案是"登录广播 + 联盟/部落欢迎语"两段, 语义更像**私聊欢迎**。
//        具体做法: `ChatHandler(player->GetSession()).SendSysMessage(text)` +
//        `PLAYERHOOK_ON_FIRST_LOGIN` + 补 `__提示文本` ID=3/4。**需运营确认意图后再做**。
//   b) `OnLogout`(`World_chat.cpp:185-192`)—— **本次不做**(用户明确限定"只做登录广播")。
//      它与 `OnLogin` 完全对称: `ST_LOG_OUT`(26) 开关 + `STR_LOGOUT`(ID=5) 文案 +
//      同一个 `BroadcastGlobalText`。复位判据: 加 `PLAYERHOOK_ON_LOGOUT` 到 `enabledHooks`
//      + 在 `LoginAnnounceHooks.cpp` 里加一个 override + 补 `__提示文本` ID=5。
//
// (5) 已修复的旧核心缺陷
// --------------------------------------------------------------------------------------------------
//   **本次为 0 条**。`OnLogin` 只有 3 行, 逐条核对后逻辑与写法都没有可修缺陷。
//   ⚠️ 以下两条**不计入缺陷数**(属既有基线 / 项目契约), 但一并登记:
//     * `sString->Format` 返回 base 的**静态缓冲区**(`MyString.cpp:31 static char str[2048]`),
//       **不是**序位 67 ServerAnnounce 遇到的那种"返回局部数组地址"。本实现**立刻拷贝**成
//       `std::string`(同 `mod-zh-instance/Deadline/Deadline.cpp:215` 的做法)。
//       ★ 这一条在本序位**比在 Deadline 更要紧**: Deadline 跑在地图线程, 本钩子跑在
//         **世界会话线程**且多玩家可同时登录(见 (6))。
//     * 文案被当 **printf 格式串**用(`vsnprintf`)—— 这是 `__提示文本` 的**既有契约**
//         (`提示文本待导入.sql` 硬约束 2: "占位符必须是 printf 风格"), 全项目 15+ 处
//         都这么用(VIP / HonorRank / Reincarnation / Requirement / Deadline…)。
//         ⇒ **保持契约**, 不改成 `Acore::StringFormat` 的 `{}`。若要收口, 应作为一次
//         独立的横切改造统一处理, 不在本序位夹带。
//
// (6) 并发
// --------------------------------------------------------------------------------------------------
//   `PLAYERHOOK_ON_LOGIN` 跑在**世界会话线程**上(不是地图线程), 多玩家可同时登录。
//   本实现**没有任何模块自管可变状态** —— 只读两个 base 表(`Switch` 的开关表 / `String` 的
//   提示文本表)+ 发包 ⇒ 不存在数据竞争。
//   ⚠️ 那两张表由**世界线程**在启动(`OnLoadCustomDatabaseTable`)或手工 `.reload config`
//      时整体换入; 本钩子只读 ⇒ 与 ServerAnnounce 的"装载线程写 / 使用线程读"是同一判据,
//      但**强度更低**(此处连"读快照"都不需要额外加锁, 因为不持有跨调用引用)。
//   ★ 2026-09-28: 那两张表已改走"原子换指针 + 旧表永不释放"双缓冲(见 `Switch.cpp` /
//      `MyString.cpp`)⇒ 上述"整体换入"现在是**真正的原子换入**; 本钩子只做单次取值 ⇒ 安全。
//
// (7) 运维前置 —— **缺任一项功能都静默**(不报错, 只是没有任何广播)
// --------------------------------------------------------------------------------------------------
//   A) 世界库 `__通用配置` 必须有 **ID = 25** 行(`SwithTypes::ST_LOG_IN`), `参数` 格式:
//          `<名类型串>#<开关>`   例如  `'311|60#1'`
//        * `#` 前 = 传给 `GetPlayerTotalName` 的**名类型串**(竖线分隔), 决定"显示什么";
//        * `#` 后 = 开关(`atoi(...) > 0`), 写 `0` 即关闭而**不必删配置行**;
//        * 不带 `#` 也可以: 此时整串既是名类型串又是开关, 开关 = `atoi(名类型串) > 0`
//          (⇒ 想关掉只能改成 `'0'`, 但那样名类型串也变成 "0" 了, 不推荐)。
//        ⚠️ **表里没有 ID=25 这一行**时 `GetOnOff()` 返回 false ⇒ 默认**不广播**。
//           (与旧核心同构 —— 旧核心线上库靠 dump 带这一行。)
//   B) 世界库 `__提示文本` 必须有 **ID = 2** 行(`CORE_STR_TYPES::STR_LOGIN`),
//      文案里用 **printf 风格**占位符(本功能只用到 1 个 `%s` = 上面那个显示名)。
//      ⇒ 文案清单见仓库根 `提示文本待导入.sql` 的 A 段"杂项域"分组。
//   ⚠️ 两处都是**世界库**。
//   ★ 2026-09-28 更新: 这两张表(`__通用配置` / `__提示文本`)**现已支持 `.reload config`**
//      —— base 的 `ZhBaseSwitch_WorldScript` / `ZhBaseString_WorldScript` 各加了
//      `OnAfterConfigLoad(bool reload)` 分支(见 `ModZhBaseLoader.cpp`)⇒ 改完配置**无需重启**,
//      执行 `.reload config` 即可生效。(在此之前它们只在启动期装载一次、改完必须重启 ——
//      那是本条注释的旧结论, 已作废。)
//
// (8) 可观测性 —— 为什么加了 `DiagnoseOnce()`(2026-09-24 补)
// --------------------------------------------------------------------------------------------------
//   (7) 的两项前置**缺任一项功能都静默**(旧核心亦然: 什么都不发、不报错、不记日志)。
//   实测代价很高 —— "编译过了但游戏里没提示"时, 无法区分下面四种情况:
//     a) 代码没进二进制(模块没被 `cmake` 纳入);   b) `__通用配置` 无 ID=25 行;
//     c) `__提示文本` 无 ID=2 行;                 d) 改完没重启世界服。
//   ⇒ 按本项目既有惯例(先例 9 处, 例如 `modules/mod-zh-combat/src/CharMod/CharMod.cpp:146`
//     的 `LOG_INFO("server.loading", ">> `_属性调整_职业` 表内无数据, 序位 25 ... 不生效。")`),
//     在**第一次**登录时打印一行诊断, 覆盖 b/c 两种情况。
//   * 判定只做一次(原子标志)⇒ 不刷屏; **成功路径不打印**(与既有惯例一致: 只报"为什么没生效")。
//   * 分类沿用模块诊断家族统一的 `"server.loading"`(全仓 961 处, 模块诊断 9 处全用它)。
//   ★ 为什么不在装载期打: 本模块**没有装载期** —— 数据由 mod-zh-base 在
//     `OnLoadCustomDatabaseTable` 里装载, 而**跨模块**的同名钩子先后顺序没有保证
//     (`modules/CMakeLists.txt` 的 `ConfigureScriptLoader` 按目录名排序注册)⇒
//     装载期读到的可能是**尚未装载**的空容器, 会误报。登录钩子必然在装载之后 ⇒ 顺序无关。
//   ★ 这是**新架构加的、旧核心没有** —— 属"可观测性"而非"玩法行为": 不改变任何
//     发包内容、文案、开关语义, 只是把原本无声的失败说出来。
// ==================================================================================================

#include "LoginAnnounce.h"

#include <atomic>
#include <string>

#include "Chat.h"            // ChatHandler::BuildChatPacket / LineFromMessage
#include "CommonFunc.h"      // sCF->GetPlayerTotalName(mod-zh-base 接缝)
#include "Log.h"             // LOG_INFO —— 一次性诊断, 见文件头 (8)
#include "MyString.h"        // sString / CORE_STR_TYPES(STR_LOGIN)
#include "Player.h"          // Player / WorldObject
#include "SharedDefines.h"   // CHAT_MSG_SYSTEM / LANG_UNIVERSAL
#include "Switch.h"          // sSwitch->GetOnOff / GetFlag(ST_LOG_IN)
#include "WorldPacket.h"
#include "WorldSessionMgr.h" // sWorldSessionMgr->SendGlobalMessage

namespace
{
// 旧 `World::SendGlobalText(text, self)` 的逐字复刻 —— 见文件头 (3) 第 1 条。
//
// 语义: 按 `\n` 逐行拆, 每行一个 `CHAT_MSG_SYSTEM` 包, 全服广播(含登录者本人)。
void BroadcastGlobalText(std::string const& text)
{
    // 旧核心: 空串时 `strtok` 立刻返回 NULL ⇒ 一个包都不发。保持同构(顺带避开
    // `std::string::data()` 在空串上的实现差异)。
    if (text.empty())
        return;

    // 旧核心 `strdup(text)` 的等价物。`LineFromMessage` 内部是 `strtok`, 需要一个
    // **可写的、`\0` 结尾的**缓冲区 ⇒ 必须拷一份, 不能直接把 `text.c_str()` 传进去。
    std::string buffer = text;
    char* pos = buffer.data();

    while (char* line = ChatHandler::LineFromMessage(pos))
    {
        WorldPacket data;
        // 两个 nullptr 显式转成 `WorldObject const*`: `BuildChatPacket` 有两个重载
        // (ObjectGuid 版 / WorldObject 版, 见 `Chat.h:43/48`), 显式转型消掉歧义
        // (与 base `CommonFunc.cpp:287-288` 的写法一致)。
        ChatHandler::BuildChatPacket(data, CHAT_MSG_SYSTEM, LANG_UNIVERSAL,
            static_cast<WorldObject const*>(nullptr),
            static_cast<WorldObject const*>(nullptr), line);
        // 不传 self(默认 nullptr)= 发给所有在世界的会话 —— 与旧核心 `SendGlobalMessage(&data, NULL)` 相同。
        sWorldSessionMgr->SendGlobalMessage(&data);
    }
}

// 一次性诊断(2026-09-24 补, 逐条理由见文件头 (8))。
//
// 把 (7) 的两个"静默分支"变成服务器日志里的一行 —— 缺 `__通用配置` ID=25 或缺
// `__提示文本` ID=2 时, 旧核心/本实现都是"什么都不发、不报错、不记日志", 排查时
// 无法区分"代码没进二进制"与"配置没配"。
//
// 只在**第一次**触发登录广播时判定并打印: 本模块没有装载期(数据由 mod-zh-base 在
// `OnLoadCustomDatabaseTable` 里装载, 而**跨模块**的同名钩子先后顺序没有保证),
// 登录钩子必然在装载之后 ⇒ 顺序无关、结果确定。用原子标志保证只打印一次, 不刷屏。
void DiagnoseOnce()
{
    static std::atomic<bool> done{false};
    if (done.exchange(true))
        return;

    if (!sSwitch->GetOnOff(ST_LOG_IN))
    {
        std::string const param = sSwitch->GetParam(ST_LOG_IN);
        if (param.empty())
            LOG_INFO("server.loading", ">> `__通用配置` 无 ID=25 行, 序位 80 登录广播不生效。");
        else
            LOG_INFO("server.loading", ">> `__通用配置` ID=25 的开关为 0(参数='{}'), 序位 80 登录广播不生效。", param);
    }

    char const* tmpl = sString->GetText(CORE_STR_TYPES(STR_LOGIN));
    if (!tmpl || !*tmpl)
        LOG_INFO("server.loading", ">> `__提示文本` 无 ID=2 行(STR_LOGIN), 序位 80 登录广播文案为空, 不生效。");
}
} // namespace

void LoginAnnounce::Broadcast(Player* player)
{
    if (!player)
        return;

    // 可观测性: 只在第一次登录时打一行诊断(见上方 DiagnoseOnce 与文件头 (8))。
    DiagnoseOnce();

    // 旧 `OnLogin` 第 1 行。⚠️ `__通用配置` 无 ID=25 行时 `GetOnOff()` 也返回 false
    // ⇒ 默认不广播(见文件头 (7)A)。
    if (!sSwitch->GetOnOff(ST_LOG_IN))
        return;

    // 旧 `OnLogin` 第 2 行, 逐字保留:
    //   `sString->Format(sString->GetText(STR_LOGIN), sCF->GetPlayerTotalName(player, flag).c_str())`
    // * `GetText` 未命中 ⇒ 空串(`MyString.cpp:41-53`)⇒ 下面 `BroadcastGlobalText` 静默返回。
    // * `GetPlayerTotalName` 的第二个实参是 `__通用配置` ID=25 的 `#` 前那一段(**名类型串**)。
    // * 返回值是 base 的静态缓冲区 ⇒ 立刻拷成 `std::string`(见文件头 (5) 末注)。
    std::string const text = sString->Format(
        sString->GetText(CORE_STR_TYPES(STR_LOGIN)),
        sCF->GetPlayerTotalName(player, sSwitch->GetFlag(ST_LOG_IN)).c_str());

    BroadcastGlobalText(text);
}
