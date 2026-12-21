# mod-zh 数据库约定（CONVENTIONS）

> **权威文档。新增表 / 新增功能前必读。**
>
> 适用范围：`modules/mod-zh-*/data/sql/db-{world,characters,auth}/*.sql`
> 与各模块 `src/**` 里的 SQL 字面量。
> 本文档 §4 的全部表名 / 列名都是**从旧核心源码机器提取**的（脚本见 §7），不是凭印象写的。
>
> ⚠️ **本文档曾丢失 / 从未落盘**（2026-09-17 全仓 `find -name "CONVENTIONS*"` 为空），
> 但 `features.txt` / 各 `data/sql/db-*/*.sql` 文件头 / 迁移技能
> `azerothcore-legacy-module-migration` 一直在引用它。
>
> ⚠️ **历史工具已移除（2026-12-21）**：迁移期的静态校验脚本 `apps/verify_module.py`、
> 手工导入脚本 `apps/import_module_sql.sh` / `deploy_fresh.*`、过程文档 `MIGRATION_PROGRESS.md`
> 及各模块的 `sql/base/verify_exempt.txt` 均已删除。模块 SQL 现由 worldserver 启动时的核心
> 数据库更新器自动应用（见 §5）；"登记豁免"这一动作已无执行者，下文凡提及处均指历史决策记录。
> 2026-09-18（B4 序位 37 落地时）**按"既有 SQL + 旧核心源码"重新归纳并重建**，
> 章节编号刻意保持与历史引用一致：**§1.1 / §2.4 / §3 / §4 / §4.1 / §4.3 均可解析**。

---

## §0 三条前提（读 §1 之前先接受这三条）

1. **线上库跑在旧核心 `CONFIG_ZHCN_DB = true` 下** —— 也就是说旧核心源码里
   `getBoolConfig(CONFIG_ZHCN_DB) ? "中文SQL" : "英文SQL"` 这种三元式的**中文分支**，
   就是**线上库的真实表名与列名**。新核心没有这个配置项 ⇒ 迁移时**固定取中文分支**。
2. **这不是风格问题而是正确性问题**：只读英文名，导入线上 dump 后会直接
   `Unknown column` / 读不到数据。反过来，把一张**线上本来就是英文名**的表硬改成中文名，
   会建出一张空表、**且不报错**（最危险的一类）。
3. **判断依据只有一个 —— 去看旧核心那几行 SQL 到底写的是哪个名字。**
   不要凭"英文习惯"推断（见 §4.0 的踩坑记录）。

---

## 模块依赖图（架构约定）

> 2026-12-21 补录。基于对全部 **238 个模块源文件**的真实 `#include` 扫描（排除注释行中的提及），
> 与 B0–B8 的设计编号完全吻合。**依赖图无环**，不要按"依赖关系"重构模块边界。

### 分层（箭头 = include 方向，A → B 表示 A 依赖 B）

```
业务领域层 B2–B8 + custom
  items · combat · chars · instance · economy · pvp · misc · custom
        │
        │ 全部单向依赖
        ▼
framework (B1)  ← 框架枢纽
        │
        ▼
base (B0)  ← 零依赖地基（所有模块的公共接缝）
```

精确依赖表（只列跨模块 `#include` 头文件；同模块内部调用不计）：

| 模块 | 依赖的其他模块 |
|------|----------------|
| base (B0) | 无（零依赖） |
| framework (B1) | base |
| items (B2) | base, framework |
| combat (B3) | base, framework |
| chars (B4) | base, framework, **items** |
| instance (B5) | base, framework |
| economy (B6) | base, framework |
| pvp (B7) | base, framework, **instance** |
| misc (B8) | base, framework |
| custom | base |

### 红线：领域模块之间禁止互相 `#include`

跨模块调用一律走 **base / framework 的中立接缝**（注册 / 单例），不在领域模块之间直接引用头文件：

| 接缝 | 归属 | 单例 | 业务模块调用次数 |
|------|------|------|------------------|
| `CommonFunc.h` | base | `sCF` | 276 |
| `Switch.h` | base | `sSwitch` | 103 |
| `MyString.h` | base | `sString` | 86 |
| `DataLoader.h` | base | `sDataLoader` | — |
| `Requirement.h` | framework | `sReq` | 205 |
| `Reward.h` | framework | `sRew` | 104 |
| `MainFunc.h` | framework | `sMF` | 99 |
| `GCAddon.h` | framework | `sGCAddon` | 135 |

### 两条跨领域例外（有记录、无环、带降级）

1. **chars → items**：`mod-zh-chars` 的 VIP / HonorRank 引用 `ItemMod.h`（`sItemMod->`）。
2. **pvp → instance**：`mod-zh-pvp` 的 `Faction::Join` 首行判据 `sEvent->InEvent(player)`
   （旧 `Player::InEvent()`，新架构归 `mod-zh-instance`）。见 `Faction.h` 的 "★ 跨模块依赖" 注释：
   报 `C1083 无法打开包括文件 CustomEvent.h` **不是代码问题**，而是 instance 不在构建树里
   （目录缺失 / 被禁用 / 新增后没重跑 CMake）；依赖方向无环，instance 只依赖 framework，不反向依赖 pvp。

两处都遵守"未装载则空操作"的降级：`chars/Rank.h` 第 11 条把 `sMapMod->OnEnterMap`
改走 base 的 `sCF->RunMapEnterChecks(player)`（MapMod 在注册时挂上去），未装载 instance 时是空操作。

### 为什么不要按依赖重构

- **依赖是约定层面的，不是编译强制**：各模块 `CMakeLists.txt` 只有 `set(SOURCE_GROUP ...)`，
  源码由 `modules/CMakeLists.txt` 统一收集成一个池子，模块间本来就能直接调用。
  重构边界既不会解决编译问题，也不带来构建收益。
- **当前结构已健康**：三层无环、跨领域依赖仅 2 条且都有记录与降级，与 B0–B8 编号吻合。
- **重构代价高**：每个模块头部注释压着大量"刻意不修的旧行为""红线例外""存量表决策"，
  挪动文件边界会拆散历史决策与其上下文；中文表名、`__通用配置` 幂等逻辑、注册顺序依赖
  （§4 的 push 而非 pull 设计）都踩坑总结出来的，与当前目录结构绑定，运行时行为不变。

**新增模块 / 新增跨模块调用时**：先确认依赖方向不成环，优先走接缝；确需例外的，
在本节登记并写明降级行为，同时更新对应模块头文件的 "★ 跨模块依赖" 注释。

---

## §1 命名约定

### §1.1 前缀层级

| 库 | 业务级表 | 框架级表 | 说明 |
|----|----------|----------|------|
| 世界库 `acore_world` | `_类别_名称` | `__名称` | 前缀 `_` 与 `__` 区分业务/框架 |
| 角色库 `acore_characters` | `_名称`（无类别段） | — | 角色库表名**一律以单个 `_` 开头** |
| 登录库 `acore_auth` | 沿用旧核心名字 / 新建表按 `_类别_名称` | — | 已存在的旧表 `account_spells` 按旧名建；`account_rank` 是**存量表、不建**（序位 40 接线即用，见 §4.7 勘误 2）；**新建**的表按世界库的业务级规则 `_类别_名称`（首例：序位 39 的 `_军衔_账号`） |

