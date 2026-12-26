// Sound tab: volumes, channel count and audio output device.
#include <string.h>

#include "imgui.h"
#include "ui/menu_tabs.h"
#include "ui/option_rows.h"

extern "C" {
#include "cfg.h"
#include "ui_text.h"
enum { AUDIO_DEVICE_NAME_MAX = 256 };
int audio_output_devices(char (*names)[AUDIO_DEVICE_NAME_MAX], int max);
}

static const char *const kSoundKeys[] = {
    "VOLUME", "VOLUME_MUSIC", "VOLUME_SFX", "VOLUME_VOICE", "AUDIO_CHANNELS", "AUDIO_DEVICE",
};

int tab_sound_keys(const char *const **out) {
    *out = kSoundKeys;
    return (int)(sizeof kSoundKeys / sizeof *kSoundKeys);
}

enum { MAX_AUDIO_DEVICES = 16 };
static char g_audio_names[MAX_AUDIO_DEVICES][AUDIO_DEVICE_NAME_MAX];
static int g_audio_n;

static void row_audio_device(void) {
    if (!opt_count_only()) {
        static int last_frame = -2;
        static double next_list;
        int frame = ImGui::GetFrameCount();
        double now = ImGui::GetTime();
        if (frame != last_frame + 1 || now >= next_list) {
            g_audio_n = audio_output_devices(g_audio_names, MAX_AUDIO_DEVICES);
            next_list = now + 1.0;
        }
        last_frame = frame;
    }
    const char *vals[MAX_AUDIO_DEVICES + 1], *names[MAX_AUDIO_DEVICES + 1];
    vals[0] = "";
    names[0] = menu_text(UI_MENU_AUDIO_DEVICE_DEFAULT);
    for (int i = 0; i < g_audio_n; i++) vals[i + 1] = names[i + 1] = g_audio_names[i];
    int cur = strcmp(cfg_value("TOTK_AUDIO_DEVICE"), "default") ? -1 : 0;
    opt_choice_list("TOTK_AUDIO_DEVICE", UI_MENU_AUDIO_DEVICE, vals, names, g_audio_n + 1, UI_MENU_AUDIO_DEVICE_DESC,
                    cur);
}

void tab_sound_rows(float scale) {
    (void)scale;
    opt_group(UI_MENU_TAB_SOUND);
    opt_slider("TOTK_VOLUME", UI_MENU_VOLUME, 0, 200, UI_MENU_VOLUME_DESC, 5, "%.0f %%");
    opt_slider("TOTK_VOLUME_MUSIC", UI_MENU_VOLUME_MUSIC, 0, 100, UI_MENU_VOLUME_MUSIC_DESC, 5, "%.0f %%");
    opt_slider("TOTK_VOLUME_SFX", UI_MENU_VOLUME_SFX, 0, 100, UI_MENU_VOLUME_SFX_DESC, 5, "%.0f %%");
    opt_slider("TOTK_VOLUME_VOICE", UI_MENU_VOLUME_VOICE, 0, 100, UI_MENU_VOLUME_VOICE_DESC, 5, "%.0f %%");
    static const UiTextId channels[] = {UI_MENU_CHANNELS_AUTO, UI_MENU_CHANNELS_STEREO, UI_MENU_CHANNELS_51};
    opt_choice("TOTK_AUDIO_CHANNELS", UI_MENU_AUDIO_CHANNELS, channels, 3, UI_MENU_AUDIO_CHANNELS_DESC);
    row_audio_device();
}
