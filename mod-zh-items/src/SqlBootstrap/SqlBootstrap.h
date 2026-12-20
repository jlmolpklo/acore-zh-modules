#ifndef ZHITEMS_SQLBOOTSTRAP_H__
#define ZHITEMS_SQLBOOTSTRAP_H__

#include <string>
#include <vector>

#include "Define.h"

// ==================================================================================================
// SQL 自检自建 (SqlBootstrap) —— mod-zh-items 基础设施 (部署零人工步骤)
//
// 目的: 编译完成后直接起 worldserver, 不跑任何导入脚本, 世界库缺表就自动补齐:
//   启动时解析本模块权威 DDL 文件 sql/base/mod_zh_items_world.sql, **只重放其中的 CREATE
//   TABLE 语句**(39 张, 全部 IF NOT EXISTS): 任一表缺失才整批重放 —— 已存在的表是空操作,
//   天然幂等, 绝不触碰已有数据/结构; 全齐则跳过。
//
// ⚠️ 为什么不重放整个文件: 文件里还有 SET @var/PREPARE/EXECUTE 形式的**列级迁移守卫**(196+78+17 条),
//   依赖会话变量与同一连接 —— 经 DirectExecute 连接池执行语义不成立(PREPARE 与 EXECUTE 可能
//   落在不同同步连接上)。列级迁移仍走 apps/import_module_sql.sh; 本功能只负责"建表"。
//
// 为什么读文件而不是把 39 份 DDL 内嵌进 C++: 表太多, 内嵌=双份维护必漂移。.sql 文件本身
//   就是唯一权威, C++ 侧只做"读取 + 语句切分 + 执行"。
//
// 文件定位(依次尝试, 纯运行时方案, 零构建配置):
//   1) SourceDirectory 配置项(与核心 DBUpdater 同源, 默认 "..")前缀查找;
//   2) 可执行文件所在目录逐级向上最多 10 级找 modules/mod-zh-items/...(取 exe 路径用
//      boost::dll::program_location, 核心已有使用先例) —— 覆盖 Windows 双击/服务运行时
//      CWD 不等于 exe 目录的场景, 构建产物在源码树内时必然命中;
//   3) CWD 逐级向上最多 10 级(兜底)。
//   文件不可用时回落到编译期内嵌 DDL(ItemsBootstrapDDL.h, 由 mod_zh_items_world.sql 生成,
//   39 张表)—— 保证起服必不因缺表 ABORT; 文件可用时自动比对两边表清单, 不一致 LOG_WARN
//   提醒重新生成内嵌副本。
//
// 语句切分: 逐字符扫描, 引号感知(单引号 + 反斜杠/双写转义) + '--' 行注释剔除, 按 ';' 切分
//   —— COMMENT '中文;含分号' 这类内容不会被误切。
//
// 范围(2026-11-30 扩展为双库):
//   - 世界库 mod_zh_items_world.sql       —— 39 张 _物品_/_装备_/_模板_ 配置表, 有内嵌 DDL 兜底;
//   - 角色库 itemmod / transmog / extraequipment 三份 —— 6 张表(_物品_解绑记录 / _物品_每日上限记录 /
//     _物品_无补丁实例 / _幻化 / _幻化套装 / _双甲), 无内嵌兜底(缺文件直接报错)。
//   ⚠️ 角色库必须在这里建: ItemMod::Load -> NoPatchItem::LoadStateAll() 会查 `_物品_无补丁实例`,
//      表缺失时核心抛 [1146] 直接 ABORT 进程(2026-11-30 线上事故), 不是跳过。
//   登录库仍走 apps/import_module_sql.sh(本钩子没有 LoginDatabase 需求)。
// ==================================================================================================
class ItemsSqlBootstrap
{
public:
    static ItemsSqlBootstrap* instance()
    {
        static ItemsSqlBootstrap instance;
        return &instance;
    }

    void Bootstrap();

private:
    ItemsSqlBootstrap() = default;
};

// 语句切分与表名提取(独立自由函数, 便于对照测试)
std::vector<std::string> SplitSqlStatements(std::string const& content);
std::vector<std::string> ExtractCreateTableNames(std::vector<std::string> const& statements);

#define sItemsSqlBootstrap ItemsSqlBootstrap::instance()

#endif // ZHITEMS_SQLBOOTSTRAP_H__