- 世界库单概念配置表：`_技能` / `_任务` / `_事件`（`_类别` 即表本身）。
- 世界库"类别 + 子表"：`_物品_当购买时` / `_技能_光环触发` / `_事件_世界状态配置`。
- 角色库单概念状态表：`_灵力` / `_转生`。记录型表：`_天赋_天赋加点记录` / `_法宝_装备记录`。
- ⚠️ **`__` 前缀 = 框架级**（跨模块共用）。例：`__通用配置`（mod-zh-base Switch）、
  `__主功能配置`（mod-zh-framework MainFunc）、`__招募`（mod-zh-chars Recruit）。
  归属与建表位置可以分离：`__转职保留技能` 名字属框架级，但 **B0 未建、当前唯一消费方是
  mod-zh-combat 的 CharMod** ⇒ 就近建在 combat，并在该 SQL 注释里说明。

### §1.2 列名

**列名一并中文**。旧核心 `CONFIG_ZHCN_DB` 的中文分支里，`SELECT 中文列名 FROM 中文表名`
是成对的 ⇒ 列名不跟着改，一样 `Unknown column`。

### §1.3 唯一的列名例外

旧核心中文分支的 SQL **本身就用英文列名**时，逐字照抄，不要"顺手翻译"。
已确认的唯一一处：`_技能_数据库修改`（旧 `_spellmod_base`，33 列全英文）。

---

## §2 建表与迁移

### §2.1 一律 `CREATE TABLE IF NOT EXISTS`

模块自管表**不用 `DROP TABLE` 再建**（判据见 §3）。
模块 SQL 由 **worldserver 启动时的核心数据库更新器自动应用**（详见 §5）：文件放在
`modules/mod-zh-<模块>/data/sql/db-{world,characters,auth}/`，核心按编译期模块清单扫描这些目录，
把每个 `.sql` 当作 `MODULE` 级更新执行并记入对应库的 `updates` 表（按**纯文件名**去重，
因此文件名必须全仓唯一）。文件名格式 `mod_zh_<模块>_<库>[_<主题>].sql`，库标识 `world` /
`characters` / `auth` 三选一，看文件名即知目标库。

### §2.2 幂等迁移块写法（不要用 `DELIMITER`）

```sql
SET @has_src = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '旧表名');
SET @has_dst = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '新表名');
SET @sql = IF(@has_src = 1 AND @has_dst = 0, 'RENAME TABLE `旧表名` TO `新表名`', 'DO 0');
PREPARE zh_migrate FROM @sql;
EXECUTE zh_migrate;
DEALLOCATE PREPARE zh_migrate;
```

- **为什么不用 `DELIMITER` / 存储过程**：SQL 也可能被手工用 GUI 客户端单独执行，
  而 GUI 不保证支持 `DELIMITER`。`SET @sql` + `PREPARE`/`EXECUTE` 是纯普通语句，到处都能跑。
- 守卫一律查 `information_schema`（表/列是否存在）+ `COUNT(*)`（目标表是否为空），
  ⇒ **可重复执行**，全新库 / 已迁移库自动跳过。

### §2.3 按库分文件（迁移块靠 `DATABASE()` 判定）

⚠️ **导入时必须带库名**：
```bash
mysql -u<user> -p --default-character-set=utf8mb4 acore_world      < mod_zh_xxx_world.sql
mysql -u<user> -p --default-character-set=utf8mb4 acore_characters < mod_zh_xxx_characters.sql
```
迁移块用 `DATABASE()` 取连接默认库；若连接**未指定默认库**，`DATABASE()` 返回 `NULL`，
迁移会被**静默跳过** —— 表能建出来、存量数据却迁不过来（最难排查的一类）。

### §2.4 ★ 迁移块的**位置**由"迁移方向"决定（最容易搞反的一条）

| 迁移类型 | 守卫 | 位置 | 例 |
|----------|------|------|----|
| **存量表改名型**（源表 → 新表名） | "旧表在 + 新表**不**在" | **`CREATE TABLE` 之前** | `custom_transmogrification` → `_幻化` |
| **从别处搬数据型**（源是核心表列 / 别的模块的表） | "源在 + 目标表**为空**" | **`CREATE TABLE` 之后** | `characters.SpiritPower` → `_灵力` |

- 改名型放**之后**会失效：`CREATE TABLE IF NOT EXISTS` 先把新表建出来，"新表不存在"的守卫
  立刻不成立，线上旧数据**永远迁不过来**（`mod_zh_items_characters_transmog.sql:40` 就地注明）。
- 搬数据型放**之前**会**直接报错**：目标表还不存在，`SELECT COUNT(*) FROM 目标表` 失败。
- B3 / mod-zh-combat 的 19 张世界库表全部 **0 段迁移** —— 那些表在旧核心本来就有中文名，
  不需要英文→中文改名（本节即其依据）。

### §2.5 主键

- 旧核心"**无主键表 + `REPLACE INTO`**" = 每次写入**新增一行**（无主键时 `REPLACE` 退化成普通
  `INSERT`）。已确认：`characters_talent_req`、`character_talisman`。
  ⇒ 迁移到模块自管表时**补主键**，迁移块用 `INSERT IGNORE` 保留第一行 ——
  旧核心登录时读的正是第一行，这样才与旧行为一致。
- 旧核心**从未提供 DDL** 的表（运营手工维护的配置表）**不要凭空发明主键**，
  写成无主键或 `KEY`；多行表用 `KEY` 而非 `PRIMARY KEY`（例：`_技能_吸血技能`）。

---

## §3 `DROP TABLE` 判据

**判据只有一条：这张表的内容能否由线上 dump 完整复原？**

| 内容性质 | 能否 dump 复原 | 结论 |
|----------|----------------|------|
| 玩家数据（角色养成 / 记录） | ❌ | **绝不 DROP**，只 `CREATE TABLE IF NOT EXISTS` |
| 运营手工配置（奖励模板 / 活动配置） | ❌ | **绝不 DROP** |
| 纯内核可再生成的缓存 / 日志 | ✅ | 可 DROP（但本仓目前**没有**这类表） |

- 本仓现状：**没有一张表加 `DROP TABLE`**（唯一的例外是 `mod_zh_base_world_switch.sql`
  对 `__通用配置` 加了 `DROP TABLE IF EXISTS`，那是 B0 早期的遗留，见 §6 事故记录）。
- ⚠️ 运维**可能先导入线上 dump、之后才执行模块 SQL** ⇒ 加了 `DROP TABLE` 就会把配置抹掉。
- 内部日志表（如 `chatacters_anticheat`）也**绝不 DROP**，且**故意沿用旧核心的历史拼写**。

---

## §4 表名判据 + 中英对照表

### §4.0 ★ 铁律：表名一律回旧核心源码核对（"猜表名"坑）

**已踩过的坑**：凭英文习惯写出 `_itemmod_buy`、`_itemmod_remove_gem`、`_itemmod_upgrade`、
`_itemmod_create_enchant` 等名字 —— **旧核心里根本不存在**。照这些名字建表，线上数据读不到，
**且不报错**。真实名字是 `_itemmod_on_buy` / `_itemmod_gem_remove` / `_itemmod_exchange_item` /
`_itemmod_creation_enchant`。

**核对手法（必须做）**：

1. ⚠️ **旧核心 `xiaohuaiazcore/src/server/scripts/Custom/**` 是 GBK 编码**（不是 UTF-8）。
   `io.open(p, encoding="utf-8")` 直接抛 `UnicodeDecodeError`；Read 工具看到的是乱码。
   必须 `open(p, "rb").read()` 后按 `gbk → gb18030 → utf-8` 逐个试解码。
