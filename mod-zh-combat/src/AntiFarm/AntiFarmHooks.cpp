#include "AntiFarm.h"

#include <cstdlib>
#include <string>

#include "Chat.h"
#include "ChatCommand.h"
#include "GCAddon.h"
#include "Player.h"
#include "ScriptMgr.h"
#include "Spell.h"

using namespace Acore::ChatCommands;

// ==================================================================================================
// 人机验证 / 防挂机 (AntiFarm) —— 核心钩子接入 (序位 23)
//
// 旧核心对核心源码共 4 处侵入, 逐条对照如下:
//
//   旧核心调用点                                             新核心落点
//   -------------------------------------------------------  ----------------------------------------
//   DataLoader.cpp:257  sAntiFarm->SetParams()                WorldScript::OnLoadCustomDatabaseTable
//   Player.cpp:2326-2343  Player::Update 里的计时器            PlayerScript::OnPlayerUpdate
//   Spell.cpp:3423  Spell::prepare 里 sAntiFarm->DisableCombat  AllSpellScript::CanPrepare
//   Player.h:1384-1387  4 个自定义字段                        模块自管 `_states`(见 AntiFarm.h)
//   cs_cast.cpp:63  .cast 触发一次验证(调试用)                模块内 GM 命令(见文件尾)
//
// --------------------------------------------------------------------------------------------------
// [已知差异 1] 拦施法: 旧核心返回 SPELL_FAILED_SPELL_UNAVAILABLE, 新核心只能返回"准备失败"
//
//   旧核心的补丁在 Spell::prepare 里做:
//       SendCastResult(SPELL_FAILED_SPELL_UNAVAILABLE); finish(false); return;
//   新核心在**同一个函数**(Spell::prepare, Spell.cpp:3451)提供 AllSpellScript::CanPrepare,
//   返回 false 时核心会 finish(false) 并返回 SPELL_FAILED_UNKNOWN 给调用方, 但**不会**下发
//   SendCastResult。差别仅在于客户端收不到那条"法术不可用"的施法结果包 —— 因为 AntiFarm
//   本来就同时在聊天框里推了一条提示(DisableCombat 里的 SendNotification), 玩家可感知度等价。
//
//   DisableCombat 里"重新上一次定身/坐下/禁战"的动作**完整保留**(旧核心每次施法都重做一遍,
//   用于在被其它逻辑解除后自愈)。
//
// [已知差异 2] 旧 `.cast` 的调试触发点不再自动生效
//
//   旧核心 cs_cast.cpp:63 在 `.cast` 后面跟了非法法术 ID 时会调一次 SendCheck, 看起来是
//   开发期留下的调试钩子(随后 `if (!spellId) return false;` 照样失败返回)。
//   该文件属于核心命令, 不可改; 本模块改为提供正式 GM 命令 `._antifarm check` 做同样的事
//   (见文件尾 ZhCombatAntiFarm_CommandScript)。
//
// [已知差异 3] 跨模块依赖
//
//   本功能读 mod-zh-base 的 Switch(`__通用配置`)、用 mod-zh-framework 的 Reward 与 GCAddon。
//   这是 mod-zh 系列里**第一处**领域模块反向调用 base/framework 的用例:
//   CMake 侧由 modules/CMakeLists.txt 把全部静态模块的 src 目录收集成同一个 `modules` 目标的
//   PUBLIC 包含目录, 且静态链接进同一个 worldserver, 故跨模块 include 与调用均可正常解析。
//   ⚠️ 代价: 若把 mod-zh-base / mod-zh-framework 从构建中摘掉, mod-zh-combat 会**链接失败**。
//   依赖方向 `base → framework → combat` 是既定约定(见 MIGRATION_FINAL.md §1.2), 顺序不可颠倒。
// ==================================================================================================

namespace
{
    // GC 上行 opcode: 客户端点完 9 宫格后上报结果
    constexpr char const* GC_RECV_OPCODE = "GC_C_ANTIFARM";
}

