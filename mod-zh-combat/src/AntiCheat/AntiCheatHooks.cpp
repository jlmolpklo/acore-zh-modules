#include "AntiCheat.h"

#include "Creature.h"
#include "Object.h"
#include "Player.h"
#include "ScriptMgr.h"
#include "Unit.h"

// ==================================================================================================
// 反作弊 (AntiCheat) —— 核心钩子接入 (序位 24)
//
// 旧核心对核心源码共 6 处侵入, 逐条对照如下:
//
//   旧核心调用点                                              新核心落点
//   --------------------------------------------------------  ---------------------------------------
//   (无: 旧核心在 SaveAndNotice 里现读全局 AntiCheatType)       WorldScript::OnAfterConfigLoad -> SetParams()
//   MovementHandler.cpp:429  CheckMovementInfo(unit, mi)      MovementHandlerScript::OnPlayerMove
//   Player.cpp:2311          CheckMovementInfo(this)          PlayerScript::OnPlayerUpdate(每 0.5 秒)
//   Player.cpp:2296-2306     m_ACKmounted / m_mountTimer      PlayerScript::OnPlayerUpdate
//   Creature.cpp:707         CreatureReset(this, diff)        AllCreatureScript::OnAllCreatureUpdate
//   SpellAuraEffects 里的 SetUnderACKmount() 调用点           PlayerScript::AnticheatSetUnderACKmount
//   Player/Unit/Creature 的 8 个自定义字段                    模块自管容器(见 AntiCheat.h)
//
// --------------------------------------------------------------------------------------------------
// [已知差异 1] 移动包判定后无法"丢弃"这个包
//
//   旧核心: `if (sAntiCheat->CheckMovementInfo(mover, movementInfo)) { recvData.rfinish(); return; }`
//   即判定为作弊后**直接不再处理这个移动包**(不 UpdateMovementInfo、不广播)。
//   新核心的 MovementHandlerScript::OnPlayerMove 返回 void, 无法中断后续处理(该 hook 在
//   MovementHandler.cpp:664 触发, 之后的 UpdateMovementInfo 与广播照常执行)。
//   影响: 作弊者的这一帧位移仍会被服务端接受并广播; 但 AntiCheat 随后会把他 TeleportTo 拉回
//   (拉回/传送/关监狱/踢线, 取决于配置的处置方式), 下一帧位置就被纠正, 玩家可感知结果一致。
//
// [已知差异 2] `lastMoveClientTimestamp` 的更新时机
//
//   旧核心该字段定义在一份未合入源码树的补丁里(全仓库只有 commit 文件里有定义),
//   按其补丁语义是"每个移动包处理时写入 movementInfo.time"。本模块在 OnPlayerMove 里
//   **先判定、后写入**, 即判定用的是上一个包的客户端时间戳 —— 与旧核心一致。
//
// [已知差异 3] 检测日志的写入方式
//
//   旧核心用预编译语句 CHAR_INS_AC(核心给 character 库加的枚举), 新核心要"核心零改动"
//   就不能再加枚举, 改为 CharacterDatabase.Execute 直接写同一张表 `chatacters_anticheat`
//   (沿用旧核心的表名, 包括它把 characters 拼成 chatacters 的历史拼写, 以免换个库就对不上)。
// ==================================================================================================

// 旧核心没有对应的加载点: 它在 `SaveAndNotice()` 里**现读**全局 `AntiCheatType`(旧 `AntiCheat.cpp:82`),
// 而该全局由 `Switch::Load()` 从 `__通用配置`.`ST_ANTICHEAT` 填入。
// 新核心对应地只在这里装载**配置项**(`Frozen.FG` 开关), 处置方式仍在判定时现读 `sSwitch`。
class ZhCombatAntiCheat_WorldScript : public WorldScript
{
public:
    ZhCombatAntiCheat_WorldScript() : WorldScript("ZhCombatAntiCheat_WorldScript", {
        WORLDHOOK_ON_AFTER_CONFIG_LOAD
    }) { }