2. 搜 `CONFIG_ZHCN_DB`，把三元式两侧的 `FROM` / `INTO` / `UPDATE` / `JOIN` / `TABLE` 后面的
   名字都取出来（脚本见 §7）。
3. **注意三元式两侧可能颠倒**：`Reward.cpp:264` / `:462` 的**报错文案**就是
   `? "数据表[_rew]未正常配置" : "数据表[_模板_奖励]未正常配置"` —— 中文侧写了英文名。
   这是旧核心自己的笔误，**不要**据此判断表名（判断表名只看真正的 SQL 语句，不看文案）。
4. 找不到中文分支 ≠ 线上是英文名 —— 还要确认**旧核心是否根本没写这个表**
   （`_spellmod_aura_on_spell` 就是"表名到列名整段被注释掉"，线上库不存在该表，
   **不要为它发明中文名**）。

**表名决策流程（4 步，逐条落地）**：

```
旧核心那几行 SQL 写的是哪个名字？
├─ 有 CONFIG_ZHCN_DB 双分支  → 取【中文分支】          ⇒ 零迁移          → §4.5（98 组）
├─ 只有中文名（无分支）      → 沿用中文名              ⇒ 零迁移          → §4.6（12 张）
└─ 只有英文名（无分支）
   ├─ 是"存量数据表"且能安全改名 → 自定中文名 + 迁移块  ⇒ 改名迁移        → §4.8（32 条）
   └─ 否则（无法确认线上是否存在 / 只读 / 登录库 / 内部日志表）
                                → 沿用英文原名、零迁移、不建表 → §4.7
```

### §4.1 B2 / mod-zh-items

**序位 20 ItemMod 的 17 张世界库表**（旧核心 `_itemmod_*`）：

| 中文表名 | 旧英文名 |
|---|---|
| `_物品_当购买时` | `_itemmod_on_buy` |
| `_物品_当装备时` | `_itemmod_on_equip` |
| `_物品_当售卖时` | `_itemmod_on_sale` |
| `_物品_当使用时` | `_itemmod_on_use` |
| `_物品_额外描述` | `_itemmod_description` |
| `_物品_几率宝石` | `_itemmod_rate_stone` |
| `_物品_解除绑定` | `_itemmod_unbind` |
| `_物品_移除宝石` | `_itemmod_gem_remove` |
| `_物品_升级` | `_itemmod_exchange_item` |
| `_物品_强化` | `_itemmod_strengthen_item` |
| `_物品_宝石上限` | `_itemmod_gem_limit` |
| `_物品_刷新附魔` | `_itemmod_refresh` |
| `_物品_自带附魔` | `_itemmod_creation_enchant` |
| `_模板_附魔组` | `_itemmod_enchant_groups` |
| `_物品_背包中获得属性` | `_itemmod_hidden` |
| `_物品_徽章掉落方式` | `_itemmod_currency_like` |
| `_物品_每日上限` | `_itemmod_day_limit` |

这 17 张全部走"**改名型**迁移"（`RENAME TABLE`，放在 `CREATE TABLE` 之前）。

B2 其余序位的表（按库分）：

- 世界库 7 张：`_物品_商人购买` / `_装备_评分`(`_gs`) / `_装备_套装`(`_itemmod_set`) /
  `_装备_套装部件`(`_itemmod_set_items`) / `_物品_双甲`(`_itemmod_extra_equipments`) /
  `_物品_双甲列表`(`_itemmod_extra_equipments_enable`) / `_物品_附魔提取与覆盖`(`_itemmod_extract_enchant`)。
- 角色库 5 张：`_幻化`(`custom_transmogrification`) / `_幻化套装`(`custom_transmogrification_sets`) /
  `_双甲`(`characters_extra_equipments`) / `_物品_每日上限记录`(`character_day_item`) /
  `_物品_解绑记录`(旧 `item_instance.unbind` 搬列)。

（世界库 24 张 = 17 ItemMod + 7 其它；`mod_zh_items_world.sql` 一份文件里全含。）

### §4.2 B0 + B1 / mod-zh-base + mod-zh-framework

mod-zh-base（7 张）：`_坐骑_使用区域` / `__连杀` / `_物品_购买幻化` / `_属性调整_玩家掉率修改` /
`_属性调整_地域可视距离` / `__提示文本` / `__通用配置`。

mod-zh-framework（7 张）：`__命令` / `__主功能配置` / `_模板_需求` / `_模板_奖励` /
`_自定义AI_物体` / `_自定义AI_生物` / `_模板_坐标`。

### §4.3 B3 / mod-zh-combat

世界库 19 张 / **0 段迁移**（旧核心本来就有中文名）：

`_属性调整_区域平衡光环` / `_属性调整_宠物` / `_属性调整_职业`(**仅中文名**) / `__转职保留技能` /
`_属性调整_生物` / `_技能` / `_技能_数据库修改` / `_技能_光环触发` / `_技能_吸血技能` /
`_技能_吸血光环` / `_技能_职业全局光环` / `_技能_主属性转换` / `_技能_光环百分比效果` /
`_技能_光环叠加` / `_技能_光环死亡触发` / `_技能_当学习时` / `_技能_当遗忘时` /
`_技能_骑术改变速度` / `_技能_目标限制`。

角色库 1 张：`chatacters_anticheat`（**故意沿用旧核心的历史拼写**，见 §6）。
登录库：`account_spells`（已建，`mod_zh_combat_auth.sql`）/ `account_rank`（**序位 40 Rank 接线即用
—— 它是旧核心存量表、不建**，见下方勘误 2）/ `_军衔_账号`（序位 39 HonorRank 已建，
`mod_zh_chars_auth.sql`）。

> ⚠️ **勘误（2026-09-18，序位 39 落地时发现）**：`account_rank`（account → level, value）一直被
> 记成"序位 39 HonorRank 用"，**错了**。它的真实消费方是旧 `Rank.cpp:163` 与
> `LoginDatabase.cpp` 的 `LOGIN_UPD_RANKVALUE`，即**序位 40 Rank（自定义等级）**。
> 序位 39 HonorRank 真正需要的是**内核表 `account` 的自定义列 `hrLevel`**
> （`CommonFunc.cpp:822/846` 的 UPDATE/SELECT），本轮改存登录库自管表 `_军衔_账号`。
>
> ⚠️ **勘误 2（2026-09-18，序位 40 落地时定案）**：`account_rank` / `character_rank` 是**存量表**
> —— 旧核心读写它们**不分** `CONFIG_ZHCN_DB` 中英分支（直写英文表名 ⇒ 英文名就是线上真实表名），
> 且全仓无 DDL ⇒ 沿用原名、**只读写不建表**、**零数据迁移**（依据同序位 32
> `character_custom_skill` / 37 `character_recruit`，见 §4.7）。
> §4.7 里"按旧名建"的旧登记就此作废 —— **不建，接线即用**。

逐表的中英对照见本文件 §4.5 / §4.8；历史迁移过程记录已随 `MIGRATION_PROGRESS.md` 移除。

### §4.4 B4 / mod-zh-chars

世界库 15 张：`__转生` / `_技能_天赋加点需求` / `_ui_rune` / `_ui_rune_category` /
`玩家魂玉记录表` / `魂玉页面购买需求激活表` / `魂玉类型表` / `玩家魂玉扩展记录表` /
`魂玉扩展类型表` / `魂玉组合配置表` / `__法宝` / `__招募` / `__招募_掉落共享` /
`__斗气`（序位 38）/ `__军衔`（序位 39）。

