#include "vm.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace bw1::script_library
{

namespace
{
// Comparison of two floats the way the x87 FCOM leaves the condition flags (unordered sets both).
struct FloatCompare
{
	bool less;
	bool equal;
	bool unordered;
};

FloatCompare Compare(float a, float b)
{
	if (std::isnan(a) || std::isnan(b))
	{
		return {true, true, true};
	}
	return {a < b, a == b, false};
}

float AsFloat(uint32_t bits)
{
	float value;
	memcpy(&value, &bits, sizeof(value));
	return value;
}

uint32_t AsBits(float value)
{
	uint32_t bits;
	memcpy(&bits, &value, sizeof(bits));
	return bits;
}
} // namespace

int32_t FloatToInt(float value)
{
	if (std::isnan(value) || value >= 2147483648.0f || value < -2147483648.0f)
	{
		return INT32_MIN;
	}
	return static_cast<int32_t>(value);
}

const VM::OpHandler VM::kOpHandlers[kOpcodeCount] = {
    &VM::OpEnd,     &VM::OpWait,       &VM::OpPush,      &VM::OpPop,        &VM::OpAdd,       &VM::OpCall,
    &VM::OpMinus,   &VM::OpUminus,     &VM::OpTimes,     &VM::OpDivide,     &VM::OpModulus,   &VM::OpNot,
    &VM::OpAnd,     &VM::OpOr,         &VM::OpEq,        &VM::OpNeq,        &VM::OpGeq,       &VM::OpLeq,
    &VM::OpGt,      &VM::OpLt,         &VM::OpJump,      &VM::OpSleep,      &VM::OpExcept,    &VM::OpIntCast,
    &VM::OpRun,     &VM::OpEndExcept,  &VM::OpRetExcept, &VM::OpFailExcept, &VM::OpBrkExcept, &VM::OpSwap,
    &VM::OpLine,
};

// ---------------------------------------------------------------------------------------------
// Stacks
// ---------------------------------------------------------------------------------------------

void VM::Push(uint32_t value, uint32_t type)
{
	Stack& stack = *current_stack_;
	stack.push_count++;
	if (stack.count < kStackCapacity)
	{
		stack.values[stack.count] = value;
		stack.types[stack.count] = type;
		stack.count++;
	}
	else
	{
		stack_overflows_++;
#ifdef BW1_VM_TRACE
		fprintf(stderr, "stack overflow in task %s ip %u\n", running_task_ ? running_task_->name : "-", running_task_ ? running_task_->ip : 0);
#endif
	}
}

uint32_t VM::Pop(uint32_t* type)
{
	Stack& stack = *current_stack_;
	stack.pop_count++;
	if (stack.count == 0)
	{
		stack_underflows_++;
		return 0;
	}
	stack.count--;
	if (type != nullptr)
	{
		*type = stack.types[stack.count];
	}
	return stack.values[stack.count];
}

float VM::PopFloat()
{
	return AsFloat(PopValue());
}

void VM::PushFloat(float value, uint32_t type)
{
	Push(AsBits(value), type);
}

// ---------------------------------------------------------------------------------------------
// Program and data
// ---------------------------------------------------------------------------------------------

void VM::ClearProgramData()
{
	program_ = Program();
	globals_.clear();
}

void VM::LoadProgram(Program&& program)
{
	Reboot();
	program_ = std::move(program);
	globals_.clear();
	globals_.reserve(program_.variable_names.size() + 1);
	globals_.push_back(Variable{kTypeFloat, 0, "Null variable"});
	for (const std::string& name : program_.variable_names)
	{
		globals_.push_back(Variable{kTypeFloat, 0, name});
	}
}

void VM::Reboot()
{
	StopAllTasks();
	ClearProgramData();
	tick_count_ = 0;
	highest_task_id_ = 0;
	executed_instructions_ = 0;
	running_task_ = nullptr;
	main_stack_.pop_count += main_stack_.count;
	main_stack_.count = 0;
	current_stack_ = &main_stack_;
}

const Script* VM::FindScriptByName(const char* name) const
{
	for (const Script& script : program_.scripts)
	{
		if (script.name == name)
		{
			return &script;
		}
	}
	return nullptr;
}

const Script* VM::FindScriptById(uint32_t id) const
{
	if (id == 0 || id > program_.scripts.size())
	{
		return nullptr;
	}
	return &program_.scripts[id - 1];
}

const char* VM::String(uint32_t offset) const
{
	// Strings are NUL terminated inside the data section.
	if (offset >= program_.data.size() || memchr(program_.data.data() + offset, 0, program_.data.size() - offset) == nullptr)
	{
		return "";
	}
	return program_.data.data() + offset;
}

Task* VM::FindTask(uint32_t id) const
{
	auto it = std::lower_bound(tasks_.begin(), tasks_.end(), id,
	                           [](const std::shared_ptr<Task>& task, uint32_t value) { return task->id < value; });
	return (it != tasks_.end() && (*it)->id == id) ? it->get() : nullptr;
}

std::shared_ptr<Task> VM::NextTaskAfter(uint32_t id) const
{
	auto it = std::upper_bound(tasks_.begin(), tasks_.end(), id,
	                           [](uint32_t value, const std::shared_ptr<Task>& task) { return value < task->id; });
	return it != tasks_.end() ? *it : nullptr;
}

// ---------------------------------------------------------------------------------------------
// Tasks
// ---------------------------------------------------------------------------------------------

uint32_t VM::StartTask(const Script* script)
{
	if (script == nullptr)
	{
		return 0;
	}
	auto task = std::make_shared<Task>();
	task->id = ++highest_task_id_;
	task->ip = script->address;
	tasks_.push_back(task);

	// Parameters move from the caller's stack; the first one popped ends up at the bottom, so the
	// callee pops them in the order they were pushed.
	for (uint32_t i = 0; i < script->parameter_count; i++)
	{
		uint32_t type = kTypeNone;
		uint32_t value = Pop(&type);
		task->stack.push_count++;
		if (task->stack.count < kStackCapacity)
		{
			task->stack.values[task->stack.count] = value;
			task->stack.types[task->stack.count] = type;
			task->stack.count++;
		}
	}

	for (const std::string& name : script->variables)
	{
		task->locals.push_back(Variable{kTypeFloat, 0, name});
	}
	task->script_id = script->id;
	task->variable_offset = script->variable_offset;
	task->name = script->name.c_str();
	task->filename = script->filename.c_str();
	task->type = script->type;
	return task->id;
}

uint32_t VM::StartScript(const char* name, uint32_t type_mask)
{
	const Script* script = FindScriptByName(name);
	if (script == nullptr || (script->type & type_mask) == 0)
	{
		return 0;
	}
	return StartTask(script);
}

uint32_t VM::StartScriptById(uint32_t script_id)
{
	return StartTask(FindScriptById(script_id));
}

uint32_t VM::FindScript(const char* name) const
{
	const Script* script = FindScriptByName(name);
	return script != nullptr ? script->id : 0;
}

void VM::AutoStart()
{
	for (uint32_t id : program_.autostart)
	{
		StartScriptById(id);
	}
}

void VM::StopTaskObject(const std::shared_ptr<Task>& task)
{
	if (task->dead)
	{
		return;
	}
	host_->TaskEnded(task->id);
	for (const Variable& variable : task->locals)
	{
		if (variable.type == kTypeObject)
		{
			host_->RemoveReference(variable.value);
		}
	}
	auto it = std::find(tasks_.begin(), tasks_.end(), task);
	if (it != tasks_.end())
	{
		tasks_.erase(it);
	}
	if (running_task_ == task.get() || current_stack_ == &task->stack)
	{
		current_stack_ = &main_stack_;
	}
	task->dead = true;
}

uint32_t VM::StopTask(uint32_t task_id)
{
	std::shared_ptr<Task> task;
	for (const std::shared_ptr<Task>& candidate : tasks_)
	{
		if (candidate->id == task_id)
		{
			task = candidate;
			break;
		}
	}
	if (!task)
	{
		return kLhFail;
	}
	StopTaskObject(task);
	return kLhOk;
}

void VM::StopAllTasks()
{
	while (!tasks_.empty())
	{
		std::shared_ptr<Task> task = tasks_.front();
		StopTaskObject(task);
		// A task that ended while it ran is marked dead but stays queued until the scheduler sweeps it.
		if (!tasks_.empty() && tasks_.front() == task)
		{
			tasks_.erase(tasks_.begin());
		}
	}
	current_stack_ = &main_stack_;
}

void VM::StopTasksOfType(uint32_t mask)
{
	std::vector<std::shared_ptr<Task>> snapshot = tasks_;
	for (const std::shared_ptr<Task>& task : snapshot)
	{
		if (task->type & mask)
		{
			StopTaskObject(task);
		}
	}
}

void VM::LookIn(uint32_t mask)
{
	// Pass 1: tasks that are not blocked on a sub-task first run their exception handlers.
	for (std::shared_ptr<Task> task = NextTaskAfter(0); task; task = NextTaskAfter(task->id))
	{
		if (!(task->type & mask))
		{
			continue;
		}
		current_stack_ = &task->stack;
		if (!task->in_handler && task->waiting == 0)
		{
			task->handler_index = 0;
			if (!task->handlers.empty())
			{
				task->prev_ip = task->ip;
				task->ip = task->handlers[task->handlers.size() - 1];
				task->in_handler = true;
			}
		}
		if (task->in_handler)
		{
			CpuLoop(task);
		}
	}

	// Pass 2: the code of every task that is not inside a handler. Tasks started meanwhile are
	// appended to the list and run in this same pass.
	for (std::shared_ptr<Task> task = NextTaskAfter(0); task; task = NextTaskAfter(task->id))
	{
		if (!(task->type & mask))
		{
			continue;
		}
		current_stack_ = &task->stack;
		if (!task->in_handler)
		{
			CpuLoop(task);
		}
	}

	// Pass 3: remove finished tasks, count the tick and release tasks whose sub-task has ended. As in
	// the original, removing a task restarts the walk from the first task, which counts the tick of
	// the tasks before it again.
	uint32_t cursor = 0;
	for (;;)
	{
		std::shared_ptr<Task> task = NextTaskAfter(cursor);
		if (!task)
		{
			break;
		}
		if (task->stop)
		{
			StopTaskObject(task);
			cursor = 0;
			continue;
		}
		cursor = task->id;
		if (!(task->type & mask))
		{
			continue;
		}
		task->ticks++;
		if (task->waiting != 0 && FindTask(task->waiting) == nullptr)
		{
			task->waiting = 0;
			task->ip++;
		}
	}

	tick_count_++;
	current_stack_ = &main_stack_;
}

void VM::CpuLoop(const std::shared_ptr<Task>& task_ptr)
{
	Task& task = *task_ptr;
	const bool was_in_handler = task.in_handler;
	task.yield = false;
	while (task.waiting == 0)
	{
		running_task_ = &task;
		executed_instructions_++;
		if (task.ip >= program_.instructions.size())
		{
			BW1_VM_FATAL("script task ran past the end of the code");
		}
		const Instruction instruction = program_.instructions[task.ip];
		if (instruction.opcode >= kOpcodeCount)
		{
			BW1_VM_FATAL("invalid script opcode");
		}
		(this->*kOpHandlers[instruction.opcode])(task, instruction);
		if (task.dead)
		{
			break; // stopped itself (or was stopped by a game function it called)
		}
		if (task.stop || task.yield || task.waiting != 0 || task.in_handler != was_in_handler)
		{
			break;
		}
		task.ip++;
	}
	running_task_ = nullptr;
}

Variable& VM::GetVariable(Task& task, uint32_t id)
{
	if (id > task.variable_offset)
	{
		uint32_t index = id - task.variable_offset - 1;
		if (index >= task.locals.size())
		{
			BW1_VM_FATAL("script local variable id out of range");
		}
		return task.locals[index];
	}
	if (id >= globals_.size())
	{
		BW1_VM_FATAL("script global variable id out of range");
	}
	return globals_[id];
}

// ---------------------------------------------------------------------------------------------
// Opcodes
// ---------------------------------------------------------------------------------------------

void VM::OpEnd(Task& task, const Instruction&)
{
	task.stop = true;
}

// WAIT: pops a condition. True lets the task continue; false jumps to the operand, which is where
// the condition is evaluated again (backward jumps end the task's time slice).
void VM::OpWait(Task& task, const Instruction& in)
{
	if (PopValue() == 0)
	{
		if (in.mode == 0)
		{
			task.ip = in.value;
			task.yield = true;
		}
		else
		{
			task.ip = in.value - 1;
		}
	}
	else
	{
		task.ticks = 1;
	}
}

void VM::OpJump(Task& task, const Instruction& in)
{
	if (in.mode == 0)
	{
		task.ip = in.value;
		task.yield = true;
	}
	else
	{
		task.ip = in.value - 1;
	}
}

void VM::OpPush(Task& task, const Instruction& in)
{
	if (in.mode == 0)
	{
		Push(in.value, in.type);
	}
	else
	{
		const Variable& variable = GetVariable(task, in.value);
		Push(variable.value, variable.type);
	}
}

void VM::OpPop(Task& task, const Instruction& in)
{
	if (in.mode == 0)
	{
		PopValue();
		return;
	}
	Variable& variable = GetVariable(task, in.value);
	uint32_t type = kTypeNone;
	uint32_t value = Pop(&type);
	if (type == kTypeObject)
	{
		host_->AddReference(value);
	}
	if (variable.type == kTypeObject)
	{
		host_->RemoveReference(variable.value);
	}
	variable.value = value;
	variable.type = type;
}

// ADD, MINUS, UMINUS, TIMES, DIVIDE and MODULUS are selected by the instruction's type: 1 int,
// 2 float, 3 vector. Any other type pushes 0.0 without popping anything.
void VM::OpAdd(Task&, const Instruction& in)
{
	switch (in.type)
	{
	case kTypeInt:
	{
		uint32_t a = PopValue();
		uint32_t b = PopValue();
		Push(a + b, kTypeInt);
		break;
	}
	case kTypeFloat:
	{
		float a = PopFloat();
		float b = PopFloat();
		PushFloat(b + a);
		break;
	}
	case kTypeVector:
	{
		float v[2][3];
		for (int i = 2; i >= 0; i--) v[1][i] = PopFloat();
		for (int i = 2; i >= 0; i--) v[0][i] = PopFloat();
		for (int i = 0; i < 3; i++) PushFloat(v[0][i] + v[1][i], kTypeVector);
		break;
	}
	default:
		PushFloat(0.0f);
	}
}

void VM::OpMinus(Task&, const Instruction& in)
{
	switch (in.type)
	{
	case kTypeInt:
	{
		uint32_t a = PopValue();
		uint32_t b = PopValue();
		Push(b - a, kTypeInt);
		break;
	}
	case kTypeFloat:
	{
		float a = PopFloat();
		float b = PopFloat();
		PushFloat(b - a);
		break;
	}
	case kTypeVector:
	{
		float v[2][3];
		for (int i = 2; i >= 0; i--) v[1][i] = PopFloat();
		for (int i = 2; i >= 0; i--) v[0][i] = PopFloat();
		for (int i = 0; i < 3; i++) PushFloat(v[0][i] - v[1][i], kTypeVector);
		break;
	}
	default:
		PushFloat(0.0f);
	}
}

void VM::OpUminus(Task&, const Instruction& in)
{
	switch (in.type)
	{
	case kTypeInt:
		Push(0u - PopValue(), kTypeInt);
		break;
	case kTypeFloat:
		PushFloat(-PopFloat());
		break;
	case kTypeVector:
	{
		float v[3];
		for (int i = 2; i >= 0; i--) v[i] = PopFloat();
		for (int i = 0; i < 3; i++) PushFloat(-v[i], kTypeVector);
		break;
	}
	default:
		PushFloat(0.0f);
	}
}

// TIMES on vectors multiplies by a scalar that was pushed before the vector.
void VM::OpTimes(Task&, const Instruction& in)
{
	switch (in.type)
	{
	case kTypeInt:
	{
		int32_t a = static_cast<int32_t>(PopValue());
		int32_t b = static_cast<int32_t>(PopValue());
		Push(static_cast<uint32_t>(a) * static_cast<uint32_t>(b), kTypeInt);
		break;
	}
	case kTypeFloat:
	{
		float a = PopFloat();
		float b = PopFloat();
		PushFloat(a * b);
		break;
	}
	case kTypeVector:
	{
		float v[3];
		for (int i = 2; i >= 0; i--) v[i] = PopFloat();
		float scalar = PopFloat();
		for (int i = 0; i < 3; i++) PushFloat(scalar * v[i], kTypeVector);
		break;
	}
	default:
		PushFloat(0.0f);
	}
}

// DIVIDE and MODULUS: the divisor is popped first. For int and float a zero divisor pushes 0 and
// leaves the dividend on the stack (the original does not pop it); a vector divided by zero pops
// the vector and pushes a zero vector. Integers are divided as unsigned.
void VM::OpDivide(Task&, const Instruction& in)
{
	switch (in.type)
	{
	case kTypeInt:
	{
		uint32_t divisor = PopValue();
		if (divisor == 0)
		{
			Push(0, kTypeInt);
			break;
		}
		uint32_t dividend = PopValue();
		Push(dividend / divisor, kTypeInt);
		break;
	}
	case kTypeFloat:
	{
		float divisor = PopFloat();
		if (divisor == 0.0f || std::isnan(divisor))
		{
			PushFloat(0.0f);
			break;
		}
		float dividend = PopFloat();
		PushFloat(dividend / divisor);
		break;
	}
	case kTypeVector:
	{
		float divisor = PopFloat();
		float v[3];
		for (int i = 2; i >= 0; i--) v[i] = PopFloat();
		bool zero = divisor == 0.0f || std::isnan(divisor);
		for (int i = 0; i < 3; i++) PushFloat(zero ? 0.0f : v[i] / divisor, kTypeVector);
		break;
	}
	default:
		PushFloat(0.0f);
	}
}

void VM::OpModulus(Task&, const Instruction& in)
{
	switch (in.type)
	{
	case kTypeInt:
	{
		uint32_t divisor = PopValue();
		if (divisor == 0)
		{
			Push(0, kTypeInt);
			break;
		}
		uint32_t dividend = PopValue();
		Push(dividend % divisor, kTypeInt);
		break;
	}
	case kTypeFloat:
	{
		// Computed from the integer parts: b - trunc(b) / trunc(a) * trunc(a).
		float divisor = PopFloat();
		if (divisor == 0.0f || std::isnan(divisor))
		{
			PushFloat(0.0f);
			break;
		}
		float dividend = PopFloat();
		int32_t whole_divisor = FloatToInt(divisor);
		if (whole_divisor == 0)
		{
			PushFloat(0.0f);
			break;
		}
		int64_t quotient = static_cast<int64_t>(FloatToInt(dividend)) / whole_divisor;
		int32_t product = static_cast<int32_t>(static_cast<uint32_t>(quotient) * static_cast<uint32_t>(whole_divisor));
		PushFloat(dividend - static_cast<float>(product));
		break;
	}
	case kTypeVector:
		// Not implemented by the original either: pushes a zero vector.
		for (int i = 0; i < 3; i++) PushFloat(0.0f, kTypeVector);
		break;
	default:
		PushFloat(0.0f);
	}
}

void VM::OpNot(Task&, const Instruction&)
{
	PushBool(PopValue() == 0);
}

void VM::OpAnd(Task&, const Instruction&)
{
	uint32_t b = PopValue();
	uint32_t a = PopValue();
	PushBool(a != 0 && b != 0);
}

void VM::OpOr(Task&, const Instruction&)
{
	uint32_t b = PopValue();
	uint32_t a = PopValue();
	PushBool(a != 0 || b != 0);
}

// Comparisons. EQ and NEQ accept int, float and boolean operands; GEQ, LEQ, GT and LT accept int
// (compared as unsigned) and float. For any other type the original pushes a constant without
// popping: false, except NEQ, which yields true.
void VM::OpEq(Task&, const Instruction& in)
{
	switch (in.type)
	{
	case kTypeInt:
	case kTypeBoolean:
	{
		uint32_t b = PopValue();
		uint32_t a = PopValue();
		PushBool(a == b);
		break;
	}
	case kTypeFloat:
	{
		float b = PopFloat();
		float a = PopFloat();
		FloatCompare c = Compare(b, a);
		PushBool(c.equal);
		break;
	}
	default:
		PushBool(false);
	}
}

void VM::OpNeq(Task&, const Instruction& in)
{
	switch (in.type)
	{
	case kTypeInt:
	case kTypeBoolean:
	{
		uint32_t b = PopValue();
		uint32_t a = PopValue();
		PushBool(a != b);
		break;
	}
	case kTypeFloat:
	{
		float b = PopFloat();
		float a = PopFloat();
		PushBool(!Compare(b, a).equal);
		break;
	}
	default:
		PushBool(true);
	}
}

void VM::OpGeq(Task&, const Instruction& in)
{
	switch (in.type)
	{
	case kTypeInt:
	{
		uint32_t b = PopValue();
		uint32_t a = PopValue();
		PushBool(a >= b);
		break;
	}
	case kTypeFloat:
	{
		float b = PopFloat();
		float a = PopFloat();
		FloatCompare c = Compare(b, a); // b <= a, or unordered
		PushBool(c.less || c.equal);
		break;
	}
	default:
		PushBool(false);
	}
}

void VM::OpLeq(Task&, const Instruction& in)
{
	switch (in.type)
	{
	case kTypeInt:
	{
		uint32_t b = PopValue();
		uint32_t a = PopValue();
		PushBool(a <= b);
		break;
	}
	case kTypeFloat:
	{
		float b = PopFloat();
		float a = PopFloat();
		PushBool(!Compare(b, a).less); // a <= b
		break;
	}
	default:
		PushBool(false);
	}
}

void VM::OpGt(Task&, const Instruction& in)
{
	switch (in.type)
	{
	case kTypeInt:
	{
		uint32_t b = PopValue();
		uint32_t a = PopValue();
		PushBool(a > b);
		break;
	}
	case kTypeFloat:
	{
		float b = PopFloat();
		float a = PopFloat();
		PushBool(Compare(b, a).less); // b < a
		break;
	}
	default:
		PushBool(false);
	}
}

void VM::OpLt(Task&, const Instruction& in)
{
	switch (in.type)
	{
	case kTypeInt:
	{
		uint32_t b = PopValue();
		uint32_t a = PopValue();
		PushBool(a < b);
		break;
	}
	case kTypeFloat:
	{
		float b = PopFloat();
		float a = PopFloat();
		FloatCompare c = Compare(b, a);
		PushBool(!(c.less || c.equal)); // b > a
		break;
	}
	default:
		PushBool(false);
	}
}

// SLEEP: pops a duration in seconds and pushes true once it has elapsed (ten ticks per second, and
// the task's tick counter restarts whenever a WAIT succeeds), false otherwise.
void VM::OpSleep(Task& task, const Instruction&)
{
	float seconds = PopFloat();
	uint32_t wanted = static_cast<uint32_t>(FloatToInt(seconds * 10.0f));
	if (wanted < task.ticks)
	{
		task.sleeping = false;
		PushBool(true);
	}
	else
	{
		task.sleeping = true;
		PushBool(false);
	}
}

void VM::OpCall(Task&, const Instruction& in)
{
	host_->CallFunction(in.value);
}

// RUN: starts another script as a task, with its parameters taken from this task's stack. The
// synchronous form (mode 0) blocks this task until the new one has ended.
void VM::OpRun(Task& task, const Instruction& in)
{
	uint32_t started = StartScriptById(in.value);
	if (in.mode == 0)
	{
		task.waiting = started;
	}
}

void VM::OpExcept(Task& task, const Instruction& in)
{
	task.handlers.push_back(in.value);
}

// ENDEXCEPT: drops the innermost handler, or (mode 1) ends the time slice and moves on.
void VM::OpEndExcept(Task& task, const Instruction& in)
{
	if (in.mode == 0)
	{
		if (!task.handlers.empty())
		{
			task.handlers.pop_back();
		}
	}
	else
	{
		task.yield = true;
		task.ip++;
	}
}

// RETEXCEPT: leaves a handler and resumes the interrupted code.
void VM::OpRetExcept(Task& task, const Instruction&)
{
	task.ip = task.prev_ip;
	task.prev_ip = 0;
	task.in_handler = false;
}

// FAILEXCEPT: the handler did not take the exception; try the next outer one, or resume.
void VM::OpFailExcept(Task& task, const Instruction&)
{
	task.handler_index++;
	if (task.handler_index < task.handlers.size())
	{
		task.ip = task.handlers[task.handlers.size() - 1 - task.handler_index] - 1;
	}
	else
	{
		task.ip = task.prev_ip;
		task.prev_ip = 0;
		task.in_handler = false;
	}
}

// BRKEXCEPT: the exception was handled; drops the handler that ran and every one inside it, and
// continues after the interrupted instruction.
void VM::OpBrkExcept(Task& task, const Instruction&)
{
	for (uint32_t i = 0; i <= task.handler_index && !task.handlers.empty(); i++)
	{
		task.handlers.pop_back();
	}
	task.ip++;
	task.prev_ip = 0;
	task.in_handler = false;
}

// INTCAST: converts the top of the stack to the type in the instruction (mode 0), or (mode 1, float)
// resets a variable to 0.0.
void VM::OpIntCast(Task& task, const Instruction& in)
{
	if (in.mode == 0)
	{
		switch (in.type)
		{
		case kTypeInt:
			Push(static_cast<uint32_t>(FloatToInt(PopFloat())), kTypeInt);
			break;
		case kTypeFloat:
			// The original converts the integer as unsigned.
			PushFloat(static_cast<float>(PopValue()));
			break;
		case kTypeVector:
		case kTypeObject:
		case kTypeBoolean:
			Push(PopValue(), in.type);
			break;
		default:
			break;
		}
	}
	else if (in.type == kTypeFloat)
	{
		Variable& variable = GetVariable(task, in.value);
		if (variable.type == kTypeObject)
		{
			host_->RemoveReference(variable.value);
		}
		variable.value = 0;
		variable.type = kTypeFloat;
	}
}

// SWAP: type 1 exchanges the two topmost values. Otherwise the operand is a depth N: mode 0 inserts
// a copy of the top value N places down; mode 1 moves the value N places down to the top.
void VM::OpSwap(Task&, const Instruction& in)
{
	if (in.type == kTypeInt)
	{
		uint32_t type_a = kTypeNone, type_b = kTypeNone;
		uint32_t a = Pop(&type_a);
		uint32_t b = Pop(&type_b);
		Push(a, type_a);
		Push(b, type_b);
		return;
	}
	const uint32_t depth = in.value;
	if (depth > kStackCapacity)
	{
		BW1_VM_FATAL("SWAP deeper than the script stack");
	}
	uint32_t values[kStackCapacity + 1] = {};
	uint32_t types[kStackCapacity + 1] = {};
	for (uint32_t i = 0; i < depth; i++)
	{
		values[i] = Pop(&types[i]);
	}
	if (in.mode == 0)
	{
		if (depth > 0)
		{
			Push(values[0], types[0]);
		}
		for (uint32_t i = depth; i > 0; i--)
		{
			Push(values[i - 1], types[i - 1]);
		}
	}
	else if (depth > 0)
	{
		for (uint32_t i = depth - 1; i > 0; i--)
		{
			Push(values[i - 1], types[i - 1]);
		}
		Push(values[depth - 1], types[depth - 1]);
	}
}

void VM::OpLine(Task&, const Instruction&) {}

} // namespace bw1::script_library
