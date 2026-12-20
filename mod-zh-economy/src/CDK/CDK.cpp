// ==================================================================================================
// mod-zh-economy / B6 · 序位 53 CDK(兑换码) —— 业务层实现
//
// 脚本层(钩子 / 注册表 / GM 命令)在 `CDKHooks.cpp`; 本文件只放"旧核心 CDKC 的五个方法"。
// 旧核心侵入面、可读性改动、已修复缺陷的逐条留痕都在 `CDK.h` 的文件头, 这里只标注**行级**对照。
// ==================================================================================================

#include "CDK.h"

#include <fstream>
#include <string>
#include <utility>

#include "Chat.h"
#include "DatabaseEnv.h"
#include "GossipDef.h"
#include "Log.h"
#include "Object.h"
#include "Player.h"
#include "QueryResult.h"
#include "Random.h"
#include "Reward.h"
#include "ScriptedGossip.h"

// 旧 `CDKC::Load()`(`CDK.cpp:9-26`)。
void CDK::Load()
{
    // 先把数据装进**局部**容器, 再在锁内整体换入 —— DB 往返留在锁外(见 CDK.h 文件头缺陷 (b))。
    std::unordered_map<std::string, uint32> loaded;

    // 旧核心是双分支(`CDK.cpp:13-15`):
    //     中文 `SELECT 兑换码, 奖励模板ID FROM __兑换码`
    //     英文 `SELECT cdk, rewId FROM _cdk`
    // 线上跑在 CONFIG_ZHCN_DB = true 下 ⇒ 真实表名是 `__兑换码`(框架级 `__` 前缀)。
    // 本模块**只按中文名读写**, 英文分支不迁移 —— 顺带绕开旧核心自己的一处不一致:
    // 同一个表在 `CDK.cpp:13` 写成 `_cdk`、在 `:100` 写成 `_CDK`(见 CONVENTIONS.md §4.5 的注)。
    QueryResult result = WorldDatabase.Query("SELECT `兑换码`, `奖励模板ID` FROM `__兑换码`");

    if (result)
    {
        do
        {
            Field* fields = result->Fetch();

            // ⚠️ `insert` = **先出现者胜**: 线上若有两行同码, 只有先读到的那一行生效。
            //    与旧核心 `CDKMap.insert(std::make_pair(...))`(`CDK.cpp:22`)逐字一致。
            //    (旧核心**没有**给 `兑换码` 加唯一约束, `Create()` 也不查重 ⇒ 重复行是可能存在的;
            //     本模块刻意不加 UNIQUE —— 加了会让 `Create()` 在撞码时直接报错, 属发明约束。)
            loaded.insert(std::make_pair(fields[0].Get<std::string>(), fields[1].Get<uint32>()));
        } while (result->NextRow());
    }
    else
    {
        // 旧核心此处静默(空表 ⇒ 地图为空 ⇒ 任何码都兑不了, 且没有任何提示)。
        // 与序位 51 LuckDraw / 52 Gift 同款, 补一条 WARN 便于运维定位"表没导进来"。
        LOG_WARN("modules.mod-zh-economy", "CDK: `__兑换码` 为空或未导入 —— 兑换码功能不可用");
    }

    std::lock_guard<std::mutex> lock(m_mutex);
    m_cdkMap.swap(loaded);
}

