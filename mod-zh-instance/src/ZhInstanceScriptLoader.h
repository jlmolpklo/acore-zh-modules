#ifndef MODZH_INSTANCE_SCRIPTLOADER_H__
#define MODZH_INSTANCE_SCRIPTLOADER_H__

// modules/CMakeLists.txt 的 ConfigureScriptLoader 会按目录名生成 `Addmod_zh_instanceScripts()`
// 的调用(目录名 `mod-zh-instance` 的 `-` 换成 `_`), 定义在 src/ScriptLoader.cpp。
void Addmod_zh_instanceScripts();

#endif // MODZH_INSTANCE_SCRIPTLOADER_H__