角色库 6 张：`_灵力` / `_转生` / `_天赋_天赋加点记录` / `_法宝_装备记录` / `_法宝_本命值` /
`_斗气`（序位 38）。

登录库 1 张：`_军衔_账号`（序位 39；旧核心是**内核表 `account` 的 `hrLevel` 列**，
本轮不碰内核表 ⇒ 搬进模块自管表，配 1 段"从内核表搬列"的迁移块）。

（合计 22 张，与上面按库分列的表数一致。）

> `_ui_rune` / `_ui_rune_category` 属 §4.7 的"沿用英文名"类；`character_recruit` 同（序位 37）。
> `_军衔_账号` 是本仓**第一张新建的登录库表** —— 没有旧名可沿用，按世界库的 `_类别_名称` 取名
> （见 §1.1 登录库那一栏）。

### §4.5 全量中英对照（98 组，机器提取）

来源：旧核心 `xiaohuaiazcore/src/server/scripts/Custom/**` 里所有 `CONFIG_ZHCN_DB ? 中文 : 英文`
三元式。**中文名 = 线上真实表名**（固定取中文分支）。

| 中文表名 | 旧英文名 | 旧核心出处（首个） |
|----------|----------|--------------------|
| `__上线奖励与提示` | `_gift` | `Gift/Gift.cpp:11` |
| `__主功能配置` | `_function` | `MainFunc/MainFunc.cpp:44` |
| `__会员` | `_vip` | `VIP/VIP.cpp:15` |
| `__兑换码` | `_cdk` | `CDK/CDK.cpp:13` |
| `__兑换码` | `_CDK` | `CDK/CDK.cpp:100` |
| `__全服提示` | `_server_announce` | `ServerAnnounce/ServerAnnounce.cpp:13` |
| `__军衔` | `_hr` | `HonorRank/HonorRank.cpp:15` |
| `__彩票` | `_lottery` | `Lottery/Lottery.cpp:18` |
| `__战场` | `_battleground` | `CustomEvent/FixedTimeBG/FixedTimeBG.cpp:16` |
| `__抢答` | `_quick_response` | `QuickResponse/QuickResponse.cpp:16` |
| `__抽奖` | `_luckdraw` | `LuckDraw/LuckDraw.cpp:14` |
| `__招募` | `_recruit` | `Recruit/Recruit.cpp:138` |
| `__招募_掉落共享` | `_recruit_lootshare` | `Recruit/Recruit.cpp:168` |
| `__提示文本` | `_string` | `String/myString.cpp:7` |
| `__斗气` | `_stat_points` | `StatPoints/StatPoints.cpp:13` |
| `__法宝` | `_talisman` | `Talisman/Talisman.cpp:14` |
| `__玩家掉落` | `_pvp_killed_loot` | `PlayerLoot/PlayerLoot.cpp:10` |
| `__聊天屏蔽词列表` | `_dirtyword` | `DataLoader/DataLoader.cpp:192` |
| `__自定义等级` | `_rank` | `Rank/Rank.cpp:19` |
| `__自定义阵营` | `_faction` | `Faction/Faction.cpp:19` |
| `__转生` | `_reincarnation` | `Reincarnation/Reincarnation.cpp:14` |
| `__转职保留技能` | `_alt_class_spells` | `UnitMod/CharMod/CharMod.cpp:71` |
| `__连杀` | `_killerstreak` | `DataLoader/DataLoader.cpp:135` |
| `__通用配置` | `_common_setting` | `Switch/Switch.cpp:15` |
| `_事件` | `_event` | `CustomEvent/Event.cpp:544` |
| `_事件_世界状态配置` | `_event_worldstate` | `CustomEvent/Event.cpp:777` |
| `_事件_世界状态队伍配置` | `_event_worldstate_team` | `CustomEvent/Event.cpp:800` |
| `_事件_生物或物体刷新配置` | `_event_spawn` | `CustomEvent/Event.cpp:820` |
| `_事件_生物或物体激活条件配置` | `_event_active` | `CustomEvent/Event.cpp:685` |
| `_事件_生物或物体激活条件队伍配置` | `_event_active_team` | `CustomEvent/Event.cpp:715` |
| `_事件_结束条件配置` | `_event_stop` | `CustomEvent/Event.cpp:659` |
| `_事件_队伍配置` | `_event_team` | `CustomEvent/Event.cpp:642` |
| `_事件_阶段生物或物体配置` | `_event_phase` | `CustomEvent/Event.cpp:733` |
| `_事件_阶段队伍配置` | `_event_phase_team` | `CustomEvent/Event.cpp:749` |
| `_任务` | `_quest_mod` | `Quest/QuestMod.cpp:18` |
| `_任务_随机配置` | `_quest_random` | `Quest/QuestMod.cpp:45` |
| `_假人_列表假人` | `_faker_list` | `FakePlayers/FakePlayers.cpp:24` |
| `_假人_在线假人` | `_faker_online` | `Faker/Faker.cpp:22` |
| `_假人_在线假人_坐标` | `_faker_online_postion` | `Faker/Faker.cpp:38` |
| `_副本_挑战模式` | `_challenge` | `Challenge/challenge.cpp:18` |
| `_副本_死亡传送` | `_instance` | `Instance/InstanceDieTele.cpp:10` |
| `_副本_重置需求` | `_instance_reset` | `ResetInstance/ResetInstance.cpp:24` |
| `_副本_闯关模式` | `_stage` | `Challenge/stage.cpp:10` |
| `_副本_限时模式` | `_deadline` | `Deadline/Deadline.cpp:13` |
| `_坐骑_使用区域` | `_mount_allowed` | `DataLoader/DataLoader.cpp:108` |
| `_坐骑_预览与售卖` | `_mount_vendor` | `MountVendor/MountVendor.cpp:13` |
| `_属性调整_区域` | `_pvp` | `PvP/PvP.cpp:18` |
| `_属性调整_区域平衡光环` | `_pvp_gap_aura` | `ZoneAura/ZoneAura.cpp:8` |
| `_属性调整_地图` | `_map` | `MapMod/MapMod.cpp:36` |
| `_属性调整_地域可视距离` | `_area_visibility` | `DataLoader/DataLoader.cpp:180` |
| `_属性调整_宠物` | `_pet` | `PetMod/PetMod.cpp:11` |
| `_属性调整_玩家掉率修改` | `_rate_charaters` | `DataLoader/DataLoader.cpp:168` |
| `_属性调整_生物` | `_attribute_creature` | `UnitMod/CreatureMod/CreatureMod.cpp:15` |
| `_技能` | `_spellmod` | `SpellMod/SpellMod.cpp:31` |
| `_技能_主属性转换` | `_spellmod_aura_pct_on_stat` | `SpellMod/SpellMod.cpp:308` |
| `_技能_光环叠加` | `_spellmod_aura_stack` | `SpellMod/SpellMod.cpp:412` |
| `_技能_光环死亡触发` | `_spellmod_aura_death_trigger` | `SpellMod/SpellMod.cpp:433` |
| `_技能_光环百分比效果` | `_spellmod_aura_pct` | `SpellMod/SpellMod.cpp:351` |
| `_技能_光环触发` | `_spellmod_aura_trigger` | `SpellMod/SpellMod.cpp:180` |
| `_技能_吸血光环` | `_spellmod_leech_aura` | `SpellMod/SpellMod.cpp:249` |
| `_技能_吸血技能` | `_spellmod_leech_spell` | `SpellMod/SpellMod.cpp:213` |
| `_技能_天赋加点需求` | `_talent_req` | `TalentReq/TalentReq.cpp:11` |
| `_技能_当学习时` | `_spellmod_on_learn` | `SpellMod/SpellMod.cpp:168` |
| `_技能_当遗忘时` | `_spellmod_on_remove` | `SpellMod/SpellMod.cpp:156` |
| `_技能_数据库修改` | `_spellmod_base` | `SpellMod/SpellMod.cpp:72` |
| `_技能_目标限制` | `_spellmod_target` | `SpellMod/SpellMod.cpp:144` |
| `_技能_职业全局光环` | `_spellmod_aura_on_classmask` | `SpellMod/SpellMod.cpp:284` |
| `_技能_骑术改变速度` | `_spellmod_mount` | `SpellMod/SpellMod.cpp:393` |
| `_模板_坐标` | `_position` | `CustomEvent/Event.cpp:467` |
| `_模板_奖励` | `_rew` | `Reward/Reward.cpp:17` |
| `_模板_附魔组` | `_itemmod_enchant_groups` | `ItemMod/ItemMod.cpp:373` |
| `_模板_随机技能组` | `_ai_random_spell_group` | `Scripts/CreatureScripts.cpp:110` |
| `_模板_需求` | `_req` | `Requirement/Requirement.cpp:23` |
| `_物品_几率宝石` | `_itemmod_rate_stone` | `ItemMod/ItemMod.cpp:203` |
| `_物品_刷新附魔` | `_itemmod_refresh` | `ItemMod/ItemMod.cpp:332` |
| `_物品_升级` | `_itemmod_exchange_item` | `ItemMod/ItemMod.cpp:257` |
| `_物品_双甲` | `_itemmod_extra_equipments` | `ExtraEquipment/ExtraEquipment.cpp:18` |
| `_物品_双甲列表` | `_itemmod_extra_equipments_enable` | `ExtraEquipment/ExtraEquipment.cpp:31` |
| `_物品_回收` | `_recovery` | `Recovery/Recovery.cpp:15` |
| `_物品_回收分组` | `_recovery_category` | `Recovery/Recovery.cpp:34` |
| `_物品_宝石上限` | `_itemmod_gem_limit` | `ItemMod/ItemMod.cpp:305` |
| `_物品_强化` | `_itemmod_strengthen_item` | `ItemMod/ItemMod.cpp:279` |
| `_物品_当使用时` | `_itemmod_on_use` | `ItemMod/ItemMod.cpp:143` |
| `_物品_当售卖时` | `_itemmod_on_sale` | `ItemMod/ItemMod.cpp:125` |
| `_物品_当装备时` | `_itemmod_on_equip` | `ItemMod/ItemMod.cpp:112` |
| `_物品_当购买时` | `_itemmod_on_buy` | `ItemMod/ItemMod.cpp:96` |
| `_物品_徽章掉落方式` | `_itemmod_currency_like` | `ItemMod/ItemMod.cpp:414` |
| `_物品_每日上限` | `_itemmod_day_limit` | `ItemMod/ItemMod.cpp:427` |
| `_物品_移除宝石` | `_itemmod_gem_remove` | `ItemMod/ItemMod.cpp:239` |
| `_物品_背包中获得属性` | `_itemmod_hidden` | `ItemMod/ItemMod.cpp:399` |
| `_物品_自带附魔` | `_itemmod_creation_enchant` | `ItemMod/ItemMod.cpp:353` |
| `_物品_解除绑定` | `_itemmod_unbind` | `ItemMod/ItemMod.cpp:221` |
| `_物品_购买幻化` | `_itemmod_buy_trans` | `DataLoader/DataLoader.cpp:156` |
| `_物品_附魔提取与覆盖` | `_itemmod_extract_enchant` | `RandomEnchant/RandomEnchant.cpp:31` |
| `_物品_额外描述` | `_itemmod_description` | `ItemMod/ItemMod.cpp:165` |
| `_自定义AI_物体` | `_ai_gameobject` | `Scripts/GameObjectScripts.cpp:10` |
| `_自定义AI_生物` | `_ai_creature` | `Scripts/CreatureScripts.cpp:23` |
| `_自定义AI_触发器` | `_trigger` | `Trigger/Trigger.cpp:10` |

