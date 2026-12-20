#ifndef MODZH_CHARS_SOULSTONEEX_H__
#define MODZH_CHARS_SOULSTONEEX_H__

#include <cstdint>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#include "Define.h"

// 序位 34 的 SoulStone.h 提供两样本序位必须复用的东西:
//   1) gossip sender 常量 GOSSIP_SENDER_SEC_SS(107000) / GOSSIP_SENDER_SEC_SS_BUY(108000)
//      —— 旧核心把魂玉基础版与扩展版的 6 个自定义 gossip 常量**一起**加在核心
//      GossipDef.h 的枚举里(旧 GossipDef.h:59-64 / :77-82), 两个功能共用同一组 sender 值。
//      零核心改动 ⇒ 常量只能落在模块里, 由先落地的序位 34 定义、本序位复用(不重复定义,
//      否则同名重定义直接编译失败)。
//   2) `SoulStoneSplitUInt()` —— 客户端可控下标的安全取值助手(见 SoulStone.h 的说明)。
//      本序位有 5 处同样的 `vec[N]` 直接下标, 必须一并加固(见下方"刻意偏离旧核心")。
#include "SoulStone.h"

class Player;

// ==================================================================================================
// 序位 35 SoulStoneEx(魂玉扩展 / 组合激活版) —— B4 玩家养成领域
//
// 旧核心: xiaohuaiazcore/src/server/scripts/Custom/SoulStoneEx/{SoulStoneEx.h, SoulStoneEx.cpp}
//         (1762 行; 本模块拆成 .h / .cpp / SoulStoneExHooks.cpp 三个文件)
//
// 与序位 34 的关系: **同一套协议的"基础版 / 扩展版"**。基础版每页 6 个插槽、按
// `魂玉页面购买需求激活表` 的 `激活给予BUFF的物品ID` 激活; 扩展版在此基础上多了
// `魂玉组合配置表` —— 一页里 6 个插槽的物品 ID 与配置表逐位匹配时, 才给出"组合激活物品",
// 并把它写进该页的 `是否激活页面属性`。两者共用 gossip sender(107000 / 108000)、
// 共用 `魂玉页面购买需求激活表`, 但**各自持有独立的玩家数据表与 map**。
//
// --------------------------------------------------------------------------------------------------
// 旧核心的"侵入"及本模块的落点:
//   (A) GCAddon.cpp:426-476   5 个 SSCEX_* 分支(核心 if-else 链)
//       —— 框架级拦截(ChatHandler.cpp 的 LANG_ADDON)已在 B1 的 mod-zh-framework/GCAddon 落地,
//          本模块只在 RegisterToGCAddon() 里把 5 个分支注册回去。
//   (B) Player.cpp:20651      `sSoulStoneEx->SavePlayerAllDate(this);`(紧跟在序位 34 的
//       `sSoulStone->SavePlayerAllDate(this)` 之后, 同在 Player::SaveToDB 末尾)
//       —— 新核心等价钩子 PLAYERHOOK_ON_SAVE(PlayerScript::OnPlayerSave),
//          调用点在 PlayerStorage.cpp:7207。落在 SoulStoneExHooks.cpp。
//   (C) SoulStoneEx.cpp:1592  `SoulStoneExWorldScript::OnAfterConfigLoad` -> Load()
//       —— WorldScript { WORLDHOOK_ON_AFTER_CONFIG_LOAD }。
//   (D) SoulStoneEx.cpp:1603  `AddSC_SoulStoneExScripts()` 注册 2 个脚本类
//       —— 改为 AddSC_zh_chars_soulstoneex(), 见 SoulStoneExHooks.cpp。
//
//   与序位 34 的差异(两处"少"):
//     - 旧核心**没有** DataLoader 里的 `sSoulStoneEx->Load()`(序位 34 有)
//       ⇒ 本序位不挂 WORLDHOOK_ON_LOAD_CUSTOM_DATABASE_TABLE, 只用 OnAfterConfigLoad;
//     - 旧 GCAddon 的 SendAllData / SendDBData 里**没有**魂玉扩展数据段
//       ⇒ 本序位**不注册** GCAddon 数据段(客户端主动发 SSCEX_LIMIT 索取)。不要"顺手"加一个。
//
// --------------------------------------------------------------------------------------------------
// 死代码(旧核心里存在但从未生效 —— 如实保留实现, 但既不注册也不调用):
//   1) `SoulStoneExPlayerScript::OnPlayerChatAddon`(旧 :1431)
//      旧核心全仓只有 2 处同名定义(另一处在序位 34), **没有任何声明与调用点**, 新核心也没有
//      这个钩子 ⇒ 真正生效的 SSCEX_* 逻辑在 GCAddon::OnRecv(旧 :426-476)。本模块不迁移该方法。
//   2) `SoulStoneEx::ReLoad()`(旧 :150) —— 全仓无调用点(与序位 34 的 ReLoad 同病)。
//   3) `SoulStoneEx::SavePlayerSlotToBase()`(旧 :317) —— 唯一调用点(旧 :313)被注释。
//      ⚠️ 那 6 条 REPLACE 只列 3 列, 会把同行其它列重置为默认值 —— 大概率正是旧作者
//         注释掉它的原因。新实现照抄其列清单, 不做"补全"。
//   4) `SoulStoneEx::AgainAddLoseBuff()`(旧 :1207) —— 全仓无调用点。保留实现。
//   5) `SoulStoneEx::GetPageActi()`(旧 :506) —— 全仓 4 处调用点**全在注释里**
//      (旧 :571 / :595 / :620 / :634 都是 `//uint32 xxx = GetPageActi(page);`),
//      实际生效的是 `GetExActiId()`。保留实现(它是"按购买表取激活物品"的唯一出处,
//      与 GetExActiId 的"按组合表取"互为对照), 但本模块不调用它。
//
// --------------------------------------------------------------------------------------------------
// 线程安全(与序位 34 同一结论: recursive_mutex, 理由比序位 34 更直白):
//   旧核心的 5 个 map 是**进程级全局且无锁**, 但会被多条线程同时触碰:
//     - 世界线程: WORLDHOOK_ON_AFTER_CONFIG_LOAD -> Load()(启动 + `.reload config`)
//     - 地图线程: OnPlayerLogin / OnPlayerGossipSelect / GCAddon handler / OnPlayerSave
//   ⇒ 必须加锁。而本类的 public 方法之间存在**"加锁方法调用另一个加锁方法"的边**:
//       SendMutualData   -> GetPlayerMaxPage + SendPlayerDataForPage
//       SendAllActiData  -> GetPlayerMaxPage + IsActi + SendActiDataToClient -> GetExActiId
//       SetActi          -> GetExActiId + SetActiId + SendActiDataToClient
//       RemoveActi       -> GetExActiId + SetActiId + SendUnActiDataToClient
//       PlayerBuyPage    -> GetPlayerMaxPage + RemoveReq + SendBuyIsOkPage
//       CreatePlayerDate -> SavePlayerAllDate
//       UpdatePlayerDate -> SavePlayerAllDate
//       CanInSetToSlot   -> GetPlayerMaxPage + GetItemType + GetItemPage + SetPlayerMsg
//       CanRemoveSlot    -> GetPlayerMaxPage + SetPlayerMsg
//   `std::mutex` 不可重入 ⇒ 上述每一条边都会在**同线程**直接死锁(单线程也死、无编译警告)。
//   ⚠️ 注意: 这里的调用图是 **DAG(无环)**, 但"无环"并不等于"能用普通锁" ——
//      判据是**有没有『持锁时再进另一个会加锁的函数』这条边**, 而不是有没有环。
//      (SKILL 铁律 11 的判据表已按本序位的实测修正。)
//   代价: OnPlayerSave 每次存档做一次全表扫描(旧核心即如此)并短暂持锁,
//   属**继承自旧核心的既有性能欠账**, 详见 features.txt, 本序位不擅自改动语义。
//
// --------------------------------------------------------------------------------------------------
// 数据表(旧核心全部用 WorldDatabase 读写 ⇒ 全部在世界库):
//   `玩家魂玉扩展记录表`      9 列  玩家每页 6 个插槽 + 第 9 列"是否激活页面属性"  ← 本序位新建
//   `魂玉扩展类型表`          3 列  物品 -> (类型, 页数) 映射                        ← 本序位新建
//   `魂玉组合配置表`          7 列  一页 6 个插槽的"组合配方" -> 激活物品 ID          ← 本序位新建
//   `魂玉页面购买需求激活表` 17 列  **与序位 34 共用同一张表**(列序逐字相同)          ← 已存在
//   `__通用配置`              框架表 `WHERE ID = 101`(= mod-zh-base 的 ST_SSEX「魂玉扩展开关」)
//                                   读 `参数` 作为 limitpageval; 本模块**不建表**
//   三张自管表都是**中文表名 = 线上真实表名**(旧核心直接写中文, 源码里没有 CONFIG_ZHCN_DB
//   双分支, 仓库里也搜不到任何 DDL/INSERT ⇒ 纯线上运维手工维护) ⇒ **零迁移**,
//   只补 `CREATE TABLE IF NOT EXISTS` 保证表存在。
//
// --------------------------------------------------------------------------------------------------
// 刻意偏离旧核心的地方(共四类; 前三类是"崩溃/UB 加固", 第四类是**逻辑缺陷修复**):
//   [1] 客户端可控下标越界读 —— 旧核心 5 处直接写 `vec[N]`(GCAddon 2 处 + gossip 3 处),
//       而 vec 来自玩家可控的 addon 消息文本: 只要发一条**不带 '#'** 的 `SSCEX_ITEM_TO_SLOT`
//       (例如就发 "SSCEX_ITEM_TO_SLOT" 这 18 个字符), split 结果长度为 1,
//       `vec[1]` / `vec[2]` 越界读, 紧接着 `.c_str()` 解引用野指针 ⇒ **崩服**。
//       与序位 34 是同一批代码的同一类缺陷(见 SoulStone.h 的实证)。本模块全部改走
//       `SoulStoneSplitUInt()`(越界返回 0)。
//       ⚠️ gossip 侧那 3 处与 addon 侧**风险同级**: 它 split 的是 `GetPlayerMsg()` 取回的
//          "上一次交互残留", 而该函数用 `operator[]`(取不到就插入空串)⇒ 点一个陈旧的
//          gossip 条目就能拿到空串。不要只加固 addon 侧。
//   [2] 空指针解引用 —— `AddOrRemovePlayerBuff` 的**三条**分支在 `itemid`/`olditemid` 为 0 时
//       会解引用空的 `ItemTemplate*`(旧核心只在"非 0 且查不到"时 return):
//         - `SSEX_XQ`: 靠 `CastItemSpells()` 内部的 `if (!proto) return;`(未改);
//         - `SSEX_FG`: 补 `if (!pProto || !pProts) return;`;
//         - `SSEX_CX`: 补 `if (!pProts) return;`。
//       ⚠️ `SSEX_CX` 这条**可达**(不是纯防御): 核心 MiscHandler.cpp:100 只要求 gossipListId 仍在
//          **服务端存储的菜单**里, 而本模块的 +3(拆卸)分支点击后**从不清菜单** ⇒ 同一个
//          `CMSG_GOSSIP_SELECT_OPTION` 包可以**重放**; 第一次点击已清空插槽, 重放时
//          `GetOldItemId` 返回 0 ⇒ `olditemid == 0` ⇒ 空 `pProts` ⇒ **崩服**。
//       ⚠️ 上一轮只补了 XQ/FG、**CX 漏着**(文档写三条、代码只两条); 2026-09-18 补齐, 见 (f)。
//   [3] `limitpageval` 旧头文件**未初始化**(读到脏值), 这里补 `= 0`。
//   [4] **旧核心的 6 条逻辑缺陷已修复**(见下一节) —— 这类会改变线上行为, 已获用户明确授权
//       ("改变线上行为没关系, 只要不改核心"), 并在 features.txt 逐条登记。
//
// --------------------------------------------------------------------------------------------------
// ★ 已修复的旧核心缺陷(6 条)。旧核心的真实行为写在每条的"旧"里, 便于对照与回退:
//
//   (a) `GetExActiId()`(旧 :1363) 的循环**只按 page 过滤, 不按 guid 过滤** —— 函数开头算了
//       `uint32 guid = player->GetGUIDLow();` 却从未使用。
//       旧行为: 只要**别的玩家**也有同一页且 6 个插槽全满, 本玩家就可能拿到那个人的组合激活
//               物品(遍历中后者覆盖前者)⇒ 跨玩家数据串味。
//       修复:   循环里加 `if (itr.first != guid) continue;`。本玩家自己的行行为不变。
//
//   (b) `UpdatePlayerDate()`(旧 :1326) 的补页起点算错: `uint32 i = limitpageval - count;`
//       旧行为: 会把**已有的页号重复插入**(limitpageval=5 / count=3 ⇒ 补 2,3,4,5, 而不是 4,5)。
//               线上表主键 `(玩家GUID, 页面)` + SavePlayerAllDate 的 REPLACE 把**库里的**重复行
//               去重了, 所以从外面看不出来; 但**内存 map 里会留下同一页的多行**, 而
//               CanInSetToSlot / CanRemoveSlot 是"遍历同一 guid+page 的所有行、后者覆盖前者"
//               ⇒ 行数一旦翻倍, 这些函数的行为跟着漂移。
//       修复:   起点改为 `count + 1`(页号由 CreatePlayerDate 与 PlayerBuyPage 保证从 1 连续
//               分配, 故 count 恰好等于当前最大页号)。
//
//   (c) `SendMutualData()`(旧 :181) 的循环变量是 `uint8 i`, 上界是 `num + 1`
//       旧行为: 当该玩家行数达到 255 时 `++i` 回绕成 0 ⇒ **死循环**(卡死跑这张地图的线程)。
//               触发条件是"某玩家拥有 >= 255 页", 而每页都要在 `魂玉页面购买需求激活表` 里
//               配好需求才买得到 ⇒ 现实几乎不可达, 但代价是挂服。
//       修复:   循环变量改 `uint32`, 上界不再回绕。
//
//   (d) `RemoveReq()`(旧 :1158) 是"先销毁 5 组物品、**最后**才 `SetMoney(GetMoney() - money)`"
//       旧行为: 1) 两边类型都是 uint32 ⇒ `money > GetMoney()` 时相减**回绕**成约 43 亿铜币
//               (巨额收益); 2) 顺序上"物品已扣、钱不足" ⇒ 玩家白亏一组需求物品。
//       修复:   把钱的校验前移到**任何扣除之前**(钱不够就一件物品都不扣、直接返回)。
//               不能只依赖 IsBuyPageReq 那一次校验 —— "看菜单时够钱、点确认时钱已被花掉"
//               这个窗口是真实存在的。
//
//   另: 下面这条**已修**(判定为"漏写"而非有意设计, 依据见条目内):
//   (e) `PlayerBuyPage()`(旧 :428) 的守卫 `page > GetPlayerMaxPage(player) + 1` 只挡住了**跳号**
//       (page > maxpage + 1), **没挡住"重复购买已拥有的页"**(page <= maxpage)。
//       判定依据(为什么是 bug): ① 守卫紧上面那句注释写的是"要按顺序购买页面" ⇒ 作者意图是
//               "只能买下一页", 条件漏写了一半; ② page 由**客户端可控**的 gossip action 决定
//               (见 SoulStoneExHooks.cpp 的 `page = action - GOSSIP_ACTION_SSEX_BUY`, 服务端无
//               二次校验)⇒ 玩家可直接发 page = 1; ③ 作者在那段还留了"这个好像不能放到这里…"
//               的 TODO, 说明这段守卫是半成品。
//       旧行为: 再扣一次需求 + 插入同页的第二行(等于花钱买一个已有的空页)。**不会**破坏组合
//               激活(GetExActiId 取的是"最后一个 6 格全满的行", 空行不覆盖它), 属玩家自伤。
//       修复:   条件改为 `page != GetPlayerMaxPage(player) + 1`, 即"只允许买下一个尚未拥有的页"。
//       影响面: 正常路径(依次购买)完全一致; 只有"重复买旧页"这一客户端可控的畸形请求由
//               "扣钱 + 插行"变成"什么都不做"。
//       附带:   这也守住了 (b) 修复所依赖的不变量("页号从 1 连续分配、count 即当前最大页号"),
//               而 PlayerBuyPage 正是维持该不变量的另一个入口(另一个是 CreatePlayerDate)。
//
//   (f) `AddOrRemovePlayerBuff()`(旧 :364) 的三条分支都在 `itemid`/`olditemid` 为 0 时
//       解引用空模板 —— 函数开头那两道守卫 `if (itemid != 0 && !pProto)` /
//       `if (olditemid != 0 && !pProts)` **明确放行参数为 0**, 此时指针就是空的。
//       旧行为: `SSEX_XQ` 在 `itemid == 0` 时解引用空 `pProto`; `SSEX_FG` 在 `itemid == 0` 时
//               同上; `SSEX_CX` 在 `olditemid == 0` 时解引用空 `pProts`。
//               **可达**(不是纯理论): 核心 MiscHandler.cpp:100 只要求 gossipListId 仍在
//               **服务端存储的菜单**里, 而 +3(拆卸)分支点击后**从不清菜单** ⇒ 同一个
//               `CMSG_GOSSIP_SELECT_OPTION` 包可以**重放**; 第一次点击已把插槽清空, 重放时
//               `GetOldItemId` 返回 0 ⇒ `olditemid == 0` ⇒ **崩服**
//               (装了插件 / 能发包的玩家即可触发, 等于 DoS)。
//       修复:   `SSEX_XQ` 走 `CastItemSpells()` 的 `if (!proto) return;`(未改);
//               `SSEX_FG` 补 `if (!pProto || !pProts) return;`(上一轮);
//               `SSEX_CX` 补 `if (!pProts) return;`(本轮 —— 上一轮加固只做了 XQ/FG, CX 漏了)。
//       影响面: 正常路径(itemid / olditemid 都非 0 且都查得到)零影响, 那时两个指针本来就非空;
//               只有"重放拆卸包 / 参数为 0"这两类畸形输入由"崩服"变成"什么都不做"。
//       ⚠️ 教训: 上一轮这里曾断言"CX 走不到、守卫为纯防御"—— **那个结论是错的**。
//          错因: 只看了"建菜单那一刻"的状态(`CanRemoveSlot` 靠 `!pProt` 让空槽不出现拆卸项),
//          没算**两次事件之间状态会变化**(第一次点击把槽清空了, 第二次重放就落进空指针分支)。
//          判"走不到"必须把**状态会在两次事件之间变化**算进去, 不能只看单次调用链。
// ==================================================================================================

