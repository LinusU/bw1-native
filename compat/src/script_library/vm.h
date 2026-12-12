// The script virtual machine behind ScriptLibraryR.dll: tasks, stacks and the 31 opcodes. This
// file has no game or platform dependencies; the plugin's C entry points (exports.cpp) and the
// standalone test harness drive it through the Host interface.
//
// Behaviour follows the original x86 plugin (established from its disassembly), including its
// oddities: unsigned integer comparison and division, a silent 31 entry stack limit, divisions by
// zero that leave the dividend on the stack, and so on. Each place says where it differs from what
// one would expect.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

// Fatal, loud failure for states the original would not survive either (corrupt code, bad ids).
#ifndef BW1_VM_FATAL
#define BW1_VM_FATAL(what) BW1_UNIMPLEMENTED(what)
#endif

namespace bw1::script_library
{

// Types of values on the stack and in variables.
enum VMType : uint32_t
{
	kTypeNone = 0,
	kTypeInt = 1,
	kTypeFloat = 2,
	kTypeVector = 3, // one component of a vector; vectors are three values, x pushed first
	kTypeObject = 4,
	kTypeBoolean = 6,
};

enum Opcode : uint32_t
{
	kOpEnd = 0,
	kOpWait,
	kOpPush,
	kOpPop,
	kOpAdd,
	kOpCall,
	kOpMinus,
	kOpUminus,
	kOpTimes,
	kOpDivide,
	kOpModulus,
	kOpNot,
	kOpAnd,
	kOpOr,
	kOpEq,
	kOpNeq,
	kOpGeq,
	kOpLeq,
	kOpGt,
	kOpLt,
	kOpJump,
	kOpSleep,
	kOpExcept,
	kOpIntCast,
	kOpRun,
	kOpEndExcept,
	kOpRetExcept,
	kOpFailExcept,
	kOpBrkExcept,
	kOpSwap,
	kOpLine,
	kOpcodeCount,
};

// Return codes of the plugin API (LH_RETURN).
constexpr uint32_t kLhOk = 0;
constexpr uint32_t kLhFail = 2;
constexpr uint32_t kLhError = 3;

// A stack holds 31 values; the 32nd slot of the original's arrays is never used. Pushing onto a full
// stack drops the value and popping an empty stack yields 0, both silently.
constexpr uint32_t kStackCapacity = 31;

struct Stack
{
	uint32_t count = 0;
	uint32_t values[kStackCapacity + 1] = {};
	uint32_t types[kStackCapacity + 1] = {};
	uint32_t push_count = 0;
	uint32_t pop_count = 0;
};

struct Instruction // 20 bytes, as in the file
{
	uint32_t opcode;
	uint32_t mode;
	uint32_t type;
	uint32_t value;
	uint32_t line;
};
static_assert(sizeof(Instruction) == 20);

struct Variable
{
	uint32_t type = kTypeFloat;
	uint32_t value = 0;
	std::string name;
};

struct Script
{
	std::string name;
	std::string filename;
	uint32_t type = 0; // VMScriptType bit
	uint32_t variable_offset = 0;
	std::vector<std::string> variables; // local variable names
	uint32_t address = 0;
	uint32_t parameter_count = 0;
	uint32_t id = 0;
};

// The static part of a compiled script file (challenge.chl).
struct Program
{
	uint32_t version = 0;
	std::vector<std::string> variable_names;
	std::vector<Instruction> instructions;
	std::vector<uint32_t> autostart;
	std::vector<Script> scripts;
	std::vector<char> data; // string section; strings are referenced by byte offset
};

struct Task
{
	uint32_t id = 0;
	uint32_t script_id = 0;
	uint32_t ip = 0;
	uint32_t prev_ip = 0; // where to resume after an exception handler
	uint32_t waiting = 0; // id of the task a synchronous RUN waits for
	uint32_t variable_offset = 0;
	Stack stack;
	std::vector<Variable> locals;
	std::vector<uint32_t> handlers; // exception handler addresses, innermost last
	uint32_t handler_index = 0;
	uint32_t ticks = 1;
	bool in_handler = false;
	bool stop = false;
	bool yield = false;
	bool sleeping = false;
	bool dead = false; // removed from the VM while still executing
	const char* name = nullptr;     // owned by the Script
	const char* filename = nullptr; // owned by the Script
	uint32_t type = 0;
};

// What the VM needs from the game.
class Host
{
public:
	virtual ~Host() = default;
	// A CALL instruction. The host runs the game function, which pops and pushes on the VM stack.
	virtual void CallFunction(uint32_t function) = 0;
	// Object variables hold counted references to game objects.
	virtual void AddReference(uint32_t object) = 0;
	virtual void RemoveReference(uint32_t object) = 0;
	// A task is about to be removed (called before its object references are released).
	virtual void TaskEnded(uint32_t task) = 0;
};

class VM
{
public:
	explicit VM(Host* host) : host_(host) {}

	// --- program ------------------------------------------------------------------------------
	// Replaces the loaded program. Stops all running tasks first.
	void LoadProgram(Program&& program);
	const Program& program() const { return program_; }
	// Stops all tasks and unloads the program; the VM returns to its initial state.
	void Reboot();

	// --- stacks (the current stack is the running task's, or the main stack between tasks) -----
	void Push(uint32_t value, uint32_t type);
	// Returns 0 on an empty stack and then leaves *type untouched, as the original does.
	uint32_t Pop(uint32_t* type);
	Stack& main_stack() { return main_stack_; }
	Stack& current_stack() { return *current_stack_; }

