#include "SqlBootstrap.h"

#include <cctype>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <set>

#include <boost/dll.hpp>

#include "BuiltInConfig.h"
#include "Config.h"
#include "DatabaseEnv.h"
#include "ItemsBootstrapDDL.h"
#include "Log.h"
#include "ScriptMgr.h"

// ==================================================================================================
// SQL 自检自建 —— 核心钩子接入 (mod-zh-items 基础设施)
//
//   钩子: WORLDHOOK_ON_LOAD_CUSTOM_DATABASE_TABLE(自管表装载窗口)
//   ⚠️ 注册顺序红线: 必须在 mod-zh-items/src/ScriptLoader.cpp 的 Addmod_zh_itemsScripts() 里
//      **最先**调用 AddSC_zh_items_sqlbootstrap()(CALL_ENABLED_HOOKS 按注册顺序遍历),
//      否则 ItemMod 等功能的 Load 先跑, 撞缺表 [1146] ⇒ ABORT() 直接终止进程。
// ==================================================================================================

std::vector<std::string> SplitSqlStatements(std::string const& content)
{
    std::vector<std::string> statements;
    std::string current;

    bool inString = false;
    for (std::size_t i = 0; i < content.size(); ++i)
    {
        char c = content[i];

        if (inString)
        {
            current += c;
            // 反斜杠转义(MySQL 默认) 与 单引号双写转义, 两者都不结束字符串
            if (c == '\\' && i + 1 < content.size())
            {
                current += content[++i];
            }
            else if (c == '\'')
            {
                if (i + 1 < content.size() && content[i + 1] == '\'')
                    current += content[++i];
                else
                    inString = false;
            }
            continue;
        }

        // '--' 行注释: 剔除到行尾
        if (c == '-' && i + 1 < content.size() && content[i + 1] == '-')
        {
            while (i < content.size() && content[i] != '\n')
                ++i;
            current += '\n';
            continue;
        }

        if (c == '\'')
        {
            inString = true;
            current += c;
            continue;
        }

        if (c == ';')
        {
            if (!current.empty())
                statements.push_back(current);
            current.clear();
            continue;
        }

        current += c;
    }

    if (!current.empty())
        statements.push_back(current);

    return statements;
}

std::vector<std::string> ExtractCreateTableNames(std::vector<std::string> const& statements)
{
    std::vector<std::string> names;

    auto isSpace = [](char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; };
    auto ieq = [](char a, char b) { return std::tolower(static_cast<unsigned char>(a)) == b; };

    for (std::string const& stmt : statements)
    {
        // 大小写不敏感找 "create table"
        for (std::size_t i = 0; i + 12 < stmt.size(); ++i)
        {
            if (!ieq(stmt[i], 'c') || !ieq(stmt[i + 1], 'r') || !ieq(stmt[i + 2], 'e')
                || !ieq(stmt[i + 3], 'a') || !ieq(stmt[i + 4], 't') || !ieq(stmt[i + 5], 'e')
                || !isSpace(stmt[i + 6]))
                continue;

            std::size_t j = i + 7;
            while (j < stmt.size() && isSpace(stmt[j]))
                ++j;

            // 关键字匹配: 大小写不敏感, 且要求词边界(避免 "tables" / "ifx" 之类误判)
            auto word = [&](std::size_t& pos, char const* keyword)
            {
                std::size_t len = std::strlen(keyword);
                for (std::size_t k = 0; k < len; ++k)
                {
                    if (pos + k >= stmt.size() || !ieq(stmt[pos + k], keyword[k]))
                        return false;
                }

                std::size_t const after = pos + len;
                if (after < stmt.size())
                {
                    // 反引号可紧随关键字(CREATE TABLE`t`), 不算粘连
                    char const c = stmt[after];
                    if (std::isalnum(static_cast<unsigned char>(c)) || c == '_')
                        return false;
                }

                pos = after;
                return true;
            };

            auto skipSpace = [&](std::size_t& pos)
            {
                while (pos < stmt.size() && isSpace(stmt[pos]))
                    ++pos;
            };

            // ⚠️ MySQL 语法是 CREATE [TEMPORARY] TABLE [IF NOT EXISTS] tbl_name ——
            //    "IF" 在 "TABLE" **之后**。此前把 IF NOT EXISTS 写在 TABLE 之前匹配,
            //    必然失配, 随后把紧跟 TABLE 的 "IF" 当成了表名(出现 "建表 `IF` 失败")。
            std::size_t pos = j;
            if (word(pos, "temporary"))
                skipSpace(pos);

            if (!word(pos, "table"))
                continue;
            skipSpace(pos);

            // 可选前缀: IF NOT EXISTS (整体匹配成功才跳过, 否则回退到表名位置)
            {
                std::size_t probe = pos;
                if (word(probe, "if"))
                {
                    skipSpace(probe);
                    if (word(probe, "not"))
                    {
                        skipSpace(probe);
                        if (word(probe, "exists"))
                        {
                            pos = probe;
                            skipSpace(pos);
                        }
                    }
                }
            }

            if (pos >= stmt.size())
                continue;

            if (stmt[pos] == '`')
            {
                std::size_t end = stmt.find('`', pos + 1);
                if (end != std::string::npos && end > pos + 1)
                    names.push_back(stmt.substr(pos + 1, end - pos - 1));
            }
            else // 无反引号形式: 取到空白或 '(' 为止
            {
                std::size_t end = pos;
                while (end < stmt.size() && !isSpace(stmt[end]) && stmt[end] != '(')
                    ++end;
                if (end > pos)
                    names.push_back(stmt.substr(pos, end - pos));
            }
            break;
        }
    }

    return names;
}

