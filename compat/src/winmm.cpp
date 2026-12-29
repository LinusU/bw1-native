// winmm: multimedia timers, waveOut volume, and the wave-in, mixer, MCI and MMIO entry points the game
// calls. Timers run on one shared dispatcher thread. waveOut volume is stored but not applied to the
// output. The devices the game probes for (microphone, CD audio, mixer) are reported absent.
#include "frame_replay.h"
#ifdef BW1_UNREAL_BRIDGE
#include "bridge.h"
#endif
#include "kernel_object.h"
#include <mmsystem.h>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <map>
#include <mutex>
#include <thread>

namespace
{

using Clock = std::chrono::steady_clock;

struct TimerEvent
{
	LPTIMECALLBACK callback;
	DWORD user;
	Clock::duration period;
	bool periodic;
	bool killSynchronous;
	Clock::time_point due;
};

struct TimerState
{
	std::mutex mutex;
	// Signalled when an event is added or removed, and when a callback returns.
	std::condition_variable changed;
	std::map<UINT, TimerEvent> events;
	UINT nextId = 1;
	UINT firingId = 0; // The event whose callback the dispatcher is running, or 0.
	bool dispatcherStarted = false;
};

// Never destroyed: the dispatcher thread can still be sleeping when the process exits.
TimerState& Timers()
{
	static TimerState* state = new TimerState;
	return *state;
}

thread_local bool onDispatcher = false;
thread_local std::pair<uint64_t, uint64_t> replayDue; // see ReplayTimerDue()

void RunDispatcher()
{
	onDispatcher = true;
	TimerState& timers = Timers();
	std::unique_lock<std::mutex> lock(timers.mutex);
	for (;;)
	{
		if (timers.events.empty())
		{
			timers.changed.wait(lock);
			continue;
		}
		auto next = timers.events.begin();
		for (auto it = timers.events.begin(); it != timers.events.end(); ++it)
		{
			if (it->second.due < next->second.due)
			{
				next = it;
			}
		}
		Clock::time_point now = Clock::now();
		if (next->second.due > now)
		{
			timers.changed.wait_until(lock, next->second.due);
			continue;
		}

		UINT id = next->first;
		LPTIMECALLBACK callback = next->second.callback;
		DWORD user = next->second.user;
		bool periodic = next->second.periodic;
		if (!periodic)
		{
			timers.events.erase(next);
		}

		// The callback runs without the lock, so it may call timeSetEvent or timeKillEvent. Only this
		// thread ever runs callbacks, so a kill from here cannot wait for itself.
		timers.firingId = id;
		lock.unlock();
		callback(id, 0, user, 0, 0);
		lock.lock();
		timers.firingId = 0;

		// Reschedule only after the callback returns, from the previous deadline, so the period does not
		// drift. Missed ticks are skipped rather than fired as a burst. Rescheduling from the dispatch time
		// instead would leave a slow periodic callback due again at once, and a waiting timeKillEvent would
		// never get the lock.
		auto again = timers.events.find(id);
		if (periodic && again != timers.events.end())
		{
			now = Clock::now();
			again->second.due += again->second.period;
			if (again->second.due <= now)
			{
				again->second.due = now + again->second.period;
			}
		}
		timers.changed.notify_all();
	}
}

// The same thread in a frame replay, on its clock.
DWORD RunReplayTimers()
{
	TimerState& timers = Timers();
	auto next = [&] {
		return std::min_element(timers.events.begin(), timers.events.end(),
		                        [](const auto& a, const auto& b) { return a.second.due < b.second.due; });
	};
	for (;;)
	{
		bw1::ReplayWorkerUntil([&] {
			std::lock_guard<std::mutex> lock(timers.mutex);
			return timers.events.empty() ? UINT64_MAX : (uint64_t)next()->second.due.time_since_epoch().count();
		});
		std::unique_lock<std::mutex> lock(timers.mutex);
		const Clock::time_point now(Clock::duration(bw1::FrameReplay::Get()->Nanoseconds()));
		auto due = next();
		const auto [id, event] = *due;
		// Missed ticks are skipped, not fired as a burst.
		if (event.periodic)
			due->second.due = event.due + event.period > now ? event.due + event.period : now + event.period;
		else
			timers.events.erase(due);
		lock.unlock();
		const Clock::time_point following = event.due + event.period;
		replayDue = {event.due.time_since_epoch().count(), following.time_since_epoch().count()};
		event.callback(id, 0, event.user, 0, 0);
	}
}

// waveOut has one device, which the game addresses through WAVE_MAPPER. Its volume is kept here.
DWORD waveOutVolume = 0xFFFFFFFF;

bool IsWaveMapper(HWAVEOUT hwo)
{
	return reinterpret_cast<uintptr_t>(hwo) == static_cast<uintptr_t>(WAVE_MAPPER);
}

// In-memory RIFF reader. The game only opens FOURCC_MEM buffers (audiotag and LHAudio samples).
struct MemoryFile
{
	const BYTE* data;
	int64_t size;
	int64_t position;
};

MemoryFile* FileOf(HMMIO hmmio)
{
	return reinterpret_cast<MemoryFile*>(hmmio);
}

// Reads a little-endian DWORD at a offset the caller has already bounds-checked.
DWORD DwordAt(const MemoryFile* file, int64_t offset)
{
	DWORD value;
	memcpy(&value, file->data + offset, sizeof(value));
	return value;
}

} // namespace