> ⚠️ `__兑换码` 有**两个**旧英文名（`_cdk` 与 `_CDK`，`CDK.cpp:13` 与 `:100`），
> 大小写不一致是旧核心自己的问题；迁移时统一用中文名，不受影响。

### §4.6 旧核心**只有中文名**的表（12 张）

旧核心源码里**直接写中文表名、没有 `CONFIG_ZHCN_DB` 分支** ⇒ 线上本来就是中文名，
**沿用、零迁移、不 DROP**。

| 中文表名 | 旧核心出处 | 本仓落点 |
|----------|------------|----------|
| `_地图装备控制` | `MapMod.cpp:21` | 未迁移（MapMod） |
| `_属性调整_地图_玩家` | `MapMod.cpp:124` | 未迁移（MapMod） |
| `_属性调整_职业` | `UnitMod/CharMod/CharMod.cpp:20` | mod-zh-combat 序位 25 |
| `_活动_公会战` | `GvgSys.cpp:131` | mod-zh-pvp 序位 62 |
| `_活动_比武大会` | `CharPvpTop.cpp:28` | mod-zh-pvp 序位 63 |
| `_生物_伤害奖励` | `Reward.cpp:92` | 未迁移（Reward） |
| `玩家魂玉记录表` | `SoulStone.cpp:15` | mod-zh-chars 序位 34/35 |
| `魂玉类型表` | `SoulStone.cpp:84` | mod-zh-chars 序位 34/35 |
| `玩家魂玉扩展记录表` | `SoulStoneEx.cpp:15` | mod-zh-chars 序位 34/35 |
| `魂玉页面购买需求激活表` | `SoulStoneEx.cpp:45` | mod-zh-chars 序位 34/35 |
| `魂玉扩展类型表` | `SoulStoneEx.cpp:84` | mod-zh-chars 序位 34/35 |
| `魂玉组合配置表` | `SoulStoneEx.cpp:120` | mod-zh-chars 序位 34/35 |

### §4.7 旧核心**只有英文名** ⇒ 沿用英文原名、零迁移、不建表

旧核心源码里**只有英文名、没有中文分支**。若该表属于"**无法安全改名**"的情形
（无法确认线上是否存在 / 只读表 / 登录库 / 内部日志表），则**沿用英文原名、零迁移**，
这些表沿用英文原名、不建表、只读写、零迁移（决策理由见本节表格）。

**已确认沿用英文名的表**：

