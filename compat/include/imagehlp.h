/* Image help (imagehlp.h): symbol lookup and stack walking, as used by the debug stack dump.
 * Declarations only; the implementation is a trap stub until a native symbolicator exists. */
#ifndef BW1_COMPAT_IMAGEHLP_H
#define BW1_COMPAT_IMAGEHLP_H

#include "windows.h"

#define SYMOPT_UNDNAME 0x00000002u
#define SYMOPT_DEFERRED_LOADS 0x00000004u
#define SYMOPT_LOAD_LINES 0x00000010u
#define SYMOPT_OMAP_FIND_NEAREST 0x00100000u

#define IMAGE_FILE_MACHINE_I386 0x014c

typedef enum ADDRESS_MODE
{
	AddrMode1616,
	AddrMode1632,
	AddrModeReal,
	AddrModeFlat
} ADDRESS_MODE;

typedef struct ADDRESS
{
	DWORD        Offset;
	WORD         Segment;
	ADDRESS_MODE Mode;
} ADDRESS, *LPADDRESS;

typedef struct STACKFRAME
{
	ADDRESS AddrPC;
	ADDRESS AddrReturn;
	ADDRESS AddrFrame;
	ADDRESS AddrStack;
	PVOID   FuncTableEntry;
	DWORD   Params[4];
	BOOL    Far;
	BOOL    Virtual;
	DWORD   Reserved[3];
} STACKFRAME, *LPSTACKFRAME;

typedef struct IMAGEHLP_SYMBOL
{
	DWORD SizeOfStruct;
	DWORD Address;
	DWORD Size;
	DWORD Flags;
	DWORD MaxNameLength;
	char  Name[1];
} IMAGEHLP_SYMBOL, *PIMAGEHLP_SYMBOL;

typedef BOOL(*PREAD_PROCESS_MEMORY_ROUTINE)(HANDLE process, DWORD base, PVOID buffer, DWORD size, PDWORD bytes_read);
typedef PVOID(*PFUNCTION_TABLE_ACCESS_ROUTINE)(HANDLE process, DWORD address);
typedef DWORD(*PGET_MODULE_BASE_ROUTINE)(HANDLE process, DWORD address);
typedef DWORD(*PTRANSLATE_ADDRESS_ROUTINE)(HANDLE process, HANDLE thread, LPADDRESS address);

#ifdef __cplusplus
extern "C" {
#endif

BOOL SymInitialize(HANDLE process, const char* user_search_path, BOOL invade_process);
BOOL SymCleanup(HANDLE process);
DWORD SymSetOptions(DWORD options);
DWORD SymLoadModule(HANDLE process, HANDLE file, const char* image_name, const char* module_name, DWORD base_of_dll,
                    DWORD size_of_dll);
DWORD SymGetModuleBase(HANDLE process, DWORD address);
PVOID SymFunctionTableAccess(HANDLE process, DWORD address);
BOOL SymGetSymFromAddr(HANDLE process, DWORD address, DWORD* displacement, PIMAGEHLP_SYMBOL symbol);
BOOL StackWalk(DWORD machine, HANDLE process, HANDLE thread, LPSTACKFRAME frame, PVOID context,
               PREAD_PROCESS_MEMORY_ROUTINE read_memory, PFUNCTION_TABLE_ACCESS_ROUTINE function_table_access,
               PGET_MODULE_BASE_ROUTINE get_module_base, PTRANSLATE_ADDRESS_ROUTINE translate_address);

#ifdef __cplusplus
}
#endif

#endif /* BW1_COMPAT_IMAGEHLP_H */
