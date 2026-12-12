// Reading and writing the script file format: the compiled program (challenge.chl) and, appended
// to it, the status of the VM (saved games).
//
//   "LHVM", u32 version (7)
//   u32 count, count NUL terminated global variable names
//   u32 count, count 20 byte instructions
//   u32 count, count u32 script ids to start automatically
//   u32 count, scripts: name\0, filename\0, u32 type, u32 variable offset, u32 count + local
//              variable names, u32 first instruction, u32 parameter count, u32 id
//   u32 size, size bytes of string data
//   status (saved games only): stack, global variable values, tasks, counters
#include <algorithm>
#include <cstring>

#include "vm.h"

namespace bw1::script_library
{

namespace
{
constexpr char kMagic[4] = {'L', 'H', 'V', 'M'};

class Reader
{
public:
	explicit Reader(FILE* file) : file_(file)
	{
		long position = ftell(file);
		fseek(file, 0, SEEK_END);
		long end = ftell(file);
		fseek(file, position, SEEK_SET);
		remaining_ = end > position ? static_cast<size_t>(end - position) : 0;
	}

	bool ok() const { return ok_; }
	size_t remaining() const { return remaining_; }
	bool at_end() const { return remaining_ == 0; }

	bool Bytes(void* out, size_t size)
	{
		if (!ok_ || size > remaining_ || fread(out, 1, size, file_) != size)
		{
			ok_ = false;
			return false;
		}
		remaining_ -= size;
		return true;
	}
	uint32_t U32()
	{
		uint32_t value = 0;
		Bytes(&value, sizeof(value));
		return value;
	}
	uint8_t U8()
	{
		uint8_t value = 0;
		Bytes(&value, sizeof(value));
		return value;
	}
	std::string String()
	{
		std::string result;
		for (;;)
		{
			uint8_t c = U8();
			if (!ok_ || c == 0)
			{
				break;
			}
			result.push_back(static_cast<char>(c));
		}
		return result;
	}
	// A count of items of at least item_size bytes each; fails when the file cannot hold that many.
	uint32_t Count(size_t item_size)
	{
		uint32_t count = U32();
		if (ok_ && static_cast<uint64_t>(count) * item_size > remaining_)
		{
			ok_ = false;
		}
		return ok_ ? count : 0;
	}

private:
	FILE* file_;
	size_t remaining_ = 0;
	bool ok_ = true;
};

class Writer
{
public:
	explicit Writer(FILE* file) : file_(file) {}
	bool ok() const { return ok_; }
	void Bytes(const void* data, size_t size)
	{
		if (size != 0 && fwrite(data, 1, size, file_) != size)
		{
			ok_ = false;
		}
	}
	void U32(uint32_t value) { Bytes(&value, sizeof(value)); }
	void U8(uint8_t value) { Bytes(&value, sizeof(value)); }
	void String(const std::string& value) { Bytes(value.c_str(), value.size() + 1); }

private:
	FILE* file_;
	bool ok_ = true;
};

void ReadStack(Reader& in, Stack& stack)
{
	uint32_t count = in.U32();
	stack.push_count = in.U32();
	stack.pop_count = in.U32();
	if (count > kStackCapacity)
	{
		in.Bytes(nullptr, ~size_t(0)); // invalid
		return;
	}
	stack.count = count;
	for (uint32_t i = 0; i < count; i++) stack.values[i] = in.U32();
	for (uint32_t i = 0; i < count; i++) stack.types[i] = in.U32();
}

void WriteStack(Writer& out, const Stack& stack)
{
	out.U32(stack.count);
	out.U32(stack.push_count);
	out.U32(stack.pop_count);
	for (uint32_t i = 0; i < stack.count; i++) out.U32(stack.values[i]);
	for (uint32_t i = 0; i < stack.count; i++) out.U32(stack.types[i]);
}

void ReadVariables(Reader& in, std::vector<Variable>& variables)
{
	uint32_t count = in.Count(6);
	variables.reserve(count);
	for (uint32_t i = 0; i < count && in.ok(); i++)
	{
		Variable variable;
		variable.type = in.U8();
		variable.value = in.U32();
		variable.name = in.String();
		variables.push_back(std::move(variable));
	}
}

void WriteVariables(Writer& out, const std::vector<Variable>& variables)
{
	out.U32(static_cast<uint32_t>(variables.size()));
	for (const Variable& variable : variables)
	{
		out.U8(static_cast<uint8_t>(variable.type));
		out.U32(variable.value);
		out.String(variable.name);
	}
}

bool ReadProgramBody(Reader& in, Program& program)
{
	char magic[4] = {};
	if (!in.Bytes(magic, 4) || memcmp(magic, kMagic, 4) != 0)
	{
		return false;
	}
	program.version = in.U32();

	uint32_t count = in.Count(1);
	for (uint32_t i = 0; i < count && in.ok(); i++) program.variable_names.push_back(in.String());

	count = in.Count(sizeof(Instruction));
	program.instructions.resize(count);
	if (count != 0)
	{
		in.Bytes(program.instructions.data(), count * sizeof(Instruction));
	}

	count = in.Count(4);
	for (uint32_t i = 0; i < count && in.ok(); i++) program.autostart.push_back(in.U32());

	count = in.Count(2 + 6 * 4);
	for (uint32_t i = 0; i < count && in.ok(); i++)
	{
		Script script;
		script.name = in.String();
		script.filename = in.String();
		script.type = in.U32();
		script.variable_offset = in.U32();
		uint32_t variables = in.Count(1);
		for (uint32_t j = 0; j < variables && in.ok(); j++) script.variables.push_back(in.String());
		script.address = in.U32();
		script.parameter_count = in.U32();
		script.id = in.U32();
		program.scripts.push_back(std::move(script));
	}

	count = in.Count(1);
	program.data.resize(count);
	if (count != 0)
	{
		in.Bytes(program.data.data(), count);
	}
	return in.ok();
}
} // namespace

bool ReadProgram(FILE* file, Program& program)
{
	Reader in(file);
	return ReadProgramBody(in, program);
}

bool WriteProgram(FILE* file, const Program& program)
{
	Writer out(file);
	out.Bytes(kMagic, 4);
	out.U32(program.version);
	out.U32(static_cast<uint32_t>(program.variable_names.size()));
	for (const std::string& name : program.variable_names) out.String(name);
	out.U32(static_cast<uint32_t>(program.instructions.size()));
	out.Bytes(program.instructions.data(), program.instructions.size() * sizeof(Instruction));
	out.U32(static_cast<uint32_t>(program.autostart.size()));
	for (uint32_t id : program.autostart) out.U32(id);
	out.U32(static_cast<uint32_t>(program.scripts.size()));
	for (const Script& script : program.scripts)
	{
		out.String(script.name);
		out.String(script.filename);
		out.U32(script.type);
		out.U32(script.variable_offset);
		out.U32(static_cast<uint32_t>(script.variables.size()));
		for (const std::string& name : script.variables) out.String(name);
		out.U32(script.address);
		out.U32(script.parameter_count);
		out.U32(script.id);
	}
	out.U32(static_cast<uint32_t>(program.data.size()));
	out.Bytes(program.data.data(), program.data.size());
	return out.ok();
}

// ---------------------------------------------------------------------------------------------
// Saved state
// ---------------------------------------------------------------------------------------------

bool VM::SaveState(FILE* file) const
{
	if (!WriteProgram(file, program_))
	{
		return false;
	}
	Writer out(file);
	WriteStack(out, main_stack_);
	WriteVariables(out, globals_);
	out.U32(static_cast<uint32_t>(tasks_.size()));
	for (const std::shared_ptr<Task>& task : tasks_)
	{
		WriteVariables(out, task->locals);
		out.U32(task->id);
		out.U32(task->ip);
		out.U32(task->prev_ip);
		out.U32(task->waiting);
		out.U32(task->variable_offset);
		out.U32(task->handler_index);
		out.U32(task->ticks);
		out.U32(task->script_id);
		out.U32(task->type);
		out.U8(task->in_handler);
		out.U8(task->stop);
		out.U8(task->yield);
		out.U8(task->sleeping);
		WriteStack(out, task->stack);
		out.U32(static_cast<uint32_t>(task->handlers.size()));
		for (uint32_t handler : task->handlers) out.U32(handler);
	}
	out.U32(tick_count_);
	out.U32(0); // line number: the VM does not track one
	out.U32(highest_task_id_);
	out.U32(static_cast<uint32_t>(program_.scripts.size()));
	out.U32(executed_instructions_);
	return out.ok();
}

bool VM::RestoreState(FILE* file)
{
	Reader in(file);
	Program program;
	if (!ReadProgramBody(in, program) || in.at_end())
	{
		return false; // unreadable, or a program without a state section
	}

	Stack main_stack;
	std::vector<Variable> globals;
	std::vector<std::shared_ptr<Task>> tasks;
	ReadStack(in, main_stack);
	ReadVariables(in, globals);
	uint32_t task_count = in.Count(10 * 4);
	for (uint32_t i = 0; i < task_count && in.ok(); i++)
	{
		auto task = std::make_shared<Task>();
		ReadVariables(in, task->locals);
		task->id = in.U32();
		task->ip = in.U32();
		task->prev_ip = in.U32();
		task->waiting = in.U32();
		task->variable_offset = in.U32();
		task->handler_index = in.U32();
		task->ticks = in.U32();
		task->script_id = in.U32();
		task->type = in.U32();
		task->in_handler = in.U8() != 0;
		task->stop = in.U8() != 0;
		task->yield = in.U8() != 0;
		task->sleeping = in.U8() != 0;
		ReadStack(in, task->stack);
		uint32_t handlers = in.Count(4);
		for (uint32_t j = 0; j < handlers && in.ok(); j++) task->handlers.push_back(in.U32());
		tasks.push_back(std::move(task));
	}
	uint32_t ticks = in.U32();
	in.U32(); // line number
	uint32_t highest_task = in.U32();
	in.U32(); // highest script id
	uint32_t executed = in.U32();
	if (!in.ok())
	{
		return false;
	}
	for (const std::shared_ptr<Task>& task : tasks)
	{
		if (task->script_id == 0 || task->script_id > program.scripts.size())
		{
			return false;
		}
	}

	StopAllTasks();
	program_ = std::move(program);
	for (const std::shared_ptr<Task>& task : tasks)
	{
		const Script& script = program_.scripts[task->script_id - 1];
		task->name = script.name.c_str();
		task->filename = script.filename.c_str();
	}
	std::sort(tasks.begin(), tasks.end(),
	          [](const std::shared_ptr<Task>& a, const std::shared_ptr<Task>& b) { return a->id < b->id; });
	tasks_ = std::move(tasks);
	globals_ = std::move(globals);
	main_stack_ = main_stack;
	current_stack_ = &main_stack_;
	running_task_ = nullptr;
	tick_count_ = ticks;
	highest_task_id_ = highest_task;
	executed_instructions_ = executed;
	return true;
}

} // namespace bw1::script_library
