#include "RuneHaste.h"

#include <algorithm>
#include <cmath>

#include "Log.h"
#include "Player.h"
#include "ScriptMgr.h"
#include "SharedDefines.h"
#include "Switch.h"

void RuneHaste::Load()
{
    // ---- 开关与参数(来源: mod-zh-base 的 __通用配置 / sSwitch, 手工 .reload config 后即时生效) ----
    // ⚠️ 依赖顺序: 模块脚本按字母序注册(base < custom) ⇒ 本 Load 触发时 sSwitch->Load() 已完成。
    //    参数缺失/非法时保留当前值(默认值见 RuneHaste.h 成员初始化), 不做破坏性回退。
    _enabled.store(sSwitch->GetOnOff(ST_RUNE_HASTE), std::memory_order_relaxed);

    int32 threshold = sSwitch->GetValueByIndex(ST_RUNE_HASTE_PARAM, 1);
    int32 cap = sSwitch->GetValueByIndex(ST_RUNE_HASTE_PARAM, 2);
    int32 rate = sSwitch->GetValueByIndex(ST_RUNE_HASTE_PARAM, 3);
    if (threshold >= 0)
        _thresholdPct.store(uint32(threshold), std::memory_order_relaxed);
    if (cap > 0)
        _capPct.store(uint32(cap), std::memory_order_relaxed);
    if (rate > 0)
        _ratePermille.store(uint32(rate), std::memory_order_relaxed);

    LOG_INFO("modules.mod-zh-custom", "RuneHaste: DK符文急速已装载 (开关={}, 阈值={}%, 上限={}%, 转化率={}).",
        _enabled.load() ? "开" : "关", _thresholdPct.load(), _capPct.load(),
        float(_ratePermille.load()) / 1000.0f);
}

void RuneHaste::OnPlayerUpdate(Player* player, uint32 pTime)
{
    if (!_enabled.load(std::memory_order_relaxed) || !player || !pTime)
        return;

    if (!player->IsClass(CLASS_DEATH_KNIGHT, CLASS_CONTEXT_ABILITY) || !player->IsAlive())
    {
        // 非 DK / 死亡: 顺手清掉残留累加器, 防表无限增长
        std::lock_guard<std::mutex> guard(_accumMutex);
        _accumulators.erase(player->GetGUID());
        return;
    }

    // 1:1 标准转化: 有效急速 = min(max(急速% - 阈值, 0) × 转化率, 软上限)
    float hastePct = player->GetRatingBonusValue(CR_HASTE_MELEE) * 100.0f;
    float threshold = float(_thresholdPct.load(std::memory_order_relaxed));
    float speedupPct = 0.0f;

    if (hastePct > threshold)
    {
        float rate = float(_ratePermille.load(std::memory_order_relaxed)) / 1000.0f;
        float cap = float(_capPct.load(std::memory_order_relaxed));
        speedupPct = std::min((hastePct - threshold) * rate, cap);
    }

    // 客户端填充动画速率同步(容差比对, 只在与服务端实际恢复速度不符时写)
    SyncRegenFields(player, 1.0f + speedupPct / 100.0f);

    if (speedupPct <= 0.0f)
    {
        std::lock_guard<std::mutex> guard(_accumMutex);
        _accumulators.erase(player->GetGUID());
        return;
    }

    ApplyHaste(player, pTime, speedupPct);
}

void RuneHaste::ApplyHaste(Player* player, uint32 pTime, float speedupPct)
{
    // 本 tick 的额外递减(毫秒, 含小数); 不足 1ms 的部分进累加器滚入下一 tick
    float extra = float(pTime) * speedupPct / 100.0f;

    float remainder = 0.0f;
    uint32 extraMs = 0;
    {
        std::lock_guard<std::mutex> guard(_accumMutex);
        float& acc = _accumulators[player->GetGUID()];
        acc += extra;
        extraMs = uint32(acc);
        if (!extraMs)
            return;
        acc -= float(extraMs);
        remainder = acc;
    }

    // 额外递减所有转好中的符文; 与核心随后的 RegenerateAll 递减(m_regenTimer)天然叠加
    for (uint8 i = 0; i < MAX_RUNES; ++i)
        if (uint32 cd = player->GetRuneCooldown(i))
            player->SetRuneCooldown(i, cd > extraMs ? cd - extraMs : 0);
}

void RuneHaste::SyncRegenFields(Player* player, float speedupFactor)
{
    // 核心口径(StatSystem.cpp:1000): regen = 1000ms / 基础冷却(ms); 我们乘加速系数。
    // GetRuneBaseCooldown(i, true) 含 POWER_RUNE 光环削减, 与核心 UpdateRuneRegen 同源。
    for (uint8 i = 0; i < MAX_RUNES; ++i)
    {
        RuneType rune = RuneType(player->GetBaseRune(i));
        if (rune >= NUM_RUNE_TYPES)
            continue;

        uint32 cooldown = player->GetRuneBaseCooldown(i, true);
        if (cooldown <= 0)
            continue;

        float regen = 1000.0f / float(cooldown) * speedupFactor;
        float const current = player->GetFloatValue(PLAYER_RUNE_REGEN_1 + uint8(rune));
        if (std::fabs(current - regen) > 0.0005f)
            player->SetFloatValue(PLAYER_RUNE_REGEN_1 + uint8(rune), regen);
    }
}

void RuneHaste::OnPlayerLogout(Player* player)
{
    std::lock_guard<std::mutex> guard(_accumMutex);
    _accumulators.erase(player->GetGUID());
}
