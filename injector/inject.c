#include <windows.h>
#include <tlhelp32.h>
#include <stdio.h>
#include <string.h>

static DWORD find_process(const char* name) {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE)
        return 0;

    PROCESSENTRY32 pe;
    pe.dwSize = sizeof(pe);

    if (Process32First(snap, &pe)) {
        do {
            if (_stricmp(pe.szExeFile, name) == 0) {
                CloseHandle(snap);
                return pe.th32ProcessID;
            }
        } while (Process32Next(snap, &pe));
    }

    CloseHandle(snap);
    return 0;
}

static int file_exists(const char* path) {
    DWORD attr = GetFileAttributesA(path);
    return attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY);
}

/* Build "<dir of current exe>\<name>" into out (size out_size). */
static int exe_dir_file(const char* name, char* out, size_t out_size) {
    char exe_path[MAX_PATH];
    DWORD len = GetModuleFileNameA(NULL, exe_path, MAX_PATH);
    if (len == 0 || len >= MAX_PATH)
        return 0;

    /* Strip the executable file name. */
    char* last_sep = strrchr(exe_path, '\\');
    if (!last_sep)
        return 0;
    *(last_sep + 1) = '\0';

    if (strlen(exe_path) + strlen(name) + 1 > out_size)
        return 0;

    strcpy(out, exe_path);
    strcat(out, name);
    return 1;
}

/* Resolve the DLL path:
 *   1. explicit argument, if given;
 *   2. liblambdahook.dll / lambdahook.dll next to inject.exe.
 * Returns 1 on success and writes the path to out. */
static int resolve_dll_path(int argc, char* argv[], char* out, size_t out_size) {
    if (argc >= 2) {
        if (strlen(argv[1]) + 1 > out_size)
            return 0;
        strcpy(out, argv[1]);
        if (!file_exists(out)) {
            printf("ERROR: DLL not found: %s\n", out);
            return 0;
        }
        return 1;
    }

    static const char* candidates[] = {
        "liblambdahook.dll",
        "lambdahook.dll",
    };

    for (size_t i = 0; i < sizeof(candidates) / sizeof(candidates[0]); i++) {
        if (!exe_dir_file(candidates[i], out, out_size))
            continue;
        if (file_exists(out))
            return 1;
    }

    char expected[MAX_PATH];
    exe_dir_file("liblambdahook.dll", expected, sizeof(expected));
    printf("ERROR: DLL not found next to inject.exe.\n");
    printf("       Put liblambdahook.dll (or lambdahook.dll) in the same folder as inject.exe:\n");
    printf("       %s\n", expected);
    return 0;
}

int main(int argc, char* argv[]) {
    char dll_path[MAX_PATH];

    if (!resolve_dll_path(argc, argv, dll_path, sizeof(dll_path))) {
        printf("\nPress Enter to exit...");
        getchar();
        return 1;
    }
    printf("Using DLL: %s\n", dll_path);

    printf("Looking for hl.exe...\n");
    DWORD pid = find_process("hl.exe");
    if (!pid) {
        printf("ERROR: hl.exe not found. Launch the game first.\n");
        printf("\nPress Enter to exit...");
        getchar();
        return 1;
    }
    printf("Found hl.exe (PID %lu)\n", pid);

    HANDLE hProc = OpenProcess(PROCESS_ALL_ACCESS, FALSE, pid);
    if (!hProc) {
        printf("OpenProcess failed: %lu\n", GetLastError());
        printf("\nPress Enter to exit...");
        getchar();
        return 1;
    }

    size_t path_len = strlen(dll_path) + 1;
    void* remote_buf = VirtualAllocEx(hProc, NULL, path_len,
                                      MEM_COMMIT | MEM_RESERVE,
                                      PAGE_READWRITE);
    if (!remote_buf) {
        printf("VirtualAllocEx failed: %lu\n", GetLastError());
        CloseHandle(hProc);
        printf("\nPress Enter to exit...");
        getchar();
        return 1;
    }

    if (!WriteProcessMemory(hProc, remote_buf, dll_path, path_len, NULL)) {
        printf("WriteProcessMemory failed: %lu\n", GetLastError());
        VirtualFreeEx(hProc, remote_buf, 0, MEM_RELEASE);
        CloseHandle(hProc);
        printf("\nPress Enter to exit...");
        getchar();
        return 1;
    }

    HMODULE k32 = GetModuleHandleA("kernel32.dll");
    void* pLoadLibraryA = (void*)GetProcAddress(k32, "LoadLibraryA");

    HANDLE hThread = CreateRemoteThread(hProc, NULL, 0,
        (LPTHREAD_START_ROUTINE)pLoadLibraryA, remote_buf, 0, NULL);
    if (!hThread) {
        printf("CreateRemoteThread failed: %lu\n", GetLastError());
        VirtualFreeEx(hProc, remote_buf, 0, MEM_RELEASE);
        CloseHandle(hProc);
        printf("\nPress Enter to exit...");
        getchar();
        return 1;
    }

    WaitForSingleObject(hThread, 10000);

    DWORD exit_code = 0;
    GetExitCodeThread(hThread, &exit_code);

    if (exit_code == 0) {
        printf("ERROR: LoadLibraryA returned NULL! DLL failed to load.\n");
    } else {
        printf("SUCCESS: DLL injected at 0x%lX\n", exit_code);
    }

    CloseHandle(hThread);
    VirtualFreeEx(hProc, remote_buf, 0, MEM_RELEASE);
    CloseHandle(hProc);

    printf("\nPress Enter to exit...");
    getchar();
    return 0;
}
