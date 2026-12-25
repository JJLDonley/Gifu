// Windows implementation of the platform layer (platform.h): Win32, UTF-16 paths,
// job objects for engines, comdlg32 dialogs, DXGI / GDI screen capture.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include "platform/platform_internal.h"

#include "base/log.h"
#include "base/vec.h"

#include <fcntl.h>
#include <io.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <commdlg.h>
#define COBJMACROS
#include <d3d11.h>
#include <dxgi1_2.h>

// ---- Files, time, paths ---------------------------------------------------------------------------

// =============================================================================
// Windows
// =============================================================================

wchar_t *os_utf8_to_wide(StringView s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data, (int)s.len, NULL, 0);
    wchar_t *w = malloc(sizeof(wchar_t) * (usize)(n + 1));
    if (!w) abort();
    MultiByteToWideChar(CP_UTF8, 0, s.data, (int)s.len, w, n);
    w[n] = 0;
    return w;
}

String os_wide_to_utf8(const wchar_t *w) {
    int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, NULL, 0, NULL, NULL);
    String out = { 0 };
    if (n <= 1) return string_from(SV(""));
    string_reserve(&out, n);
    WideCharToMultiByte(CP_UTF8, 0, w, -1, out.data, n, NULL, NULL);
    out.len = n - 1;
    return out;
}

bool os_read_file(StringView path, String *out) {
    wchar_t *wpath = os_utf8_to_wide(path);
    FILE *f = _wfopen(wpath, L"rb");
    free(wpath);
    if (!f) return false;
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    string_clear(out);
    string_reserve(out, size);
    out->len = (isize)fread(out->data, 1, (usize)size, f);
    out->data[out->len] = '\0';
    fclose(f);
    return true;
}

bool os_read_file_range(StringView path, i64 offset, i64 size, String *out) {
    string_clear(out);
    if (offset < 0 || size < 0) return false;
    wchar_t *wpath = os_utf8_to_wide(path);
    FILE *f = _wfopen(wpath, L"rb");
    free(wpath);
    if (!f) return false;
    string_reserve(out, (isize)size);
    bool ok = _fseeki64(f, offset, SEEK_SET) == 0 && fread(out->data, 1, (usize)size, f) == (usize)size;
    out->len = ok ? (isize)size : 0;
    out->data[out->len] = '\0';
    fclose(f);
    return ok;
}

bool os_write_file(StringView path, StringView data) {
    if (os_view_only()) return false;
    wchar_t *wpath = os_utf8_to_wide(path);
    FILE *f = _wfopen(wpath, L"wb");
    free(wpath);
    if (!f) return false;
    bool ok = fwrite(data.data, 1, (usize)data.len, f) == (usize)data.len;
    fclose(f);
    return ok;
}

bool os_file_exists(StringView path) {
    wchar_t *wpath = os_utf8_to_wide(path);
    DWORD attrs = GetFileAttributesW(wpath);
    free(wpath);
    return attrs != INVALID_FILE_ATTRIBUTES && !(attrs & FILE_ATTRIBUTE_DIRECTORY);
}

i64 os_file_mtime(StringView path) {
    wchar_t *wpath = os_utf8_to_wide(path);
    WIN32_FILE_ATTRIBUTE_DATA data;
    BOOL ok = GetFileAttributesExW(wpath, GetFileExInfoStandard, &data);
    free(wpath);
    if (!ok) return 0;
    return ((i64)data.ftLastWriteTime.dwHighDateTime << 32) | (i64)data.ftLastWriteTime.dwLowDateTime;
}

i64 os_file_size(StringView path) {
    wchar_t *wpath = os_utf8_to_wide(path);
    WIN32_FILE_ATTRIBUTE_DATA data;
    BOOL ok = GetFileAttributesExW(wpath, GetFileExInfoStandard, &data);
    free(wpath);
    return ok ? ((i64)data.nFileSizeHigh << 32) | (i64)data.nFileSizeLow : -1;
}

bool os_rename(StringView from, StringView to) {
    if (os_view_only()) return false;
    wchar_t *a = os_utf8_to_wide(from), *b = os_utf8_to_wide(to);
    BOOL ok = MoveFileExW(a, b, MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED);
    free(a);
    free(b);
    return ok;
}

bool os_remove(StringView path) {
    if (os_view_only()) return false;
    wchar_t *w = os_utf8_to_wide(path);
    BOOL ok = DeleteFileW(w);
    free(w);
    return ok;
}

bool os_remove_dir(StringView path) {
    if (os_view_only()) return false;
    wchar_t *w = os_utf8_to_wide(path);
    BOOL ok = RemoveDirectoryW(w);
    free(w);
    return ok;
}

