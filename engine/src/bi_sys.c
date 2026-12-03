/* audio, input, window and device builtins + registry */
#include "bi.h"

void audio_set_channels(int n);

/* ---------------------------------------------------------------- audio */
int g_snd_mute;    /* (natives2.c writer_more: the letters typed in the same tick play no second blip) */
BI(audio_play_sound) { if (g_snd_mute) { ret_real(ret, -1); return; } ret_real(ret, audio_play(AI(argc, a, 0), AI(argc, a, 1), AI(argc, a, 2))); }
BI(audio_stop_sound) { UNUSED; if (!g_snd_mute) audio_stop(AI(argc, a, 0)); }
BI(audio_stop_all) { UNUSED; audio_stop_all(); }
BI(audio_is_playing) { ret_real(ret, audio_is_playing(AI(argc, a, 0))); }
BI(audio_pause_sound) { UNUSED; audio_pause(AI(argc, a, 0), 1); }
BI(audio_resume_sound) { UNUSED; audio_pause(AI(argc, a, 0), 0); }
BI(audio_pause_all) { UNUSED; audio_pause_all(1); }
BI(audio_resume_all) { UNUSED; audio_pause_all(0); }
BI(audio_sound_gain) { UNUSED; audio_gain(AI(argc, a, 0), AN(argc, a, 1), AN(argc, a, 2)); }
BI(audio_sound_get_gain) { ret_real(ret, audio_get_gain(AI(argc, a, 0))); }
BI(audio_sound_pitch) { UNUSED; audio_pitch(AI(argc, a, 0), AN(argc, a, 1)); }
BI(audio_sound_get_pitch) { ret_real(ret, audio_get_pitch(AI(argc, a, 0))); }
BI(audio_sound_get_track_position) { ret_real(ret, audio_get_pos(AI(argc, a, 0))); }
BI(audio_sound_set_track_position) { UNUSED; audio_set_pos(AI(argc, a, 0), AN(argc, a, 1)); }
BI(audio_channel_num) { UNUSED; audio_set_channels(AI(argc, a, 0)); }
BI(audio_master_gain) { extern double g_master_volume; UNUSED; g_master_volume = AN(argc, a, 0); }
BI(audio_exists) { int s = AI(argc, a, 0); ret_real(ret, s >= 0 && s < G.nsnd); }
BI(audio_get_name) {
    int s = AI(argc, a, 0);
    if (s >= 0 && s < G.nsnd) { str_ref(G.snd[s].name); ret_str(ret, G.snd[s].name); }
    else ret_cstr(ret, "");
}

/* ---------------------------------------------------------------- input */
BI(keyboard_check) { ret_real(ret, key_down(AI(argc, a, 0))); }
BI(keyboard_check_direct) { ret_real(ret, key_down(AI(argc, a, 0))); }
BI(keyboard_check_pressed) { ret_real(ret, key_pressed(AI(argc, a, 0))); }
BI(keyboard_check_released) { ret_real(ret, key_released(AI(argc, a, 0))); }
BI(keyboard_clear) { UNUSED; input_clear(AI(argc, a, 0)); }
BI(keyboard_key_press) { UNUSED; input_sim(AI(argc, a, 0), 1); }
BI(keyboard_key_release) { UNUSED; input_sim(AI(argc, a, 0), 0); }
BI(io_clear) { int k; UNUSED; for (k = 0; k < 256; k++) input_clear(k); }
BI(mouse_check_button) { UNUSED; ret_real(ret, 0); }
BI(mouse_check_button_pressed) { UNUSED; ret_real(ret, 0); }
BI(gamepad_is_connected) { UNUSED; ret_real(ret, 0); }
BI(gamepad_get_device_count) { UNUSED; ret_real(ret, 0); }
BI(gamepad_button_check) { UNUSED; ret_real(ret, 0); }
BI(gamepad_button_check_pressed) { UNUSED; ret_real(ret, 0); }
BI(gamepad_axis_value) { UNUSED; ret_real(ret, 0); }
BI(joystick_exists) { UNUSED; ret_real(ret, 0); }
BI(joystick_buttons) { UNUSED; ret_real(ret, 0); }
BI(joystick_check_button) { UNUSED; ret_real(ret, 0); }
BI(joystick_direction) { UNUSED; ret_real(ret, 101); }
BI(joystick_has_pov) { UNUSED; ret_real(ret, 0); }
BI(joystick_pov) { UNUSED; ret_real(ret, -1); }
BI(joystick_xpos) { UNUSED; ret_real(ret, 0); }
BI(joystick_ypos) { UNUSED; ret_real(ret, 0); }