enum SoulStoneExSlotType
{
    SSEX_XQ = 1,   // 镶嵌: 只加新物品的 BUFF
    SSEX_FG = 2,   // 覆盖: 先摘旧物品的 BUFF, 再加新物品的
    SSEX_CX = 3,   // 拆卸: 只摘旧物品的 BUFF
};

// `魂玉组合配置表` 的一行: 某页 6 个插槽的"配方", 以及配方齐备时给出的激活物品 ID。
struct SoulStoneExDate
{
    uint32 page;
    uint32 itemid1;
    uint32 itemid2;
    uint32 itemid3;
    uint32 itemid4;
    uint32 itemid5;
    uint32 itemid6;
    uint32 itemid7;   // 组合齐备时给予 BUFF 的物品 ID(即"激活物品")
};

struct SoulStoneExItemType
{
    uint32 page;
    uint32 type;
};

// `玩家魂玉扩展记录表` 的一行(每页一行)。
struct SoulStoneExPlayerData
{
    uint32 guid;
    uint32 page;
    uint32 itemid1;
    uint32 itemid2;
    uint32 itemid3;
    uint32 itemid4;
    uint32 itemid5;
    uint32 itemid6;
    // 与序位 34 完全同理: 它**不来自"插槽7物品ID"**(那张表没有这一列), 而是 SELECT 的
    // 第 9 列 `是否激活页面属性` —— 该页被激活时写入"激活给予BUFF的物品ID", 未激活时为 0。
    uint32 itemid7;
};

