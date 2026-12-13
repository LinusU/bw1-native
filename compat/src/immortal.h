// Storage for objects that must outlive static destruction.
//
// libc++'s std::mutex, std::recursive_mutex and std::condition_variable destructors call
// pthread_*_destroy, which makes any later lock of the object fail with EINVAL; std::mutex::lock
// then throws std::system_error ("mutex lock failed"). The game's own threads (mouse input, music,
// audio mixing, timers) are still running while exit() runs the static destructors, so a global
// that those threads lock must not be destroyed. Windows does not run into this: threads are killed
// at ExitProcess and a CRITICAL_SECTION has no destructor to invalidate.
//
// Immortal<T> constructs T like a global (constant-initialised when T's constructor is constexpr,
// as std::mutex's is) and never runs its destructor.
#pragma once

namespace bw1
{
template <class T>
class Immortal
{
public:
	constexpr Immortal() : value_() {}
	~Immortal() {}
	Immortal(const Immortal&) = delete;
	Immortal& operator=(const Immortal&) = delete;

	T& get() { return value_; }

private:
	union
	{
		T value_;
	};
};
} // namespace bw1
