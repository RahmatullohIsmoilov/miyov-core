/* SPDX-License-Identifier: Apache-2.0
 * Copyright (c) 2026 The MiyovUI Authors
 *
 * Notes.exe of an app in Python that `miyov package` made: runs
 * app\__miyov__.py with the Python in the folder next to it. The tool puts
 * the app's icon, name and version into a copy of this program.
 */

#ifndef UNICODE
#define UNICODE
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <shellapi.h>
#include <wchar.h>

#define MAX_FOLDER 32000

typedef int(__cdecl *py_main_fn)(int argc, wchar_t **argv);

static wchar_t g_folder[MAX_FOLDER + 1];
static wchar_t g_dll[MAX_FOLDER + 64];
static wchar_t g_script[MAX_FOLDER + 64];

static int fail(const wchar_t *what) {
    MessageBoxW(NULL, what, L"This app cannot start", MB_OK | MB_ICONERROR);
    return 1;
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE previous, wchar_t *command_line, int show) {
    DWORD n;
    int argc = 0;
    int i;
    wchar_t **given;
    wchar_t **argv;
    wchar_t *slash;
    HMODULE python;
    union {
        FARPROC proc;
        py_main_fn call;
    } py_main;
    int code;

    (void)instance;
    (void)previous;
    (void)command_line;
    (void)show;

    n = GetModuleFileNameW(NULL, g_folder, MAX_FOLDER);
    if (n == 0 || n >= MAX_FOLDER) {
        return fail(L"The path of its folder is too long.");
    }
    slash = wcsrchr(g_folder, L'\\');
    if (slash != NULL) {
        *slash = L'\0';
    }
    /* Only this folder and the system's: not the current one. */
    SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
    wcscpy(g_dll, g_folder);
    wcscat(g_dll, L"\\python\\python3.dll");
    python = LoadLibraryExW(g_dll, NULL, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (python == NULL) {
        return fail(L"Its files are not complete. Please install it again.");
    }
    py_main.proc = GetProcAddress(python, "Py_Main");
    if (py_main.proc == NULL) {
        return fail(L"Its files are damaged. Please install it again.");
    }

    given = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (given == NULL) {
        return fail(L"There is not enough memory.");
    }
    argv = (wchar_t **)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, ((SIZE_T)argc + 3) * sizeof(wchar_t *));
    if (argv == NULL) {
        return fail(L"There is not enough memory.");
    }
    wcscpy(g_script, g_folder);
    wcscat(g_script, L"\\app\\__miyov__.py");
    argv[0] = given[0];
    argv[1] = g_script;
    for (i = 1; i < argc; ++i) {
        argv[i + 1] = given[i];
    }
    code = py_main.call(argc + 1, argv);
    HeapFree(GetProcessHeap(), 0, argv);
    LocalFree(given);
    return code;
}
