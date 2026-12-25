// os.h - the thin platform layer: files, directories, paths, time.
// All paths are UTF-8 (converted to UTF-16 internally on Windows).
#pragma once

#include "base/base.h"
#include "base/str.h"
#include "base/vec.h"

typedef Vec(String) StringVec;
void string_vec_free(StringVec *v);

NODISCARD bool os_read_file(StringView path, String *out);
// `size` bytes of a file from `offset`: all of them, or false. For files too big to read whole.
NODISCARD bool os_read_file_range(StringView path, i64 offset, i64 size, String *out);
NODISCARD bool os_write_file(StringView path, StringView data);
bool os_file_exists(StringView path);
i64 os_file_mtime(StringView path);   // modification time (opaque units), 0 if missing
i64 os_file_size(StringView path);    // bytes, -1 if missing
bool os_rename(StringView from, StringView to);   // replaces `to`
bool os_remove(StringView path);
bool os_remove_dir(StringView path);   // an empty directory
bool os_remove_tree(StringView path);  // a file, or a directory and everything in it
// Starts a program that outlives this one (no pipes, not in the engines' job object,
// its own session on POSIX): restarting after an update.
bool os_spawn_detached(StringView program, const StringView *args, isize arg_count);
i64 os_process_id(void);
void os_open_url(StringView url);   // in the default browser
// Waits until process `pid` has exited (or `timeout_ms` passes). True if it is gone.
bool os_wait_process_exit(i64 pid, i32 timeout_ms);
bool os_set_executable(StringView path);          // chmod +x (no-op on Windows)
bool os_dir_exists(StringView path);
bool os_make_dirs(StringView path);
// Lists entry names (not full paths) in `dir`, sorted. Returns false if missing.
bool os_list_dir(StringView dir, StringVec *out_names);

// For a run of this program that only shows something (a window of the app in a process of its own,
// app/window_link.h): from this call on, the run writes, renames and removes no file, makes no folder and
// starts no program. Those calls fail. There is no way back.
void os_set_view_only(void);
bool os_view_only(void);

f64 os_time_seconds(void);   // monotonic
// For a run of this program that is a link between two others (engine/katago_remote.h): stdin and stdout
// carry lines untouched (no text translation), and a reader that has gone away ends a write, not the program.
void os_stdio_plain(void);
void os_sleep_ms(i32 ms);
// Sets a variable in this process's environment (programs started afterwards inherit it); an empty value removes it.
bool os_set_env(const char *name, StringView value);
// Logs the caller's stack as offsets into the executable ("#3 gifu+0x38020"),
// for symbolizing a user's log with llvm-symbolizer (debug builds have the symbols).
void os_log_backtrace(void);

String os_executable_dir(void);
String os_config_dir(void);  // %APPDATA%\Gifu, $XDG_CONFIG_HOME/gifu, ~/.config/gifu
const char *os_platform_name(void);   // "windows" | "linux" | "macos"
const char *os_executable_suffix(void);   // ".exe" on Windows, else ""

String path_join(StringView a, StringView b);
StringView path_basename(StringView path);
StringView path_dirname(StringView path);
StringView path_extension(StringView path);   // includes the dot, or empty

#if defined(OS_WINDOWS)
#include <wchar.h>
// Caller frees with free().
wchar_t *os_utf8_to_wide(StringView s);
String os_wide_to_utf8(const wchar_t *w);
#endif