| 表名 | 库 | 沿用理由 |
|------|----|----------|
| `_ui_rune` / `_ui_rune_category` | 世界库 | 旧核心只有英文名；**无法确认线上库是否存在该表** ⇒ 不能凭空发明中文名 |
| `character_custom_skill` | 角色库 | 旧核心只有英文名、且模块**只读**；改名会读不到线上数据 |
| `character_recruit` | 角色库 | 旧核心只有英文名；**全仓搜不到任何 DDL** ⇒ 不知道真实主键与列类型，凭空 `CREATE` 等于发明结构 |
| `chatacters_anticheat` | 角色库 | **旧核心把 `characters` 拼成了 `chatacters`**；线上表名就是这个拼写，改了就读不到。内部日志表，绝不 DROP |
| `account_spells` | 登录库 | 旧核心自定义表（fork 的 `LoginDatabase.cpp` 里 INSERT），新核心没有；按旧名建 |
| `account_rank` | 登录库 | **序位 40 Rank（自定义等级）** 用（旧 `Rank.cpp:163`）；此前误记为序位 39，已更正。**存量表、不建**（读写不分中英分支 ⇒ 英文名即线上表名，全仓无 DDL），只读写、零迁移（历史决策记录） |
| `GuildvsGuild` | 角色库 | **序位 62 GvgSys（公会战）** 用（旧 `GvgSys.cpp:163/:174` 读并补行，`StopEventSys`/`GCtijiao` 更新）。**存量表、不建**（读写不分中英分支 ⇒ 英文名即线上表名；**全仓含 3.3 MB 补丁搜不到任何 DDL** ⇒ 不知道真实主键与列类型，凭空 `CREATE` 等于发明结构）。只读写、零迁移（历史决策记录）。⚠️ 旧核心的 `else` 分支那句 `INSERT INTO GuildvsGuild (guid) VALUES ('1')` **不迁移**（观测效果相同：查不到行 ⇔ 三列都是 0） |

**其余"只有英文名"的表清单**（71 张，含内核自有表；迁移时按 §4.0 决策流程逐张判断）：

内核自有表（**模块不建、不要碰**）：`characters` / `character_pet` / `character_glyphs` /
`item_instance` / `item_template` / `creature_template` / `npc_vendor` / `game_event` /
`arena_team` / `arena_team_member` / `account`。

旧核心自定义、本仓**尚未**起中文名的（后续序位处理）：

```
_command _dbc_charstartoutfit _dbc_itemdisplayinfo _dbc_itemextendedcost 
_dbc_spell _dbc_spellicon _dbc_spellitemenchantment _dbc_talent _fake_players _function_index 
_function_menu _game_event_active_condition _game_event_rew_setting _game_event_stop_condition 
_game_event_world_state _itemmod_add _itemmod_nopatch_aura _itemmod_nopatch_compound 
_itemmod_nopatch_level_statmod _itemmod_nopatch_map _itemmod_nopatch_map_enchant 
_itemmod_nopatch_map_statmod _itemmod_nopatch_map_weapon _itemmod_nopatch_src 
_itemmod_nopatch_stat _itemmod_nopatch_stat_prefix _itemmod_nopatch_tolevel _leader_reward 
_morph _npc _random_enchant _signin _skill _skill_category _ui_blackmarket _xlchar armory_pvp 
armory_sigil armory_token character_lottery character_rank character_rune characters_arena_duel 
pc_ban xy_battleground_reward 
```

> ✅ `_xlchar` 的**归属 = 序位 63 CharPvpTop**（它读写 `top` / `toptitle` / `lasttop` 三列，
> 旧 `Player.cpp:18758` 的登录装载 + 名次落库）。表名是**英文**、全仓**搜不到任何 DDL**
> ⇒ 沿用英文原名、**不建表**、只读写（§4.7）。
>
> ⚠️ 该表另有两列 `inguildtime` / `lqguildtime` 是**序位 62 GvgSys** 要的（旧 `Player.cpp:18758`
> 同一次读取）。**登录查询已合并**（2026-09-20，序位 63 落地时兑现）：
> `CharPvpTop::OnLogin` 用**一条** `SELECT top,toptitle,lasttop,inguildtime,lqguildtime`
> 全取，再把这 2 列通过 `sGvgSys->SetGuildTimes` **推送**给序位 62 ⇒
> **登录路径上同一张表只查一次**。方向是 **push 而非 pull**（消除两子系统的注册顺序依赖，
> 详见 `mod-zh-pvp/features.txt` 序位 63 节 (7) 与 `GvgSys.h` 的 `SetGuildTimes` 注释）。
> 故本表**全部 5 列**的读者都是序位 63，序位 62 不再直接接触它。

### §4.8 旧英文名 ⇒ 自定中文名的迁移清单（32 条）

| 旧表 / 旧列 | 新表名 | 模块 | 迁移方式 |
|-------------|--------|------|----------|
| `characters_extra_equipments` | `_双甲` | mod-zh-items | RENAME TABLE |
| `character_day_item` | `_物品_每日上限记录` | mod-zh-items | RENAME TABLE |
| `custom_transmogrification` | `_幻化` | mod-zh-items | RENAME TABLE |
| `custom_transmogrification_sets` | `_幻化套装` | mod-zh-items | RENAME TABLE |
| `_gs` | `_装备_评分` | mod-zh-items | RENAME TABLE |
| `_itemmod_set` | `_装备_套装` | mod-zh-items | RENAME TABLE |
| `_itemmod_set_items` | `_装备_套装部件` | mod-zh-items | RENAME TABLE |
| `_itemmod_extra_equipments` | `_物品_双甲` | mod-zh-items | RENAME TABLE |
| `_itemmod_extra_equipments_enable` | `_物品_双甲列表` | mod-zh-items | RENAME TABLE |
| `_itemmod_extract_enchant` | `_物品_附魔提取与覆盖` | mod-zh-items | RENAME TABLE |
| `_itemmod_creation_enchant` | `_物品_自带附魔` | mod-zh-items | RENAME TABLE |
| `_itemmod_enchant_groups` | `_模板_附魔组` | mod-zh-items | RENAME TABLE |
| `_itemmod_on_buy` | `_物品_当购买时` | mod-zh-items | RENAME TABLE |
| `_itemmod_on_equip` | `_物品_当装备时` | mod-zh-items | RENAME TABLE |
| `_itemmod_on_sale` | `_物品_当售卖时` | mod-zh-items | RENAME TABLE |
| `_itemmod_on_use` | `_物品_当使用时` | mod-zh-items | RENAME TABLE |
| `_itemmod_description` | `_物品_额外描述` | mod-zh-items | RENAME TABLE |
| `_itemmod_rate_stone` | `_物品_几率宝石` | mod-zh-items | RENAME TABLE |
| `_itemmod_unbind` | `_物品_解除绑定` | mod-zh-items | RENAME TABLE |
| `_itemmod_gem_remove` | `_物品_移除宝石` | mod-zh-items | RENAME TABLE |
| `_itemmod_exchange_item` | `_物品_升级` | mod-zh-items | RENAME TABLE |
| `_itemmod_strengthen_item` | `_物品_强化` | mod-zh-items | RENAME TABLE |
| `_itemmod_gem_limit` | `_物品_宝石上限` | mod-zh-items | RENAME TABLE |
| `_itemmod_refresh` | `_物品_刷新附魔` | mod-zh-items | RENAME TABLE |
| `_itemmod_hidden` | `_物品_背包中获得属性` | mod-zh-items | RENAME TABLE |
| `_itemmod_currency_like` | `_物品_徽章掉落方式` | mod-zh-items | RENAME TABLE |
| `_itemmod_day_limit` | `_物品_每日上限` | mod-zh-items | RENAME TABLE |
| `characters_talent_req` | `_天赋_天赋加点记录` | mod-zh-chars | INSERT IGNORE |
| `character_talisman` | `_法宝_装备记录 + _法宝_本命值` | mod-zh-chars | INSERT IGNORE(拆两表) |
| `item_instance.unbind` | `_物品_解绑记录` | mod-zh-items | INSERT ... SELECT(搬列) |
| `characters.SpiritPower/MaxSpiritPower` | `_灵力` | mod-zh-chars | INSERT ... SELECT(搬列) |
| `characters.reincarnationLv` | `_转生` | mod-zh-chars | INSERT ... SELECT(搬列) |