/* --------------------------------------------------------------- window */
BI(window_get_width) { UNUSED; ret_real(ret, G.win_w > 0 ? G.win_w : 640); }
BI(window_get_height) { UNUSED; ret_real(ret, G.win_h > 0 ? G.win_h : 480); }
BI(window_get_x) { UNUSED; ret_real(ret, 0); }
BI(window_get_y) { UNUSED; ret_real(ret, 0); }
BI(window_get_fullscreen) { UNUSED; ret_real(ret, 1); }
BI(window_set_fullscreen) { UNUSED; }
BI(window_set_caption) { UNUSED; }
BI(window_set_position) { UNUSED; }
BI(window_set_size) { UNUSED; }
BI(window_center) { UNUSED; }
BI(display_get_width) { UNUSED; ret_real(ret, 640); }
BI(display_get_height) { UNUSED; ret_real(ret, 480); }
BI(display_reset) { UNUSED; }
BI(display_set_gui_size) { UNUSED; }

const BiEntry bi_sys[] = {
    REG(audio_play_sound), REG(audio_stop_sound), REG(audio_stop_all), REG(audio_is_playing),
    REG(audio_pause_sound), REG(audio_resume_sound), REG(audio_pause_all), REG(audio_resume_all),
    REG(audio_sound_gain), REG(audio_sound_get_gain), REG(audio_sound_pitch), REG(audio_sound_get_pitch),
    REG(audio_sound_get_track_position), REG(audio_sound_set_track_position), REG(audio_channel_num),
    REG(audio_master_gain), REG(audio_exists), REG(audio_get_name),
    REG(keyboard_check), REG(keyboard_check_direct), REG(keyboard_check_pressed), REG(keyboard_check_released),
    REG(keyboard_clear), REG(keyboard_key_press), REG(keyboard_key_release), REG(io_clear),
    REG(mouse_check_button), REG(mouse_check_button_pressed),
    REG(gamepad_is_connected), REG(gamepad_get_device_count), REG(gamepad_button_check),
    REG(gamepad_button_check_pressed), REG(gamepad_axis_value),
    REG(joystick_exists), REG(joystick_buttons), REG(joystick_check_button), REG(joystick_direction),
    REG(joystick_has_pov), REG(joystick_pov), REG(joystick_xpos), REG(joystick_ypos),
    REG(window_get_width), REG(window_get_height), REG(window_get_x), REG(window_get_y),
    REG(window_get_fullscreen), REG(window_set_fullscreen), REG(window_set_caption), REG(window_set_position),
    REG(window_set_size), REG(window_center), REG(display_get_width), REG(display_get_height),
    REG(display_reset), REG(display_set_gui_size),
    {NULL, NULL}
};

/* ------------------------------------------------------------- registry */
extern const BiEntry bi_core[], bi_game[], bi_draw[], bi_ds[], bi_file[];
static const BiEntry *tables[] = {bi_core, bi_game, bi_draw, bi_ds, bi_file, bi_sys, NULL};

BuiltinFn builtin_lookup(const char *name) {
    int t, i;
    for (t = 0; tables[t]; t++)
        for (i = 0; tables[t][i].name; i++)
            if (!strcmp(tables[t][i].name, name)) return tables[t][i].fn;
    fprintf(stderr, "note: builtin '%s' not implemented\n", name);
    return NULL;
}
