// The C entry points of ScriptLibraryR.dll, as the game's ScriptDLL (Black/ScriptDLL.cpp) looks them
// up with GetProcAddress, implemented on the VM in vm.cpp. The first argument of most functions is
// the LHTransport the original uses to talk to the game; nothing here needs it.
#include <cstdarg>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include <Black/ScriptFunctionTable.h>

#include "../platform.h"
#include "script_library.h"
#include "vm.h"

namespace bw1::script_library
{
namespace
{
using LibraryEnd = void*;
using EventCallback = void (*)(unsigned long);
using ErrorCallback = void (*)(int code, char* message);
using VariableCallback = void (*)(const char* name, uint32_t type, float value);
using ScriptCheck = bool (*)(const char* script_name, const char* filename);

constexpr uint32_t kScriptTypeScript = 1; // VMScriptType_Script

const char* const kOpcodeNames[kOpcodeCount] = {
    "END",  "WAIT",  "PUSH", "POP", "ADD", "CALL", "MINUS", "UMINUS", "TIMES",     "DIVIDE",    "MODULUS",
    "NOT",  "AND",   "OR",   "EQ",  "NEQ", "GEQ",  "LEQ",   "GT",     "LT",        "JUMP",      "SLEEP",
    "EXCEPT", "INTCAST", "RUN", "ENDEXCEPT", "RETEXCEPT", "FAILEXCEPT", "BRKEXCEPT", "SWAP", "LINE",
};

float AsFloat(uint32_t bits)
{
	float value;
	memcpy(&value, &bits, sizeof(value));
	return value;
}

// The game's function table is the VM's CALL target; this adapts it to the VM's Host interface.
class GameHost : public Host
{
public:
	VM* vm = nullptr;
	ScriptFunctionTable* table = nullptr;
	ErrorCallback error_callback = nullptr;
	EventCallback start_call = nullptr;
	EventCallback end_call = nullptr;
	void (*debug_callback)() = nullptr;
	EventCallback end_task = nullptr;
	void (*add_reference)() = nullptr;    // the game's ADD_REFERENCE and REMOVE_REFERENCE functions,
	void (*remove_reference)() = nullptr; // which pop an object from the VM stack

	void CallFunction(uint32_t id) override
	{
		if (table == nullptr || id == 0 || id >= SCRIPT_FUNCTION_COUNT)
		{
			return; // silently ignored, as in the original
		}
		const ScriptFunctionTable& function = table[id];
		if (function.Handler != nullptr)
		{
			vm->current_stack().push_count = 0;
			vm->current_stack().pop_count = 0;
			if (start_call != nullptr)
			{
				start_call(id);
			}
			const bool log = ScriptLogEnabled();
			char arguments[160] = "";
			if (log)
			{
				FormatValues(function.ArgCount, arguments, sizeof(arguments));
			}
			function.Handler();
			if (log)
			{
				LogCall(function, arguments);
			}
			if (end_call != nullptr)
			{
				end_call(id);
			}
			return;
		}
		// A function the game does not implement: consume its arguments and answer with zeros.
		for (uint32_t i = 0; i < function.ArgCount; i++)
		{
			vm->Pop(nullptr);
		}
		for (uint32_t i = 0; i < function.ReturnCount; i++)
		{
			vm->Push(0, kTypeFloat);
		}
	}

	static bool ScriptLogEnabled()
	{
		static const bool enabled = getenv("BW1_SCRIPT_LOG") != nullptr;
		return enabled;
	}

	// Formats the topmost values of the running task's stack, the last one being on top.
	void FormatValues(uint32_t wanted, char* out, size_t size) const
	{
		const Stack& stack = vm->current_stack();
		size_t used = 0;
		out[0] = '\0';
		const uint32_t count = wanted < stack.count ? wanted : stack.count;
		for (uint32_t i = stack.count - count; i < stack.count && used + 1 < size; i++)
		{
			const bool is_float = stack.types[i] == kTypeFloat || stack.types[i] == kTypeVector;
			const int written = is_float ? snprintf(out + used, size - used, " %g", AsFloat(stack.values[i]))
			                             : snprintf(out + used, size - used, " %d", static_cast<int>(stack.values[i]));
			if (written < 0)
			{
				break;
			}
			used += static_cast<size_t>(written);
		}
	}

