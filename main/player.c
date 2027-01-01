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

// The medium one is enough here. Addresses can't be cut off, so a longer one is left out.
static const char *find_art(const cJSON *art)
{
    const char *best = "";
    const cJSON *a;
    cJSON_ArrayForEach(a, art) {
        const char *url = get_string(a, "url"), *size = get_string(a, "size");
        if (!url || strncmp(url, "http", 4) || strlen(url) >= ART_MAX) continue;
        bool medium = size && !strcmp(size, "medium");
        if (medium || !best[0]) best = url;
        if (medium) break;
    }
    return best;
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
        copy_text(p->art, sizeof p->art, find_art(cJSON_GetObjectItem(data, "art")));
        copy_text(p->leader, sizeof p->leader, get_string(cJSON_GetObjectItem(data, "remoteLeader"), "friendlyName"));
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
    if (!strcmp(type, "WebSocketEventBeolinkJoinResult")) {
        const char *status = get_string(data, "status"), *error = get_string(data, "error");
        if (!status || strcmp(status, "failed")) return false;
        copy_text(p->link_error, sizeof p->link_error, error && error[0] ? error : "unknown");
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

static bool listens(const cJSON *listeners, const char *jid)
{
    const cJSON *item;
    cJSON_ArrayForEach(item, listeners) {
        const char *other = get_string(item, "jid");
        if (other && !strcmp(other, jid)) return true;
    }
    return false;
}

static const peer_t *find_peer(const player_t *p, const char *jid)
{
    for (int i = 0; i < p->peer_count; i++)
        if (!strcmp(p->peers[i].jid, jid)) return &p->peers[i];
    return NULL;
}

bool player_apply_peers(player_t *p, const char *peers_json, const char *listeners_json)
{
    cJSON *peers = cJSON_Parse(peers_json), *listeners = cJSON_Parse(listeners_json);
    bool ok = cJSON_IsArray(peers) && cJSON_IsArray(listeners);
    if (ok) {
        static peer_t list[PEERS_MAX]; // too large for the stack; callers hold the LVGL lock
        int count = 0;
        const cJSON *item;
        cJSON_ArrayForEach(item, peers) {
            const char *jid = get_string(item, "jid"), *name = get_string(item, "friendlyName");
            if (count == PEERS_MAX) break;
            if (!jid || strlen(jid) >= sizeof list->jid) continue;
            peer_t *peer = &list[count++];
            memset(peer, 0, sizeof *peer);
            copy_text(peer->name, sizeof peer->name, name && name[0] ? name : jid);
            strcpy(peer->jid, jid);
            copy_text(peer->address, sizeof peer->address, get_string(item, "ipAddress"));
            const peer_t *before = find_peer(p, jid);
            peer->waiting = before && before->waiting;
            peer->linked = peer->waiting || listens(listeners, jid);
            peer->volume = before && peer->linked ? before->volume : -1;
        }
        memcpy(p->peers, list, sizeof list);
        p->peer_count = count;
    }
    cJSON_Delete(peers);
    cJSON_Delete(listeners);
    return ok;
}