// `魂玉页面购买需求激活表` 的一行 —— 与序位 34 的 SoulStoneBuyReqData **同构同源**
// (同一张表、同样的 17 列、同样的列序)。两边各留一份结构体是旧核心的现状,
// 本序位不合并(合并会牵动已落地的序位 34)。
struct SoulStoneExBuyReqData
{
    uint32 page;
    uint32 itemid1;
    uint32 val1;
    uint32 itemid2;
    uint32 val2;
    uint32 itemid3;
    uint32 val3;
    uint32 itemid4;
    uint32 val4;
    uint32 itemid5;
    uint32 val5;
    uint32 vip;
    uint32 junxian;
    uint32 zhuansheng;
    uint32 douqival;
    uint32 money;            // 已 × GOLD(Load 时换算), 单位铜币
    uint32 jihuoshuxingid;   // 激活本页时给予 BUFF 的物品 ID(扩展版实际不用, 走组合表)
};

// 旧核心把这 4 个自定义 gossip 常量加在**核心** GossipDef.h 的枚举里(旧 :62-64 / :80-82)。
// 零核心改动 ⇒ 定义在本模块, 取值与旧核心逐字一致。
// (另外两个 sender `GOSSIP_SENDER_SEC_SS` / `GOSSIP_SENDER_SEC_SS_BUY` 由 SoulStone.h 提供,
//  两个功能共用 —— 见文件头的 include 说明。)
constexpr uint32 GOSSIP_SENDER_SEC_SSEX_ERR = 109000;
constexpr uint32 GOSSIP_ACTION_SSEX_ERR = 109000;
constexpr uint32 GOSSIP_ACTION_SSEX = 110000;
constexpr uint32 GOSSIP_ACTION_SSEX_BUY = 111000;