bool os_set_executable(StringView path) {
    if (os_view_only()) return false;
    UNUSED(path);
    return true;
}

bool os_dir_exists(StringView path) {
    wchar_t *wpath = os_utf8_to_wide(path);
    DWORD attrs = GetFileAttributesW(wpath);
    free(wpath);
    return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY);
}

bool os_make_dirs(StringView path) {
    if (os_dir_exists(path)) return true;
    if (os_view_only()) return false;
    StringView parent = path_dirname(path);
    if (parent.len > 0 && parent.len < path.len && !sv_eq(parent, path)) os_make_dirs(parent);
    wchar_t *wpath = os_utf8_to_wide(path);
    BOOL ok = CreateDirectoryW(wpath, NULL);
    free(wpath);
    return ok || GetLastError() == ERROR_ALREADY_EXISTS;
}

bool os_list_dir(StringView dir, StringVec *out_names) {
    String pattern = path_join(dir, SV("*"));
    wchar_t *wpattern = os_utf8_to_wide(string_sv(&pattern));
    string_free(&pattern);
    WIN32_FIND_DATAW data;
    HANDLE h = FindFirstFileW(wpattern, &data);
    free(wpattern);
    if (h == INVALID_HANDLE_VALUE) return false;
    do {
        if (wcscmp(data.cFileName, L".") == 0 || wcscmp(data.cFileName, L"..") == 0) continue;
        vec_push(out_names, os_wide_to_utf8(data.cFileName));
    } while (FindNextFileW(h, &data));
    FindClose(h);
    if (out_names->len > 1) qsort(out_names->items, (usize)out_names->len, sizeof(String), platform_compare_strings);
    return true;
}

f64 os_time_seconds(void) {
    static LARGE_INTEGER frequency;
    if (frequency.QuadPart == 0) QueryPerformanceFrequency(&frequency);
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    return (f64)now.QuadPart / (f64)frequency.QuadPart;
}

void os_sleep_ms(i32 ms) { Sleep((DWORD)ms); }

String os_executable_dir(void) {
    wchar_t buffer[MAX_PATH * 2];
    DWORD n = GetModuleFileNameW(NULL, buffer, (DWORD)countof(buffer));
    buffer[n] = 0;
    String full = os_wide_to_utf8(buffer);
    String dir = string_from(path_dirname(string_sv(&full)));
    string_free(&full);
    return dir;
}

String os_config_dir(void) {
    PWSTR appdata = NULL;
    String out = { 0 };
    if (SHGetKnownFolderPath(&FOLDERID_RoamingAppData, 0, NULL, &appdata) == S_OK) {
        String base = os_wide_to_utf8(appdata);
        out = path_join(string_sv(&base), SV("Gifu"));
        string_free(&base);
    } else {
        out = string_from(SV("."));
    }
    CoTaskMemFree(appdata);
    return out;
}

const char *os_platform_name(void) { return "windows"; }
const char *os_executable_suffix(void) { return ".exe"; }

// ---- Diagnostics, URLs, detached processes ---------------------------------------------------------

void os_log_backtrace(void) {
    void *frames[32];
    u16 n = CaptureStackBackTrace(1, 32, frames, NULL);
    uintptr_t base = (uintptr_t)GetModuleHandleW(NULL);
    for (u16 i = 0; i < n; ++i) log_warn("  #%u gifu.exe+0x%llx", (unsigned)i, (unsigned long long)((uintptr_t)frames[i] - base));
}


void os_open_url(StringView url) {
    wchar_t *w = os_utf8_to_wide(url);
    ShellExecuteW(NULL, L"open", w, NULL, NULL, SW_SHOWNORMAL);
    free(w);
}

i64 os_process_id(void) { return (i64)GetCurrentProcessId(); }

bool os_wait_process_exit(i64 pid, i32 timeout_ms) {
    HANDLE h = OpenProcess(SYNCHRONIZE, FALSE, (DWORD)pid);
    if (!h) return true;   // already gone
    DWORD rc = WaitForSingleObject(h, timeout_ms < 0 ? INFINITE : (DWORD)timeout_ms);
    CloseHandle(h);
    return rc == WAIT_OBJECT_0;
}

bool os_spawn_detached(StringView program, const StringView *args, isize count) {
    if (os_view_only()) return false;
    String cmd = string_format("\"" SV_FMT "\"", SV_ARG(program));
    for (isize i = 0; i < count; ++i) string_pushf(&cmd, " \"" SV_FMT "\"", SV_ARG(args[i]));
    wchar_t *w = os_utf8_to_wide(string_sv(&cmd));
    STARTUPINFOW si = { .cb = sizeof(si) };
    PROCESS_INFORMATION pi;
    BOOL ok = CreateProcessW(NULL, w, NULL, NULL, FALSE, CREATE_NEW_PROCESS_GROUP | CREATE_BREAKAWAY_FROM_JOB, NULL, NULL, &si, &pi);
    if (!ok) ok = CreateProcessW(NULL, w, NULL, NULL, FALSE, CREATE_NEW_PROCESS_GROUP, NULL, NULL, &si, &pi);   // breakaway not allowed
    if (ok) CloseHandle(pi.hThread), CloseHandle(pi.hProcess);
    free(w);
    string_free(&cmd);
    return ok;
}

