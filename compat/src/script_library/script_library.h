// Native replacement for the game's script virtual machine plugin, Plug Ins/ScriptLibraryR.dll.
#pragma once

#include "../platform.h"

namespace bw1::script_library
{
// The plugin as a builtin module: LoadLibraryA(".\\Plug Ins\\ScriptLibraryR") resolves to it.
extern const BuiltinModule Module;
} // namespace bw1::script_library