    // 注 ① 为什么本序位**可以**(也应该)只挂 `OnAfterConfigLoad`:
    //   `SetParams()` 只写 `_enabled = sConfigMgr->GetOption<bool>("Frozen.FG", false)`, 而
    //   `sConfigMgr` 在 `World.cpp:297` 触发本钩子**之前**就已装载完毕 ⇒ 启动与 `.reload config`
    //   两种情形都拿到正确的值, 故**不需要** `if (reload)` 守卫, 也不需要启动钩子。
    //
    // 注 ② ⚠️ 但它**绝不能**在这里快照 `sSwitch` 的值 —— 这正是 2026-09-20 跨批清账修掉的缺陷:
    //   `Switch::Load()` 挂在 base 的 `OnLoadCustomDatabaseTable`(`World.cpp:376`), **晚于**
    //   `OnAfterConfigLoad`(`:297`) ⇒ 启动时 `Switch` 表还是空的, `GetValue(ST_ANTICHEAT)` 恒返回 0
    //   ⇒ 处置方式被静默写成 `AC_ACTION_FALL`, 与运维在 `__通用配置` 里配的值无关
    //   (**无报错、无异常日志**, 只有一条打印 `0` 的 INFO —— 极易漏看)。
    //   现改为在 `SaveAndNotice()` 里现读(与旧核心逐字一致), 既修掉该缺陷, 也去掉了
    //   "base 必须先注册"这一顺序假设。⚠️ 该陷阱的通用形态见 `MIGRATION_PROGRESS.md` §4.2 的
    //   "静默失效类"表(`OnAfterConfigLoad` 读不到更晚装载的数据)。
    void OnAfterConfigLoad(bool /*reload*/) override
    {
        sAntiCheat->SetParams();
    }
};

// 旧 MovementHandler.cpp:429 —— 每个移动包到达时做一次速度/传送判定
class ZhCombatAntiCheat_MovementScript : public MovementHandlerScript
{
public:
    ZhCombatAntiCheat_MovementScript() : MovementHandlerScript("ZhCombatAntiCheat_MovementScript", {
        MOVEMENTHOOK_ON_PLAYER_MOVE
    }) { }

    void OnPlayerMove(Player* player, MovementInfo movementInfo, uint32 /*opcode*/) override
    {
        if (!player)
            return;

        // 先判定(用上一次的时间戳), 再把本次的时间戳存下来供下一次用 —— 见文件头 [已知差异 2]
        sAntiCheat->CheckMovementInfo(player, movementInfo);
        sAntiCheat->UpdateLastMoveClientTimestamp(player, movementInfo.time);
    }
};

// 旧 Player.cpp:2296-2315 —— ACK 坐骑计时器 + 每 0.5 秒一次的飞天检测
class ZhCombatAntiCheat_PlayerScript : public PlayerScript
{
public:
    ZhCombatAntiCheat_PlayerScript() : PlayerScript("ZhCombatAntiCheat_PlayerScript", {
        PLAYERHOOK_ON_UPDATE,
        PLAYERHOOK_ANTICHEAT_SET_UNDER_ACK_MOUNT,
        PLAYERHOOK_ON_LOGOUT
    }) { }

    void OnPlayerUpdate(Player* player, uint32 diff) override
    {
        // ACK 坐骑计时器(旧 Player.cpp:2296-2306) + 每 0.5 秒一次的飞天检测(旧 m_otherhackTimer)
        sAntiCheat->UpdateTimers(player, diff);
    }

    // 旧 SpellAuraEffects 里的 SetUnderACKmount() 调用点; 新核心把它做成了 PlayerScript 钩子
    void AnticheatSetUnderACKmount(Player* player) override
    {
        sAntiCheat->SetUnderACKmount(player);
    }

    void OnPlayerLogout(Player* player) override
    {
        sAntiCheat->ResetPlayerState(player);
    }
};

// 旧 Creature.cpp:707 —— 生物在战斗中离家过远就拉回并重置
class ZhCombatAntiCheat_CreatureScript : public AllCreatureScript
{
public:
    ZhCombatAntiCheat_CreatureScript() : AllCreatureScript("ZhCombatAntiCheat_CreatureScript") { }

    void OnAllCreatureUpdate(Creature* creature, uint32 diff) override
    {
        sAntiCheat->CreatureReset(creature, diff);
    }

    void OnCreatureRemoveWorld(Creature* creature) override
    {
        sAntiCheat->ResetCreatureState(creature);
    }
};

void AddSC_zh_combat_anticheat()
{
    new ZhCombatAntiCheat_WorldScript();
    new ZhCombatAntiCheat_MovementScript();
    new ZhCombatAntiCheat_PlayerScript();
    new ZhCombatAntiCheat_CreatureScript();
}
