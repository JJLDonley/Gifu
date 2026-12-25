#include "app/custom_engines.h"

#include "platform/os.h"

#include <stdio.h>

void custom_engine_free(CustomEngine *e) {
    string_free(&e->id);
    string_free(&e->name);
    string_free(&e->kind);
    string_free(&e->command);
    string_free(&e->analysis_command);
}

void custom_engines_free(CustomEngineVec *list) {
    vec_foreach(CustomEngine, e, list) custom_engine_free(e);
    vec_free(list);
}

static CustomEngine *find(CustomEngineVec *list, StringView id) {
    vec_foreach(CustomEngine, e, list) {
        if (sv_eq(string_sv(&e->id), id)) return e;
    }
    return NULL;
}

static void set(String *field, StringView value) {
    string_clear(field);
    string_push(field, value);
}

void custom_engines_from_kv(const KvFile *kv, CustomEngineVec *out) {
    vec_foreach(KvEntry, entry, &kv->entries) {
        isize dot = sv_find_char(entry->key, '.');
        if (dot <= 0) continue;
        StringView id = sv_take(entry->key, dot), field = sv_drop(entry->key, dot + 1);
        CustomEngine *e = find(out, id);
        if (!e) {
            vec_push(out, (CustomEngine){ .id = string_from(id), .name = string_from(id), .kind = string_from(SV("gtp")),
                                          .command = string_from(SV("")), .analysis_command = string_from(SV("")) });
            e = &vec_last(out);
        }
        if (sv_eq(field, SV("name"))) set(&e->name, entry->value);
        else if (sv_eq(field, SV("kind"))) set(&e->kind, entry->value);
        else if (sv_eq(field, SV("command"))) set(&e->command, entry->value);
        else if (sv_eq(field, SV("analysis_command"))) set(&e->analysis_command, entry->value);
    }
}

static void write_field(String *out, const CustomEngine *e, const char *field, StringView value) {
    string_pushf(out, SV_FMT ".%s = ", SV_ARG(string_sv(&e->id)), field);
    kv_write_value(out, value);
    string_push(out, SV("\n"));
}

void custom_engines_write(const CustomEngineVec *list, String *out) {
    string_push(out, SV("# Engines added in Analysis -> Custom engines... (that window writes this file whole).\n"));
    vec_foreach(CustomEngine, e, list) {
        string_push(out, SV("\n"));
        write_field(out, e, "name", string_sv(&e->name));
        write_field(out, e, "kind", string_sv(&e->kind));
        write_field(out, e, "command", string_sv(&e->command));
        if (e->analysis_command.len) write_field(out, e, "analysis_command", string_sv(&e->analysis_command));
    }
}

void custom_engines_load(StringView path, CustomEngineVec *out) {
    KvFile kv = { 0 };
    if (kv_load(&kv, path)) custom_engines_from_kv(&kv, out);
    kv_free(&kv);
}

bool custom_engines_save(StringView path, const CustomEngineVec *list) {
    String text = { 0 };
    custom_engines_write(list, &text);
    os_make_dirs(path_dirname(path));
    bool ok = os_write_file(path, string_sv(&text));
    string_free(&text);
    return ok;
}

// One line, without outer spaces.
static String one_line(StringView text) {
    String s = string_from(sv_trim(text));
    for (isize i = 0; i < s.len; ++i) {
        if (s.data[i] == '\n' || s.data[i] == '\r') s.data[i] = ' ';
    }
    return s;
}

isize custom_engines_put(CustomEngineVec *list, StringView id, StringView name, StringView kind, StringView command,
                         StringView analysis_command) {
    CustomEngine *e = id.len ? find(list, id) : NULL;
    if (!e) {
        char fresh[32];
        for (i32 n = 1;; ++n) {   // the first number not in use
            snprintf(fresh, sizeof(fresh), "custom-%d", n);
            if (!find(list, sv(fresh))) break;
        }
        vec_push(list, (CustomEngine){ .id = string_from(sv(fresh)) });
        e = &vec_last(list);
    }
    string_free(&e->name), string_free(&e->kind), string_free(&e->command), string_free(&e->analysis_command);
    e->name = one_line(name);
    e->kind = one_line(kind);
    e->command = one_line(command);
    e->analysis_command = one_line(analysis_command);
    return (isize)(e - list->items);
}

void custom_engines_remove(CustomEngineVec *list, isize index) {
    if (index < 0 || index >= list->len) return;
    custom_engine_free(&list->items[index]);
    for (isize i = index; i + 1 < list->len; ++i) list->items[i] = list->items[i + 1];
    list->len--;
}