// 旧 DataLoader.cpp:257 sAntiFarm->SetParams();
class ZhCombatAntiFarm_WorldScript : public WorldScript
{
public:
    // ⚠️ 钩子列表是**显式**的 ⇒ 每个要用的钩子都必须登记, 漏登记 = 静默不触发
    //    (对比 base 的三个类: 它们刻意不传列表, 按 `WorldScript.cpp:90-93` 空列表 = 启用全部钩子)。
    ZhCombatAntiFarm_WorldScript() : WorldScript("ZhCombatAntiFarm_WorldScript", {
        WORLDHOOK_ON_LOAD_CUSTOM_DATABASE_TABLE,
        WORLDHOOK_ON_AFTER_CONFIG_LOAD
    }) { }

    void OnLoadCustomDatabaseTable() override
    {
        sAntiFarm->SetParams();
    }

    // ==============================================================================================
    // ★★ 2026-09-28 补回热重载 —— 取代 2026-09-20 跨批清账的"**刻意不补**"
    //
    //   旧决定的前提: "本序位唯一数据源是 base 的 `Switch`(`ST_ANTFARM`), 而当时 `Switch` 的热重载
    //   已被放弃 ⇒ 补了只是把同一批值再读一遍, 纯空操作"。
    //   该前提**已被推翻**: `Switch` 现已恢复热重载(容器走"原子换指针 + 旧表永不释放"双缓冲,
    //   三个派生全局改 `std::atomic`) ⇒ **数据源会变**, 补钩子有实际收益。
    //
    //   ⚠️ 但**不是加一行**的事 —— 连带的线程模型改动(本次一并做完):
    //     `SetParams()` 原挂在启动期钩子, 4 个参数标量(`_interval` / `_timeout` / `_rewId` /
    //     `_onOff`)的无锁前提是"启动后只读"。一旦本钩子可在地图线程运行期重跑, 该前提失效:
    //       * `_onOff` / `_timeout` / `_interval` 被 `UpdateTimer()` 读 —— **地图线程**(每玩家每帧);
    //       * `_rewId` 被 `Action()` 读 —— 世界更新线程, 且原来在**锁外**用(`sRew->Rew`)。
    //     ⇒ 处置: 这 4 个标量**统一纳入既有 `_mutex`**(不是改 `std::atomic`)。依据:
    //       ① 三个读者里两个**本来就已经持锁**(`UpdateTimer` 每帧取锁, 是既有热路径)
    //          ⇒ **零新增取锁、零新增争用**;
    //       ② 互斥量顺带保证"参数组一致性"(不会出现"新开关 + 旧间隔"的撕裂);
    //       ③ 少引入 4 个原子类型 ⇒ 少一类"漏改某个读者"的失误面。
    //       详见 `AntiFarm.h` 私有段成员注释与 `AntiFarm.cpp` 的 `SetParams` / `Action`。
    //
    //   ⚠️ `if (reload)` 守卫**必需**(与 base 三个类的写法一致): 启动时本钩子(`World.cpp:297`,
    //      实参 false)**早于** `OnLoadCustomDatabaseTable`(`:376`), 而 `Switch` 表正是在 `:376` 才装载
    //      ⇒ 不加守卫会在开服时用**空表**算出一组假参数(开关=false、间隔=默认值)覆盖掉,
    //      并打出一条误导性的 INFO 日志。(随后 `:376` 会再算一次覆盖回来, 故功能上不会永久错,
    //      但仍属无谓的空转 + 日志污染 ⇒ 按纪律加守卫。)
    //
    //   ★ 拓扑顺序已核实(本钩子依赖 base 先跑): 钩子按**脚本注册顺序**执行
    //      (`ScriptRegistry::AddScript` → `EnabledHooks[hook].emplace_back`, `ScriptMgr.h:790-791`),
    //      而模块注册顺序 = `GetModuleSourceList()` 的 `file(GLOB)` **字典序**
    //      (`src/cmake/macros/ConfigureModules.cmake:34-44`) ⇒ `mod-zh-base` 恒在 `mod-zh-combat` 之前
    //      ⇒ 本钩子触发时 `sSwitch->Load()` **已经跑完**。✅ 无需级联重载。
    //      ⚠️ 但注意 `mod-zh-framework` 排在 combat **之后**(字典序 f > c) —— 若将来本序位要读
    //      framework 的数据(Req/Rew/命令表), 该顺序假设**不再成立**, 需另行处置。
    // ==============================================================================================
    void OnAfterConfigLoad(bool reload) override
    {
        if (reload)
            sAntiFarm->SetParams();
    }
};

