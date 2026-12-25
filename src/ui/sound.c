#include "ui/sound.h"

#include "base/log.h"
#include "platform/os.h"
#include "ui/ui.h"

#include <stdio.h>

static void list_free(UiSoundList *l) {
    for (i32 i = 0; i < l->count; ++i) UnloadSound(l->sounds[i]);
    *l = (UiSoundList){ .last = -1 };
}

// <assets>/sounds/<set>/<name>1.mp3, <name>2.mp3, ...: as many as there are.
static void list_load(Ui *ui, StringView set, const char *name, UiSoundList *l) {
    list_free(l);
    for (i32 i = 1; i <= UI_SOUND_VARIANTS; ++i) {
        char file[64];
        snprintf(file, sizeof(file), "%s%d.mp3", name, i);
        String dir = path_join(string_sv(&ui->app->assets_dir), SV("sounds")), in_set = path_join(string_sv(&dir), set);
        String path = path_join(string_sv(&in_set), sv(file));
        bool there = os_file_exists(string_sv(&path));
        if (there) {
            Sound sound = LoadSound(string_cstr(&path));
            if (IsSoundValid(sound)) l->sounds[l->count++] = sound;
            else log_warn("sound: cannot read %s", string_cstr(&path));
        }
        string_free(&dir);
        string_free(&in_set);
        string_free(&path);
        if (!there) break;
    }
}

// The set's name is a folder's: nothing that leaves assets/sounds.
static bool set_name_ok(StringView set) {
    if (!set.len || sv_eq(set, SV("none"))) return false;
    for (isize i = 0; i < set.len; ++i) {
        char c = set.data[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_')) return false;
    }
    return true;
}

static bool sounds_ready(Ui *ui, StringView set) {
    UiSounds *s = &ui->sounds;
    if (!s->device_tried) {
        s->device_tried = true;
        InitAudioDevice();
        s->device_ready = IsAudioDeviceReady();
        if (!s->device_ready) log_warn("sound: no sound device");
        s->random = (u32)(os_time_seconds() * 1000.0) | 1u;
    }
    if (!s->device_ready) return false;
    if (!sv_eq(string_sv(&s->set), set)) {
        list_load(ui, set, "stone", &s->stone);
        list_load(ui, set, "capture", &s->capture);
        string_free(&s->set);
        s->set = string_from(set);
        log_info("sound: set " SV_FMT " (%d stone, %d capture)", SV_ARG(set), s->stone.count, s->capture.count);
    }
    return true;
}

void ui_sound_board(Ui *ui, const Board *board) {
    MoveSound which = move_sound_update(&ui->move_sound, board);   // (always: the board seen last stays current)
    const Config *c = &ui->app->config;
    StringView set = string_sv(&c->sound_set);
    if (which == MOVE_SOUND_NONE || c->sound_volume <= 0.0f || !set_name_ok(set)) return;
    if (ui->app->options.window.len > 0 || !sounds_ready(ui, set)) return;   // (a pop-up's own window has no game of its own to sound)
    UiSounds *s = &ui->sounds;
    UiSoundList *l = which == MOVE_SOUND_CAPTURE && s->capture.count > 0 ? &s->capture : &s->stone;
    if (l->count == 0) return;
    s->random = s->random * 1664525u + 1013904223u;
    l->last = move_sound_pick(l->count, l->last, s->random >> 8);
    SetSoundVolume(l->sounds[l->last], CLAMP(c->sound_volume, 0.0f, 1.0f));
    PlaySound(l->sounds[l->last]);
}

void ui_sound_shutdown(Ui *ui) {
    UiSounds *s = &ui->sounds;
    if (s->device_ready) {
        list_free(&s->stone);
        list_free(&s->capture);
        CloseAudioDevice();
    }
    string_free(&s->set);
    *s = (UiSounds){ 0 };
}