// Timers

std::pair<uint64_t, uint64_t> bw1::ReplayTimerDue()
{
	return replayDue;
}

DWORD WINAPI timeGetTime(void)
{
	if (auto* replay = bw1::FrameReplay::Get())
		return replay->ReadTickMs(__builtin_return_address(0));
#ifdef BW1_UNREAL_BRIDGE
	if (bw1::bridge::Launched())
		return static_cast<DWORD>(bw1::bridge::Now() / 1000000);
#endif
	static const Clock::time_point start = Clock::now();
	return static_cast<DWORD>(std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - start).count());
}

MMRESULT WINAPI timeSetEvent(UINT uDelay, UINT uResolution, LPTIMECALLBACK fptc, DWORD_PTR dwUser, UINT fuEvent)
{
	if (fuEvent & ~(TIME_PERIODIC | TIME_KILL_SYNCHRONOUS))
	{
		BW1_UNIMPLEMENTED("timeSetEvent with event callbacks or unknown flags");
	}
	if (!fptc || uDelay == 0)
	{
		return MMSYSERR_INVALPARAM;
	}
	if (dwUser > 0xFFFFFFFFu)
	{
		BW1_UNIMPLEMENTED("timeSetEvent with a dwUser that does not fit in 32 bits");
	}
	// uResolution is a hint only: deadlines are kept on the steady clock, which is finer than 1 ms.

	auto* replay = bw1::FrameReplay::Get();
	if (replay)
	{
		replay->AwaitMoment(bw1::FrameReplay::kTimerStart);
	}
	TimerState& timers = Timers();
	std::lock_guard<std::mutex> lock(timers.mutex);
	if (!timers.dispatcherStarted)
	{
		timers.dispatcherStarted = true;
		if (replay)
			CloseHandle(bw1::StartThread(RunReplayTimers, 0));
		else
			std::thread(RunDispatcher).detach();
	}
	UINT id = timers.nextId++;
	Clock::duration period = std::chrono::milliseconds(uDelay);
	const auto now = replay ? Clock::time_point(std::chrono::nanoseconds(replay->Nanoseconds())) : Clock::now();
	timers.events.emplace(id, TimerEvent{fptc, static_cast<DWORD>(dwUser), period, (fuEvent & TIME_PERIODIC) != 0,
	                                     (fuEvent & TIME_KILL_SYNCHRONOUS) != 0, now + period});
	timers.changed.notify_all();
	return id;
}

MMRESULT WINAPI timeKillEvent(UINT uTimerID)
{
	TimerState& timers = Timers();
	std::unique_lock<std::mutex> lock(timers.mutex);
	auto event = timers.events.find(uTimerID);
	if (event == timers.events.end())
	{
		return MMSYSERR_INVALPARAM;
	}
	const bool synchronous = event->second.killSynchronous;
	timers.events.erase(event);
	// Only on request must a callback running on the dispatcher finish before the kill returns. The game's
	// video timer may be waiting for a section that the caller holds. From inside the callback there is
	// nothing to wait for.
	while (synchronous && timers.firingId == uTimerID && !onDispatcher)
	{
		timers.changed.wait(lock);
	}
	return TIMERR_NOERROR;
}

// waveOut: one device (WAVE_MAPPER), volume only

MMRESULT WINAPI waveOutGetDevCapsA(UINT_PTR uDeviceID, LPWAVEOUTCAPSA pwoc, UINT cbwoc)
{
	if (uDeviceID != 0 && uDeviceID != WAVE_MAPPER)
	{
		return MMSYSERR_BADDEVICEID;
	}
	if (!pwoc)
	{
		return MMSYSERR_INVALPARAM;
	}
	WAVEOUTCAPSA caps;
	memset(&caps, 0, sizeof(caps));
	caps.vDriverVersion = 0x0100;
	strncpy(caps.szPname, "SDL Audio", sizeof(caps.szPname) - 1);
	caps.dwFormats = WAVE_FORMAT_1M16 | WAVE_FORMAT_1S16 | WAVE_FORMAT_2M16 | WAVE_FORMAT_2S16 | WAVE_FORMAT_4M16 |
	                 WAVE_FORMAT_4S16 | WAVE_FORMAT_48M16 | WAVE_FORMAT_48S16;
	caps.wChannels = 2;
	caps.dwSupport = WAVECAPS_VOLUME | WAVECAPS_LRVOLUME;
	memcpy(pwoc, &caps, cbwoc < sizeof(caps) ? cbwoc : sizeof(caps));
	return MMSYSERR_NOERROR;
}

