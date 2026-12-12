/* The Last Story private launcher entry point (C / Windows subsystem).
 * Built on the owner's/tester's Windows computer with their existing clang toolchain.
 * No installer, elevation, network, registry, driver, or game-code modifications.
 * It launches the existing tkinter UI with pythonw.exe, without a console.
 * '--make-desktop-shortcut' is only invoked on explicit consent.
 */
#define WIN32_LEAN_AND_MEAN
#define UNICODE
#define _UNICODE
#define COBJMACROS
#include <windows.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <objbase.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#define TLS_PATH_CAP 32768

static void error_box(const wchar_t *message) {
    MessageBoxW(NULL, message, L"The Last Story Launcher", MB_OK | MB_ICONERROR);
}

static int file_exists(const wchar_t *path) {
    DWORD a = GetFileAttributesW(path);
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

static int make_path(wchar_t *out, size_t cap, const wchar_t *folder, const wchar_t *leaf) {
    size_t a = wcslen(folder), b = wcslen(leaf);
    if (a + b + 2 > cap) return 0;
    wmemcpy(out, folder, a);
    out[a] = L'\\';
    wmemcpy(out + a + 1, leaf, b + 1);
    return 1;
}

static int find_install(wchar_t *exe, wchar_t *root) {
    DWORD n = GetModuleFileNameW(NULL, exe, TLS_PATH_CAP);
    if (!n || n >= TLS_PATH_CAP - 1) return 0;
    wchar_t *last = wcsrchr(exe, L'\\');
    if (!last) return 0;
    size_t keep = (size_t)(last - exe);
    wmemcpy(root, exe, keep);
    root[keep] = L'\0';
    return 1;
}

/* The interpreter is always private to this installation. Never execute an
   absolute interpreter path from an editable configuration file. */
static int read_pythonw(const wchar_t *root, wchar_t *out, size_t cap) {
    if (!make_path(out, cap, root, L"runtime\\python\\pythonw.exe")) return 0;
    return file_exists(out);
}

static int launch_ui(const wchar_t *root) {
    wchar_t interpreter[TLS_PATH_CAP], folder[TLS_PATH_CAP], script[TLS_PATH_CAP];
    if (!read_pythonw(root, interpreter, TLS_PATH_CAP)) {
        error_box(L"The bundled Python GUI interpreter is missing from this game folder. No system Python installation is required or used.");
        return 1;
    }
    if (!make_path(folder, TLS_PATH_CAP, root, L"TheLastStoryLauncher") ||
        !make_path(script, TLS_PATH_CAP, folder, L"launcher_gui_entry.pyw") || !file_exists(script)) {
        error_box(L"Launcher source is missing from this installation. No changes were made.");
        return 1;
    }
    size_t needed = wcslen(interpreter) + wcslen(script) + 16;
    wchar_t *command = (wchar_t *)calloc(needed, sizeof(wchar_t));
    if (!command) { error_box(L"Not enough memory to launch the UI."); return 1; }
    swprintf(command, needed, L"\"%ls\" -B \"%ls\"", interpreter, script);
    /* Set interpreter location for this launcher process/child only. */
    wchar_t pyhome[TLS_PATH_CAP];
    wcscpy(pyhome, interpreter);
    wchar_t *pyslash = wcsrchr(pyhome, L'\\');
    if (!pyslash) { free(command); return 1; }
    *pyslash = L'\0';
    SetEnvironmentVariableW(L"PYTHONHOME", pyhome);
    SetEnvironmentVariableW(L"PYTHONPATH", NULL);
    SetEnvironmentVariableW(L"PYTHONNOUSERSITE", L"1");
    STARTUPINFOW startup;
    PROCESS_INFORMATION proc;
    ZeroMemory(&startup, sizeof(startup));
    ZeroMemory(&proc, sizeof(proc));
    startup.cb = sizeof(startup);
    BOOL ok = CreateProcessW(interpreter, command, NULL, NULL, FALSE,
                            CREATE_UNICODE_ENVIRONMENT, NULL, folder, &startup, &proc);
    free(command);
    if (!ok) {
        error_box(L"Unable to start the Python GUI. Check your local Python installation and launcher files.");
        return 1;
    }
    CloseHandle(proc.hThread);
    CloseHandle(proc.hProcess);
    return 0;
}

static int make_shortcut(const wchar_t *exe, const wchar_t *root) {
    PWSTR desktop = NULL;
    HRESULT hr = SHGetKnownFolderPath(&FOLDERID_Desktop, 0, NULL, &desktop);
    if (FAILED(hr) || !desktop) {
        return 10;
    }
    wchar_t link[TLS_PATH_CAP], icon[TLS_PATH_CAP];
    int good = make_path(link, TLS_PATH_CAP, desktop, L"The Last Story.lnk") &&
               make_path(icon, TLS_PATH_CAP, root, L"TheLastStoryLauncher\\assets\\tls.ico");
    CoTaskMemFree(desktop);
    if (!good || !file_exists(icon)) {
        return 11;
    }
    if (GetFileAttributesW(link) != INVALID_FILE_ATTRIBUTES) {
        return 12;
    }
    hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    if (FAILED(hr)) return 13;
    IShellLinkW *shortcut = NULL;
    IPersistFile *persist = NULL;
    hr = CoCreateInstance(&CLSID_ShellLink, NULL, CLSCTX_INPROC_SERVER,
                          &IID_IShellLinkW, (void **)&shortcut);
    if (SUCCEEDED(hr)) hr = IShellLinkW_SetPath(shortcut, exe);
    if (SUCCEEDED(hr)) hr = IShellLinkW_SetWorkingDirectory(shortcut, root);
    if (SUCCEEDED(hr)) hr = IShellLinkW_SetIconLocation(shortcut, icon, 0);
    if (SUCCEEDED(hr)) hr = IShellLinkW_SetDescription(shortcut, L"Launch The Last Story native PC edition");
    if (SUCCEEDED(hr)) hr = IShellLinkW_QueryInterface(shortcut, &IID_IPersistFile, (void **)&persist);
    if (SUCCEEDED(hr)) hr = IPersistFile_Save(persist, link, TRUE);
    if (persist) IPersistFile_Release(persist);
    if (shortcut) IShellLinkW_Release(shortcut);
    CoUninitialize();
    if (FAILED(hr)) {
        return 14;
    }
    /* No modal success dialog here. A modal dialog caused the builder to
       wait for user interaction and time out after 45 seconds even on success.
       Setup displays the result using this process exit code instead. */
    return 0;
}

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE previous, PWSTR commandLine, int show) {
    (void)hInstance; (void)previous; (void)show;
    wchar_t exe[TLS_PATH_CAP], root[TLS_PATH_CAP];
    if (!find_install(exe, root)) {
        error_box(L"Could not locate The Last Story installation directory."); return 1;
    }
    if (wcscmp(commandLine, L"--make-desktop-shortcut") == 0)
        return make_shortcut(exe, root);
    if (commandLine[0] != L'\0') {
        error_box(L"Unknown launcher option. The launcher was not started."); return 1;
    }
    return launch_ui(root);
}