	// One line per game function a script calls; the results are the values left on the stack.
	void LogCall(const ScriptFunctionTable& function, const char* arguments) const
	{
		const Task* task = vm->running_task();
		char results[96];
		FormatValues(function.ReturnCount, results, sizeof(results));
		static const std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
		const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
		fprintf(stderr, "[script] %.2f #%u t%u %s ip %u: %s(%s ) ->%s\n", seconds, vm->tick_count(), task != nullptr ? task->id : 0,
		        task != nullptr ? task->name : "-", task != nullptr ? task->ip : 0, function.Name, arguments, results);
	}

	void AddReference(uint32_t object) override { CallReference(add_reference, object); }
	void RemoveReference(uint32_t object) override { CallReference(remove_reference, object); }

	void TaskEnded(uint32_t task) override
	{
		if (end_task != nullptr)
		{
			end_task(task);
		}
	}

private:
	void CallReference(void (*function)(), uint32_t object)
	{
		if (object != 0 && function != nullptr)
		{
			vm->Push(object, kTypeObject);
			function();
		}
	}
};

struct Plugin
{
	GameHost host;
	VM vm{&host};
	Plugin() { host.vm = &vm; }
};

Plugin& P()
{
	static Plugin plugin;
	return plugin;
}

VM& V()
{
	return P().vm;
}

FILE* OpenFile(const char* path, const char* mode)
{
	if (path == nullptr)
	{
		return nullptr;
	}
	return fopen(bw1::TranslatePath(path).c_str(), mode);
}

// DLL_GETTIME, the one game function the plugin implements itself: the game time in seconds, as the
// number of LookIn passes times a tenth.
void GetTime()
{
	VM& vm = V();
	float seconds = static_cast<float>(static_cast<double>(vm.tick_count()) * static_cast<double>(0.1f));
	uint32_t bits;
	memcpy(&bits, &seconds, sizeof(bits));
	vm.Push(bits, kTypeFloat);
}

const Instruction* CurrentInstruction()
{
	const Task* task = V().running_task();
	if (task == nullptr || task->ip >= V().program().instructions.size())
	{
		return nullptr;
	}
	return &V().program().instructions[task->ip];
}

// --- exported functions ---------------------------------------------------------------------------

// The game declares Initialise and LookIn as variadic (LHDLL::_initialise, _lookin), which on arm64
// passes every argument after the first on the stack, so they have to be read with va_arg.
//   Initialise(library_end, ScriptFunctionTable* table, error_callback, start_call, end_call,
//              debug_callback, end_task)
uint32_t Initialise(LibraryEnd library_end, ...)
{
	va_list args;
	va_start(args, library_end);
	ScriptFunctionTable* table = va_arg(args, ScriptFunctionTable*);
	ErrorCallback error_callback = va_arg(args, ErrorCallback);
	EventCallback start_call = va_arg(args, EventCallback);
	EventCallback end_call = va_arg(args, EventCallback);
	void (*debug_callback)() = va_arg(args, void (*)());
	EventCallback end_task = va_arg(args, EventCallback);
	va_end(args);
	Plugin& plugin = P();
	GameHost& host = plugin.host;
	host.table = table;
	host.error_callback = error_callback;
	host.start_call = start_call;
	host.end_call = end_call;
	host.debug_callback = debug_callback;
	host.end_task = end_task;
	host.add_reference = nullptr;
	host.remove_reference = nullptr;
	if (table != nullptr)
	{
		bool found_time = false;
		for (uint32_t i = 0; i < SCRIPT_FUNCTION_COUNT; i++)
		{
			const char* name = table[i].Name;
			if (strcmp(name, "DLL_GETTIME") == 0 && table[i].Handler == nullptr)
			{
				table[i].Handler = GetTime;
				found_time = true;
			}
			else if (strcmp(name, "ADD_REFERENCE") == 0)
			{
				host.add_reference = table[i].Handler;
			}
			else if (strcmp(name, "REMOVE_REFERENCE") == 0)
			{
				host.remove_reference = table[i].Handler;
			}
		}
		if (!found_time)
		{
			BW1_UNIMPLEMENTED("script function table has no DLL_GETTIME entry for the plugin to implement");
		}
	}
	plugin.vm.Reboot();
	return kLhOk;
}

uint32_t UnInitialise(LibraryEnd)
{
	V().Reboot();
	return kLhOk;
}

uint32_t LookIn(LibraryEnd library_end, ...)
{
	va_list args;
	va_start(args, library_end);
	uint32_t script_type_mask = va_arg(args, uint32_t);
	va_end(args);
	V().LookIn(script_type_mask);
	return kLhOk;
}

uint32_t ParseFile(LibraryEnd, const char*, const char*)
{
	// The text script compiler. The shipped game only ever loads compiled scripts (challenge.chl).
	BW1_UNIMPLEMENTED("script text compiler (ParseFile)");
}

uint32_t ParsedFile(const char*)
{
	return 0;
}

uint32_t StartScript(LibraryEnd, const char* name, uint32_t type)
{
	return V().StartScript(name, type);
}

uint32_t FindScript(LibraryEnd, const char* name)
{
	return V().FindScript(name);
}

uint32_t AutoStart(LibraryEnd)
{
	V().AutoStart();
	return kLhOk;
}

uint32_t StopTask(LibraryEnd, uint32_t task)
{
	return V().StopTask(task);
}

void StopAllTasks(LibraryEnd)
{
	V().StopAllTasks();
}

void StopTasksOfType(LibraryEnd, uint32_t type)
{
	V().StopTasksOfType(type);
}

void StopScripts(LibraryEnd, ScriptCheck check)
{
	V().StopScripts([check](const char* name, const char* filename) { return check(name, filename); });
}

uint32_t LoadBinary(LibraryEnd, const char* path)
{
	FILE* file = OpenFile(path, "rb");
	if (file == nullptr)
	{
		return kLhFail;
	}
	Program program;
	bool ok = ReadProgram(file, program);
	fclose(file);
	if (!ok)
	{
		return kLhFail;
	}
	V().LoadProgram(std::move(program));
	return kLhOk;
}

uint32_t SaveBinary(LibraryEnd, const char* path)
{
	FILE* file = OpenFile(path, "wb");
	if (file == nullptr)
	{
		return kLhFail;
	}
	bool ok = WriteProgram(file, V().program());
	fclose(file);
	return ok ? kLhOk : kLhFail;
}

uint32_t SaveState(LibraryEnd, const char* path)
{
	FILE* file = OpenFile(path, "wb");
	if (file == nullptr)
	{
		return kLhFail;
	}
	bool ok = V().SaveState(file);
	fclose(file);
	return ok ? kLhOk : kLhFail;
}

uint32_t RestoreState(LibraryEnd, const char* path)
{
	FILE* file = OpenFile(path, "rb");
	if (file == nullptr)
	{
		return kLhFail;
	}
	bool ok = V().RestoreState(file);
	fclose(file);
	return ok ? kLhOk : kLhFail;
}

uint32_t Reboot(LibraryEnd)
{
	V().Reboot();
	return kLhOk;
}

// The VM stack, for the game functions the scripts CALL. Values are 32 bits wide; the game passes
// them in a pointer.
void PUSH(void* value, uint32_t type)
{
	V().Push(static_cast<uint32_t>(reinterpret_cast<uintptr_t>(value)), type);
}

uint32_t POP(uint32_t* type)
{
	return V().Pop(type);
}

char* STRING(unsigned long index)
{
	return const_cast<char*>(V().String(static_cast<uint32_t>(index)));
}

// --- introspection (debugger and error messages) -----------------------------------------------------

uint32_t NumTasks(LibraryEnd)
{
	return static_cast<uint32_t>(V().task_count());
}

uint32_t LineNumber(LibraryEnd)
{
	const Instruction* instruction = CurrentInstruction();
	return instruction != nullptr ? instruction->line : 0;
}

uint32_t TaskNumber(LibraryEnd)
{
	const Task* task = V().running_task();
	return task != nullptr ? task->id : 0;
}

char* TaskName(LibraryEnd)
{
	const Task* task = V().running_task();
	if (task == nullptr)
	{
		return const_cast<char*>("No Task");
	}
	return const_cast<char*>(task->name != nullptr ? task->name : "Unnamed Task");
}

char* TaskFilename(LibraryEnd)
{
	const Task* task = V().running_task();
	return const_cast<char*>(task != nullptr ? task->filename : "No Filename");
}

char* GetTaskName(LibraryEnd, uint32_t id)
{
	const Task* task = V().FindTask(id);
	return const_cast<char*>(task != nullptr ? task->name : "No Task Name");
}

// The original indexes the script list, not the task list, with its argument.
char* GetTaskFilename(LibraryEnd, uint32_t index)
{
	const std::vector<Script>& scripts = V().program().scripts;
	return index < scripts.size() ? const_cast<char*>(scripts[index].filename.c_str()) : nullptr;
}

uint32_t OpCode(LibraryEnd)
{
	const Instruction* instruction = CurrentInstruction();
	return instruction != nullptr ? instruction->opcode : 0;
}

uint32_t Mode(LibraryEnd)
{
	const Instruction* instruction = CurrentInstruction();
	return instruction != nullptr ? instruction->mode : 1;
}

uint32_t Type(LibraryEnd)
{
	const Instruction* instruction = CurrentInstruction();
	return instruction != nullptr ? instruction->type : 1;
}

uint32_t Value(LibraryEnd)
{
	const Instruction* instruction = CurrentInstruction();
	return instruction != nullptr ? instruction->value : 0;
}

char* OpCodeName(LibraryEnd, uint32_t opcode)
{
	return const_cast<char*>(opcode < kOpcodeCount ? kOpcodeNames[opcode] : "UNKNOWN");
}

uint32_t GetCurrentScriptType(LibraryEnd)
{
	const Task* task = V().running_task();
	return task != nullptr ? task->type : kScriptTypeScript;
}

uint32_t GetScriptInstructionCount(LibraryEnd)
{
	return V().executed_instructions();
}

uint32_t GetScriptID(LibraryEnd)
{
	const Task* task = V().running_task();
	return task != nullptr ? task->script_id : 0;
}

uint32_t GetScriptType(LibraryEnd, unsigned long id)
{
	const Task* task = V().FindTask(static_cast<uint32_t>(id));
	return task != nullptr ? task->type : kScriptTypeScript;
}

uint32_t Version(LibraryEnd)
{
	return 7;
}

uint32_t CodeSize(LibraryEnd)
{
	return static_cast<uint32_t>(V().program().instructions.size());
}

void LoopTaskVariables(LibraryEnd, VariableCallback callback, uint32_t id)
{
	const Task* task = V().FindTask(id);
	if (task == nullptr)
	{
		return;
	}
	for (const Variable& variable : task->locals)
	{
		callback(variable.name.c_str(), variable.type, AsFloat(variable.value));
	}
}

void LoopGlobalVariables(LibraryEnd, VariableCallback callback)
{
	for (const Variable& variable : V().globals())
	{
		callback(variable.name.c_str(), variable.type, AsFloat(variable.value));
	}
}

uint32_t GetPreviousTask(LibraryEnd, uint32_t id)
{
	uint32_t previous = 0;
	for (const std::shared_ptr<Task>& task : V().tasks())
	{
		if (task->id == id)
		{
			return previous;
		}
		previous = task->id;
	}
	return 0;
}

uint32_t GetHighestRunningTask(LibraryEnd)
{
	return V().tasks().empty() ? 0 : V().tasks().back()->id;
}

// The first task after the given one, or the last task when there is none.
uint32_t GetNextTask(LibraryEnd library_end, uint32_t id)
{
	for (const std::shared_ptr<Task>& task : V().tasks())
	{
		if (task->id > id)
		{
			return task->id;
		}
	}
	return GetHighestRunningTask(library_end);
}

// The original answers with the highest task id handed out so far (not the id of the task it
// found) when a task of that name is running, and 0 otherwise.
uint32_t GetFirstRunningTaskId(LibraryEnd, const char* name)
{
	for (const std::shared_ptr<Task>& task : V().tasks())
	{
		if (strcmp(task->name, name) == 0)
		{
			return V().highest_task_id();
		}
	}
	return 0;
}

float GetGlobalVariableValue(LibraryEnd, const char* name)
{
	for (const Variable& variable : V().globals())
	{
		if (variable.name == name)
		{
			return AsFloat(variable.value);
		}
	}
	return 0.0f;
}

float GetLocalVariableValue(LibraryEnd, const char* script_name, const char* name)
{
	for (const std::shared_ptr<Task>& task : V().tasks())
	{
		if (strcmp(task->name, script_name) != 0)
		{
			continue;
		}
		for (const Variable& variable : task->locals)
		{
			if (variable.name == name)
			{
				return AsFloat(variable.value);
			}
		}
		return 0.0f;
	}
	return 0.0f;
}

#define EXPORT(name) {#name, reinterpret_cast<void*>(&name)}
const BuiltinExport kExports[] = {
    EXPORT(Initialise),
    EXPORT(UnInitialise),
    EXPORT(LookIn),
    EXPORT(ParseFile),
    EXPORT(ParsedFile),
    EXPORT(StartScript),
    EXPORT(FindScript),
    EXPORT(AutoStart),
    EXPORT(StopTask),
    EXPORT(StopAllTasks),
    EXPORT(StopTasksOfType),
    EXPORT(StopScripts),
    EXPORT(LoadBinary),
    EXPORT(SaveBinary),
    EXPORT(SaveState),
    EXPORT(RestoreState),
    EXPORT(Reboot),
    EXPORT(PUSH),
    EXPORT(POP),
    EXPORT(STRING),
    EXPORT(NumTasks),
    EXPORT(LineNumber),
    EXPORT(TaskNumber),
    EXPORT(TaskName),
    EXPORT(TaskFilename),
    EXPORT(GetTaskName),
    EXPORT(GetTaskFilename),
    EXPORT(OpCode),
    EXPORT(Mode),
    EXPORT(Type),
    EXPORT(Value),
    EXPORT(OpCodeName),
    EXPORT(GetCurrentScriptType),
    EXPORT(GetScriptInstructionCount),
    EXPORT(GetScriptID),
    EXPORT(GetScriptType),
    EXPORT(Version),
    EXPORT(CodeSize),
    EXPORT(LoopTaskVariables),
    EXPORT(LoopGlobalVariables),
    EXPORT(GetPreviousTask),
    EXPORT(GetNextTask),
    EXPORT(GetHighestRunningTask),
    EXPORT(GetFirstRunningTaskId),
    EXPORT(GetGlobalVariableValue),
    EXPORT(GetLocalVariableValue),
};
#undef EXPORT
} // namespace

const BuiltinModule Module = {"ScriptLibraryR", kExports, sizeof(kExports) / sizeof(kExports[0])};

} // namespace bw1::script_library
