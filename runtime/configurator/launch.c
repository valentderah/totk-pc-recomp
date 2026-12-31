/* totk-config: starts the totk executable next to this program with --config, forwarding any extra arguments
   (such as --tab=mods). Opens the shared settings menu (runtime/config_app.cpp) and writes totk.ini beside the game. */

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <wchar.h>

#define PATH_CHARS 32768

static void fail(const wchar_t *text) {
    MessageBoxW(NULL, text, L"TotK Recomp", MB_OK | MB_ICONERROR);
}

static const wchar_t *args_after_name(const wchar_t *c) {
    while (*c == L' ' || *c == L'\t') c++;
    if (*c == L'"') {
        for (c++; *c && *c != L'"'; c++) {}
        if (*c) c++;
    } else {
        while (*c && *c != L' ' && *c != L'\t') c++;
    }
    while (*c == L' ' || *c == L'\t') c++;
    return c;
}

int WINAPI WinMain(HINSTANCE instance, HINSTANCE previous, LPSTR command_line, int show) {
    wchar_t self[PATH_CHARS], exe[PATH_CHARS], dir[PATH_CHARS];
    STARTUPINFOW si = {sizeof si};
    PROCESS_INFORMATION pi;
    (void)instance;
    (void)previous;
    (void)command_line;
    (void)show;
    DWORD n = GetModuleFileNameW(NULL, self, PATH_CHARS);
    wchar_t *slash = n && n < PATH_CHARS ? wcsrchr(self, L'\\') : NULL;
    if (!slash) {
        fail(L"Could not find totk-config.exe.");
        return 1;
    }
    size_t stem = (size_t)(slash - self);
    if (stem + 10 >= PATH_CHARS) {
        fail(L"The path to totk-config.exe is too long.");
        return 1;
    }
    size_t dir_len = (stem == 2 && self[1] == L':') ? 3 : stem;
    memcpy(dir, self, dir_len * sizeof(wchar_t));
    dir[dir_len] = 0;
    memcpy(exe, self, (stem + 1) * sizeof(wchar_t));
    wcscat(exe, L"totk.exe");
    if (GetFileAttributesW(exe) == INVALID_FILE_ATTRIBUTES) {
        fail(L"totk.exe was not found next to totk-config.exe.");
        return 1;
    }
    const wchar_t *rest = args_after_name(GetCommandLineW());
    size_t cap = wcslen(exe) + wcslen(rest) + 32;
    if (cap > 32767) {
        fail(L"The command line for totk.exe is too long.");
        return 1;
    }
    wchar_t *command = HeapAlloc(GetProcessHeap(), 0, cap * sizeof(wchar_t));
    if (!command) {
        fail(L"Out of memory.");
        return 1;
    }
    swprintf(command, cap, L"\"%ls\" --config%ls%ls", exe, *rest ? L" " : L"", rest);
    BOOL ok = CreateProcessW(exe, command, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, dir, &si, &pi);
    HeapFree(GetProcessHeap(), 0, command);
    if (!ok) {
        fail(L"Could not start totk.exe.");
        return 1;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return 0;
}
#else
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int main(int argc, char **argv) {
    char self[PATH_MAX], exe[PATH_MAX];
    ssize_t n = readlink("/proc/self/exe", self, sizeof self - 1);
    if (n < 0 || n >= (ssize_t)sizeof self - 1) {
        fprintf(stderr, "totk-config: cannot find this program\n");
        return 1;
    }
    self[n] = 0;
    char *slash = strrchr(self, '/');
    if (!slash || (size_t)(slash - self) + 6 >= sizeof exe) {
        fprintf(stderr, "totk-config: cannot find this program\n");
        return 1;
    }
    size_t stem = (size_t)(slash - self);
    memcpy(exe, self, stem);
    memcpy(exe + stem, "/totk", 6);
    if (access(exe, X_OK) != 0) {
        fprintf(stderr, "totk-config: %s was not found next to totk-config\n", exe);
        return 1;
    }
    char cwd[PATH_MAX];
    if (stem == 0) {
        strcpy(cwd, "/");
    } else {
        memcpy(cwd, exe, stem);
        cwd[stem] = 0;
    }
    if (chdir(cwd) != 0) fprintf(stderr, "totk-config: cannot use %s as the working folder\n", cwd);
    size_t slots = (size_t)(argc > 0 ? argc : 1) + 2;
    char **nargv = calloc(slots, sizeof(char *));
    if (!nargv) return 1;
    int k = 0;
    nargv[k++] = exe;
    nargv[k++] = (char *)"--config";
    for (int i = 1; i < argc; i++) nargv[k++] = argv[i];
    nargv[k] = NULL;
    execv(exe, nargv);
    perror("totk-config");
    return 1;
}
#endif