> `RENAME TABLE` 型必须放在 `CREATE TABLE` **之前**；`INSERT ... SELECT` 型必须放在**之后**
> （§2.4）。全部**不 DROP 旧表** —— 旧表里是玩家已付费的数据。

---

## §5 导入方式

### 自动（默认，无需手工干预）

**worldserver 启动时由核心数据库更新器自动应用**（`src/server/database/Updater/UpdateFetcher.cpp`）。
核心按编译期模块清单（`AC_MODULES_LIST`）扫描 `modules/<模块名>/data/sql/` 下目录名里含
`world` / `auth` / `characters` 的子目录，把其中的 `.sql` 当作 `MODULE` 级更新逐个执行，
并把文件名 + SHA1 + `state='MODULE'` 写入对应库的 `updates` 表。

执行顺序：空库 → 导入核心 `data/sql/base` → 应用核心 updates → 应用模块 SQL → 加载模块。
所以：模块 SQL 可以引用核心表，模块代码可以依赖模块表。

- 首次放入新 SQL / SQL 内容变化（哈希变化）→ 下次启动自动执行/重放，**SQL 必须幂等**
  （§2.1 / §2.2）。文件内容不变则按 `updates` 记录跳过。
- `updates` 表按**纯文件名**为主键（不是路径）⇒ 模块 SQL 文件名必须全局唯一（现有
  `mod_zh_*` 前缀已满足，也不要与核心 update 重名）。
- 只有 worldserver 带模块清单执行更新；authserver 不带模块清单，模块的 `db-auth` SQL
  同样是 worldserver 首次启动时应用。
- 没有模块（纯核心）时这些目录不存在，更新器直接跳过，不影响核心启动。
- 不带 `updates` 记录的手工导入（见下）下次启动仍会被当作新 `MODULE` 重放一次（幂等，安全）。

### 手工逐文件（务必带库名, 见 §2.3）

```bash
mysql -u<user> -p --default-character-set=utf8mb4 acore_world      < modules/mod-zh-xxx/data/sql/db-world/mod_zh_xxx_world.sql
mysql -u<user> -p --default-character-set=utf8mb4 acore_characters < modules/mod-zh-xxx/data/sql/db-characters/mod_zh_xxx_characters.sql
mysql -u<user> -p --default-character-set=utf8mb4 acore_auth       < modules/mod-zh-xxx/data/sql/db-auth/mod_zh_xxx_auth.sql
```

**漏导的表现**：开服时报 `[1146] Table 'acore_xxx.<表名>' doesn't exist` +
`Your database structure is not up to date. ...`（该提示来自 DB 层通用报错，
**不代表** `data/sql/updates` 有问题）。

**自检**：迁移期的静态校验脚本 `apps/verify_module.py` 已移除，当前没有独立校验工具。
列序契约（"C++ SELECT 的列序 ↔ 建表列序"）现靠人工核对 + 开服实测保证：表缺失会在启动时
报 `[1146]`，列序错位则表现为数据读错，需对照 §4.5 / §4.8 与 C++ 源文件逐字检查。
中文表名未建表是最危险的一类（建空表且不报错），尤其要按 §4.0 回源码核对。

---

## §6 事故 / 坑记录（按发现时间）

| # | 现象 | 根因 | 处理 |
|---|------|------|------|
| 1 | `acore_auth.account_spells` 不存在，开服报 `[1146]` | 误判为"上游内核表、无需建表" | 补建 `mod_zh_combat_auth.sql`；**登录库的表不都是内核自带的**，`account_rank` 同理 |
| 2 | 凭印象写的 `_itemmod_buy` / `_itemmod_remove_gem` 等表建出来了，线上数据读不到且不报错 | 没回源码核对 | §4.0；本文件 §4.5 即为权威对照表 |
| 3 | `character_recruit` 等"英文名存量表"被硬改成中文名 | 把"一律中文名"当无条件规则 | §4.0 决策流程；这类表沿用英文原名、不建表（§4.7） |
| 4 | 迁移块放在 `CREATE TABLE` 之后，线上数据永远迁不过来（改名型） | 位置反了 | §2.4 |
| 5 | 迁移块放在 `CREATE TABLE` 之前直接报错（搬数据型） | 位置反了 | §2.4 |
| 6 | 导入时没带库名，`DATABASE()` 返回 `NULL`，迁移静默跳过 | 见 §2.3 | 一律带库名 |
| 7 | `mod_zh_base_world_switch.sql` 对 `__通用配置` 加了 `DROP TABLE IF EXISTS` | B0 早期遗留 | 见 §3；新增表**不要**照抄这一处 |
| 8 | 旧核心 `Reward.cpp:264` 的报错文案中文侧写了英文表名 | 旧核心自己的笔误 | §4.0 第 3 条：判断表名只看 SQL 语句 |
| 9 | `chatacters_anticheat` 看起来是 `characters` 的拼写错误 | 旧核心确实拼错了，线上表名就是这个 | **不要"顺手修正"**，沿用历史拼写 |

---

## §7 附：提取脚本（重建本文件 §4.5 用）

⚠️ **旧核心 `Custom/**` 是 GBK**，必须先正确解码。三元式的 SQL 字符串常**跨行拼接**、
两侧还可能**夹注释行**，直接正则只能提到一部分 —— 必须先合并相邻字面量，再按
"括号层级 + 字符串状态"切分 `? :`，不能只靠正则。

```python
import io, os, re

def dec(raw):                      # GBK -> gb18030 -> utf-8 逐个试
    for e in ("gbk", "gb18030", "utf-8"):
        try: return raw.decode(e)
        except Exception: pass
    return raw.decode("gbk", "replace")

def split_ternary(txt, qpos):      # 从 CONFIG_ZHCN_DB 之后切出 ? 与 : 两侧
    i = txt.find("?", qpos)
    if i < 0: return None
    j, depth, instr, esc, colon, end = i + 1, 0, False, False, -1, -1
    while j < len(txt):
        c = txt[j]
        if instr:
            if esc: esc = False
            elif c == "\\": esc = True
            elif c == '"': instr = False
        else:
            if   c == '"': instr = True
            elif c == "(": depth += 1
            elif c == ")": depth -= 1
            elif c == ":" and depth == 0 and colon < 0: colon = j
            elif c == ";" and depth <= 0: end = j; break
        j += 1
    return (txt[i+1:colon], txt[colon+1:end]) if colon >= 0 and end >= 0 else None

TBL = re.compile(r"\\b(?:FROM|INTO|UPDATE|JOIN|TABLE)\\s+`?([A-Za-z0-9_\\u4e00-\\u9fff]{2,})`?", re.I)
for dp, dn, fn in os.walk("xiaohuaiazcore/src"):
    for f in fn:
        if not f.endswith((".cpp", ".h")): continue
        p = os.path.join(dp, f)
        txt = dec(io.open(p, "rb").read())
        if "CONFIG_ZHCN_DB" not in txt: continue
        for m in re.finditer("CONFIG_ZHCN_DB", txt):
            r = split_ternary(txt, m.end())
            if not r: continue
            cn, en = r
            print(p, txt[:m.start()].count("\\n") + 1, TBL.findall(cn), TBL.findall(en))
```

> ⚠️ `os.walk` **不要扫全仓**（本仓实测大范围 `os.walk` 会被 SIGTERM，exit 137）。
> 限定 `xiaohuaiazcore/src` 即可；查表名的引用同理，优先用 Grep 工具。

### §7.1 反向校验脚本（把 §4.5 的每一行拿回源码逐条比对）