// ---- Threads --------------------------------------------------------------------------------------



_Static_assert(sizeof(SRWLOCK) <= sizeof(((Mutex *)0)->storage), "grow Mutex storage");

typedef struct ThreadStart {
    ThreadMain main;
    void *arg;
} ThreadStart;

static DWORD WINAPI thread_trampoline(LPVOID param) {
    ThreadStart start = *(ThreadStart *)param;
    free(param);
    return (DWORD)start.main(start.arg);
}

bool thread_start(Thread *thread, ThreadMain main, void *arg) {
    ThreadStart *start = malloc(sizeof(ThreadStart));
    if (!start) return false;
    *start = (ThreadStart){ main, arg };
    HANDLE h = CreateThread(NULL, 0, thread_trampoline, start, 0, NULL);
    if (!h) {
        free(start);
        return false;
    }
    thread->handle = h;
    return true;
}

void thread_join(Thread *thread) {
    if (!thread->handle) return;
    WaitForSingleObject(thread->handle, INFINITE);
    CloseHandle(thread->handle);
    thread->handle = NULL;
}
void thread_detach(Thread *thread) {
    if (!thread->handle) return;
    CloseHandle(thread->handle);   // the thread keeps running and cleans up after itself
    thread->handle = NULL;
}

void mutex_init(Mutex *m) { InitializeSRWLock((SRWLOCK *)m->storage); }
void mutex_lock(Mutex *m) { AcquireSRWLockExclusive((SRWLOCK *)m->storage); }
void mutex_unlock(Mutex *m) { ReleaseSRWLockExclusive((SRWLOCK *)m->storage); }
void mutex_destroy(Mutex *m) { UNUSED(m); }

void run_once(OnceFlag *flag, void (*fn)(void)) {
    if (flag->state == 2) return;
    if (InterlockedCompareExchange((volatile LONG *)&flag->state, 1, 0) == 0) {
        fn();
        InterlockedExchange((volatile LONG *)&flag->state, 2);
        return;
    }
    while (flag->state != 2) Sleep(0);
}


// ---- Processes ------------------------------------------------------------------------------------

// =============================================================================
// Windows
// =============================================================================


struct Process {
    PROCESS_INFORMATION info;
    HANDLE stdin_write;
    HANDLE stdout_read;
    HANDLE stderr_read;
};

// Quotes one argument per the MSVCRT / CommandLineToArgvW rules.
static void append_quoted(String *cmd, StringView arg) {
    bool needs_quotes = arg.len == 0;
    for (isize i = 0; i < arg.len && !needs_quotes; ++i) {
        char c = arg.data[i];
        needs_quotes = c == ' ' || c == '\t' || c == '"';
    }
    if (!needs_quotes) {
        string_push(cmd, arg);
        return;
    }
    string_push_char(cmd, '"');
    for (isize i = 0; i < arg.len; ++i) {
        isize backslashes = 0;
        while (i < arg.len && arg.data[i] == '\\') ++i, ++backslashes;
        if (i == arg.len) {
            for (isize k = 0; k < backslashes * 2; ++k) string_push_char(cmd, '\\');
            break;
        }
        if (arg.data[i] == '"') {
            for (isize k = 0; k < backslashes * 2 + 1; ++k) string_push_char(cmd, '\\');
        } else {
            for (isize k = 0; k < backslashes; ++k) string_push_char(cmd, '\\');
        }
        string_push_char(cmd, arg.data[i]);
    }
    string_push_char(cmd, '"');
}

// Every engine runs in one job object that dies with Gifu: a crash or a killed
// GUI must not leave KataGo processes holding the GPU (KataGo's analysis mode
// keeps working through its queued queries after stdin closes).
static HANDLE g_job;
static INIT_ONCE g_job_once = INIT_ONCE_STATIC_INIT;

static BOOL CALLBACK create_job(PINIT_ONCE once, PVOID param, PVOID *context) {
    (void)once, (void)param, (void)context;
    g_job = CreateJobObjectW(NULL, NULL);
    if (g_job) {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits = { 0 };
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        SetInformationJobObject(g_job, JobObjectExtendedLimitInformation, &limits, sizeof(limits));
    }
    return TRUE;
}