class SoulStoneEx
{
public:
    static SoulStoneEx* instance()
    {
        static SoulStoneEx instance;
        return &instance;
    }

    // ---- 数据装载 ----
    void Load();
    void ReLoad();

    // ---- 下发 ----
    void SendMutualData(Player* player);
    void SendPlayerDataForPage(Player* player, uint32 page);
    void SendAllActiData(Player* player);
    void SendActiDataToClient(Player* player, uint32 page);
    void SendUnActiDataToClient(Player* player, uint32 page);
    void SendBuyIsOkPage(Player* player, uint32 page);

    // ---- 存档 ----
    void SavePlayerAllDate(Player* player);
    void CreatePlayerDate(Player* player);
    void UpdatePlayerDate(Player* player);
    void SavePlayerSlotToSTL(Player* player, uint32 page, uint32 slot, uint32 itemid);
    void SavePlayerSlotToBase(Player* player, uint32 page, uint32 slot, uint32 itemid);

    // ---- 业务 ----
    void AddOrRemovePlayerBuff(Player* player, uint32 itemid, uint32 olditemid = 0,
        SoulStoneExSlotType t = SSEX_XQ);
    void PlayerBuyPage(Player* player, uint32 page);
    void SetActi(Player* player, uint32 page);
    void RemoveActi(Player* player, uint32 page);
    void SetActiId(Player* player, uint32 page, uint32 itemid);
    void RemoveReq(Player* player, uint32 page);
    void CanInSetToSlot(Player* player, uint32 page, uint32 slot, uint32 itemid, std::string msg);
    void CanRemoveSlot(Player* player, uint32 page, uint32 slot, std::string msg);
    void AgainAddLoseBuff(Player* player);

