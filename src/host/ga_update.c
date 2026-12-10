/* ga_update.c — see ga_update.h. Windows only; other platforms get inert stubs. */
#include "ga_update.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>

typedef struct Job { HANDLE proc; wchar_t status[MAX_PATH]; int started; GaUpdJob last; } Job;
static Job jobs[GA_UPD_N];
static const wchar_t *ACTION[GA_UPD_N] = { L"hd", L"pc6", L"release", L"check" };

static int exe_dir(wchar_t *dir, DWORD size)
{
    DWORD n = GetModuleFileNameW(NULL, dir, size);
    wchar_t *sep;
    if (!n || n >= size) return 0;
    sep = wcsrchr(dir, L'\\');
    if (!sep) return 0;
    *sep = 0;
    return 1;
}

static int script_path(wchar_t *script, DWORD size, wchar_t *dir)
{
    if (!exe_dir(dir, MAX_PATH)) return 0;
    if (_snwprintf(script, size, L"%ls\\downloads.ps1", dir) < 0) return 0;
    return GetFileAttributesW(script) != INVALID_FILE_ATTRIBUTES;
}

int ga_update_available(void)
{
    wchar_t dir[MAX_PATH], script[MAX_PATH + 32];
    return script_path(script, MAX_PATH + 32, dir);
}

int ga_update_busy(void)
{
    GaUpdJob j;
    for (int a = 0; a < GA_UPD_CHECK; a++) {
        ga_update_poll(a, &j);
        if (j.state == GA_UPD_RUN) return 1;
    }
    return 0;
}

int ga_update_start(int action)
{
    wchar_t dir[MAX_PATH], script[MAX_PATH + 32], tmp[MAX_PATH], cmd[4 * MAX_PATH];
    STARTUPINFOW si; PROCESS_INFORMATION pi;
    Job *j;
    if (action < 0 || action >= GA_UPD_N) return 0;
    j = &jobs[action];
    if (j->proc) {                                   /* still running? */
        if (WaitForSingleObject(j->proc, 0) == WAIT_TIMEOUT) return 0;
        CloseHandle(j->proc); j->proc = NULL;
    }
    if (action != GA_UPD_CHECK && ga_update_busy()) return 0;   /* one heavy job at a time */
    if (!script_path(script, MAX_PATH + 32, dir)) return 0;
    if (!GetTempPathW(MAX_PATH, tmp)) return 0;
    _snwprintf(j->status, MAX_PATH, L"%lsga_update_%lu_%ls.txt", tmp, GetCurrentProcessId(), ACTION[action]);
    DeleteFileW(j->status);
    _snwprintf(cmd, 4 * MAX_PATH,
               L"powershell.exe -NoProfile -ExecutionPolicy Bypass -WindowStyle Hidden -File \"%ls\" -Action %ls -Status \"%ls\"",
               script, ACTION[action], j->status);
    memset(&si, 0, sizeof si); si.cb = sizeof si;
    memset(&pi, 0, sizeof pi);
    if (!CreateProcessW(NULL, cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, dir, &si, &pi)) return 0;
    CloseHandle(pi.hThread);
    j->proc = pi.hProcess;
    j->started = 1;
    memset(&j->last, 0, sizeof j->last);
    j->last.state = GA_UPD_RUN;
    return 1;
}

void ga_update_poll(int action, GaUpdJob *out)
{
    Job *j;
    FILE *f;
    memset(out, 0, sizeof *out);
    if (action < 0 || action >= GA_UPD_N) return;
    j = &jobs[action];
    if (!j->started) return;
    f = _wfopen(j->status, L"rb");
    if (f) {
        char line[600] = {0}, *p1, *p2;
        size_t n = fread(line, 1, sizeof line - 1, f);
        fclose(f);
        line[n] = 0;
        p1 = strchr(line, '|');
        p2 = p1 ? strchr(p1 + 1, '|') : NULL;
        if (p1 && p2) {
            *p1 = 0; *p2 = 0;
            j->last.state = !strcmp(line, "done") ? GA_UPD_DONE : !strcmp(line, "error") ? GA_UPD_ERROR : GA_UPD_RUN;
            j->last.pct = atoi(p1 + 1);
            snprintf(j->last.detail, sizeof j->last.detail, "%s", p2 + 1);
        }
    }
    /* helper gone without a final status: report an error */
    if (j->proc && WaitForSingleObject(j->proc, 0) == WAIT_OBJECT_0) {
        CloseHandle(j->proc); j->proc = NULL;
        if (j->last.state == GA_UPD_RUN) {
            j->last.state = GA_UPD_ERROR;
            snprintf(j->last.detail, sizeof j->last.detail, "%s", "helper stopped");
        }
    }
    *out = j->last;
}

/* "v0.5-test" -> 5000, "0.6" -> 6000, "1.2.3" -> 1002003 (major*1e6 + minor*1e3 + patch) */
static long version_num(const char *s)
{
    long v[3] = {0, 0, 0};
    int k = 0;
    while (*s && (*s < '0' || *s > '9')) s++;
    while (*s && k < 3) {
        if (*s >= '0' && *s <= '9') v[k] = v[k] * 10 + (*s - '0');
        else if (*s == '.') k++;
        else break;
        s++;
    }
    return v[0] * 1000000L + v[1] * 1000L + v[2];
}

int ga_update_newer(char *tag, int tag_size)
{
    GaUpdJob j;
    ga_update_poll(GA_UPD_CHECK, &j);
    if (j.state != GA_UPD_DONE || !j.detail[0]) return 0;
    if (tag && tag_size > 0) snprintf(tag, (size_t)tag_size, "%s", j.detail);
    return version_num(j.detail) > version_num(GA_APP_VERSION);
}

int ga_update_pack_installed(int which)
{
    if (which) return GetFileAttributesW(L"data/hd_bg_pc_realesrgan/complete.ok") != INVALID_FILE_ATTRIBUTES;
    /* pack-N.txt (.txt: the installers only accept png/txt/ref) ships inside texture pack N: an older pack counts as missing, so the game
     * offers the download again (pack 2 = Gilius lightning in HD). */
    return GetFileAttributesW(L"data/hd_bg_v8") != INVALID_FILE_ATTRIBUTES &&
           GetFileAttributesW(L"data/hdobj/pack-2.txt") != INVALID_FILE_ATTRIBUTES;
}

void ga_update_restart(void)
{
    wchar_t exe[MAX_PATH], *cmd = _wcsdup(GetCommandLineW());
    STARTUPINFOW si; PROCESS_INFORMATION pi;
    if (!cmd || !GetModuleFileNameW(NULL, exe, MAX_PATH)) { free(cmd); return; }
    memset(&si, 0, sizeof si); si.cb = sizeof si;
    if (CreateProcessW(exe, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) {
        CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
    }
    free(cmd);
}

#else  /* not Windows: Android has its own launcher for downloads */

int  ga_update_available(void) { return 0; }
int  ga_update_start(int action) { (void)action; return 0; }
void ga_update_poll(int action, GaUpdJob *out) { (void)action; memset(out, 0, sizeof *out); }
int  ga_update_busy(void) { return 0; }
int  ga_update_newer(char *tag, int tag_size) { (void)tag; (void)tag_size; return 0; }
int  ga_update_pack_installed(int which) { (void)which; return 1; }
void ga_update_restart(void) {}

#endif
