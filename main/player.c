#include "player.h"

#include <stdio.h>
#include <string.h>

#include "accents.h"
#include "cJSON.h"

// Some titles spell "é" as "e" followed by a separate accent (U+0300-U+036F), which the font
// can't draw. Join the two, or drop the accent if there is no such character in the font.
// Never cuts a UTF-8 character in half.
static void copy_text(char *dst, size_t size, const char *src)
{
    const unsigned char *s = (const unsigned char *)(src ? src : "");
    size_t n = 0;
    while (*s) {
        if ((s[0] == 0xCC && (s[1] & 0xC0) == 0x80) || (s[0] == 0xCD && s[1] >= 0x80 && s[1] <= 0xAF)) {
            unsigned accent = (s[0] & 0x1F) << 6 | (s[1] & 0x3F);
            s += 2;
            for (size_t i = 0; n > 0 && i < sizeof ACCENTS / sizeof *ACCENTS; i++) {
                if (ACCENTS[i].base != dst[n - 1] || ACCENTS[i].accent != accent) continue;
                if (n + 1 < size) {
                    dst[n - 1] = (char)(0xC0 | ACCENTS[i].joined >> 6);
                    dst[n++] = (char)(0x80 | (ACCENTS[i].joined & 0x3F));
                }
                break;
            }
            continue;
        }
        size_t len = 1;
        while ((s[len] & 0xC0) == 0x80) len++;
        if (n + len >= size) break;
        memcpy(dst + n, s, len);
        n += len;
        s += len;
    }
    dst[n] = '\0';
}

static const char *get_string(const cJSON *obj, const char *key)
{
    return cJSON_GetStringValue(cJSON_GetObjectItem(obj, key));
}

static int get_int(const cJSON *obj, const char *key, int fallback)
{
    const cJSON *item = cJSON_GetObjectItem(obj, key);
    return cJSON_IsNumber(item) ? item->valueint : fallback;
}

static bool apply(player_t *p, const char *type, const cJSON *data)
{
    if (!strcmp(type, "WebSocketEventPlaybackState")) {
        const char *value = get_string(data, "value");
        if (!value) return false;
        p->playing = !strcmp(value, "started") || !strcmp(value, "buffering");
        return true;
    }
    if (!strcmp(type, "WebSocketEventPlaybackProgress")) {
        p->progress = get_int(data, "progress", p->progress);
        return true;
    }
    if (!strcmp(type, "WebSocketEventPlaybackMetadata")) {
        copy_text(p->title, sizeof p->title, get_string(data, "title"));
        copy_text(p->artist, sizeof p->artist, get_string(data, "artistName"));
        p->duration = get_int(data, "totalDurationSeconds", 0);
        return true;
    }
    if (!strcmp(type, "WebSocketEventSourceChange")) {
        copy_text(p->source, sizeof p->source, get_string(data, "name"));
        return true;
    }
    if (!strcmp(type, "WebSocketEventVolume")) {
        p->volume = get_int(cJSON_GetObjectItem(data, "level"), "level", p->volume);
        const cJSON *muted = cJSON_GetObjectItem(cJSON_GetObjectItem(data, "muted"), "muted");
        if (cJSON_IsBool(muted)) p->muted = cJSON_IsTrue(muted);
        return true;
    }
    return false;
}

bool player_apply_event(player_t *p, const char *json, size_t len)
{
    cJSON *root = cJSON_ParseWithLength(json, len);
    const char *type = get_string(root, "eventType");
    bool changed = type && apply(p, type, cJSON_GetObjectItem(root, "eventData"));
    cJSON_Delete(root);
    return changed;
}

bool player_apply_presets(player_t *p, const char *json, size_t len)
{
    cJSON *root = cJSON_ParseWithLength(json, len);
    if (!cJSON_IsObject(root)) {
        cJSON_Delete(root);
        return false;
    }
    for (int i = 0; i < PRESET_COUNT; i++) {
        char slot[4];
        snprintf(slot, sizeof slot, "%d", i + 1);
        const cJSON *preset = cJSON_GetObjectItem(root, slot);
        const char *name = get_string(preset, "title");
        if (!name) name = get_string(cJSON_GetObjectItem(preset, "content"), "label");
        if (!name) name = get_string(preset, "name");
        copy_text(p->presets[i], sizeof p->presets[i], name);
    }
    cJSON_Delete(root);
    return true;
}