MMRESULT WINAPI waveOutGetVolume(HWAVEOUT hwo, LPDWORD pdwVolume)
{
	if (!IsWaveMapper(hwo))
	{
		return MMSYSERR_INVALHANDLE;
	}
	if (!pdwVolume)
	{
		return MMSYSERR_INVALPARAM;
	}
	*pdwVolume = waveOutVolume;
	return MMSYSERR_NOERROR;
}

MMRESULT WINAPI waveOutSetVolume(HWAVEOUT hwo, DWORD dwVolume)
{
	if (!IsWaveMapper(hwo))
	{
		return MMSYSERR_INVALHANDLE;
	}
	// Stored only. The SDL mixer output does not apply it yet, so the game's wave volume has no effect on
	// what is heard. Reading it back gives the value the game set.
	waveOutVolume = dwVolume;
	return MMSYSERR_NOERROR;
}

// waveIn: no capture device. The microphone code (CreatureDanceLineInput) checks the device count first.

UINT WINAPI waveInGetNumDevs(void)
{
	return 0;
}

MMRESULT WINAPI waveInGetDevCapsA(UINT_PTR, LPWAVEINCAPSA, UINT)
{
	return MMSYSERR_BADDEVICEID;
}

MMRESULT WINAPI waveInOpen(LPHWAVEIN phwi, UINT, LPCWAVEFORMATEX, DWORD_PTR, DWORD_PTR, DWORD)
{
	if (phwi)
	{
		*phwi = nullptr;
	}
	return MMSYSERR_NODRIVER;
}

MMRESULT WINAPI waveInClose(HWAVEIN)
{
	return MMSYSERR_INVALHANDLE;
}

MMRESULT WINAPI waveInPrepareHeader(HWAVEIN, LPWAVEHDR, UINT)
{
	return MMSYSERR_INVALHANDLE;
}

MMRESULT WINAPI waveInUnprepareHeader(HWAVEIN, LPWAVEHDR, UINT)
{
	return MMSYSERR_INVALHANDLE;
}

MMRESULT WINAPI waveInAddBuffer(HWAVEIN, LPWAVEHDR, UINT)
{
	return MMSYSERR_INVALHANDLE;
}

MMRESULT WINAPI waveInStart(HWAVEIN)
{
	return MMSYSERR_INVALHANDLE;
}

MMRESULT WINAPI waveInReset(HWAVEIN)
{
	return MMSYSERR_INVALHANDLE;
}

// Mixer: no mixer device. LHAudio's Redbook code treats a failed mixerOpen as "no CD volume control" and
// leaves its mixer handle NULL, which makes every later mixer call skipped.

MMRESULT WINAPI mixerOpen(LPHMIXER phmx, UINT, DWORD_PTR, DWORD_PTR, DWORD)
{
	if (phmx)
	{
		*phmx = nullptr;
	}
	return MMSYSERR_NODRIVER;
}

MMRESULT WINAPI mixerClose(HMIXER)
{
	return MMSYSERR_INVALHANDLE;
}

MMRESULT WINAPI mixerGetLineInfoA(HMIXEROBJ, LPMIXERLINEA, DWORD)
{
	return MMSYSERR_INVALHANDLE;
}

MMRESULT WINAPI mixerGetLineControlsA(HMIXEROBJ, LPMIXERLINECONTROLSA, DWORD)
{
	return MMSYSERR_INVALHANDLE;
}

MMRESULT WINAPI mixerGetControlDetailsA(HMIXEROBJ, LPMIXERCONTROLDETAILS, DWORD)
{
	return MMSYSERR_INVALHANDLE;
}

MMRESULT WINAPI mixerSetControlDetails(HMIXEROBJ, LPMIXERCONTROLDETAILS, DWORD)
{
	return MMSYSERR_INVALHANDLE;
}

// MCI: no devices. The Redbook (CD audio) code checks MCI_OPEN and stops there; every other command
// names a device that cannot exist.

MCIERROR WINAPI mciSendCommandA(MCIDEVICEID, UINT uMsg, DWORD_PTR, DWORD_PTR)
{
	return uMsg == MCI_OPEN ? MCIERR_INVALID_DEVICE_NAME : MCIERR_INVALID_DEVICE_ID;
}