namespace
{
    // 在给定起始目录及其各上级目录(最多 10 级)中查找 <relative>
    std::string SearchUpwards(std::string const& relative, std::filesystem::path const& start)
    {
        std::error_code ec;
        std::filesystem::path cur = start;
        for (int depth = 0; depth < 10 && !ec; ++depth)
        {
            std::filesystem::path p = cur / relative;
            if (std::filesystem::is_regular_file(p, ec))
                return p.generic_string();
            std::filesystem::path parent = cur.parent_path();
            if (parent == cur)
                break;
            cur = parent;
        }
        return {};
    }

    // 定位模块 SQL 文件(世界库/角色库共用)
    std::string FindSqlFile(std::string const& relative)
    {
        // 1) 与核心 DBUpdater 完全同源: BuiltInConfig 优先取 conf 里的 SourceDirectory,
        //    conf 留空则回落到**编译期**的 CMAKE_SOURCE_DIR(绝对路径)。
        //    ⚠️ 不能直接用 sConfigMgr->GetOption("SourceDirectory", "..") —— 该配置项存在但
        //    值为空时返回 "", 拼出来的相对路径按 CWD 解析必然失败, 而本项目的源码树
        //    (azerothcore-wotlk/) 并不在 exe 的父目录链上(bulid/bin/Debug → bulid → 根),
        //    向上搜索永远够不到。2026-11-30 角色库建表失败就是踩的这个坑。
        {
            std::error_code ec;
            std::filesystem::path const p =
                std::filesystem::path(BuiltInConfig::GetSourceDirectory()) / relative;
            if (std::filesystem::is_regular_file(p, ec))
                return p.generic_string();
        }

        // 2) 可执行文件所在目录逐级向上找 —— 覆盖部署机把 SQL 平铺在 exe 上层的情况。
        //    (boost::dll 核心已有使用先例: OpenSSLCrypto.cpp / mmaps_generator。
        //     注意: 返回 boost::filesystem::path, 须先 .string() 转成 std:: 路径 —— MSVC 下两种
        //     path 不隐式互转, PathCommon.h 同款处理。)
        std::filesystem::path const exeDir(boost::dll::program_location().parent_path().string());
        if (std::string found = SearchUpwards(relative, exeDir); !found.empty())
            return found;

        // 3) CWD 逐级向上找(兜底)
        return SearchUpwards(relative, std::filesystem::current_path());
    }

    // ⚠️ 世界库与角色库可能是**不同 MySQL 实例**, 存在性必须用各自的连接池查,
    //    不能共用一条连接(否则信息库查错实例, 结论全反)。
    template <typename Pool>
    bool TableExists(Pool& db, std::string const& tableName)
    {
        QueryResult result = db.Query(Acore::StringFormat(
            "SELECT 1 FROM information_schema.tables WHERE table_schema = DATABASE() AND table_name = '{}'",
            tableName));
        return result != nullptr;
    }

