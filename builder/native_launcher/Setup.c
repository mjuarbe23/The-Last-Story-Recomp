/* Private portable R2 setup entry point. No elevation, network, or OS install. */
#define WIN32_LEAN_AND_MEAN
#define UNICODE
#define _UNICODE
#include <windows.h>
#include <wchar.h>
#include <stdlib.h>
#define CAP 32768
static wchar_t root[CAP], py[CAP], script[CAP], hold[CAP], cmd[CAP];
static int error(const wchar_t *s) { MessageBoxW(NULL,s,L"The Last Story R2 Setup",MB_OK|MB_ICONERROR); return 1; }
static int join(wchar_t *out,const wchar_t *leaf) {
    if(wcslen(root)+wcslen(leaf)+2>CAP) return 0;
    wcscpy(out,root); wcscat(out,L"\\"); wcscat(out,leaf); return 1;
}
static int file(const wchar_t *p) {
    DWORD a=GetFileAttributesW(p); return a!=INVALID_FILE_ATTRIBUTES && !(a&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT));
}
int WINAPI wWinMain(HINSTANCE h,HINSTANCE prev, PWSTR args,int show) {
    (void)h;(void)prev;(void)args;(void)show;
    DWORD n=GetModuleFileNameW(NULL,root,CAP);
    if(!n||n>=CAP-1) return error(L"Cannot find the setup folder.");
    wchar_t *last=wcsrchr(root,L'\\'); if(!last) return error(L"Invalid setup path."); *last=0;
    if(!join(hold,L"ASSEMBLY-HOLD.txt")||GetFileAttributesW(hold)!=INVALID_FILE_ATTRIBUTES) return error(L"Setup assembly incomplete. Do not run this package.");
    if(!join(py,L"kit\\offline\\python\\pythonw.exe")||!join(script,L"repository\\builder\\setup_gui.pyw")||!file(py)||!file(script)) return error(L"Setup files missing. Keep Setup.exe next to kit, sdk and repository folders.");
    if(wcslen(py)+wcslen(script)+40>=CAP) return error(L"Setup path too long.");
    swprintf(cmd,CAP,L"\"%ls\" -E -s -B \"%ls\" --bundled",py,script);
    SetEnvironmentVariableW(L"PYTHONHOME",NULL); SetEnvironmentVariableW(L"PYTHONPATH",NULL);
    STARTUPINFOW si={0}; PROCESS_INFORMATION pi={0}; si.cb=sizeof(si);
    if(!CreateProcessW(py,cmd,NULL,NULL,FALSE,CREATE_UNICODE_ENVIRONMENT,NULL,root,&si,&pi)) return error(L"Could not open bundled setup UI.");
    CloseHandle(pi.hThread); CloseHandle(pi.hProcess); return 0;
}