// 旧 `CDKC::Create()`(`CDK.cpp:28-42`)。
std::string CDK::CreateRandomCode() const
{
    // 旧核心的两个魔数, 这里显式写成常量:
    //   `int name_len = 10;` 但循环只写到 `name_len - 1` ⇒ 实产 **9 个字符**;
    //   字母表 = 大写 26 + 小写 26 + 数字 10 = **62** 个, 旧写法 `metachar[urand(0, 61)]`。
    constexpr std::size_t CODE_LENGTH = 9;
    constexpr char ALPHABET[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789";

    std::string code;
    code.reserve(CODE_LENGTH);

    for (std::size_t i = 0; i < CODE_LENGTH; ++i)
        code.push_back(ALPHABET[urand(0, uint32(sizeof(ALPHABET)) - 2)]);   // -2: 去掉末尾 '\0'

    return code;
}

// 旧 `CDKC::Create(uint32 count, uint32 rewId, std::string comment)`(`CDK.cpp:44-52`)。
void CDK::Create(uint32 count, uint32 rewId, std::string comment)
{
    // ★ 已修复的旧核心缺陷 (a): 备注以 `%s` 原样拼进 SQL(不转义) ⇒ 含 `'` / `\` 时语句被破坏。
    //   走核心的 `EscapeString`(与 `src/server/scripts/Commands/cs_tele.cpp:352` 同一手法)。
    WorldDatabase.EscapeString(comment);

    for (uint32 i = 0; i < count; ++i)
    {
        // ⚠️ 必须是**同步**的 `DirectExecute`: 旧核心用的是 `DirectPExecute`(同步), 而末尾紧接着
        //    `Load()` 会同步 `Query` 同一张表 —— 若换成异步的 `Execute`, 新插入的行可能还没落库,
        //    `Load()` 就会读到旧数据(建完码当场兑不了, 要等下次重载)。
        // 列清单与旧核心 `(备注,兑换码,奖励模板ID)` 逐字一致。
        WorldDatabase.DirectExecute(
            "INSERT INTO `__兑换码` (`备注`,`兑换码`,`奖励模板ID`) VALUES ('{}','{}',{})",
            comment, CreateRandomCode(), rewId);
    }

    Load();
}

// 旧 `CDKC::OutPut()`(`CDK.cpp:54-74`)。
bool CDK::OutPut()
{
    // 旧核心把文件写在**进程工作目录**下(运营的既有习惯: 去核心根目录找 `兑换码.txt`)。
    // 文件名是中文 —— 新核心的 MSVC 构建设置里有 `/utf-8`, 与旧核心的
    // `#pragma execution_character_set("utf-8")` 效果一致, 因此保留原名。
    std::ofstream outfile("兑换码.txt");

    if (!outfile.is_open())
    {
        // ★ 已修复的旧核心缺陷 (c): 旧核心此处静默跳过, 命令却仍报"导出完成"。
        LOG_WARN("modules.mod-zh-economy", "CDK: 兑换码.txt 打开失败(目录只读 / 磁盘满?), 导出未完成");
        return false;
    }

    // 旧核心是双分支(`CDK.cpp:61-63`):
    //     中文 `SELECT 备注,ID,兑换码,奖励模板ID FROM __兑换码 ORDER BY 备注,ID`
    //     英文 `SELECT comment,id,cdk,rewId FROM _cdk ORDER BY comment,id`
    // 输出格式与旧核心 `CDK.cpp:68` 逐字一致: `[备注][编号N][奖励N][码]`。
    // ⚠️ `ID` 是**只读**列(旧核心从不写它, 说明线上是自增列, 见 sql/base 的建表注释)。
    if (QueryResult result = WorldDatabase.Query(
            "SELECT `备注`,`ID`,`兑换码`,`奖励模板ID` FROM `__兑换码` ORDER BY `备注`,`ID`"))
    {
        do
        {
            Field* fields = result->Fetch();
            outfile << "[" << fields[0].Get<std::string>()
                    << "][编号" << fields[1].Get<uint32>()
                    << "][奖励" << fields[3].Get<uint32>()
                    << "][" << fields[2].Get<std::string>() << "]" << std::endl;
        } while (result->NextRow());
    }

    outfile.close();
    return true;
}

// 旧 `CDKC::AddGossip(Player* player, Object* obj)`(`CDK.cpp:76-87`)。
void CDK::AddGossip(Player* player, Object* obj)
{
    if (!player || !obj)
        return;

    // 旧 `CDK.cpp:78` 的 `player->PlayerTalkClass->ClearMenus()`。
    ClearGossipMenuFor(player);

    // 旧 `CDK.cpp:79`:
    //     `ADD_GOSSIP_ITEM_EXTENDED(GOSSIP_ICON_BATTLE, "", 9991, 9991, "", 0, true)`
    //   = (icon = BATTLE, 条目文本 = "", sender = 9991, action = 9991, 弹窗文本 = "", 弹窗金额 = 0,
    //      coded = true)。旧宏展开后与核心 `AddGossipItemFor(..., popupText, popupMoney, coded)`
    //      的参数顺序**完全相同**(`ScriptedGossip.h:115` 的宏定义 → `AddMenuItem(-1, a..g)`)。
    // ⚠️ **条目文本与弹窗文本都是空串, 这是旧核心的原样** —— 客户端显示一个"点了就弹输入框"的
    //    空条目, 说明文字由紧随其后的系统消息给出。不要"顺手"补文案(那是发明行为)。
    AddGossipItemFor(player, GOSSIP_ICON_BATTLE, "", SENDER_CDK, SENDER_CDK, "", 0, true);

    // 旧 `CDK.cpp:81-84`: NPC 用生物模板自带的对话文本, 其它载体(物品 / 物体)用默认对话框。
    if (obj->IsCreature())
        SendGossipMenuFor(player, obj->GetEntry(), obj->GetGUID());
    else
        SendGossipMenuFor(player, DEFAULT_GOSSIP_MESSAGE, obj->GetGUID());

    // 旧 `CDK.cpp:86`。新核心是 fmt 版 ⇒ 常量文本也走 `"{}"` 参数化(与序位 50 Lottery 的
    // 缺陷 (a) 同一手法: 不让任何"内容"参与格式解析)。
    ChatHandler(player->GetSession()).PSendSysMessage("{}", "[兑换码]：请输入正确的兑换码来换取奖励！");
}

// 旧 `CDKC::Redeem(Player*, uint32 sender, uint32 action, std::string)`(`CDK.cpp:89-111`)。
void CDK::Redeem(Player* player, std::string const& cdk)
{
    if (!player)
        return;

    // 旧 `CDK.cpp:93` `player->CLOSE_GOSSIP_MENU()` —— **无条件**关掉输入框面板(在查表之前)。
    // ⚠️ 新架构下这一步**不能省**: framework 的 `DoActionCode` 只在"sender 未注册"时才兜底
    //    `ClearMenu`, 而 9991 是注册过的 ⇒ 不走兜底。不关面板玩家会一直停在对话框里。
    // ⚠️ 在这里关是**安全**的: 核心 `MiscHandler.cpp:178` 是在调用处理函数**之前**就把
    //    `sender`/`action` 从服务端存储的菜单条目里取出来的(`GetGossipOptionSender/Action`),
    //    关面板只清 `_menuItems` / `_menuItemData` 并置 `_senderGUID = Empty`, 不影响本次回执。
    CloseGossipMenuFor(player);

    uint32 rewId = 0;
    bool   found = false;

    {
        // 临界区**只做"查 + 摘"**: 一个码只能被摘走一次, 发奖与删库都放到锁外。
        // (旧核心的顺序是 `Rew` -> 删库 -> 提示 -> `erase`; 这里把 `erase` 提前到锁内,
        //  否则"查到了但还没摘"的窗口里同一个码会被两个请求同时领走。)
        std::lock_guard<std::mutex> lock(m_mutex);

        auto itr = m_cdkMap.find(cdk);
        if (itr != m_cdkMap.end())
        {
            rewId = itr->second;
            m_cdkMap.erase(itr);   // 旧 `CDKMap.erase(itr++)`(`CDK.cpp:102`)—— 等价写法
            found = true;
        }
    }

    if (!found)
    {
        // 旧 `CDK.cpp:106`。走到这里说明这个码不在内存表里(打错 / 已被兑走 / 表没加载)。
        ChatHandler(player->GetSession()).PSendSysMessage("{}", "[兑换码]：兑换码错误");
        return;
    }

    // 旧 `CDK.cpp:99` `sRew->Rew(player, itr->second)` —— 发奖由 framework 负责,
    // `rewId` 为 0 或模板缺失时它自己会拒绝并提示(见 `Reward.cpp:104-114`)。
    sRew->Rew(player, rewId);

    // 旧 `CDK.cpp:100` 用的是 `WorldDatabase.PExecute`(**异步**) ⇒ 这里同样用异步的 `Execute`。
    // ⚠️ `cdk` 是**客户端可控**字符串, 但能走到这里说明它已**逐字命中内存表里的一个键**;
    //    键来自运营配置(正常路径是 `CreateRandomCode()` 的 62 字符字母表) ⇒ 正常情况不可能含引号。
    //    仍然按核心的规矩转义一份再拼 SQL, 只为兜住"运营手工 INSERT 了一个带引号的码"这种边界。
    std::string escapedCdk = cdk;
    WorldDatabase.EscapeString(escapedCdk);
    WorldDatabase.Execute("DELETE FROM `__兑换码` WHERE `兑换码` = '{}'", escapedCdk);

    ChatHandler(player->GetSession()).PSendSysMessage("{}", "[兑换码]：兑换完成");
}
