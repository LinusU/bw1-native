// Native entry point: prepares the process the way Windows would for runblack.exe, then enters
// the game's WinMain.
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include <cstdio>
#include <cstdlib>
#include <string>

#include <unistd.h>

struct HINSTANCE__;
extern "C" int WinMain(HINSTANCE__* instance, HINSTANCE__* prev_instance, char* cmd_line, int cmd_show);

namespace bw1
{
// Set by compat/src: the command line GetCommandLineA() reports (program name + arguments).
extern std::string g_commandLine;
} // namespace bw1

int main(int argc, char* argv[])
{
	const char* gameDir = getenv("BW1_GAME_DIR");
	std::string arguments;
	for (int i = 1; i < argc; ++i)
	{
		std::string arg = argv[i];
		if (arg == "--game-dir" && i + 1 < argc)
		{
			gameDir = argv[++i];
			continue;
		}
		if (arg == "--headless")
		{
			setenv("BW1_HEADLESS", "1", 1);
			continue;
		}
		if (!arguments.empty())
			arguments += ' ';
		arguments += arg;
	}
#ifdef BW1_DEFAULT_GAME_DIR
	if (!gameDir)
		gameDir = BW1_DEFAULT_GAME_DIR;
#endif
	if (!gameDir || chdir(gameDir) != 0)
	{
		fprintf(stderr, "bw1: set BW1_GAME_DIR or pass --game-dir to the Black & White install (got %s)\n",
		        gameDir ? gameDir : "nothing");
		return 1;
	}

	bw1::g_commandLine = "runblack.exe" + (arguments.empty() ? std::string() : " " + arguments);
	static std::string commandArgs = arguments;
	return WinMain(reinterpret_cast<HINSTANCE__*>(0x400000), nullptr, commandArgs.data(), 1 /* SW_SHOWNORMAL */);
}
