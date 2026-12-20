#ifndef MODZH_CUSTOM_RUNEHASTE_H__
#define MODZH_CUSTOM_RUNEHASTE_H__

#include <atomic>
#include <mutex>
#include <unordered_map>

#include "Define.h"
#include "ObjectGuid.h"

class Player;

// ==================================================================================================
// DK符文急速 (RuneHaste) —— mod-zh-custom 第二个功能
//
// 痛点: 核心里符文基础冷却(10s, Player.h RUNE_BASE_COOLDOWN)在 Player::GetRuneBaseCooldown
//       (Player.cpp:13677) 中只被 SPELL_AURA_MOD_POWER_REGEN_PERCENT(POWER_RUNE) 光环削减,
//       **完全没有急速参与** —— 死亡骑士堆急速只提升白字攻速, 符文资源循环纹丝不动,
//       急速对 DK 的价值天然残缺。
//
// 方案 (零核心改动, tick 级加速递减):
//   sScriptMgr->OnPlayerUpdate (PlayerUpdates.cpp:310) 每 tick 触发, 且**先于** RegenerateAll
//   (PlayerUpdates.cpp:315 -> Player.cpp:1811 的符文恢复块)。在本钩子里对每枚 cd>0 的符文
//   额外扣除 p_time * 急速收益 毫秒, 与核心 tick 天然叠加 —— 恢复速度等价于 基础 ×(1+收益)。
//   同时覆盖两个诉求:
//     - 符文冷却: 符文消耗后 SetRuneCooldown 设的绝对冷却(含 grace 扣减 / MISS 1.5s 短冷却)
//       都会被加速递减, 实际转好时间 = 冷却 ÷ (1+收益);
//     - 恢复速度: 同一公式, 无需区分。
//
// 转化曲线(用户拍板): **1:1 标准转化** —— 恢复速度 = 基础 ×(1 + 有效急速%),
//   有效急速 = min(max(急速% - 阈值, 0) × 转化率, 软上限); 默认 阈值0 / 上限100 / 转化率1.0,
//   即急速全额 1:1 转化, 最高恢复快一倍(上限可配)。
//
// 急速读数: GetRatingBonusValue(CR_HASTE_MELEE), 与 CombatBalance 同源 —— 只取"急速等级",
//   嗜血/光环急速不参与。
//
// 精度: 符文冷却为毫秒整数, 50ms tick 下小额收益的额外递减不足 1ms 会被截断吞掉,
//   故每玩家保留浮点累加器(map<ObjectGuid, float>), 余数滚入下一 tick。
//
// 线程安全: Player::Update 按 Map 并行, 累加器表会被多地图线程并发访问 ⇒ 整表一把
//   std::mutex(临界区仅 find + 浮点加, 纳秒级, 无热点风险)。
//
// 客户端同步: PLAYER_RUNE_REGEN_1..4 是客户端符文填充动画的速率字段, 核心只在
//   UpdateRuneRegen(光环增删/属性重算)时刷新。本功能每 tick 比对速率, 与服务端加速后的
//   实际恢复速度不一致时改写(带容差防每帧写), 避免 UI 填充与服务端转好节奏不同步。
//
// 不碰: DK 技能 GCD(WotLK 机制急速本就不缩 DK GCD, 避免超模); 符文符能转化光环
//   (SPELL_AURA_CONVERT_RUNE) 逻辑; grace 期奖励(xinef 机制)原样保留 —— 我们只让
//   冷却更早到 0, grace 依旧由核心在转好瞬间按原逻辑起算。
// ==================================================================================================
class RuneHaste
{
public:
    static RuneHaste* instance()
    {
        static RuneHaste instance;
        return &instance;
    }

    void Load();

    // 每 tick 入口 (PlayerScript PLAYERHOOK_ON_UPDATE; 核心在 RegenerateAll 之前调用)
    void OnPlayerUpdate(Player* player, uint32 pTime);

    // 登出清理累加器 (PlayerScript PLAYERHOOK_ON_LOGOUT)
    void OnPlayerLogout(Player* player);

private:
    RuneHaste() = default;

    // ---- 配置缓存(原子, tick 热路径零锁读) —— Load() 里由 sSwitch 解析后发布 ----
    std::atomic<bool>   _enabled{ false };
    std::atomic<uint32> _thresholdPct{ 0 };     // 起算阈值: 急速超过该百分比才加速
    std::atomic<uint32> _capPct{ 100 };         // 收益上限(百分点), 100 = 恢复最快一倍
    std::atomic<uint32> _ratePermille{ 1000 };  // 转化率(千分比), 1000 = 1:1 标准转化

    // ---- 每玩家亚毫秒累加器(仅地图线程 + 登出线程访问, 整表互斥) ----
    std::mutex _accumMutex;
    std::unordered_map<ObjectGuid, float> _accumulators;

    // ---- 每 tick 主体(不含累加器表操作, 便于拆分锁粒度) ----
    void ApplyHaste(Player* player, uint32 pTime, float speedupPct);
    void SyncRegenFields(Player* player, float speedupFactor);
};

#define sRuneHaste RuneHaste::instance()

#endif // MODZH_CUSTOM_RUNEHASTE_H__