    // ---- 查询 ----
    uint32 GetPlayerMaxPage(Player* player);
    uint32 GetItemType(uint32 itemid);
    int32 GetItemPage(uint32 itemid);
    uint32 GetPageActi(uint32 page);
    uint32 GetOldItemId(Player* player, uint32 page, uint32 slot);
    uint32 GetExActiId(Player* player, uint32 page);
    bool IfSoulStoneItem(uint32 item);
    bool CanSetActi(Player* player, uint32 page);
    bool IsActi(Player* player, uint32 page);
    bool IsData(Player* player);
    bool IsBuyPageReq(Player* player, uint32 page);

    // ---- 玩家侧提示文本(旧核心是头文件里的 inline 实现, 这里移到 .cpp 以便统一加锁) ----
    void SetPlayerMsg(Player* player, std::string msg);
    std::string GetPlayerMsg(Player* player);

    // 旧核心 `SoulStoneEx::split` —— 与序位 34 的 `SoulStone::split` **逐字相同的算法**
    // (已逐行比对确认: 两份旧源码除了类名以外完全一致)。这里保留同名同形的签名(便于与旧核心
    // 逐行对照), 但**委托**给序位 34 的实现, 避免同一算法在模块里出现两份、将来漂移。
    std::vector<std::string> split(std::string str, std::string pattern);

