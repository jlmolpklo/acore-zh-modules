#ifndef MODZH_CHARS_SOULSTONE_H__
#define MODZH_CHARS_SOULSTONE_H__

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#include "Define.h"

class Player;

// ==================================================================================================
// 序位 34 SoulStone(魂玉) —— B4 玩家养成领域
//
// 旧核心: xiaohuaiazcore/src/server/scripts/Custom/SoulStone/{SoulStone.h, SoulStone.cpp} (1672 行)
//
// 旧核心的 3 处"侵入"及本模块的落点:
//   (A) ChatHandler.cpp:366   `if (lang == LANG_ADDON && sGCAddon->OnRecv(sender, msg)) return;`
//       —— 框架级拦截, 已在 B1 的 mod-zh-framework/GCAddon 里落地。本模块只在
//          RegisterToGCAddon() 里把 5 个 SSC_* 分支注册回去。
//   (B) Player.cpp:20650      `sSoulStone->SavePlayerAllDate(this);`(Player::SaveToDB 末尾)
//       —— 新核心已有等价钩子 PLAYERHOOK_ON_SAVE(PlayerScript::OnPlayerSave),
//          调用点在 PlayerStorage.cpp:7207。落在 SoulStoneHooks.cpp。
//   (C) SoulStone.cpp:1666    `AddSC_SoulStoneScripts()` 注册 2 个脚本类
//       —— 改为 AddSC_zh_chars_soulstone(), 见 SoulStoneHooks.cpp。
//   另有 GCAddon.cpp:714 的 SendDBData / SendAllData **不含** SoulStone 数据段
//   ⇒ 本序位**不注册** GCAddon 数据段(魂玉数据由客户端主动发 SSC_LIMIT 索取)。
//
// 归属澄清: 旧核心 Custom/UI/ 下另有 BlackMarket(黑市), 按 MIGRATION_FINAL 归
//   economy(B6 序位 57)。本序位**不要**顺手把它搬过来。
//
// --------------------------------------------------------------------------------------------------
// 死代码(旧核心里存在但从未生效 —— 如实保留实现, 但既不注册也不调用):
//   1) `SoulStonePlayerScript::OnPlayerChatAddon`(旧 :1366)
//      旧核心全仓只有 2 处定义、**没有任何声明与调用点**, 新核心也没有这个钩子
//      ⇒ 真正生效的 SSC_* 逻辑在 GCAddon::OnRecv(旧 :375-425)。本模块不迁移该方法。
//   2) `SoulStone::ReLoad()`(旧 :121) —— 全仓无调用点。保留实现, 不注册钩子/命令。
//   3) `SoulStone::SavePlayerSlotToBase()`(旧 :288) —— 唯一调用点(旧 :284)被注释。
//      保留实现(它是 6 条"按插槽 REPLACE"的唯一出处), 但不调用。
//      ⚠️ 那 6 条 REPLACE 只列 3 列, 会把同行其它列重置为默认值 —— 这大概率正是旧作者
//         注释掉它的原因。新实现照抄其列清单, 不做"补全"。
//   4) `SoulStone::AgainAddLoseBuff()`(旧 :1185) —— 全仓无调用点。保留实现。
//   5) 旧头文件声明的 `GetExActiId()`(旧 .h:136) —— **从未定义、从未调用**(4 处调用点
//      全在注释里)。本模块不声明它, 否则 apps/verify_module.py 第 [5] 项会报
//      "头文件声明了但没有定义"。
//
// --------------------------------------------------------------------------------------------------
// ★ 已修复的旧核心缺陷(5 条; 用户已授权"改变线上行为没关系, 只要不改核心")。
//   旧核心的真实行为写在每条的"旧"里, 便于对照与回退。逐条留痕另见 features.txt 序位 34。
//   注: 本序位另有 2 处**崩溃/UB 加固**(客户端可控下标越界读、空指针守卫), 属正常路径行为
//       不变的防御性改动, 见 features.txt 的"刻意偏离旧核心的 2 处"。
//       ⚠️ 其中"空指针守卫"那一处原先只覆盖了 `SS_XQ` 一条(靠迁移时抽出的 `CastItemSpells()`
//          的内部守卫), `SS_FG` / `SS_CX` **两条都漏着**, 且 `SS_CX` **可达**
//          ⇒ 已于 2026-09-18 一并补齐, 见下方 (f)。
//
//   (b) `UpdatePlayerDate()`(旧 :1304) 的补页起点算错: `uint32 i = limitpageval - count;`
//       旧行为: 会把**已有的页号重复插入**(limitpageval=5 / count=3 ⇒ 补 2,3,4,5, 而不是 4,5)。
//               线上表主键 `(玩家GUID, 页面)` + SavePlayerAllDate 的 REPLACE 把**库里的**重复行
//               去重了, 所以从外面看不出来; 但**内存 map 里会留下同一页的多行**, 而
//               CanInSetToSlot / CanRemoveSlot 是"遍历同一 guid+page 的所有行、后者覆盖前者"
//               ⇒ 行数一旦翻倍, 这些函数的行为跟着漂移。
//       修复:   起点改为 `count + 1`(页号由 CreatePlayerDate 与 PlayerBuyPage 保证从 1 连续
//               分配, 故 count 恰好等于当前最大页号)。
//
//   (c) `SendMutualData()`(旧 :133) 的循环变量是 `uint8 i`, 上界是 `num + 1`
//       旧行为: 当该玩家行数达到 255 时 `++i` 回绕成 0 ⇒ **死循环**(卡死跑这张地图的线程)。
//               触发条件是"某玩家拥有 >= 255 页", 而每页都要在 `魂玉页面购买需求激活表` 里
//               配好需求才买得到 ⇒ 现实几乎不可达, 但代价是挂服。
//       修复:   循环变量改 `uint32`, 上界不再回绕。
//
//   (d) `RemoveReq()`(旧 :1136) 是"先销毁 5 组物品、**最后**才 `SetMoney(GetMoney() - money)`"
//       旧行为: 1) 两边类型都是 uint32 ⇒ `money > GetMoney()` 时相减**回绕**成约 43 亿铜币
//               (巨额收益); 2) 顺序上"物品已扣、钱不足" ⇒ 玩家白亏一组需求物品。
//       修复:   把钱的校验前移到**任何扣除之前**(钱不够就一件物品都不扣、直接返回)。
//               不能只依赖 IsBuyPageReq 那一次校验 —— "看菜单时够钱、点确认时钱已被花掉"
//               这个窗口是真实存在的。
//
//   (e) `PlayerBuyPage()`(旧 :399) 的守卫 `page > GetPlayerMaxPage(player) + 1` 只挡住了**跳号**
//       (page > maxpage + 1), **没挡住"重复购买已拥有的页"**(page <= maxpage)。
//       判定依据(为什么是 bug): ① 守卫紧上面那句注释写的是"要按顺序购买页面" ⇒ 作者意图是
//               "只能买下一页", 条件漏写了一半; ② page 由**客户端可控**的 gossip action 决定
//               (见 SoulStoneHooks.cpp 的 `page = action - GOSSIP_ACTION_SS_BUY`, 服务端无二次
//               校验)⇒ 玩家可直接发 page = 1; ③ 作者在那段还留了"这个好像不能放到这里…"的
//               TODO, 说明这段守卫是半成品。
//       旧行为: 再扣一次需求 + 插入同页的第二行(等于花钱买一个已有的空页)。不会破坏"页面激活"
//               判定(CanSetActi 要求 6 格全非 0, 空行不满足), 属玩家自伤。
//       修复:   条件改为 `page != GetPlayerMaxPage(player) + 1`, 即"只允许买下一个尚未拥有的页"。
//       影响面: 正常路径(依次购买)完全一致; 只有"重复买旧页"这一客户端可控的畸形请求由
//               "扣钱 + 插行"变成"什么都不做"。
//       附带:   这也守住了 (b) 修复所依赖的不变量("页号从 1 连续分配、count 即当前最大页号"),
//               而 PlayerBuyPage 正是维持该不变量的另一个入口(另一个是 CreatePlayerDate)。
//
//   (f) `AddOrRemovePlayerBuff()`(旧 :335) 的三条分支都在 `itemid`/`olditemid` 为 0 时
//       解引用空模板 —— 函数开头那两道守卫 `if (itemid != 0 && !pProto)` /
//       `if (olditemid != 0 && !pProts)` **明确放行参数为 0**, 此时指针就是空的。
//       旧行为: `SS_XQ` 在 `itemid == 0` 时解引用空 `pProto`; `SS_FG` 在 `itemid == 0` 时
//               同上; `SS_CX` 在 `olditemid == 0` 时解引用空 `pProts`。
//               **可达**(不是纯理论): 核心 MiscHandler.cpp:100 只要求 gossipListId 仍在
//               **服务端存储的菜单**里, 而 +3(拆卸)分支点击后**从不清菜单** ⇒ 同一个
//               `CMSG_GOSSIP_SELECT_OPTION` 包可以**重放**; 第一次点击已把插槽清空, 重放时
//               `GetOldItemId` 返回 0 ⇒ `olditemid == 0` ⇒ **崩服**
//               (装了插件 / 能发包的玩家即可触发, 等于 DoS)。
//       修复:   `SS_XQ` 走 `CastItemSpells()` 的 `if (!proto) return;`(未改);
//               `SS_FG` 补 `if (!pProto || !pProts) return;`;
//               `SS_CX` 补 `if (!pProts) return;`(两者均于 2026-09-18 补)。
//       影响面: 正常路径(itemid / olditemid 都非 0 且都查得到)零影响, 那时两个指针本来就非空;
//               只有"重放拆卸包 / 参数为 0"这两类畸形输入由"崩服"变成"什么都不做"。
//       注:     序位 35(SoulStoneEx)是同一批代码的另一份拷贝, 其 `SSEX_CX` 同样漏着 ——
//               本次两版一起补齐, 保持对称。
// --------------------------------------------------------------------------------------------------
// 线程安全(为什么这里用 recursive_mutex, 而不是序位 32 Skill 用的 std::mutex):
//   旧核心的 4 个 map 是**进程级全局且无锁**, 但本模块的数据会被多个线程同时触碰:
//     - 世界线程: WORLDHOOK_ON_AFTER_CONFIG_LOAD -> Load()(启动 + `.reload config`)
//     - 地图线程: OnPlayerLogin / OnPlayerGossipSelect / GCAddon handler / OnPlayerSave
//   ⇒ 必须加锁。而本类的方法调用图**高度互相嵌套**:
//       SendMutualData      -> GetPlayerMaxPage + SendPlayerDataForPage
//       CanInSetToSlot      -> GetPlayerMaxPage + GetItemType + GetItemPage + SetPlayerMsg
//       SetActi             -> GetPageActi + SetActiId + SendActiDataToClient
//       PlayerBuyPage       -> GetPlayerMaxPage + RemoveReq + SendBuyIsOkPage
//       CreatePlayerDate    -> SavePlayerAllDate
//       ...
//   且 AddOrRemovePlayerBuff / SetActi 里的 `player->CastSpell` 会触发 ScriptMgr 钩子,
//   别的模块的钩子可能再绕回本类(例如某个 OnStoreNewItem 钩子调 sGCAddon->SendAllData)。
//   用非递归 std::mutex 会在**同线程重入**时直接死锁, 且没有任何编译期警告 ——
//   序位 32 已经踩过一次(见 SKILL 铁律 11)。递归锁让"每个 public 方法入口加锁 +
//   内部自由互相调用"成为安全写法。
//   代价: OnPlayerSave 每次存档会做一次全表扫描(旧核心即如此)并短暂持锁,
//   属**继承自旧核心的既有性能欠账**, 详见 features.txt, 本序位不擅自改动语义。
//
// --------------------------------------------------------------------------------------------------
// 数据表(全部在世界库, 旧核心用 WorldDatabase 读写):
//   `玩家魂玉记录表`            9 列  —— 玩家每页 6 个插槽 + 第 9 列"是否激活页面属性"
//   `魂玉页面购买需求激活表`   17 列  —— 购买某页的物品/金币/军衔/转生/斗气需求
//   `魂玉类型表`                3 列  —— 物品 -> (类型, 页数) 映射
//   `__通用配置`               框架表 —— `WHERE ID = 100`(= mod-zh-base 的 ST_SS「魂玉开关」)
//                                       读 `参数` 作为 limitpageval; 本模块**不建表**(见 SQL 文件)
//   三张自管表都是**中文表名 = 线上真实表名**, 源码里没有 CONFIG_ZHCN_DB 双分支,
//   仓库里也搜不到任何 DDL/INSERT(纯线上运维手工维护) ⇒ **零迁移**, 只补
//   `CREATE TABLE IF NOT EXISTS` 保证表存在。
// ==================================================================================================