	// --- tasks --------------------------------------------------------------------------------
	void LookIn(uint32_t script_type_mask);
	// Returns the task id, or 0 when the script does not exist or its type is not in the mask.
	uint32_t StartScript(const char* name, uint32_t type_mask);
	uint32_t StartScriptById(uint32_t script_id);
	uint32_t FindScript(const char* name) const; // script id or 0
	void AutoStart();
	uint32_t StopTask(uint32_t task_id); // kLhFail when there is no such task
	void StopAllTasks();
	void StopTasksOfType(uint32_t mask);
	template <class Check> void StopScripts(Check&& check) // check(name, filename) -> bool
	{
		std::vector<std::shared_ptr<Task>> snapshot = tasks_;
		for (const std::shared_ptr<Task>& task : snapshot)
		{
			if (!task->dead && check(task->name, task->filename))
			{
				StopTaskObject(task);
			}
		}
	}

	size_t task_count() const { return tasks_.size(); }
	const std::vector<std::shared_ptr<Task>>& tasks() const { return tasks_; }
	Task* FindTask(uint32_t id) const;
	Task* running_task() const { return running_task_; }
	uint32_t highest_task_id() const { return highest_task_id_; }
	uint32_t tick_count() const { return tick_count_; }
	uint32_t executed_instructions() const { return executed_instructions_; }
	// Silently ignored stack errors (popping an empty stack, pushing onto a full one), for diagnosis.
	uint32_t stack_underflows() const { return stack_underflows_; }
	uint32_t stack_overflows() const { return stack_overflows_; }

	// --- data ---------------------------------------------------------------------------------
	std::vector<Variable>& globals() { return globals_; }
	const Script* FindScriptByName(const char* name) const;
	const Script* FindScriptById(uint32_t id) const;
	const char* String(uint32_t offset) const;

	// --- state files (state.cpp) ----------------------------------------------------------------
	bool SaveState(FILE* file) const;
	bool RestoreState(FILE* file);

private:
	friend struct StateIO;

	using OpHandler = void (VM::*)(Task&, const Instruction&);
	static const OpHandler kOpHandlers[kOpcodeCount];

	void CpuLoop(const std::shared_ptr<Task>& task);
	std::shared_ptr<Task> NextTaskAfter(uint32_t id) const; // first task with a larger id
	void StopTaskObject(const std::shared_ptr<Task>& task);
	uint32_t StartTask(const Script* script);
	Variable& GetVariable(Task& task, uint32_t id);
	void ClearProgramData();

	uint32_t PopValue() { uint32_t type = kTypeNone; return Pop(&type); }
	float PopFloat();
	void PushFloat(float value, uint32_t type = kTypeFloat);
	void PushBool(bool value) { Push(value ? 1 : 0, kTypeBoolean); }

	void OpEnd(Task&, const Instruction&);
	void OpWait(Task&, const Instruction&);
	void OpPush(Task&, const Instruction&);
	void OpPop(Task&, const Instruction&);
	void OpAdd(Task&, const Instruction&);
	void OpCall(Task&, const Instruction&);
	void OpMinus(Task&, const Instruction&);
	void OpUminus(Task&, const Instruction&);
	void OpTimes(Task&, const Instruction&);
	void OpDivide(Task&, const Instruction&);
	void OpModulus(Task&, const Instruction&);
	void OpNot(Task&, const Instruction&);
	void OpAnd(Task&, const Instruction&);
	void OpOr(Task&, const Instruction&);
	void OpEq(Task&, const Instruction&);
	void OpNeq(Task&, const Instruction&);
	void OpGeq(Task&, const Instruction&);
	void OpLeq(Task&, const Instruction&);
	void OpGt(Task&, const Instruction&);
	void OpLt(Task&, const Instruction&);
	void OpJump(Task&, const Instruction&);
	void OpSleep(Task&, const Instruction&);
	void OpExcept(Task&, const Instruction&);
	void OpIntCast(Task&, const Instruction&);
	void OpRun(Task&, const Instruction&);
	void OpEndExcept(Task&, const Instruction&);
	void OpRetExcept(Task&, const Instruction&);
	void OpFailExcept(Task&, const Instruction&);
	void OpBrkExcept(Task&, const Instruction&);
	void OpSwap(Task&, const Instruction&);
	void OpLine(Task&, const Instruction&);

	Host* host_;
	Program program_;
	std::vector<Variable> globals_; // index 0 is the "Null variable"; script variable ids start at 1
	Stack main_stack_;
	Stack* current_stack_ = &main_stack_;
	std::vector<std::shared_ptr<Task>> tasks_; // ascending id, which is also creation order
	Task* running_task_ = nullptr;
	uint32_t highest_task_id_ = 0; // last task id handed out
	uint32_t tick_count_ = 0;      // LookIn passes since the program was loaded
	uint32_t executed_instructions_ = 0;
	uint32_t stack_underflows_ = 0;
	uint32_t stack_overflows_ = 0;
};

// File format (file_io.cpp). ReadProgram reads the static part only; the state section of a saved
// game is ignored. Both return false on failure.
bool ReadProgram(FILE* file, Program& program);
bool WriteProgram(FILE* file, const Program& program);

// Truncating float to int as the x87 _ftol does; out of range gives 0x80000000.
int32_t FloatToInt(float value);

} // namespace bw1::script_library