// 旧 Player.cpp:2326-2343 的计时器 + 旧 AntiFarmPlayerScript::OnLogin
class ZhCombatAntiFarm_PlayerScript : public PlayerScript
{
public:
    ZhCombatAntiFarm_PlayerScript() : PlayerScript("ZhCombatAntiFarm_PlayerScript", {
        PLAYERHOOK_ON_UPDATE,
        PLAYERHOOK_ON_LOGIN,
        PLAYERHOOK_ON_LOGOUT
    }) { }

    void OnPlayerUpdate(Player* player, uint32 diff) override
    {
        sAntiFarm->UpdateTimer(player, diff);
    }

    // 旧 AntiFarmPlayerScript::OnLogin -> sAntiFarm->UnBan(player)
    void OnPlayerLogin(Player* player) override
    {
        sAntiFarm->UnBan(player);
    }

    void OnPlayerLogout(Player* player) override
    {
        sAntiFarm->ResetState(player);
    }
};

// 旧 Spell.cpp:3423 —— 被禁期间禁止施法
class ZhCombatAntiFarm_SpellScript : public AllSpellScript
{
public:
    ZhCombatAntiFarm_SpellScript() : AllSpellScript("ZhCombatAntiFarm_SpellScript", {
        ALLSPELLHOOK_CAN_PREPARE
    }) { }

    [[nodiscard]] bool CanPrepare(Spell* spell, SpellCastTargets const* /*targets*/,
                                  AuraEffect const* /*triggeredByAura*/) override
    {
        if (!spell)
            return true;

        // 旧核心: m_caster 为玩家时才调 DisableCombat
        if (Player* player = spell->GetCaster()->ToPlayer())
            return !sAntiFarm->DisableCombat(player);

        return true;
    }
};

// 旧 cs_cast.cpp:63 的调试触发点 —— 见文件头 [已知差异 2]
class ZhCombatAntiFarm_CommandScript : public CommandScript
{
public:
    ZhCombatAntiFarm_CommandScript() : CommandScript("ZhCombatAntiFarm_CommandScript") { }

    ChatCommandTable GetCommands() const override
    {
        static ChatCommandTable checkCommandTable =
        {
            { "check", HandleAntiFarmCheckCommand, SEC_GAMEMASTER, Console::No }
        };

        static ChatCommandTable commandTable =
        {
            { "_antifarm", checkCommandTable }
        };

        return commandTable;
    }

    static bool HandleAntiFarmCheckCommand(ChatHandler* handler, char const* /*args*/)
    {
        Player* player = handler->GetSession()->GetPlayer();

        if (!player)
            return false;

        sAntiFarm->SendCheck(player);
        return true;
    }
};

void AddSC_zh_combat_antifarm()
{
    new ZhCombatAntiFarm_WorldScript();
    new ZhCombatAntiFarm_PlayerScript();
    new ZhCombatAntiFarm_SpellScript();
    new ZhCombatAntiFarm_CommandScript();

    // 旧 GCAddon.cpp:140-146 —— 客户端点完 9 宫格后上报结果。
    // 直接在注册点挂到 framework 的 GCAddon 注册表上(只执行一次; 若改挂 OnAfterConfigLoad,
    // 每次 `.reload config` 都会重复注册一次)。sGCAddon 是单例, 与框架模块的 AddSC 无先后依赖。
    sGCAddon->RegisterHandler(GC_RECV_OPCODE, [](Player* player, std::string const& msg) -> bool
    {
        if (!player)
            return true;

        uint32 const num = uint32(atoi(sGCAddon->SplitStr(msg, 1).c_str()));

        // 旧 GCAddon.cpp:140 —— 当前没有待答的验证却收到上报 => 视为非法, 直接 Ban
        // (旧核心读 player->AntiFarmCount, 新核心无该字段, 改由 AntiFarm 提供等价查询)
        if (sAntiFarm->GetStateCount(player) == 0)
        {
            sAntiFarm->Action(player, AF_CHECK_KILL);
            return true;
        }

        sAntiFarm->DoCheck(player, num);
        return true;

    }, "人机验证");
}
