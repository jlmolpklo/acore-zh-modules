#ifndef MODZH_COMBAT_SPELLMOD_H__
#define MODZH_COMBAT_SPELLMOD_H__

#include <mutex>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

#include "DBCStructure.h"   // MAX_SPELL_EFFECTS
#include "Define.h"
#include "Util.h"           // flag96

class Aura;
class AuraEffect;
class Player;
class SpellInfo;
class Unit;

// ==================================================================================================
// 技能调整 (SpellMod) —— 序位 27
//
// 旧核心位置: xiaohuaiazcore/src/server/scripts/Custom/SpellMod/ (.h 225 + .cpp 1305 + SpellScripts.cpp 47)
//
// --------------------------------------------------------------------------------------------------
// 与旧核心的落点对照 (核心零改动)
//
//   旧核心侵入点                                          新核心落点                          一致性
//   --------------------------------------------------    --------------------------------    --------
//   DataLoader/SpellMgr 调 sSpellMod->Load()              WorldScript::OnLoadCustomDatabaseTable  ✔
//   SpellMgr.cpp:6460  主表 procChance/冷却/周期覆写      GlobalScript::OnLoadSpellCustomAttr     ✔
//   SpellMgr.cpp:6509  `_技能_职业全局光环`               GlobalScript::OnLoadSpellCustomAttr     ✔
//   SpellMgr.cpp:6530  `_技能_主属性转换`                 GlobalScript::OnLoadSpellCustomAttr     ✔
//   SpellMgr.cpp:6550  `_技能_光环百分比效果`             GlobalScript::OnLoadSpellCustomAttr     ✔
//   Player.cpp:4656    `_技能_当学习时`                   PlayerScript::OnPlayerLearnSpell        ✔
//   Player.cpp:4678    `_技能_当遗忘时`                   PlayerScript::OnPlayerForgotSpell       ✔
//   Spell.cpp:3423     Enable                             AllSpellScript::CanPrepare              ✔
//   Unit.cpp:13835     GetDmgMod                          UnitScript::ModifySpellDamageTaken      ⚠ 时机
//   SpellInfo.cpp:500  GetHealMod                         UnitScript::ModifyHealReceived          ⚠ 时机
//   Spell.cpp:2806/2857 HealOnDamage(吸血)                UnitScript::ModifySpellDamageTaken      ⚠ 时机
//   SpellAuras.cpp:949 `_技能_光环叠加`                   UnitScript::OnAuraApply                 ⚠ 时机
//   Unit.cpp:922-963   `_技能_光环死亡触发`               UnitScript::OnDamage                    ⚠ 时机
//   SpellInfo.cpp:854  `_技能_目标限制`(CusTargetMask)    ——                                      ✘ 无落点
//   Unit.cpp:9121      `_技能_光环触发`                   AuraScript::OnEffectProc                 ✔ (手法见下)
//   (旧核心整段注释)    _spellmod_aura_on_spell            ——                                      ✘ 死代码
//
// ⚠ = 近似复刻, 逐条差异说明见 SpellModHooks.cpp 文件头 [已知差异]。
// ✘ = 无等价落点。两处的处置:
//     `_技能_目标限制` —— 旧核心把它读进 SpellInfo::CusTargetMask, 但该字段在**旧核心就已经是
//       死字段**(`HasCusTargetMask()` 与 `SPELL_CUS_TARGET_MASK_*` 全库只有定义、零消费),
//       新核心更是连声明都没有 ⇒ 本模块**不加载该表**, 行为无差异。
//     `_spellmod_aura_on_spell` —— 旧核心那两行从表名到列名整段被 `//` 注释掉, 而且**只有英文名、
//       没有中文分支**, 说明该表在线上库根本不存在(若存在则中文分支必须给名)。
//       ⇒ 本模块不加载、不建表; 也不要为它编一个中文名(参见 CONVENTIONS.md §4 的"猜表名"坑)。
//
// `_技能_光环触发` 的接线手法 (旧 Unit.cpp:9121, 在 HandleProcTriggerSpell 内部):
//   新核心的 proc 链对每个触发中的光环效果都会先走 AuraScript::OnEffectProc
//   (AuraEffect::HandleProc, SpellAuraEffects.cpp:1285), 在这里 PreventDefaultAction() 即可
//   阻止原生触发施放 —— 等价于旧核心 `if (AuraTrigger(...)) return true;`。
//   注册方式: 光环脚本 `spell_zh_combat_aura_trigger` (SpellModHooks.cpp), Load() 时为每条
//   配置自动写入 `spell_script_names` 绑定; 缺 `spell_proc` 行的光环补一行"全默认"行
//   (ProcFlags/Chance/Charges 留 0 会回落到 SpellInfo 的 DBC 值, 与旧核心判定同源)。
//
// --------------------------------------------------------------------------------------------------
// ★ 数据层: 旧核心 14 张实际被读取的表, 本模块的处理
//
//   加载并生效 (13 张):
//     `_技能` `_技能_数据库修改` `_技能_光环触发` `_技能_吸血技能` `_技能_吸血光环`
//     `_技能_职业全局光环` `_技能_主属性转换` `_技能_光环百分比效果` `_技能_光环叠加`
//     `_技能_光环死亡触发` `_技能_当学习时` `_技能_当遗忘时` `_技能_骑术改变速度`
//     + 登录库 `account_spells`
//   不加载 (1 张, 理由见上):
//     `_技能_目标限制`(存而不读)
//   (另有 `_spellmod_aura_on_spell` 一张死表, 连中文名都没有, 不参与迁移。)
//
// --------------------------------------------------------------------------------------------------
// ★ 锁约定 (重要)
//
//   _mutex 只保护**本类的容器**。任何**回调进核心**的调用(learnSpell / RemoveAura / CastSpell /
//   HealBySpell / CustomCommand::DoCommand)都必须**在锁外**执行 —— 否则核心回调可能再次进入
//   本类(如 CastSpell -> CanPrepare -> Enable)造成自死锁。
//   因此所有对外函数都是"锁内取副本 -> 解锁 -> 再动作"的形状, 不是"锁住整段"。
// ==================================================================================================

