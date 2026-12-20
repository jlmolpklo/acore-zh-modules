#ifndef MODZH_ECONOMY_CDK_H__
#define MODZH_ECONOMY_CDK_H__

#include <cstddef>
#include <mutex>
#include <string>
#include <unordered_map>

#include "Define.h"

class Player;
class Object;

// ==================================================================================================
// mod-zh-economy / B6 · 序位 53 CDK(兑换码) —— 业务层
//
// 玩法一句话: 玩家在主功能菜单点"兑换码" -> 弹一个输入框 -> 填码 -> 命中就发一份奖励模板,
// 并把该码从**内存表**与**世界库**同时删掉(一码一用)。
//
// 旧核心侵入面 -> 新核心落点(逐条见 `CDKHooks.cpp` 文件头)
// --------------------------------------------------------------------------------------------------
//   `DataLoader.cpp:271 sCDK->Load()`             → WorldScript::OnLoadCustomDatabaseTable
//                                                   (+ OnAfterConfigLoad(reload) 保留手工重载)
//   `MainFunc.cpp:508 sCDK->AddGossip(pl, obj)`   → sMF->RegisterHandler(MF_CDK, ...)
//   `MainFunc.cpp:639/680/719 输入框分支`          → sMF->RegisterCodeSender(SENDER_CDK, ...)
//   `CustomCommand.cpp:126/127 .cdk create / out` → 本模块自带的 CommandScript
//                                                   (`ZhEconomyCdk_CommandScript`)
//
// ★ 本序位的"提升可读性 / 可维护性"落点
// --------------------------------------------------------------------------------------------------
// (1) 旧核心的**文件级全局容器** `std::unordered_map<std::string, uint32> CDKMap`(`CDK.h:1` 是
//     `extern`, `CDK.cpp:7` 是定义)收敛成单例的**私有成员**。旧写法下任何 include 了 `CDK.h`
//     的文件都能直接 `CDKMap.clear()` / 遍历它 —— 状态的所有权与不变量(见下"线程")无处安放。
//     现在对外只有语义方法(`Load` / `Redeem` / …), 容器本身不再暴露。
// (2) 旧核心的 `Redeem(Player*, uint32 sender, uint32 action, std::string)` 带 `sender`/`action`
//     两个形参与 `bool` 返回值 —— 那是"旧核心在三个载体脚本里各写一段
//     `if (sCDK->Redeem(player, sender, action, code)) return;` 直调"的**分发残留**。
//     新架构按 **sender** 查 `MainFunc` 的 code 注册表(见 `MainFunc.h` 的 `MFCodeHandler`)
//     ⇒ 签名收敛为 `Redeem(player, cdk)`; `sender`/`action` 的判定由注册表完成, 见 `CDKHooks.cpp`。
// (3) 旧核心 `Create()` 里 `char buff[128]` + 手写 `'\0'` 的 C 风格拼串改成 `std::string`
//     (`CreateRandomCode()`), 顺带把"9 个字符 / 62 个字符的字母表"这两个魔数写成常量。
// (4) 旧核心命令处理里的 `std::ostringstream` 拼接改成 `Acore::StringFormat`(项目约定, AGENTS.md)。
// (5) 旧核心的 `#pragma execution_character_set("utf-8")`(MSVC 专用 hack)刻意丢弃 —— 新核心的
//     MSVC 构建设置里已有 `/utf-8`(`src/cmake/compiler/msvc/settings.cmake:37`), 与序位 52 同款。
//
// ★ 已修复的旧核心缺陷(逐条留痕三段式见 `features.txt` 序位 53 节)
// --------------------------------------------------------------------------------------------------
// (a) **`Create(count, rewId, comment)` 把运营输入的备注直接拼进 SQL**(`CDK.cpp:48-49`)。
//     旧写法 `INSERT INTO __兑换码(备注,兑换码,奖励模板ID) VALUES ('%s','%s','%u')` 三个实参
//     **都不转义** ⇒ 备注里只要有一个单引号(或反斜杠)就会破坏语句: 轻则该条 INSERT 报错、
//     重则注入。该命令虽然是 `SEC_CONSOLE`(只有控制台能敲), 但"备注里有个 `'` 就写不进去"
//     本身就是缺陷。
//     修复: 先 `WorldDatabase.EscapeString(comment)` 再拼 SQL(与核心 `cs_tele.cpp:352` 同一手法)。
//     影响面: 仅"备注含 `'` 或 `\`"时不同(旧行为是 SQL 报错)。回退: 删掉那一行。
// (b) **初判"`CDKMap` 被两条线程同时读写" —— 经复核为误判, 见下方"★ 线程(更正)"节。**
//     初判依据: `Load()` 由 `.cdk create` 触发, 以为该命令来自**控制台线程**;
//     `Redeem()` 由 `CMSG_GOSSIP_SELECT_OPTION` 触发, 以为是另一条线程。
//     复核结论: `.cdk create` 走 `CliRunnable` 时**只是入队**(`CliRunnable.cpp:231`
//     `sWorld->QueueCliCommand`), 真正执行在 `World::ProcessCliCommands()`(`World.cpp:1327`),
//     而它在 `World::Update` 里 ⇒ 与世界会话包分发 `UpdateSessions`(`:1205`) **同一条线程**。
//     ⇒ 旧核心**不存在**这个数据竞争, 本项**不是**已修复缺陷。
//     处置: 那把 `std::mutex` **保留**(纯防御, 见下), 但**不再**登记为缺陷修复。
// (c) **`OutPut()` 把"文件打不开"当成成功**(`CDK.cpp:59-73`)。
//     旧核心 `if (outfile.is_open()) { ... }` 之外什么都不做、也不返回任何状态, 而命令**无条件**
//     报"兑换码导出完成" ⇒ 目录只读 / 磁盘满时, 运营会以为导出成功了。
//     修复: `OutPut()` 返回 `bool`, 命令按返回值给提示(见 `CDKHooks.cpp`)。
//     影响面: 仅"导出失败"时不同(旧行为是谎报成功)。回退: 改回 `void` + 无条件提示。
//
// ★ 线程(更正: **全部入口同线程 ⇒ 那把锁是防御性的, 不是缺陷修复**)
// --------------------------------------------------------------------------------------------------
//   `m_cdkMap` 的读写点只有三处:
//     * `Load()`   —— 启动时 `WorldScript::OnLoadCustomDatabaseTable`(主线程, 尚未起 worker);
//                     `.reload config` 时 `OnAfterConfigLoad`; `.cdk create` 末尾(`Create()` 调它)。
//     * `Redeem()` —— `CMSG_GOSSIP_SELECT_OPTION`(gossip 输入框回执)。
//   ★ 复核: 它们**全部落在世界更新线程上**。`World::Update`(`World.cpp:1109`)里依次跑
//     `UpdateSessions`(`:1205`, 会话包分发 —— `WorldSession::Update` 是**内联**调用的, 不开线程)、
//     `ProcessCliCommands`(`:1327`, 控制台 / SOAP / RA 命令)、`OnWorldUpdate`(`:1332`)。
//     ⚠️ 关键(也正是初判出错的地方): **控制台命令不在 CLI 线程上执行** ——
//     `CliRunnable.cpp:231` 只做 `sWorld->QueueCliCommand(...)`(线程安全队列 `World.h:292`),
//     真正的执行发生在世界更新线程的 `ProcessCliCommands()` 里。SOAP(`ACSoap.cpp:121`)与
//     远程访问(`RASession.cpp:201`)同样只是入队。
//   ⇒ 判据(与序位 51/52 同源): **"这个状态会被哪些入口碰?"** —— 这里只有**一条**线程 ⇒ 不需要锁。
//   ⚠️ 与 51/52 的区别: 那两处的 `PlayerScript::OnPlayerUpdate` 由 `Map::Update` 在**地图线程**
//      (`MapUpdater` 多线程)调用 ⇒ 与会话包分发**真的**并发, 所以必须加锁。
//   ⇒ 本类**保留** `std::mutex` 属**防御性**: CDK 目前没有任何地图线程入口, 但一旦将来给它加
//     `PlayerScript` 钩子(例如"上线自动提示兑换码")就会立刻需要它。它**不是**任何旧核心缺陷的
//     修复 —— 旧核心同样没有竞争。
//   ⚠️ 锁类型仍是 `std::mutex`: 数"加锁方法 -> 另一个加锁方法"的边 = **0 条**(`Load()` 加锁、
//      `Redeem()` 加锁、`Create()` **不加锁** —— 它只做 DB 写入 + 末尾调 `Load()`), 用普通锁更严、
//      能暴露真实的重入缺陷(见铁律 11)。
// ==================================================================================================