// MMIO: in-memory RIFF files only

HMMIO WINAPI mmioOpenA(LPSTR szFileName, LPMMIOINFO info, DWORD dwOpenFlags)
{
	if (szFileName || !info || info->fccIOProc != FOURCC_MEM)
	{
		BW1_UNIMPLEMENTED("mmioOpen of a file or of a non-memory I/O procedure");
	}
	if (dwOpenFlags != MMIO_READ)
	{
		BW1_UNIMPLEMENTED("mmioOpen with write or parse flags");
	}
	if (!info->pchBuffer || info->cchBuffer < 0)
	{
		return nullptr;
	}
	MemoryFile* file = new MemoryFile{reinterpret_cast<const BYTE*>(info->pchBuffer), info->cchBuffer, 0};
	return reinterpret_cast<HMMIO>(file);
}

MMRESULT WINAPI mmioClose(HMMIO hmmio, UINT uFlags)
{
	if (!FileOf(hmmio))
	{
		return MMSYSERR_INVALHANDLE;
	}
	if (uFlags)
	{
		BW1_UNIMPLEMENTED("mmioClose with flags");
	}
	delete FileOf(hmmio);
	return MMSYSERR_NOERROR;
}

LONG WINAPI mmioRead(HMMIO hmmio, HPSTR pch, LONG cch)
{
	MemoryFile* file = FileOf(hmmio);
	if (!file || !pch || cch < 0)
	{
		return -1;
	}
	int64_t available = file->size - file->position;
	int64_t count = cch < available ? cch : available;
	if (count < 0)
	{
		count = 0;
	}
	memcpy(pch, file->data + file->position, static_cast<size_t>(count));
	file->position += count;
	return static_cast<LONG>(count);
}

MMRESULT WINAPI mmioDescend(HMMIO hmmio, LPMMCKINFO lpck, const MMCKINFO* lpckParent, UINT uFlags)
{
	MemoryFile* file = FileOf(hmmio);
	if (!file || !lpck)
	{
		return MMSYSERR_INVALHANDLE;
	}
	UINT search = uFlags & (MMIO_FINDCHUNK | MMIO_FINDRIFF | MMIO_FINDLIST);
	if (uFlags != search)
	{
		BW1_UNIMPLEMENTED("mmioDescend with create flags");
	}

	// Search within the parent's data when there is one, else to the end of the file.
	int64_t end = file->size;
	if (lpckParent)
	{
		int64_t parentEnd = static_cast<int64_t>(lpckParent->dwDataOffset) + lpckParent->cksize;
		end = parentEnd < end ? parentEnd : end;
	}

	// RIFF and LIST chunks carry a form type after the size field; other chunks have none.
	const DWORD riffId = mmioFOURCC('R', 'I', 'F', 'F');
	const DWORD listId = mmioFOURCC('L', 'I', 'S', 'T');
	DWORD wantId = (search & MMIO_FINDRIFF) ? riffId : (search & MMIO_FINDLIST) ? listId : lpck->ckid;
	bool wantType = (search & (MMIO_FINDRIFF | MMIO_FINDLIST)) != 0;

	for (int64_t at = file->position; at + 8 <= end;)
	{
		DWORD ckid = DwordAt(file, at);
		DWORD cksize = DwordAt(file, at + 4);
		bool hasType = ckid == riffId || ckid == listId;
		if (hasType && at + 12 > end)
		{
			break;
		}
		DWORD type = hasType ? DwordAt(file, at + 8) : 0;

		bool match = search == 0 || (ckid == wantId && (!wantType || type == lpck->fccType));
		if (match)
		{
			lpck->ckid = ckid;
			lpck->cksize = cksize;
			lpck->fccType = type;
			lpck->dwDataOffset = static_cast<DWORD>(at + 8);
			lpck->dwFlags = 0;
			file->position = at + (hasType ? 12 : 8);
			return MMSYSERR_NOERROR;
		}
		// Chunk data is padded to an even length.
		at += 8 + static_cast<int64_t>(cksize) + (cksize & 1);
	}
	return MMIOERR_CHUNKNOTFOUND;
}

MMRESULT WINAPI mmioAscend(HMMIO hmmio, LPMMCKINFO lpck, UINT uFlags)
{
	MemoryFile* file = FileOf(hmmio);
	if (!file || !lpck)
	{
		return MMSYSERR_INVALHANDLE;
	}
	if (uFlags)
	{
		BW1_UNIMPLEMENTED("mmioAscend with flags");
	}
	int64_t next = static_cast<int64_t>(lpck->dwDataOffset) + lpck->cksize + (lpck->cksize & 1);
	file->position = next < file->size ? next : file->size;
	return MMSYSERR_NOERROR;
}