    // 把旧 GCAddon.cpp:426-476 的 5 个 SSCEX_* 分支注册进框架 GCAddon(替代旧核心的侵入式
    // if-else 链)。本序位**没有**数据段要注册 —— 见文件头说明。
    void RegisterToGCAddon();

    typedef std::multimap<uint32, SoulStoneExPlayerData> SoulStoneExPlayerDataMap;
    typedef std::map<uint32, SoulStoneExBuyReqData> SoulStoneExBuyReqDataMap;
    typedef std::map<uint32, SoulStoneExItemType> SoulStoneExItemTypeMap;
    typedef std::map<uint32, std::string> SoulStoneExPlayerMsgMap;
    typedef std::multimap<uint32, SoulStoneExDate> SoulStoneExDateMap;

private:
    SoulStoneEx() = default;
    ~SoulStoneEx() = default;
    SoulStoneEx(SoulStoneEx const&) = delete;
    SoulStoneEx& operator=(SoulStoneEx const&) = delete;

    // 按 GUID 索引的 multimap(旧核心即如此): 同一玩家有多行(每页一行)。
    // 保留 multimap 而非改成嵌套 map, 是为了让"遍历全表按 first 过滤"的既有语义
    // (以及它在 IsActi / CanSetActi 里的**首/末匹配**行为)逐字不变。
    SoulStoneExPlayerDataMap _SoulStoneExPlayerDataMap;
    SoulStoneExBuyReqDataMap _SoulStoneExBuyReqDataMap;
    SoulStoneExItemTypeMap _SoulStoneExItemTypeMap;
    SoulStoneExPlayerMsgMap _SoulStoneExPlayerMsgMap;
    // 组合配置表: 旧核心用的是 multimap(旧 .h:141), 虽然 `_SoulStoneExExDateMap.insert`
    // 只插一个键值 —— 保持 multimap 以免改变 GetExActiId 的遍历语义。
    SoulStoneExDateMap _SoulStoneExExDateMap;

    uint32 limitpageval = 0;   // 旧核心未初始化, 这里补 0 初值(避免读到脏值; 语义相同)

    mutable std::recursive_mutex _mutex;
};

#define sSoulStoneEx SoulStoneEx::instance()

#endif // MODZH_CHARS_SOULSTONEEX_H__
