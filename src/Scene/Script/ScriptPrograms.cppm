module;
#include "quickjs.h"

export module wescene.script:programs;

export namespace owe::script::programs
{
const char*  BootstrapSource();
JSModuleDef* LoadBuiltinModule(JSContext*, const char*, void*);
// true for a module owe provides itself (WEMath, WEVector, WEColor, in any case)
bool IsBuiltinModule(const char* module_name);
// Compiles `source` (of `length` bytes) as the ES module `module_name`; nullptr, with the exception pending, when it
// does not compile.
JSModuleDef* CompileModule(JSContext*, const char* module_name, const char* source, size_t length);
} // namespace owe::script::programs
