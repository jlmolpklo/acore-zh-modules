#ifndef MODZH_FRAMEWORK_SCRIPTS_H__
#define MODZH_FRAMEWORK_SCRIPTS_H__

#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "Define.h"

class Creature;
class GameObject;
class Player;
class Unit;

// ==================================================================================================
// 表驱动事件脚本引擎 (序位 12: 通用脚本注册)
// 对应世界库表: `_自定义AI_物体` / `_自定义AI_生物` / `_模板_随机技能组` / `_模板_坐标`
// 与官方 SmartAI 并行: 本引擎面向 custom 内容, 表结构与旧核心线上库保持一致 (中文列名分支)。
// 迁移说明:
//   - 随机技能组 (`_自定义AI_生物` 绑定入口) 依赖旧核心在 Creature 上自定义的
//     RandSpellGroupId/RandSpellTimer 字段, 新核心无对应成员; 该能力待跟随
//     MapMod/UnitMod 模块 (B5/B3) 迁移时以 AI 内存成员方式落回, B1 暂按 inactive 处理。
//   - 生物动作 `传送` (TelePosId) 与 `召唤` 的坐标点位来自共享 `_模板_坐标` 表,
//     本模块统一加载 (Coordinates), 后续 MainFunc/CustomEvent 复用同一张表。
// ======================================================================

// --- 物体(GameObject)动作类型 ---
enum GobActionTypes
{
    gob_ACTION_TYPE_NONE,
    gob_ACTION_TYPE_AURA,                       // 施加光环                 AuraID1, AuraID2
    gob_ACTION_TYPE_TELE,                       // 传送玩家                 TelePosId, TeleAuraId(0=无)
    gob_ACTION_TYPE_ACTIVE_OR_DEACTIVE_OBJECT,  // 激活/失活(正=启用, 负=停用) |abs(Guid)|, 0=生物 1=物体
    gob_ACTION_TALK,                            // 说话信息                Text, 1区域消息 2区域弹窗 3两者 4中央刷屏
    gob_ACTION_SUMMON,                          // 召唤生物(正Entry)/物体(负Entry), 持续分钟
};

struct GobScriptTemplate
{
    int32 ID;                   // 匹配: entry 或负数的 guid(取绝对)
    GobActionTypes gobActionType;
    std::string actionParam1;   // 编号或文本
    int32 actionParam2;         // 数值参数
};

// --- 生物(Creature)事件类型 ---
enum CreatureEventTypes
{
    EVENT_TYPE_NONE,
    EVENT_TYPE_COMBAT,          // 进入战斗(首次触发延时)
    EVENT_TYPE_KILL,            // 杀死玩家
    EVENT_TYPE_HP_90,           // 血量低于 90%
    EVENT_TYPE_HP_75,
    EVENT_TYPE_HP_50,
    EVENT_TYPE_HP_25,
    EVENT_TYPE_HP_10,
    EVENT_TYPE_DIED,            // 死亡
    EVENT_TYPE_RESET,           // 重置 AI
};

// --- 生物(Creature)动作类型 ---
enum CreatureActionTypes
{
    ACTION_TYPE_NONE,
    ACTION_TYPE_CAST_SPELL,                     // 释放技能(随机二选一: param1=spell1, param2=spell2)
    ACTION_TYPE_TALK,                           // 说话(1说 2喊 3密语 4区域文字 5区域弹窗 6弹窗+文字 7中央刷屏)
    ACTION_TYPE_ACTIVE_OR_DEACTIVE_OBJECT,      // 激活/失活(param3<0 移除对象)
    ACTION_TYPE_SUMMON,                         // 召唤生物/物体(param1=Entry正负, param2=毫秒持续, param3=坐标ID)
    ACTION_TYPE_ALT_PHASE,                      // 设定阶段
    ACTION_TYPE_ALT_GOB,                        // 打开/关闭物体(GameObject Entry, 半径)
    ACTION_TYPE_MOVE_RANDOM,                    // 随机移动(半径)
};

struct CreatureScriptTemplate
{
    uint32 entry;
    CreatureEventTypes eventType;
    uint32 eventPhase;
    uint32 delayTime;           // 首次触发延时(ms)
    uint32 repeatMinTime;       // 最小重复间隔(ms)
    uint32 repeatMaxTime;       // 最大重复间隔(ms)
    CreatureActionTypes actionType;
    std::string actionParam1;
    int32 actionParam2;
    uint32 actionFlags;
    int32 actionParam3;
};

