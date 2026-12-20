#include "MyString.h"

#include <cstdarg>
#include <cstdio>
#include <memory>
#include <mutex>

#include "DatabaseEnv.h"
#include "QueryResult.h"

void CoreString::Load()
{
    std::lock_guard<std::mutex> guard(_loadMutex);

    // 新表一创建就交给墓地持有(见 .h) —— `_active` 只是"当前是哪一份"的标记。
    // 旧表仍留在墓地 ⇒ 读者手上的 c_str() 永不被释放。
    // (墓地 vector 扩容只搬 unique_ptr, 不搬 TextTable 本体 ⇒ `_active` 指针始终稳定。)
    _graveyard.emplace_back(std::make_unique<TextTable>());
    TextTable* table = _graveyard.back().get();

    QueryResult result = WorldDatabase.Query("SELECT ID, 文本 FROM `__提示文本`");
    if (result)
    {
        do
        {
            Field* fields = result->Fetch();
            StringTemplate temp;
            temp.types = fields[0].Get<uint32>();
            temp.text = fields[1].Get<std::string>();
            table->push_back(std::move(temp));
        } while (result->NextRow());
    }

    // 表已填满, 一次性发布。release 与 GetText 的 acquire 配对
    // ⇒ 读者要么看到旧表(完整), 要么看到新表(完整), 绝不会看到半成品。
    // ⚠️ 查库失败(result 为空)时同样发布空表: 与旧核心"clear() 后 return"的等价行为一致。
    _active.store(table, std::memory_order_release);
}

const char* CoreString::Format(const char* format, ...)
{
    va_list ap;
    static char str[2048];
    va_start(ap, format);
    vsnprintf(str, 2048, format, ap);
    va_end(ap);
    return str;
}

const char* CoreString::GetText(CORE_STR_TYPES type)
{
    // 一次 acquire load 取当前表。该表在本进程内**永不被释放**(见 .h 的"墓地"),
    // 因此这里返回的 c_str() 在调用点使用期间始终有效 —— 全程无需持锁, 地图线程零阻塞。
    TextTable const* table = _active.load(std::memory_order_acquire);
    if (!table)
        return "";

    for (StringTemplate const& entry : *table)
    {
        if (type == entry.types)
            return entry.text.c_str();
    }

    return "";
}

void CoreString::Replace(std::string& s1, const std::string& s2, const std::string& s3)
{
    std::string::size_type pos = 0;
    std::string::size_type a = s2.size();
    std::string::size_type b = s3.size();
    while ((pos = s1.find(s2, pos)) != std::string::npos)
    {
        s1.replace(pos, a, s3);
        pos += b;
    }
}