enum SoulStoneSlotType
{
    SS_XQ = 1,   // 镶嵌: 只加新物品的 BUFF
    SS_FG = 2,   // 覆盖: 先摘旧物品的 BUFF, 再加新物品的
    SS_CX = 3,   // 拆卸: 只摘旧物品的 BUFF
};

struct SoulStoneItemType
{
    uint32 page;
    uint32 type;
};

struct SoulStonePlayerData
{
    uint32 guid;
    uint32 page;
    uint32 itemid1;
    uint32 itemid2;
    uint32 itemid3;
    uint32 itemid4;
    uint32 itemid5;
    uint32 itemid6;
    // 第 7 个物品位。**它不来自"插槽7物品ID"**(那张表没有这一列),
    // 而是 SELECT 的第 9 列 `是否激活页面属性` —— 该页被激活时写入"激活给予BUFF的物品ID",
    // 未激活时为 0。IsActi() / SetActiId() / GetPageActi() 全部围绕这个字段工作。
    uint32 itemid7;
};

struct SoulStoneBuyReqData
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
    uint32 jihuoshuxingid;   // 激活本页时给予 BUFF 的物品 ID
};

// 旧核心把这 6 个自定义 gossip 常量加在**核心** GossipDef.h 的枚举里
// (旧 GossipDef.h:59-64 / :77-82)。零核心改动 ⇒ 定义在本模块, 取值与旧核心逐字一致。
constexpr uint32 GOSSIP_SENDER_SEC_SS_ERR = 106000;
constexpr uint32 GOSSIP_SENDER_SEC_SS = 107000;
constexpr uint32 GOSSIP_SENDER_SEC_SS_BUY = 108000;
constexpr uint32 GOSSIP_ACTION_SS_ERR = 106000;
constexpr uint32 GOSSIP_ACTION_SS = 107000;
constexpr uint32 GOSSIP_ACTION_SS_BUY = 108000;