// --- AI 阶段动作(由生物模板展开为实例) ---
struct ActionTemplate
{
    uint32 eventID;
    CreatureEventTypes eventType;
    uint32 eventPhase;
    uint32 delayTime;
    uint32 repeatMinTime;
    uint32 repeatMaxTime;
    CreatureActionTypes actionType;
    std::string actionParam1;
    int32 actionParam2;
    uint32 actionFlags;
    int32 actionParam3;
};

// --- 共享传送点 (世界表 `_模板_坐标`) ---
struct CoordTemplate
{
    uint32 MapId;
    float X;
    float Y;
    float Z;
    float O;
};

class CustomScript
{
public:
    static CustomScript* instance()
    {
        static CustomScript instance;
        return &instance;
    }

    void Load();                         // 汇总装载(物体 + 生物 + 坐标)
    void LoadGobScripts();
    void LoadCreatureScripts();
    void LoadCoordinates();

    // ★ 热重载: 返回**当前表**的 const 引用(不是拷贝) —— 调用点零改动; 旧表进墓地永不释放
    //   ⇒ 该引用跨越 swap 依然有效。详见下方成员注释。
    std::vector<GobScriptTemplate> const& GetGobScripts() const
    {
        GobTable const* t = _gobTable.load(std::memory_order_acquire);
        return t ? *t : _gobEmpty;
    }

    std::vector<CreatureScriptTemplate> const& GetCreatureScripts() const
    {
        CreatureTable const* t = _creatureTable.load(std::memory_order_acquire);
        return t ? *t : _creatureEmpty;
    }
    bool HasCreatureScript(uint32 entry) const;

    // 技能修正工具 (移交给 Spell 脚本调用)
    void Cast(Unit* caster, Unit* target, uint32 spellId, int32 value);
    void CastSpellToNearbyPlayers(Unit* caster, uint32 eSpellId, uint32 fSpellId, float range);
    void CastSpellToNearbyCreatures(Unit* caster, uint32 eSpellId, uint32 fSpellId, float range);

    // 坐标
    bool GetCoord(uint32 coordId, CoordTemplate& out) const;
    void TelePlayer(Player* player, uint32 coordId);

private:
    CustomScript() = default;
    ~CustomScript() = default;
    CustomScript(CustomScript const&) = delete;
    CustomScript& operator=(CustomScript const&) = delete;

    using GobTable      = std::vector<GobScriptTemplate>;
    using CreatureTable = std::vector<CreatureScriptTemplate>;

    // ★ 热重载: 两张表用"原子换指针 + 旧表永不释放" —— 与 base 的 CoreString / Switch 同款。
    //   ⚠️ 访问器返回**当前表的 const 引用**(不是拷贝), 调用点 `for (auto const& x : ...)` 零改动;
    //      旧表进墓地永不释放 ⇒ 该引用跨越 swap 依然有效。
    //   ⚠️ 实测两个调用点(`Scripts.cpp:383` 物体 / `:540` 生物)**都只做"遍历 + 拷贝"**
    //      (生物侧拷进 AI 自己的 `ActionView`), 不跨语句持有引用 ⇒ **不必改成返回拷贝**,
    //      否则 `GetCreatureAI` 每次刷怪都要拷贝整张 `_自定义AI_生物`。
    std::atomic<GobTable*>      _gobTable{ nullptr };
    std::atomic<CreatureTable*> _creatureTable{ nullptr };
    std::vector<std::unique_ptr<GobTable>>      _gobGraveyard;
    std::vector<std::unique_ptr<CreatureTable>> _creatureGraveyard;
    GobTable const      _gobEmpty;
    CreatureTable const _creatureEmpty;

    // ★ `_模板_坐标` 走互斥量(读者 `GetCoord()` 已返回拷贝, 临界区只有"查一次 + 拷一份"),
    //   与上面两张表策略不同 —— 因为坐标读取不在热路径上, 锁开销可忽略。
    //   ⚠️ `coordMap` 必须与 `_coordMutex` 相邻: 两者是**同一份状态**(成员 + 保护它的锁)。
    std::unordered_map<uint32, CoordTemplate> coordMap;
    mutable std::mutex _coordMutex;

    // 串行化三个 `Load*()`(防手工 `.reload config` 与开服装载并发)。
    // ⚠️ `Load()` 本身**不加锁**, 由三个子函数各自加 —— 避免同一线程递归取锁。
    std::mutex _scriptLoadMutex;
};

#define sCustomScript CustomScript::instance()

#endif