Process *process_spawn(const ProcessSpec *original, String *error) {
    if (os_view_only()) {
        if (error) *error = string_from(SV("a view-only window starts no program"));
        return NULL;
    }
    InitOnceExecuteOnce(&g_job_once, create_job, NULL, NULL);
    StringView storage[64];
    ProcessSpec flat = platform_apply_launcher(original, storage, countof(storage));
    const ProcessSpec *spec = &flat;
    SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, TRUE };
    HANDLE in_r = NULL, in_w = NULL, out_r = NULL, out_w = NULL, err_r = NULL, err_w = NULL;
    if (!CreatePipe(&in_r, &in_w, &sa, 0) || !CreatePipe(&out_r, &out_w, &sa, 0) || !CreatePipe(&err_r, &err_w, &sa, 0)) {
        if (error) *error = string_format("CreatePipe failed (%lu)", GetLastError());
        return NULL;
    }
    SetHandleInformation(in_w, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(out_r, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(err_r, HANDLE_FLAG_INHERIT, 0);

    String cmd = { 0 };
    append_quoted(&cmd, spec->program);
    for (isize i = 0; i < spec->arg_count; ++i) {
        string_push_char(&cmd, ' ');
        append_quoted(&cmd, spec->args[i]);
    }
    wchar_t *wcmd = os_utf8_to_wide(string_sv(&cmd));
    wchar_t *wdir = spec->working_dir.len ? os_utf8_to_wide(spec->working_dir) : NULL;
    string_free(&cmd);

    STARTUPINFOW si = { 0 };
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = in_r;
    si.hStdOutput = out_w;
    si.hStdError = err_w;

    Process *proc = calloc(1, sizeof(Process));
    if (!proc) abort();
    // Suspended until it is in the job, so its own children (e.g. ssh) are covered too.
    BOOL ok = CreateProcessW(NULL, wcmd, NULL, NULL, TRUE, CREATE_NO_WINDOW | CREATE_SUSPENDED, NULL, wdir, &si, &proc->info);
    DWORD last_error = GetLastError();
    if (ok) {
        if (g_job) AssignProcessToJobObject(g_job, proc->info.hProcess);
        ResumeThread(proc->info.hThread);
    }
    free(wcmd);
    free(wdir);
    CloseHandle(in_r);
    CloseHandle(out_w);
    CloseHandle(err_w);
    if (!ok) {
        if (error) *error = string_format("cannot start " SV_FMT " (error %lu)", SV_ARG(spec->program), last_error);
        CloseHandle(in_w);
        CloseHandle(out_r);
        CloseHandle(err_r);
        free(proc);
        return NULL;
    }
    proc->stdin_write = in_w;
    proc->stdout_read = out_r;
    proc->stderr_read = err_r;
    return proc;
}

static isize read_handle(HANDLE h, char *buffer, isize capacity) {
    DWORD n = 0;
    if (!ReadFile(h, buffer, (DWORD)capacity, &n, NULL)) {
        return GetLastError() == ERROR_BROKEN_PIPE ? 0 : -1;
    }
    return (isize)n;
}

isize process_read_stdout(Process *proc, char *buffer, isize capacity) { return read_handle(proc->stdout_read, buffer, capacity); }
isize process_read_stderr(Process *proc, char *buffer, isize capacity) { return read_handle(proc->stderr_read, buffer, capacity); }

bool process_write(Process *proc, StringView data) {
    if (!proc->stdin_write) return false;
    while (data.len > 0) {
        DWORD written = 0;
        if (!WriteFile(proc->stdin_write, data.data, (DWORD)data.len, &written, NULL)) return false;
        data = sv_drop(data, (isize)written);
    }
    return true;
}

void process_close_stdin(Process *proc) {
    if (proc->stdin_write) CloseHandle(proc->stdin_write);
    proc->stdin_write = NULL;
}

void process_kill(Process *proc) { TerminateProcess(proc->info.hProcess, 1); }

bool process_wait(Process *proc, i32 timeout_ms, i32 *exit_code) {
    DWORD rc = WaitForSingleObject(proc->info.hProcess, timeout_ms < 0 ? INFINITE : (DWORD)timeout_ms);
    if (rc != WAIT_OBJECT_0) return false;
    DWORD code = 0;
    GetExitCodeProcess(proc->info.hProcess, &code);
    if (exit_code) *exit_code = (i32)code;
    return true;
}

void process_destroy(Process *proc) {
    if (!proc) return;
    process_close_stdin(proc);
    if (!process_wait(proc, 0, NULL)) {
        process_kill(proc);
        process_wait(proc, 2000, NULL);
    }
    CloseHandle(proc->stdout_read);
    CloseHandle(proc->stderr_read);
    CloseHandle(proc->info.hThread);
    CloseHandle(proc->info.hProcess);
    free(proc);
}


// ---- File dialogs ---------------------------------------------------------------------------------




// The common dialogs refuse '/' in their starting path (GetSaveFileName fails at once,
// FNERR_INVALIDFILENAME, without showing anything): our paths mix both separators.
static void backslashes(wchar_t *w) {
    for (; w && *w; ++w) {
        if (*w == L'/') *w = L'\\';
    }
}

static bool run_dialog(bool save, StringView initial, String *out_path) {
    wchar_t buffer[4096] = { 0 };
    if (save && initial.len) {
        wchar_t *w = os_utf8_to_wide(initial);
        wcsncpy(buffer, w, countof(buffer) - 1);
        free(w);
        backslashes(buffer);
    }
    wchar_t *dir = !save && initial.len ? os_utf8_to_wide(initial) : NULL;
    backslashes(dir);
    OPENFILENAMEW ofn = { 0 };
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = GetActiveWindow();
    ofn.lpstrFilter = L"SGF files (*.sgf)\0*.sgf\0All files\0*.*\0";
    ofn.lpstrFile = buffer;
    ofn.nMaxFile = (DWORD)countof(buffer);
    ofn.lpstrInitialDir = dir;
    ofn.lpstrDefExt = L"sgf";
    ofn.Flags = OFN_NOCHANGEDIR | (save ? OFN_OVERWRITEPROMPT : OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST);
    BOOL ok = save ? GetSaveFileNameW(&ofn) : GetOpenFileNameW(&ofn);
    DWORD err = ok ? 0 : CommDlgExtendedError();   // 0: the user cancelled
    if (err) {
        log_warn("file dialog failed (error 0x%lx): opening it without the suggested name", (unsigned long)err);
        buffer[0] = 0;
        ofn.lpstrInitialDir = NULL;
        ok = save ? GetSaveFileNameW(&ofn) : GetOpenFileNameW(&ofn);
    }
    free(dir);
    if (!ok) return false;
    *out_path = os_wide_to_utf8(buffer);
    return true;
}

bool file_dialog_available(void) { return true; }
bool file_dialog_open_sgf(StringView start_dir, String *out_path) { return run_dialog(false, start_dir, out_path); }
bool file_dialog_save_sgf(StringView suggested_path, String *out_path) { return run_dialog(true, suggested_path, out_path); }


// ---- Text encoding --------------------------------------------------------------------------------



static UINT code_page(Charset cs) {
    switch (cs) {
        case CS_GB18030: return 54936;
        case CS_BIG5: return 950;
        case CS_SHIFT_JIS: return 932;
        case CS_EUC_JP: return 20932;
        case CS_EUC_KR: return 949;
        case CS_LATIN1: return 1252;
        default: return 0;
    }
}

bool text_to_utf8(StringView charset, StringView input, String *out) {
    Charset cs = charset_from_label(charset);
    if (cs == CS_UTF8) {
        *out = string_from(input);
        return utf8_is_valid(input);
    }
    UINT cp = code_page(cs);
    if (!cp) return false;
    if (input.len == 0) {
        *out = string_from(SV(""));
        return true;
    }
    int wide_len = MultiByteToWideChar(cp, MB_ERR_INVALID_CHARS, input.data, (int)input.len, NULL, 0);
    if (wide_len <= 0) wide_len = MultiByteToWideChar(cp, 0, input.data, (int)input.len, NULL, 0);   // lenient
    if (wide_len <= 0) return false;
    wchar_t *wide = malloc(sizeof(wchar_t) * (usize)wide_len);
    if (!wide) return false;
    MultiByteToWideChar(cp, 0, input.data, (int)input.len, wide, wide_len);
    int len = WideCharToMultiByte(CP_UTF8, 0, wide, wide_len, NULL, 0, NULL, NULL);
    String result = { 0 };
    string_reserve(&result, len);
    WideCharToMultiByte(CP_UTF8, 0, wide, wide_len, result.data, len, NULL, NULL);
    result.len = len;
    result.data[len] = '\0';
    free(wide);
    *out = result;
    return true;
}


// ---- Screen capture (GDI) ---------------------------------------------------------------------------

static bool capture_grab_gdi(const ScreenRect *rect, RgbaImage *out, String *error) {
    i32 vx = GetSystemMetrics(SM_XVIRTUALSCREEN), vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
    i32 vw = GetSystemMetrics(SM_CXVIRTUALSCREEN), vh = GetSystemMetrics(SM_CYVIRTUALSCREEN);
    ScreenRect r = rect ? *rect : (ScreenRect){ vx, vy, vw, vh };   // desktop coordinates (may be negative)
    i32 x0 = MAX(r.x, vx), y0 = MAX(r.y, vy), x1 = MIN(r.x + r.width, vx + vw), y1 = MIN(r.y + r.height, vy + vh);
    if (x1 <= x0 || y1 <= y0 || !rgba_image_alloc(out, x1 - x0, y1 - y0)) {
        capture_set_error(error, string_from(SV("the area is outside the screen")));
        return false;
    }
    HDC screen = GetDC(NULL), mem = CreateCompatibleDC(screen);
    BITMAPINFO bi = { .bmiHeader = { sizeof(BITMAPINFOHEADER), out->width, -out->height, 1, 32, BI_RGB } };
    void *bits = NULL;
    HBITMAP bmp = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
    bool ok = bmp && bits;
    if (ok) {
        HGDIOBJ old = SelectObject(mem, bmp);
        ok = BitBlt(mem, 0, 0, out->width, out->height, screen, x0, y0, SRCCOPY | CAPTUREBLT) != 0;
        GdiFlush();
        const u8 *src = bits;
        for (isize i = 0; ok && i < (isize)out->width * out->height; ++i) {   // BGRX -> RGBA
            out->pixels[i * 4 + 0] = src[i * 4 + 2];
            out->pixels[i * 4 + 1] = src[i * 4 + 1];
            out->pixels[i * 4 + 2] = src[i * 4 + 0];
            out->pixels[i * 4 + 3] = 255;
        }
        SelectObject(mem, old);
    }
    if (bmp) DeleteObject(bmp);
    DeleteDC(mem);
    ReleaseDC(NULL, screen);
    if (!ok) {
        rgba_image_free(out);
        capture_set_error(error, string_from(SV("BitBlt failed")));
    }
    return ok;
}

// ---- Screen capture (DXGI desktop duplication) -----------------------------------------------------
// What the compositor shows, overlay planes included: browsers play video on a hardware
// overlay that GDI's BitBlt reads as black. Each monitor has its own duplication, created
// on the GPU that drives it. A monitor whose duplication fails (Windows 7, rotated, a
// remote session...) is grabbed with GDI instead. DRM-protected video stays black either way.

#define DXGI_MAX_OUTPUTS 16

typedef struct DxgiOutput {
    ID3D11Device *device;
    ID3D11DeviceContext *context;
    IDXGIOutputDuplication *dup;   // NULL: this monitor goes through GDI
    ID3D11Texture2D *staging;      // the latest frame, CPU-readable
    RECT bounds;                   // desktop coordinates
    bool have_frame;
} DxgiOutput;

typedef struct DxgiCapture {
    DxgiOutput outputs[DXGI_MAX_OUTPUTS];
    i32 count;
} DxgiCapture;

static void dxgi_release_output(DxgiOutput *o) {
    if (o->staging) ID3D11Texture2D_Release(o->staging);
    if (o->dup) IDXGIOutputDuplication_Release(o->dup);
    if (o->context) ID3D11DeviceContext_Release(o->context);
    if (o->device) ID3D11Device_Release(o->device);
    *o = (DxgiOutput){ 0 };
}

static void dxgi_close(DxgiCapture *d) {
    if (!d) return;
    for (i32 i = 0; i < d->count; ++i) dxgi_release_output(&d->outputs[i]);
    free(d);
}

static bool dxgi_duplicate(DxgiOutput *o, IDXGIOutput *output, ID3D11Device *device, ID3D11DeviceContext *context) {
    IDXGIOutput1 *output1 = NULL;
    HRESULT hr = IDXGIOutput_QueryInterface(output, &IID_IDXGIOutput1, (void **)&output1);
    if (SUCCEEDED(hr)) hr = IDXGIOutput1_DuplicateOutput(output1, (IUnknown *)device, &o->dup);
    if (output1) IDXGIOutput1_Release(output1);
    if (FAILED(hr)) {
        log_info("screen capture: dxgi cannot duplicate the monitor at %ld,%ld (0x%08lx), it uses gdi", o->bounds.left, o->bounds.top,
                 (unsigned long)hr);
        o->dup = NULL;
        return false;
    }
    DXGI_OUTDUPL_DESC desc;
    IDXGIOutputDuplication_GetDesc(o->dup, &desc);
    if (desc.Rotation != DXGI_MODE_ROTATION_IDENTITY && desc.Rotation != DXGI_MODE_ROTATION_UNSPECIFIED) {
        log_info("screen capture: the monitor at %ld,%ld is rotated, it uses gdi", o->bounds.left, o->bounds.top);
        IDXGIOutputDuplication_Release(o->dup);
        o->dup = NULL;
        return false;
    }
    o->device = device, o->context = context;
    ID3D11Device_AddRef(device), ID3D11DeviceContext_AddRef(context);
    return true;
}

static DxgiCapture *dxgi_open(void) {
    IDXGIFactory1 *factory = NULL;
    if (FAILED(CreateDXGIFactory1(&IID_IDXGIFactory1, (void **)&factory))) return NULL;
    DxgiCapture *d = calloc(1, sizeof(DxgiCapture));
    if (!d) abort();
    bool any = false;
    IDXGIAdapter1 *adapter = NULL;
    for (UINT a = 0; d->count < DXGI_MAX_OUTPUTS && IDXGIFactory1_EnumAdapters1(factory, a, &adapter) != DXGI_ERROR_NOT_FOUND; ++a) {
        ID3D11Device *device = NULL;
        ID3D11DeviceContext *context = NULL;
        IDXGIOutput *output = NULL;
        for (UINT i = 0; d->count < DXGI_MAX_OUTPUTS && IDXGIAdapter1_EnumOutputs(adapter, i, &output) != DXGI_ERROR_NOT_FOUND; ++i) {
            DXGI_OUTPUT_DESC desc;
            if (SUCCEEDED(IDXGIOutput_GetDesc(output, &desc)) && desc.AttachedToDesktop) {
                if (!device) {   // one device per GPU that drives a monitor
                    HRESULT hr = D3D11CreateDevice((IDXGIAdapter *)adapter, D3D_DRIVER_TYPE_UNKNOWN, NULL, 0, NULL, 0, D3D11_SDK_VERSION,
                                                   &device, NULL, &context);
                    if (FAILED(hr)) device = NULL, context = NULL;
                }
                DxgiOutput *o = &d->outputs[d->count++];
                o->bounds = desc.DesktopCoordinates;
                if (device && dxgi_duplicate(o, output, device, context)) any = true;
            }
            IDXGIOutput_Release(output);
        }
        if (context) ID3D11DeviceContext_Release(context);
        if (device) ID3D11Device_Release(device);
        IDXGIAdapter1_Release(adapter);
    }
    IDXGIFactory1_Release(factory);
    if (!any) {
        dxgi_close(d);
        return NULL;
    }
    return d;
}

typedef enum DxgiResult { DXGI_GRABBED, DXGI_USE_GDI, DXGI_LOST } DxgiResult;

// Takes the newest frame into o->staging (keeps the last one when nothing changed).
// DXGI_USE_GDI: no picture yet (a new duplication's first frames can be empty until the
// monitor presents one); DXGI_LOST: mode change, secure desktop, fullscreen switch...
static DxgiResult dxgi_update(DxgiOutput *o) {
    for (i32 attempt = 0; attempt < 4; ++attempt) {
        DXGI_OUTDUPL_FRAME_INFO info;
        IDXGIResource *resource = NULL;
        HRESULT hr = IDXGIOutputDuplication_AcquireNextFrame(o->dup, o->have_frame ? 0 : 50, &info, &resource);
        if (hr == DXGI_ERROR_WAIT_TIMEOUT) return o->have_frame ? DXGI_GRABBED : DXGI_USE_GDI;   // nothing new
        if (FAILED(hr)) return DXGI_LOST;
        bool picture = info.LastPresentTime.QuadPart != 0;   // 0: only the pointer moved, or nothing drawn yet
        ID3D11Texture2D *texture = NULL;
        bool ok = SUCCEEDED(IDXGIResource_QueryInterface(resource, &IID_ID3D11Texture2D, (void **)&texture));
        if (ok && picture && !o->staging) {
            D3D11_TEXTURE2D_DESC desc;
            ID3D11Texture2D_GetDesc(texture, &desc);
            ok = desc.Format == DXGI_FORMAT_B8G8R8A8_UNORM;
            desc.Usage = D3D11_USAGE_STAGING, desc.BindFlags = 0, desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ, desc.MiscFlags = 0;
            desc.MipLevels = 1, desc.ArraySize = 1, desc.SampleDesc.Count = 1, desc.SampleDesc.Quality = 0;
            ok = ok && SUCCEEDED(ID3D11Device_CreateTexture2D(o->device, &desc, NULL, &o->staging));
        }
        if (ok && picture) {
            ID3D11DeviceContext_CopyResource(o->context, (ID3D11Resource *)o->staging, (ID3D11Resource *)texture);
            o->have_frame = true;
        }
        if (texture) ID3D11Texture2D_Release(texture);
        IDXGIResource_Release(resource);
        IDXGIOutputDuplication_ReleaseFrame(o->dup);
        if (!ok) return DXGI_LOST;
        if (o->have_frame) return DXGI_GRABBED;
    }
    return DXGI_USE_GDI;
}

// DXGI_USE_GDI: a monitor under the rectangle has no duplication (or the area is off screen);
// DXGI_LOST: a duplication must be created again.
static DxgiResult dxgi_grab(DxgiCapture *d, const ScreenRect *rect, RgbaImage *out) {
    i32 vx = GetSystemMetrics(SM_XVIRTUALSCREEN), vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
    i32 vw = GetSystemMetrics(SM_CXVIRTUALSCREEN), vh = GetSystemMetrics(SM_CYVIRTUALSCREEN);
    ScreenRect r = rect ? *rect : (ScreenRect){ vx, vy, vw, vh };
    i32 x0 = MAX(r.x, vx), y0 = MAX(r.y, vy), x1 = MIN(r.x + r.width, vx + vw), y1 = MIN(r.y + r.height, vy + vh);
    if (x1 <= x0 || y1 <= y0) return DXGI_USE_GDI;   // GDI reports it
    for (i32 i = 0; i < d->count; ++i) {
        DxgiOutput *o = &d->outputs[i];
        bool hit = o->bounds.left < x1 && o->bounds.right > x0 && o->bounds.top < y1 && o->bounds.bottom > y0;
        DxgiResult result = !hit ? DXGI_GRABBED : o->dup ? dxgi_update(o) : DXGI_USE_GDI;
        if (result != DXGI_GRABBED) return result;
    }
    if (!rgba_image_alloc(out, x1 - x0, y1 - y0)) return DXGI_USE_GDI;
    for (isize i = 0; i < (isize)out->width * out->height; ++i) {   // black where no monitor is
        out->pixels[i * 4 + 0] = out->pixels[i * 4 + 1] = out->pixels[i * 4 + 2] = 0;
        out->pixels[i * 4 + 3] = 255;
    }
    for (i32 i = 0; i < d->count; ++i) {
        DxgiOutput *o = &d->outputs[i];
        i32 ix0 = MAX(x0, (i32)o->bounds.left), iy0 = MAX(y0, (i32)o->bounds.top);
        i32 ix1 = MIN(x1, (i32)o->bounds.right), iy1 = MIN(y1, (i32)o->bounds.bottom);
        if (ix1 <= ix0 || iy1 <= iy0) continue;
        D3D11_MAPPED_SUBRESOURCE map;
        if (FAILED(ID3D11DeviceContext_Map(o->context, (ID3D11Resource *)o->staging, 0, D3D11_MAP_READ, 0, &map))) {
            rgba_image_free(out);
            return DXGI_LOST;
        }
        for (i32 y = iy0; y < iy1; ++y) {   // BGRA -> RGBA
            const u8 *src = (const u8 *)map.pData + (isize)(y - o->bounds.top) * map.RowPitch + (isize)(ix0 - o->bounds.left) * 4;
            u8 *dst = out->pixels + ((isize)(y - y0) * out->width + (ix0 - x0)) * 4;
            for (i32 x = ix0; x < ix1; ++x, src += 4, dst += 4) dst[0] = src[2], dst[1] = src[1], dst[2] = src[0], dst[3] = 255;
        }
        ID3D11DeviceContext_Unmap(o->context, (ID3D11Resource *)o->staging, 0);
    }
    return DXGI_GRABBED;
}

// ---- Screen capture: this system's backends -------------------------------------------------------

CaptureKind capture_default_kind(StringView command) { return command.len ? CAPTURE_COMMAND : CAPTURE_DXGI; }
bool capture_kind_available(CaptureKind kind) { return kind == CAPTURE_GDI || kind == CAPTURE_DXGI; }
bool capture_grab_native(ScreenCapture *c, const ScreenRect *rect, RgbaImage *out, String *error) {
    if (c->kind == CAPTURE_DXGI) {
        // Opened on first use and again after a lost duplication (display change, UAC prompt...).
        if (!c->dxgi && c->dxgi_retry++ % 8 == 0) c->dxgi = dxgi_open();   // when it fails, retry now and then
        DxgiResult result = c->dxgi ? dxgi_grab(c->dxgi, rect, out) : DXGI_USE_GDI;
        if (result == DXGI_GRABBED) return true;
        if (result == DXGI_LOST) {
            dxgi_close(c->dxgi);
            c->dxgi = NULL;
            c->dxgi_retry = 0;   // reopen on the next grab
        }
    }
    return capture_grab_gdi(rect, out, error);
}
void capture_close_native(ScreenCapture *c) {
    dxgi_close(c->dxgi);
    c->dxgi = NULL;
}

void os_stdio_plain(void) {
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
}

bool os_set_env(const char *name, StringView value) {
    String text = string_from(value);
    bool ok = _putenv_s(name, text.len ? string_cstr(&text) : "") == 0;   // an empty value removes the variable
    string_free(&text);
    return ok;
}