    bool ReadWholeFile(std::string const& path, std::string& content)
    {
        std::ifstream in(path, std::ios::binary);
        if (!in)
            return false;
        content.assign((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        return true;
    }
}

namespace
{
    // 一个连接池的自检自建: 读 .sql(或内嵌兜底) -> 只重放 CREATE TABLE -> 复查
    template <typename Pool>
    void BootstrapDatabase(Pool& db, char const* relative, std::string const& embedded, char const* label)
    {
    // ---- 1. 取 DDL 来源: .sql 文件(权威, 永远最新)优先, 找不到则内嵌 DDL 兜底 ----
    std::string content;
    std::string source;

    std::string const file = FindSqlFile(relative);
    if (!file.empty())
    {
        if (ReadWholeFile(file, content))
            source = file;
        else
            LOG_ERROR("modules.mod-zh-items", "SqlBootstrap[{}]: 文件存在但无法读取: {}", label, file);
    }

    if (content.empty())
    {
        if (embedded.empty())
        {
            // 没有内嵌兜底的库(角色库): 宁可明确报错, 也不静默放过 —— 起服后撞 [1146] 是 ABORT。
            LOG_ERROR("modules.mod-zh-items",
                "SqlBootstrap[{}]: 未找到/无法读取 {} 且无内嵌 DDL 兜底 —— 该库自管表无法自建, "
                "起服后撞缺表会 ABORT。请确认该 SQL 位于 data/sql/db-*（worldserver 启动自动应用），或手工导入该文件。", label, relative);
            return;
        }

        LOG_WARN("modules.mod-zh-items",
            "SqlBootstrap[{}]: 未找到/无法读取 {} —— 改用编译期内嵌 DDL 建表。"
            "内副本可能落后于最新表结构, 稳定后建议: 在 worldserver.conf 配 SourceDirectory 指向源码根目录,"
            "或确认该 SQL 位于 data/sql/db-* 后重启 worldserver 让核心自动应用", label, relative);
        content = embedded;
        source = "<内嵌 DDL>";
    }

    // ⚠️ 只重放 CREATE TABLE 语句: .sql 里的 SET @var / PREPARE / EXECUTE 是列级迁移守卫,
    //    依赖会话变量与同一连接 —— 经 DirectExecute 连接池执行语义不成立(PREPARE 与 EXECUTE
    //    可能落在不同同步连接上), 列级迁移由核心数据库更新器（MODULE 更新）应用。
    std::vector<std::string> const statements = SplitSqlStatements(content);
    std::vector<std::string> createStatements;
    std::vector<std::string> tables;

    for (std::string const& stmt : statements)
    {
        // 首词大小写不敏感比对 "CREATE"
        std::size_t first = stmt.find_first_not_of(" \t\r\n");
        if (first == std::string::npos)
            continue;

        char const* keyword = "create";
        bool isCreate = true;
        for (std::size_t k = 0; keyword[k]; ++k)
        {
            if (first + k >= stmt.size()
                || std::tolower(static_cast<unsigned char>(stmt[first + k])) != keyword[k])
            {
                isCreate = false;
                break;
            }
        }

        if (!isCreate)
            continue;

        createStatements.push_back(stmt);
    }

    tables = ExtractCreateTableNames(createStatements);
    if (tables.empty())
    {
        LOG_ERROR("modules.mod-zh-items", "SqlBootstrap[{}]: {} 中未解析出任何 CREATE TABLE, 放弃(文件被改坏?)", label, source);
        return;
    }

    // ---- 1b. 防御: 表名里出现 SQL 关键字 = 解析器跟不上语句形态 ----
    //   曾因 CREATE TABLE [IF NOT EXISTS] 被当成 CREATE [IF NOT EXISTS] TABLE, 把 "IF"
    //   当表名, 39 张表全被判"缺失", 最后刷屏 "建表 `IF` 失败 —— 检查数据库账号 CREATE 权限",
    //   把排查方向带偏到权限上。这里先把解析异常点出来, 不再伪装成权限问题。
    {
        uint32 suspicious = 0;
        for (std::string const& name : tables)
        {
            std::string upper;
            for (char c : name)
                upper += static_cast<char>(std::toupper(static_cast<unsigned char>(c)));

            if (upper == "IF" || upper == "NOT" || upper == "EXISTS" || upper == "TABLE")
                ++suspicious;
        }

        if (suspicious)
        {
            LOG_ERROR("modules.mod-zh-items",
                "SqlBootstrap[{}]: 表名解析异常 —— 解析结果中有 {} 个疑似 SQL 关键字(而非表名)。"
                "{} 的 CREATE TABLE 语句形态超出解析器预期(ExtractCreateTableNames), 建表已跳过; "
                "这**不是**数据库权限问题, 请修正解析器或改用反向 DDL。", label, suspicious, source);
            return;
        }
    }

    // ---- 2. 漂移检查(仅对有内嵌副本的库): 文件与内嵌 DDL 的表清单不一致则提醒重新生成 ----
    if (!file.empty() && !content.empty() && !embedded.empty())
    {
        std::set<std::string> const fileTables(tables.begin(), tables.end());
        std::vector<std::string> const embeddedStatements = SplitSqlStatements(embedded);
        std::vector<std::string> const embeddedNames = ExtractCreateTableNames(embeddedStatements);
        std::set<std::string> const embeddedTables(embeddedNames.begin(), embeddedNames.end());

        if (fileTables != embeddedTables)
            LOG_WARN("modules.mod-zh-items",
                "SqlBootstrap[{}]: {} 的表清单({} 张)与内嵌 DDL({} 张)不一致 —— .sql 已更新, "
                "请重新生成 ItemsBootstrapDDL.h(见该文件头注释)", label, source, fileTables.size(), embeddedTables.size());
    }

    // ---- 3. 全齐则跳过(避免每次起服空跑几十条 DDL) ----
    uint32 missing = 0;
    for (std::string const& name : tables)
        if (!TableExists(db, name))
            ++missing;

    if (!missing)
    {
        LOG_DEBUG("modules.mod-zh-items", "SqlBootstrap[{}]: {} 张表齐全, 跳过自检自建.", label, tables.size());
        return;
    }

    LOG_INFO("modules.mod-zh-items", "SqlBootstrap[{}]: 缺 {}/{} 张表(来源: {}) —— 重放 {} 份 CREATE TABLE(IF NOT EXISTS, 幂等).",
        label, missing, tables.size(), source, createStatements.size());

    // 整批重放: CREATE TABLE IF NOT EXISTS 对已存在的表是空操作, 不会触碰已有数据
    for (std::string const& stmt : createStatements)
        db.DirectExecute(stmt);

    // 复查: 仍有缺失 = DDL 权限问题, 明确报错(随后的 Load 撞到时日志里能立刻对上根因)
    uint32 stillMissing = 0;
    for (std::string const& name : tables)
        if (!TableExists(db, name))
        {
            LOG_ERROR("modules.mod-zh-items", "SqlBootstrap[{}]: 建表 `{}` 失败 —— 检查该库账号的 CREATE 权限", label, name);
            ++stillMissing;
        }

    if (!stillMissing)
        LOG_INFO("modules.mod-zh-items", "SqlBootstrap[{}]: {} 张表全部就绪.", label, tables.size());
    }
}

void ItemsSqlBootstrap::Bootstrap()
{
    // ---- 世界库: 39 张 _物品_ / _装备_ / _模板_ 配置表(有内嵌 DDL 兜底) ----
    BootstrapDatabase(WorldDatabase,
        "modules/mod-zh-items/data/sql/db-world/mod_zh_items_world.sql",
        ItemsBootstrapDDL::Join(), "世界库");

    // ---- 角色库: ItemMod(3) + 幻化(2) + 双甲(1) 共 6 张表 ----
    //   ⚠️ 为什么角色库也必须在这里建(2026-11-30 事故):
    //     ItemMod::Load -> NoPatchItem::LoadStateAll() 会 `SELECT ... FROM _物品_无补丁实例`,
    //     表缺失时核心 Database::Query 抛 [1146] 并直接 ABORT 整个进程, 不是"跳过"。
    //     本脚本在 ScriptLoader.cpp 里是**第一个**注册的 OnLoadCustomDatabaseTable,
    //     所以建表必然早于 ItemMod 的 Load —— 顺序不能破。
    //   角色库三份 SQL 没有内嵌 DDL 副本(表结构仍在演进, 双份必漂移):
    //     找不到文件时明确报错, 不做静默兜底。
    BootstrapDatabase(CharacterDatabase,
        "modules/mod-zh-items/data/sql/db-characters/mod_zh_items_characters_itemmod.sql",
        std::string(), "角色库/ItemMod");
    BootstrapDatabase(CharacterDatabase,
        "modules/mod-zh-items/data/sql/db-characters/mod_zh_items_characters_transmog.sql",
        std::string(), "角色库/Transmog");
    BootstrapDatabase(CharacterDatabase,
        "modules/mod-zh-items/data/sql/db-characters/mod_zh_items_characters_extraequipment.sql",
        std::string(), "角色库/ExtraEquipment");
}

class ItemsSqlBootstrap_WorldScript : public WorldScript
{
public:
    ItemsSqlBootstrap_WorldScript() : WorldScript("ItemsSqlBootstrap_WorldScript", {
        WORLDHOOK_ON_LOAD_CUSTOM_DATABASE_TABLE
    }) { }

    void OnLoadCustomDatabaseTable() override
    {
        sItemsSqlBootstrap->Bootstrap();
    }
};

void AddSC_zh_items_sqlbootstrap()
{
    new ItemsSqlBootstrap_WorldScript();
}