// 主表 `_技能` 的一行
struct SpellModTemplate
{
    uint32 reqId       = 0;
    float  dmgMod      = 1.0f;
    float  healMod     = 1.0f;
    bool   accountBind = false;
    bool   disable     = false;
    uint32 castingTime = 0;
    uint32 duration    = 0;
    uint32 cooldown    = 0;
    uint32 procChance  = 0;
    uint32 periodic[MAX_SPELL_EFFECTS] = { };
};

// `_技能_数据库修改` 的一行 —— 运行时改写 SpellInfo(旧 SpellModBaseTemplate)
struct SpellModBaseTemplate
{
    uint32  effect[MAX_SPELL_EFFECTS]                = { };
    uint32  effectApplyAuraName[MAX_SPELL_EFFECTS]   = { };
    int32   effectMiscValue[MAX_SPELL_EFFECTS]       = { };
    int32   effectBasePoints[MAX_SPELL_EFFECTS]      = { };
    uint32  effectTriggerSpell[MAX_SPELL_EFFECTS]    = { };
    uint32  effectImplicitTargetA[MAX_SPELL_EFFECTS] = { };
    flag96  effectSpellClassMask[MAX_SPELL_EFFECTS];
    uint32  spellFamilyName = 0;
    uint32  procChance      = 0;
    int32   procCharges     = 0;
    uint32  procFlags       = 0;
    int32   recoveryTime    = 0;
};

// 旧 AuraTriggerIgnoreMask —— 光环触发时要跳过的目标类型
enum AuraTriggerIgnoreMask
{
    AURA_TRIGGER_IGNORE_BOSS        = 1,
    AURA_TRIGGER_IGNORE_DUNGEON     = 2,
    AURA_TRIGGER_IGNORE_NO_DUNGEON  = 4,
    AURA_TRIGGER_IGNORE_PLAYER      = 8,
    AURA_TRIGGER_IGNORE_UNIT        = 16
};

// `_技能_光环触发` 的一行
struct AuraTriggerSpellTemplate
{
    uint32              auraId = 0;
    std::vector<uint32> triggerSpellData;
    std::vector<uint32> linkSpellData;
    float               procChance  = 0.0f;
    float               bpApPct[MAX_SPELL_EFFECTS] = { };
    float               bpSpPct[MAX_SPELL_EFFECTS] = { };
    uint32              cooldown    = 0;
    uint32              ignoreMask  = 0;
    uint32              targets     = 0;
    float               targetRange = 0.0f;
    uint32              procFlags   = 0;
};