// gossip 输入框条目的 sender。
// **与旧核心逐字一致(9991)** —— 旧核心同时拿它当 action 用(`CDK.cpp:79` 的
// `ADD_GOSSIP_ITEM_EXTENDED(..., 9991, 9991, ...)`, `Redeem` 里判 `sender == 9991 && action == 9991`)。
// 新架构只按 **sender** 查注册表; `action` 由服务端存储的 gossip 条目原样带回、客户端无法自选
// (核心 `MiscHandler.cpp:178` 取的是 `PlayerTalkClass->GetGossipOptionAction(gossipListId)`)
// ⇒ 保留同一取值, 不再判 `action`(判定由注册表完成)。
// 该值已在 `ScriptLoader.cpp` 的"注册表键分配"表里登记为 `9991 -> CDK(53)`, 全项目只此一处使用。
constexpr uint32 SENDER_CDK = 9991;

class CDK
{
public:
    static CDK* instance()
    {
        static CDK instance;
        return &instance;
    }

    // ---- 数据加载 ----
    // 旧 `CDKC::Load()`(`CDK.cpp:9-26`) —— 世界库 `__兑换码`。
    // ⚠️ 遍历**全部**行, 但重复 `兑换码` 时**先出现者胜**(旧核心用 `map::insert`, 见 .cpp 注释)。
    void Load();