// 从 `SoulStone::split` 的结果里按位取数 —— **客户端可控的下标访问必须走这里**。
//
// 旧核心在 5 处直接写 `vec[0] / vec[1] / vec[2]`, 而 vec 来自玩家可控的 addon 消息文本:
// 只要发一条**不带 '#'** 的 `SSC_ITEM_TO_SLOT`(例如就发 "SSC_ITEM_TO_SLOT" 这 16 个字符),
// split 的结果就是长度 1 的 vector, `vec[1]` / `vec[2]` 是**越界读**;
// 紧接着 `.c_str()` 会解引用野指针 ⇒ 崩服。这是旧核心的真实缺陷, 一条 addon 消息就能触发。
//
// 本模块统一改走这里: 取不到就返回 0(等价于"该参数缺失"), **正常消息路径行为完全不变**。
// 这是本序位第 2 处刻意偏离旧核心的地方(纯加固), 与 CastItemSpells 的空指针守卫一并
// 记在 features.txt 的"刻意偏离"节。
inline uint32 SoulStoneSplitUInt(std::vector<std::string> const& vec, size_t index)
{
    return index < vec.size() ? uint32(atoi(vec[index].c_str())) : 0u;
}

class SoulStone
{
public:
    static SoulStone* instance()
    {
        static SoulStone instance;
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
    void AddOrRemovePlayerBuff(Player* player, uint32 itemid, uint32 olditemid = 0, SoulStoneSlotType t = SS_XQ);
    void PlayerBuyPage(Player* player, uint32 page);
    void SetActi(Player* player, uint32 page);
    void RemoveActi(Player* player, uint32 page);
    void SetActiId(Player* player, uint32 page, uint32 itemid);
    void RemoveReq(Player* player, uint32 page);
    void CanInSetToSlot(Player* player, uint32 page, uint32 slot, uint32 itemid, std::string msg);
    void CanRemoveSlot(Player* player, uint32 page, uint32 slot, std::string msg);
    void AgainAddLoseBuff(Player* player);
    void setPlayerDataForPage(Player* player);

    // ---- 查询 ----
    uint32 GetPlayerMaxPage(Player* player);
    uint32 GetItemType(uint32 itemid);
    int32 GetItemPage(uint32 itemid);
    uint32 GetPageActi(uint32 page);
    uint32 GetOldItemId(Player* player, uint32 page, uint32 slot);
    bool IfSoulStoneItem(uint32 item);
    bool CanSetActi(Player* player, uint32 page);
    bool IsActi(Player* player, uint32 page);
    bool IsData(Player* player);
    bool IsBuyPageReq(Player* player, uint32 page);

    // ---- 玩家侧提示文本(旧核心是头文件里的 inline 实现, 这里移到 .cpp 以便统一加锁) ----
    void SetPlayerMsg(Player* player, std::string msg);
    std::string GetPlayerMsg(Player* player);

    // 旧核心 SoulStone::split —— 逐字照抄(注意它与 mod-zh-base 的全局 SplitStr **不等价**:
    // 后者会丢弃空段, 本函数保留末尾空段。输入 "page#slot#item" 不含空段, 二者结果相同,
    // 但既然旧核心用的是这一份, 就继续用这一份)。
    std::vector<std::string> split(std::string str, std::string pattern);

    // 把旧 GCAddon.cpp:375-425 的 5 个 SSC_* 分支注册进框架 GCAddon(替代旧核心的侵入式
    // if-else 链)。本序位**没有**数据段要注册 —— 见文件头说明。
    void RegisterToGCAddon();

    typedef std::multimap<uint32, SoulStonePlayerData> SoulStonePlayerDataMap;
    typedef std::map<uint32, SoulStoneBuyReqData> SoulStoneBuyReqDataMap;
    typedef std::map<uint32, SoulStoneItemType> SoulStoneItemTypeMap;
    typedef std::map<uint32, std::string> SoulStonePlayerMsgMap;

private:
    SoulStone() = default;
    ~SoulStone() = default;
    SoulStone(SoulStone const&) = delete;
    SoulStone& operator=(SoulStone const&) = delete;

    // 按 GUID 索引的 multimap(旧核心即如此): 同一玩家有多行(每页一行)。
    // 保留 multimap 而非改成嵌套 map, 是为了让"遍历全表按 first 过滤"的既有语义
    // (以及它在 IsActi / CanSetActi 里的**首/末匹配**行为)逐字不变。
    SoulStonePlayerDataMap _SoulStonePlayerDataMap;
    SoulStoneBuyReqDataMap _SoulStoneBuyReqDataMap;
    SoulStoneItemTypeMap _SoulStoneItemTypeMap;
    SoulStonePlayerMsgMap _SoulStonePlayerMsgMap;

    uint32 limitpageval = 0;   // 旧核心未初始化, 这里补 0 初值(避免读到脏值; 语义相同)

    mutable std::recursive_mutex _mutex;
};

#define sSoulStone SoulStone::instance()

#endif // MODZH_CHARS_SOULSTONE_H__
