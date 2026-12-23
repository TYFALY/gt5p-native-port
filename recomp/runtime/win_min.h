// Minimal Win32 declarations so the port builds without the Windows SDK or CRT.
#pragma once
#include <stdint.h>
#include <stddef.h>

typedef void* HANDLE;
typedef unsigned long DWORD;
typedef int BOOL;
#define WINAPI __stdcall
#define MEM_COMMIT 0x1000
#define MEM_RESERVE 0x2000
#define PAGE_READWRITE 0x04
#define STD_OUTPUT_HANDLE ((DWORD)-11)
#define GENERIC_READ 0x80000000
#define FILE_SHARE_READ 1
#define OPEN_EXISTING 3
#define INVALID_HANDLE_VALUE ((HANDLE)(intptr_t)-1)
#define WAIT_TIMEOUT 258
#define EXCEPTION_ACCESS_VIOLATION 0xC0000005u
#define EXCEPTION_CONTINUE_EXECUTION (-1)
#define EXCEPTION_CONTINUE_SEARCH 0

#define GENERIC_WRITE 0x40000000
#define FILE_SHARE_WRITE 2
#define CREATE_NEW 1
#define CREATE_ALWAYS 2
#define OPEN_ALWAYS 4
#define TRUNCATE_EXISTING 5
#define FILE_ATTRIBUTE_DIRECTORY 0x10
#define INVALID_FILE_ATTRIBUTES ((DWORD)-1)
#define MOVEFILE_REPLACE_EXISTING 1
struct FILETIME { DWORD lo, hi; };
struct SRWLOCK { void* Ptr; };
struct CONDITION_VARIABLE { void* Ptr; };
struct WIN32_FIND_DATAA {
    DWORD dwFileAttributes; FILETIME ftCreationTime, ftLastAccessTime, ftLastWriteTime;
    DWORD nFileSizeHigh, nFileSizeLow, dwReserved0, dwReserved1; char cFileName[260]; char cAlternateFileName[14];
    DWORD dwFileType, dwCreatorType; unsigned short wFinderFlags;
};
struct EXCEPTION_RECORD {
    DWORD ExceptionCode; DWORD ExceptionFlags; EXCEPTION_RECORD* ExceptionRecord; void* ExceptionAddress;
    DWORD NumberParameters; uintptr_t ExceptionInformation[15];
};
struct EXCEPTION_POINTERS { EXCEPTION_RECORD* ExceptionRecord; void* ContextRecord; };
typedef long (WINAPI* PVECTORED_EXCEPTION_HANDLER)(EXCEPTION_POINTERS*);
typedef DWORD (WINAPI* LPTHREAD_START_ROUTINE)(void*);

extern "C" {
__declspec(dllimport) void* WINAPI VirtualAlloc(void*, size_t, DWORD, DWORD);
__declspec(dllimport) BOOL WINAPI VirtualProtect(void*, size_t, DWORD, DWORD*);
__declspec(dllimport) DWORD WINAPI SuspendThread(HANDLE);
__declspec(dllimport) BOOL WINAPI GetThreadContext(HANDLE, void*);
__declspec(dllimport) HANDLE WINAPI GetStdHandle(DWORD);
__declspec(dllimport) BOOL WINAPI WriteFile(HANDLE, const void*, DWORD, DWORD*, void*);
__declspec(dllimport) BOOL WINAPI ReadFile(HANDLE, void*, DWORD, DWORD*, void*);
__declspec(dllimport) HANDLE WINAPI CreateFileA(const char*, DWORD, DWORD, void*, DWORD, DWORD, HANDLE);
__declspec(dllimport) DWORD WINAPI GetFileSize(HANDLE, DWORD*);
__declspec(dllimport) BOOL WINAPI CloseHandle(HANDLE);
__declspec(dllimport) __declspec(noreturn) void WINAPI ExitProcess(unsigned);
__declspec(dllimport) __declspec(noreturn) void WINAPI ExitThread(DWORD);
__declspec(dllimport) HANDLE WINAPI CreateThread(void*, size_t, LPTHREAD_START_ROUTINE, void*, DWORD, DWORD*);
__declspec(dllimport) DWORD WINAPI WaitForSingleObject(HANDLE, DWORD);
__declspec(dllimport) HANDLE WINAPI CreateEventA(void*, int, int, const char*);
__declspec(dllimport) int WINAPI SetEvent(HANDLE);
__declspec(dllimport) BOOL WINAPI TerminateThread(HANDLE, DWORD);
__declspec(dllimport) BOOL WINAPI GetExitCodeThread(HANDLE, DWORD*);
__declspec(dllimport) void* WINAPI AddVectoredExceptionHandler(unsigned long, PVECTORED_EXCEPTION_HANDLER);
__declspec(dllimport) BOOL WINAPI QueryPerformanceCounter(int64_t*);
__declspec(dllimport) BOOL WINAPI QueryPerformanceFrequency(int64_t*);
__declspec(dllimport) char* WINAPI GetCommandLineA();
__declspec(dllimport) DWORD WINAPI GetCurrentThreadId();
__declspec(dllimport) void WINAPI Sleep(DWORD);
__declspec(dllimport) void WINAPI AcquireSRWLockExclusive(SRWLOCK*);
__declspec(dllimport) void WINAPI ReleaseSRWLockExclusive(SRWLOCK*);
__declspec(dllimport) BOOL WINAPI SleepConditionVariableSRW(CONDITION_VARIABLE*, SRWLOCK*, DWORD, unsigned long);
__declspec(dllimport) void WINAPI WakeAllConditionVariable(CONDITION_VARIABLE*);
__declspec(dllimport) void WINAPI WakeConditionVariable(CONDITION_VARIABLE*);
__declspec(dllimport) uint64_t WINAPI GetTickCount64();
__declspec(dllimport) BOOL WINAPI SetFilePointerEx(HANDLE, int64_t, int64_t*, DWORD);
__declspec(dllimport) BOOL WINAPI GetFileSizeEx(HANDLE, int64_t*);
__declspec(dllimport) BOOL WINAPI CreateDirectoryA(const char*, void*);
__declspec(dllimport) BOOL WINAPI RemoveDirectoryA(const char*);
__declspec(dllimport) BOOL WINAPI DeleteFileA(const char*);
__declspec(dllimport) BOOL WINAPI MoveFileExA(const char*, const char*, DWORD);
__declspec(dllimport) DWORD WINAPI GetFileAttributesA(const char*);
__declspec(dllimport) BOOL WINAPI SetEndOfFile(HANDLE);
__declspec(dllimport) BOOL WINAPI FlushFileBuffers(HANDLE);
__declspec(dllimport) HANDLE WINAPI FindFirstFileA(const char*, WIN32_FIND_DATAA*);
__declspec(dllimport) BOOL WINAPI FindNextFileA(HANDLE, WIN32_FIND_DATAA*);
__declspec(dllimport) BOOL WINAPI FindClose(HANDLE);
}
