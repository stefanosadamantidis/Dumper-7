#include <Windows.h>
#include <iostream>
#include <chrono>
#include <fstream>
#include <TLHelp32.h>
#include <vector>

#include "Generators/CppGenerator.h"
#include "Generators/MappingGenerator.h"
#include "Generators/IDAMappingGenerator.h"
#include "Generators/DumpspaceGenerator.h"

#include "Generators/Generator.h"

enum class EFortToastType : uint8
{
    Default                                  = 0,
    Subdued                                  = 1,
    Impactful                                = 2,
    Lock                                     = 3,
    EFortToastType_MAX                       = 4,
};

/* Suspends every thread of this process except the calling thread.
 * Runs two suspend passes with a delay between them: a thread that was mid-run
 * during pass 1 gets caught by pass 2 too, so no game thread keeps mutating
 * GObjects/GNames while we iterate them. Returns the handles that were
 * suspended (each exactly twice); caller must ResumeThread() each twice. */
static std::vector<HANDLE> SuspendAllOtherThreads()
{
	std::vector<HANDLE> Threads;
	const DWORD OwnThreadId = GetCurrentThreadId();
	const DWORD OwnProcessId = GetCurrentProcessId();

	HANDLE Snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
	if (Snapshot == INVALID_HANDLE_VALUE)
	{
		std::cerr << "[ThreadFreeze] CreateToolhelp32Snapshot failed, error=" << GetLastError() << "\n";
		return Threads;
	}

	THREADENTRY32 Entry{};
	Entry.dwSize = sizeof(Entry);
	if (Thread32First(Snapshot, &Entry))
	{
		do
		{
			if (Entry.th32OwnerProcessID == OwnProcessId && Entry.th32ThreadID != OwnThreadId)
			{
				HANDLE Thread = OpenThread(THREAD_SUSPEND_RESUME | THREAD_QUERY_INFORMATION, FALSE, Entry.th32ThreadID);
				if (Thread)
					Threads.push_back(Thread);
				else
					std::cerr << "[ThreadFreeze] OpenThread(" << Entry.th32ThreadID << ") failed, error=" << GetLastError() << "\n";
			}
		} while (Thread32Next(Snapshot, &Entry));
	}
	else
	{
		std::cerr << "[ThreadFreeze] Thread32First failed, error=" << GetLastError() << "\n";
	}
	CloseHandle(Snapshot);

	std::cerr << "[ThreadFreeze] Found " << Threads.size() << " other threads, suspending...\n";

	int Suspended1 = 0;
	for (HANDLE Thread : Threads)
	{
		if (SuspendThread(Thread) != (DWORD)-1)
			Suspended1++;
		else
			std::cerr << "[ThreadFreeze] SuspendThread pass1 failed, error=" << GetLastError() << "\n";
	}

	/* Give threads that were running kernel code in pass 1 time to return to
	 * user mode so pass 2 can catch them. */
	Sleep(300);

	int Suspended2 = 0;
	for (HANDLE Thread : Threads)
	{
		if (SuspendThread(Thread) != (DWORD)-1)
			Suspended2++;
		else
			std::cerr << "[ThreadFreeze] SuspendThread pass2 failed, error=" << GetLastError() << "\n";
	}

	std::cerr << "[ThreadFreeze] Suspended pass1=" << Suspended1 << " pass2=" << Suspended2 << "\n";
	return Threads;
}

static void ResumeAllThreads(std::vector<HANDLE>& Threads)
{
	std::cerr << "[ThreadFreeze] Resuming " << Threads.size() << " threads...\n";
	for (HANDLE Thread : Threads)
	{
		ResumeThread(Thread);
		ResumeThread(Thread);
		CloseHandle(Thread);
	}
	Threads.clear();
	std::cerr << "[ThreadFreeze] All threads resumed.\n";
}

DWORD MainThread(HMODULE Module)
{
	AllocConsole();
	FILE* Dummy;
	freopen_s(&Dummy, "CONIN$", "r", stdin);
	freopen_s(&Dummy, "CONOUT$", "w", stderr);
	std::cerr.clear(); // clear internal error flags on cerr after redirect
	std::cerr << std::boolalpha << std::hex;

	std::cerr << "Initializing [Dumper-7]\n";

	Settings::Config::Load();
	Settings::Config::DelayDumperStart();

	std::cerr << "Started Generation [Dumper-7]!\n";
	auto DumpStartTime = std::chrono::high_resolution_clock::now();

	/* Freeze all game threads: they mutate GObjects/GNames concurrently and
	 * caused nondeterministic crashes mid-iteration. */
	std::vector<HANDLE> FrozenThreads = SuspendAllOtherThreads();

	Generator::InitEngineCore();
	Generator::InitInternal();

	FetchGameNameAndVersion();

	std::cerr << "GameName: " << Settings::Generator::GameName << "\n";
	std::cerr << "GameVersion: " << Settings::Generator::GameVersion << "\n\n";

	std::cerr << "FolderName: " << (Settings::Generator::GameVersion + '-' + Settings::Generator::GameName) << "\n\n";

	Generator::Generate<CppGenerator>();
	Generator::Generate<MappingGenerator>();
	Generator::Generate<IDAMappingGenerator>();
	Generator::Generate<DumpspaceGenerator>();

	ResumeAllThreads(FrozenThreads);

	auto DumpFinishTime = std::chrono::high_resolution_clock::now();

	std::chrono::duration<double, std::milli> DumpTime = DumpFinishTime - DumpStartTime;

	std::cerr << "\n\nGenerating SDK took (" << DumpTime.count() << "ms)\n\n\n";

	if (Settings::Debug::bExecuteSDKTestScript)
	{
		/* Executes a python script to test if the SDK compiles correctly. */
		CppGenerator::ExecuteSDKCompilationTestScript();
	}

	std::cerr << "\n\nPress F6 to unload\n\n\n";

	while (true)
	{
		if (GetAsyncKeyState(VK_F6) & 1 || Settings::Config::bShouldAutoUnload)
		{
			std::cerr << "\nUnloaded [Dumper-7]\n";

			fclose(stderr);
			if (Dummy) 
			{
				fclose(Dummy);
			}
			FreeConsole();

			FreeLibraryAndExitThread(Module, 0);
		}

		Sleep(100);
	}

	return 0;
}

BOOL APIENTRY DllMain(HMODULE hModule, DWORD reason, LPVOID lpReserved)
{
	switch (reason)
	{
	case DLL_PROCESS_ATTACH:
		CreateThread(0, 0, (LPTHREAD_START_ROUTINE)MainThread, hModule, 0, 0);
		break;
	}
	
	return TRUE;
}