生成表**必须**再跑一遍反向校验 —— 提取脚本会漏掉"多段拼接 / 手工补录"的条目，
**人工补的行号尤其容易错**（实测：手工补的 3 条里有 1 条把"仅中文名"的表错认成了中英对照）。

```python
# 用法: 在仓库根目录执行。
# 判据不是"窗口内出现两个名字"(那样会放过巧合), 而是:
#   ① 用记录的行号定位到该文件里**最近一个** CONFIG_ZHCN_DB;
#   ② 用与提取脚本相同的 split_ternary 切出 ? 侧 / : 侧;
#   ③ 要求 中文名 ∈ ? 侧  且  英文名 ∈ : 侧。
# 这样才能真正证明"这一对是同一条三元式的两侧"。
import io, os, re

def dec(p):
    raw = io.open(p, "rb").read()
    for e in ("gbk", "gb18030", "utf-8"):
        try: return raw.decode(e)
        except Exception: pass
    return raw.decode("gbk", "replace")

def split_ternary(txt, qpos):          # 与 §7 提取脚本同一份实现
    i = txt.find("?", qpos)
    if i < 0: return None
    j, depth, instr, esc, colon, end = i + 1, 0, False, False, -1, -1
    while j < len(txt):
        c = txt[j]
        if instr:
            if esc: esc = False
            elif c == "\\": esc = True
            elif c == '"': instr = False
        else:
            if   c == '"': instr = True
            elif c == "(": depth += 1
            elif c == ")":
                depth -= 1
                if depth < -4: return None          # !! 放宽到 -4, 否则长表达式会被误判失败
            elif c == ":" and depth == 0 and colon < 0: colon = j
            elif c == ";" and depth <= 0: end = j; break
        j += 1
    return (txt[i+1:colon], txt[colon+1:end]) if colon >= 0 and end >= 0 else None

L = io.open("modules/mod-zh-base/CONVENTIONS.md", encoding="utf-8").read().split("\n")
s = [i for i, l in enumerate(L, 1) if l.startswith("### §4.5")][0]
e = [i for i, l in enumerate(L, 1) if l.startswith("### §4.6")][0]
ok, bad = 0, []
for l in L[s:e]:
    if not l.startswith("|"): continue
    cells = [c.strip() for c in l.strip("|").split("|")]
    if len(cells) != 3 or cells[0].startswith("---") or cells[0] == "中文表名": continue
    cn, en, loc = (c.strip("`") for c in cells)
    rel, ln = loc.rsplit(":", 1); ln = int(ln)
    p = "xiaohuaiazcore/src/server/scripts/Custom/" + rel
    if not os.path.exists(p): bad.append((cn, en, loc, "文件不存在")); continue
    txt = dec(p)
    cands = [m for m in re.finditer("CONFIG_ZHCN_DB", txt)
             if txt[:m.start()].count("\n") + 1 <= ln + 2]
    if not cands: bad.append((cn, en, loc, "该行之前没有 CONFIG_ZHCN_DB")); continue
    r = split_ternary(txt, cands[-1].end())
    if not r: bad.append((cn, en, loc, "三元式切分失败")); continue
    cnside, enside = r
    if cn in cnside and en in enside: ok += 1
    else:
        w = []
        if cn not in cnside: w.append("? 侧缺中文名")
        if en not in enside: w.append(": 侧缺英文名")
        bad.append((cn, en, loc, "; ".join(w)))
print("§4.5 反向校验: 通过 %d / %d" % (ok, ok + len(bad)))
for x in bad: print("  ⚠️", x)
```

**判定"某条对照是否成立"的唯一标准**：旧核心源码里**同一个 `CONFIG_ZHCN_DB` 三元式**的
`?` 与 `:` 两侧。**只在一侧出现的表名不是对照关系** —— 它属于 §4.6（仅中文名）或 §4.7（仅英文名）。

**§4.6 也要做交叉检查**：§4.6 里的中文名**不应**出现在 §4.5 的中文列（否则说明它其实有英文对照）：

```python
s6 = [i for i, l in enumerate(L, 1) if l.startswith("### §4.6")][0]
e6 = [i for i, l in enumerate(L, 1) if l.startswith("### §4.7")][0]
pairs = {c[0].strip("`") for l in L[s:e] if l.startswith("|")
         for c in [[x.strip() for x in l.strip("|").split("|")]]
         if len(c) == 3 and not c[0].startswith("---") and c[0] != "中文表名"}
for l in L[s6:e6]:
    if not l.startswith("|"): continue
    c = [x.strip() for x in l.strip("|").split("|")]
    if len(c) != 3 or c[0].startswith("---") or c[0] == "中文表名": continue
    if c[0].strip("`") in pairs: print("  ❌ 与 §4.5 冲突:", c[0])
```

**实测记录**：按"窗口法"只过 97/98（`SpellMod.cpp:72` 的英文名在 `:92`，跨 21 行）；
换成"三元式范围法"后 **98/98 全过**。⇒ **不要用窗口法**。

---

## 修订记录

| 日期 | 变更 |
|------|------|
| 2026-12-21 | **补录"模块依赖图"章节**（置于 §0 后、§1 前，无编号，不占用历史编号体系）。基于 238 个源文件的真实 `#include` 扫描：三层无环依赖（业务层 → framework → base），跨领域例外仅 chars→items 与 pvp→instance 两条，均有记录与降级。同步清理历史工具失效引用（见顶部说明）。 |
| 2026-09-18 | **重建本文件**（此前丢失 / 未落盘）。§4.5 机器提取 **98 组**，§4.6 仅中文名 **12 张**，§4.7 仅英文名 **71 张**（其中已确认沿用英文名 **6 张**），§4.8 改名迁移 **32 条**。章节编号刻意与历史引用对齐（§1.1 / §2.4 / §3 / §4 / §4.1 / §4.3）。 |
| 2026-09-21 | **序位 64 PvP（区域 PVP）落地**，表 `_属性调整_区域` 经回源码核对确认属 **§4.5 双分支类**（旧 `PvP.cpp:18` 的 `CONFIG_ZHCN_DB ? ... FROM _属性调整_区域 : ... FROM _pvp`）⇒ 中文分支即线上表名、零迁移。⚠️ §4.5 表内那一行**不需要修改** —— 该表第三列是"**旧核心出处**"，不是迁移落点（落点写在 `mod-zh-pvp/features.txt`）。§4.6 只收"仅中文名"的表，故本序位**不往 §4.6 加行**（加了会与 §7.1 的 §4.5↔§4.6 交叉检查冲突）。 |

**重建的细节（表格放不下的部分）**

- **§4.5 另有 1 条经反向校验后改判**：`_属性调整_职业` 被手工补录成 `_attribute_class` 的对照，
  但旧核心里 `_attribute_class` **一次都没出现**（全仓命中 0）⇒ 改判为"仅中文名"并入 §4.6。
- **§4.5 已做过一次反向校验**：把表里每一行拿回旧核心源码，定位到该行之前最近的
  `CONFIG_ZHCN_DB`、用 `split_ternary` 切出两侧，要求"中文名 ∈ `?` 侧 **且** 英文名 ∈ `:` 侧"，
  **98/98 通过**；§4.6 与 §4.5 的交叉检查也通过（12 张无冲突）。校验脚本见 §7.1。
- ⚠️ **改动 §4.5 后必须重跑 §7.1** —— 第一版用"±15 行窗口法"只过 97/98
  （`SpellMod.cpp:72` 的英文名在 `:92`，跨 21 行），窗口法不可靠。