// 旧 LeechTypes
enum LeechTypes
{
    LEECH_TYPE_NONE,
    LEECH_TYPE_SELF_CUR_PCT,        // 自身当前生命值百分比
    LEECH_TYPE_SELF_MAX_PCT,        // 自身最大生命值百分比
    LEECH_TYPE_TARGET_CUR_PCT,      // 目标当前生命值百分比
    LEECH_TYPE_TARGET_MAX_PCT,      // 目标最大生命值百分比
    LEECH_TYPE_STATIC,              // 固定数值
    LEECH_TYPE_DAMGE_PCT            // 技能伤害百分比
};

struct SpellLeechTemplate
{
    uint32     spellId    = 0;
    float      chance     = 0.0f;
    LeechTypes type       = LEECH_TYPE_NONE;
    float      basePoints = 0.0f;
    bool       addDmg     = false;
    uint32     meetAura   = 0;
};

struct AuraLeechTemplate
{
    uint32     auraId     = 0;
    float      chance     = 0.0f;
    LeechTypes type       = LEECH_TYPE_NONE;
    float      basePoints = 0.0f;
    bool       addDmg     = false;
};

// `_技能_骑术改变速度` 的一行
struct MountSpellTemplate
{
    uint32 mount60  = 0;
    uint32 mount100 = 0;
    uint32 mount150 = 0;
    uint32 mount280 = 0;
    uint32 mount310 = 0;
};

// `_技能_职业全局光环` 的一行 (旧 AuraModClassSpellTemplate)
// type/op 分别是 SpellModType / SpellModOp 枚举的数值, 落点会原样写进 SpellInfo
struct AuraModClassSpellTemplate
{
    uint32 familyName               = 0;
    uint32 type[MAX_SPELL_EFFECTS]  = { };
    uint32 op[MAX_SPELL_EFFECTS]    = { };
    int32  value[MAX_SPELL_EFFECTS] = { };
};

// `_技能_主属性转换` 与 `_技能_光环百分比效果` 的一行。
// 两张表字段语义不同(转换百分比 / 提升数值), 但落到 SpellInfo 的写法完全一致, 故共用同一结构。
// auraType 是 AuraType 枚举的数值, 0 (SPELL_AURA_NONE) 表示该槽位不生效。
struct AuraModStatTemplate
{
    uint32 auraType[MAX_SPELL_EFFECTS]   = { };
    int32  basePoints[MAX_SPELL_EFFECTS] = { };
    int32  misc[MAX_SPELL_EFFECTS]       = { };
    int32  miscB[MAX_SPELL_EFFECTS]      = { };
};

// `_技能_光环叠加` 的一行
struct AuraStackTriggerTemplate
{
    uint32              stacks = 0;         // 达到该层数时触发
    std::vector<uint32> triggerSpells;      // 触发技能组(空格分隔)
    uint32              removeStacks = 0;   // 触发后移除的层数
};

// `_技能_光环死亡触发` 的一行
struct AuraTriggerOnDeathTemplate
{
    uint32 cooldown          = 0;
    uint32 attackerSpell     = 0;
    float  attackerChance    = 0.0f;
    uint32 selfSpell         = 0;
    float  selfChance        = 0.0f;
    bool   preventLastDamage = false;
};

class SpellMod
{
public:
    static SpellMod* instance()
    {
        static SpellMod instance;
        return &instance;
    }

    void Load();

    // ---- `_技能` 主表 ----------------------------------------------------------
    // 技能是否可用(旧 SpellMod::Enable) —— 同时负责 sReq->Des 提示
    bool   Enable(Player* player, uint32 spellId);
    uint32 GetReqId(uint32 spellId) const;
    float  GetDmgMod(uint32 spellId) const;
    float  GetHealMod(uint32 spellId) const;
    bool   IsAccountBind(uint32 spellId) const;

    // ---- 账号共享法术 ----------------------------------------------------------
    void LearnAccountSpell(Player* player);
    void InsertAccountSpell(Player* player);

    // ---- 换区时收回不满足需求的技能光环(旧 SpellModPlayerScripts::OnUpdateZone) ----
    void OnUpdateZone(Player* player);

    // ---- 吸血(旧 SpellMod::HealOnDamage) ---------------------------------------
    void HealOnDamage(Unit* caster, Unit* target, SpellInfo const* spellInfo, uint32& damage);

    // ---- 骑术分速(旧 spell_gen_mount_custom) ----------------------------------
    MountSpellTemplate const* GetMountTemplate(uint32 spellId) const;