    // ---- GM 工具(由本模块自带的 CommandScript 调用, 见 `CDKHooks.cpp`)----
    // 旧 `CDKC::Create(uint32 count, uint32 rewId, std::string comment)`(`CDK.cpp:44-52`)
    // —— 批量建码 + 落库, 末尾重载内存表。
    void Create(uint32 count, uint32 rewId, std::string comment);

    // 旧 `CDKC::OutPut()`(`CDK.cpp:54-74`) —— 把全部兑换码导出到进程工作目录下的 `兑换码.txt`。
    // 返回 false = 文件打不开(旧核心**不返回任何状态**, 见文件头缺陷 (c))。
    [[nodiscard]] bool OutPut();

    // ---- 玩家侧 ----
    // 旧 `CDKC::AddGossip(Player* player, Object* obj)`(`CDK.cpp:76-87`)。
    void AddGossip(Player* player, Object* obj);

    // 旧 `CDKC::Redeem(Player*, uint32 sender, uint32 action, std::string)`(`CDK.cpp:89-111`)。
    // 形参从 4 个收敛到 2 个, 理由见文件头 (2)。
    void Redeem(Player* player, std::string const& cdk);

private:
    CDK() = default;
    ~CDK() = default;
    CDK(CDK const&) = delete;
    CDK& operator=(CDK const&) = delete;

    // 旧 `CDKC::Create()`(`CDK.cpp:28-42`) —— 9 位随机码(字母表 62 个字符)。
    // 旧核心把它写成 public, 但全工程**没有外部调用点**(只被 `Create(count, ...)` 用)
    // ⇒ 收成私有并按职责改名(与 `Create(count, ...)` 重载区分开)。
    std::string CreateRandomCode() const;

    // 兑换码 -> 奖励模板 ID。旧核心是文件级全局 `CDKMap`(见文件头 (1))。
    std::unordered_map<std::string, uint32> m_cdkMap;

    // 见文件头"★ 线程(更正)": 本类**全部入口同线程**(世界更新线程) ⇒ 这把锁是**防御性**的,
    // 不是缺陷修复。保留理由: 一旦新增地图线程入口(如 `PlayerScript` 钩子)就会需要它。
    mutable std::mutex m_mutex;
};

#define sCDK CDK::instance()

#endif // MODZH_ECONOMY_CDK_H__
