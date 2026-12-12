// Loud failure for missing functionality: generated trap stubs, missing data symbols, and crashes.
//
// Every diagnostic goes to stderr and, when BW1_CRASH_LOG is set, to that file too, so the
// automated run loop (tools/run.py) can pick it up.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <csignal>
#include <cstdint>

#include <execinfo.h>
#include <fcntl.h>
#include <mach-o/getsect.h>
#include <mach-o/ldsyms.h>
#include <sys/mman.h>
#include <unistd.h>

namespace
{
struct MissingData
{
	const char* address;
	const char* description;
};

int g_logFd = -1;

void Emit(const char* text)
{
	write(STDERR_FILENO, text, strlen(text));
	if (g_logFd >= 0)
		write(g_logFd, text, strlen(text));
}

void EmitBacktrace()
{
	void* frames[128];
	int n = backtrace(frames, 128);
	Emit("backtrace:\n");
	backtrace_symbols_fd(frames, n, STDERR_FILENO);
	if (g_logFd >= 0)
		backtrace_symbols_fd(frames, n, g_logFd);
}

[[noreturn]] void Die(const char* kind, const char* what)
{
	char buffer[2048];
	snprintf(buffer, sizeof(buffer), "\n=== BW1 %s: %s\n", kind, what);
	Emit(buffer);
	EmitBacktrace();
	Emit("=== end\n");
	signal(SIGABRT, SIG_DFL);
	_exit(134);
}
} // namespace

extern "C" const MissingData bw1_missing_data_table[] __attribute__((weak_import));
extern "C" char bw1_missing_data_begin[] __attribute__((weak_import));
extern "C" char bw1_missing_data_end[] __attribute__((weak_import));

extern "C" [[noreturn]] void bw1_trap_missing_function(const char* description)
{
	Die("MISSING FUNCTION", description);
}

extern "C" [[noreturn]] void bw1_unimplemented(const char* function, const char* file, int line, const char* what)
{
	char buffer[1024];
	snprintf(buffer, sizeof(buffer), "%s (%s:%d): %s", function, file, line, what ? what : "");
	Die("UNIMPLEMENTED", buffer);
}

namespace
{
const char* DescribeMissingData(const void* address)
{
	if (!bw1_missing_data_table)
		return nullptr;
	const MissingData* best = nullptr;
	for (const MissingData* entry = bw1_missing_data_table; entry->address; ++entry)
	{
		if (entry->address <= address && (!best || entry->address > best->address))
			best = entry;
	}
	if (best && address < bw1_missing_data_end)
		return best->description;
	return nullptr;
}

void OnFault(int sig, siginfo_t* info, void*)
{
	char buffer[1024];
	if (const char* missing = DescribeMissingData(info->si_addr))
	{
		snprintf(buffer, sizeof(buffer), "%s (access at %p)", missing, info->si_addr);
		Die("MISSING DATA", buffer);
	}
	snprintf(buffer, sizeof(buffer), "signal %d (%s) at address %p", sig, strsignal(sig), info->si_addr);
	Die("CRASH", buffer);
}

void OnAbort(int)
{
	Die("ABORT", "abort() called");
}

__attribute__((constructor(101))) void InstallTraps()
{
	if (const char* path = getenv("BW1_CRASH_LOG"))
		g_logFd = open(path, O_WRONLY | O_CREAT | O_APPEND, 0644);

	const char* mode = getenv("BW1_MISSING_DATA");
	if (bw1_missing_data_begin && bw1_missing_data_end > bw1_missing_data_begin && !(mode && !strcmp(mode, "zero")))
		mprotect(bw1_missing_data_begin, bw1_missing_data_end - bw1_missing_data_begin, PROT_NONE);

	if (getenv("BW1_NO_SIGNAL_HANDLERS"))
		return;
	static char altStack[1 << 16];
	stack_t ss = {};
	ss.ss_sp = altStack;
	ss.ss_size = sizeof(altStack);
	sigaltstack(&ss, nullptr);
	struct sigaction sa = {};
	sa.sa_sigaction = OnFault;
	sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
	sigaction(SIGSEGV, &sa, nullptr);
	sigaction(SIGBUS, &sa, nullptr);
	sigaction(SIGILL, &sa, nullptr);
	sigaction(SIGFPE, &sa, nullptr);
	signal(SIGABRT, OnAbort);
}
} // namespace
