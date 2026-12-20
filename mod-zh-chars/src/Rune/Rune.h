#ifndef MODZH_CHARS_RUNE_H__
#define MODZH_CHARS_RUNE_H__

#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "Define.h"

class Player;

// ==================================================================================================
// 序位 33 Rune(UI) —— 符文界面
//
// 旧核心的实现方式(2 处侵入 + 1 处 GCAddon 接线):
//   1) 全局两个容器 `RuneVec` / `RuneCategoryMap`(旧 Rune.cpp:5-6);
//   2) 上行协议 GC_C_BUY_RUNE 被硬编码进 GCAddon::OnRecv(旧 GCAddon.cpp:170-176);
//   3) 下行数据段被硬编码进 GCAddon::SendAllData(旧 GCAddon.cpp:714)。
//   另外 CustomCommand.cpp:1029 调 `sRune->Add(target, spellid)`(GM 命令, 属命令批次)。
//
// 新核心(零核心改动)的替代:
//   - 两个全局容器 -> 收进类内私有成员 _vec / _categories;
//   - GCAddon 的两处硬编码 -> framework 已提供的两个注册表:
//       sGCAddon->RegisterHandler("GC_C_BUY_RUNE", ...)   (对应旧 GCAddon.cpp:170-176)
//       sGCAddon->RegisterDataSender("RUNE", ...)         (对应旧 GCAddon.cpp:714)
//
// ★ 归属说明: MIGRATION_FINAL 里 `Rune(UI)` 归 **chars**(B4 序位 33), 而 `BlackMarket`
//   归 **economy**(B6 序位 57)。虽然旧核心把两者放在同一个 `Custom/UI/` 目录下, 本模块
//   **只迁 Rune** —— 不要顺手把 BlackMarket 一起搬进来。
//
// 数据表: 世界库 `_ui_rune`(符文配置) / `_ui_rune_category`(分类标题/提示/图标)。
//   两张表在旧核心**只有英文名、无 CONFIG_ZHCN_DB 中文分支**(旧 Rune.cpp:12 / :30 直接写
//   英文表名) ⇒ 英文名就是线上真实表名。本模块**沿用原名、零迁移**, 只补一份
//   `CREATE TABLE IF NOT EXISTS` 保证表存在(与 B0/B1 对存量表的做法一致)。
// ==================================================================================================

// 旧 Rune.h:1-8 的同名结构体(成员与旧核心一一对应)
struct RuneTemplate
{
    uint32 page;
    uint32 id;
    uint32 spellid;
    uint32 reqId;
    uint32 classIndex;
};

// 旧 Rune.h:12-17 的同名结构体
struct RuneCategoryTemplate
{
    std::string title;
    std::string tip;
    std::string icon;
};

class Rune
{
public:
    static Rune* instance()
    {
        static Rune instance;
        return &instance;
    }

    // ---- 数据加载(旧 DataLoader.cpp:267 sRune->Load()) ----
    void Load();

    // ---- 旧核心接口逐字对应 ----
    void SendData(Player* player);                      // 旧 GCAddon.cpp:714
    void Update(Player* player, uint32 page, uint32 id); // 旧 GCAddon.cpp:174
    void Add(Player* player, uint32 spellId);           // 旧 CustomCommand.cpp:1029

    // ---- 注册到 framework 的 GCAddon 注册表 ----
    void RegisterToGCAddon();

private:
    Rune() = default;
    ~Rune() = default;
    Rune(Rune const&) = delete;
    Rune& operator=(Rune const&) = delete;

    // 旧核心的两个全局容器(旧 Rune.cpp:5-6), 收进类内。
    // 二者都是"启动时 Load 一次、之后只读"的配置表, 但 GC 上行处理与数据段下发跑在
    // **不同玩家各自的地图线程**上 ⇒ 读侧仍加锁(与序位 29 Reincarnation 同风格)。
    std::vector<RuneTemplate>                        _vec;
    std::unordered_map<uint32, RuneCategoryTemplate> _categories;
    mutable std::mutex                               _mutex;
};

#define sRune Rune::instance()

#endif // MODZH_CHARS_RUNE_H__