    // ---- SpellInfo 自定义属性(旧 SpellMgr.cpp:6460-6570 那段全局覆写) ------------
    // 传入的 SpellInfo 会在本函数内被就地修改, 只应在 SpellMgr::LoadSpellCustomAttr 期间调用。
    void ApplySpellCustomAttr(SpellInfo* spell);

    // ---- `_技能_当学习时` / `_技能_当遗忘时` ------------------------------------
    // learned = true 查"当学习时", false 查"当遗忘时"; 命中则执行其 GM 命令组。
    // 返回 true 表示有命中并已执行(调用方无需再处理)。
    bool RunSpellCommand(Player* player, uint32 spellId, bool learned);

    // ---- `_技能_光环叠加`(旧 Aura::SetStackAmount 内的一段) ----------------------
    void CheckAuraStackTrigger(Unit* owner, Aura* aura);

    // ---- `_技能_光环死亡触发`(旧 Unit::DealDamage 致死分支内的一段) --------------
    // damage 是本次伤害; 若配置了"是否阻止死亡", 会把它压到刚好剩 1 点血。
    void TriggerAuraOnDeath(Unit* victim, Unit* attacker, uint32& damage);

    // ---- 光环触发链(旧 Unit.cpp:9121 HandleProcTriggerSpell 内的一段) ------------
    // 由光环脚本 spell_zh_combat_aura_trigger 的 OnEffectProc 调用(仅对配置了的光环生效)。
    // 返回 true 表示"旧核心会吞掉本次原生触发"(调用方应 PreventDefaultAction)。
    // 判定在 proc 钩子内完成(保留旧随机序列位置), 实际施法经 m_Events 延迟到下一更新周期
    // (见 SpellModHooks.cpp [已知差异 7])。
    bool QueueAuraTrigger(Unit* caster, Unit* victim, SpellInfo const* auraSpellInfo, SpellInfo const* procSpell,
                          uint32 procFlags, Unit*& target, AuraEffect const* aurEff);

    // ---- 光环触发的运行期注册(仅 Load() 末尾调用一次) ----------------------------
    // 为 `_技能_数据库修改` + `_技能_光环触发` 涉及的光环写 spell_script_names 绑定,
    // 并给缺 spell_proc 行的光环补一行全默认配置。依赖启动顺序:
    //   本函数(World.cpp:376) -> LoadSpellProcs(:498) -> LoadSpellScriptNames(:867)。
    void SyncAuraTriggerBindings();

private:
    static bool Ignore(uint32 ignoreMask, Unit* target);

    // 吸血量换算。旧核心对"技能吸血"和"光环吸血"写的是两段几乎相同的 switch,
    // 差异与保留理由见 SpellMod.cpp 内该函数上方的注释。
    static uint32 GetLeechAmount(LeechTypes type, Unit* caster, Unit* target, uint32 damage, float basePoints);

    std::unordered_map<uint32, SpellModTemplate>            _spellMods;
    std::unordered_map<uint32, SpellModBaseTemplate>        _baseMods;
    std::unordered_map<uint32, AuraTriggerSpellTemplate>    _auraTriggers;
    std::unordered_map<uint32, MountSpellTemplate>          _mounts;
    std::unordered_map<uint32, AuraModClassSpellTemplate>   _auraModClassSpells;
    std::unordered_map<uint32, AuraModStatTemplate>         _auraModStats;          // `_技能_主属性转换`
    std::unordered_map<uint32, AuraModStatTemplate>         _auraPcts;              // `_技能_光环百分比效果`
    std::unordered_map<uint32, AuraStackTriggerTemplate>    _auraStackTriggers;
    std::unordered_map<uint32, AuraTriggerOnDeathTemplate>  _auraTriggerOnDeaths;
    std::unordered_map<uint32, std::string>                 _onLearnCommands;
    std::unordered_map<uint32, std::string>                 _onRemoveCommands;
    std::set<uint32>                                        _runningSpellCommands;
    std::vector<SpellLeechTemplate>                         _spellLeeches;
    std::unordered_map<uint32, AuraLeechTemplate>           _auraLeeches;

    // `account_spells` 的内存副本(账号 -> 已记录的法术)。
    // 旧核心每次登录都查一次库, 这里改为启动时全量载入 + 登出时同步追加, 语义等价。
    std::unordered_map<uint32, std::vector<uint32>>         _accountSpells;

    mutable std::mutex                                      _mutex;
};

#define sSpellMod SpellMod::instance()

#endif // MODZH_COMBAT_SPELLMOD_H__
