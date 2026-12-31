// Shrine exits in the 1.4.3 BYML v7 placement and start position tables.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fs.h"
#include "travel_anchors.h"

typedef struct {
    uint8_t *data;
    size_t size;
} Byml;

enum { STRING = 0xa0, ARRAY = 0xc0, DICT = 0xc1, STRINGS = 0xc2, FLOAT32 = 0xd2 };

static uint32_t word(const uint8_t *p) {
    uint32_t value;
    memcpy(&value, p, sizeof value);
    return value;
}

// Nodes start with a type byte and a 24-bit count. Array types precede the aligned value table.
static const uint8_t *node(Byml file, size_t offset, unsigned type) {
    if (offset < 16 || (offset & 3) || offset > file.size || file.size - offset < 4) return NULL;
    const uint8_t *p = file.data + offset;
    if (p[0] != type) return NULL;
    size_t count = word(p) >> 8;
    size_t bytes = count * (type == DICT ? 8 : 4);
    if (type == ARRAY) bytes += (count + 3) & ~(size_t)3;
    return bytes <= file.size - offset - 4 ? p : NULL;
}

static int matches(Byml file, size_t table, unsigned index, const char *name) {
    const uint8_t *p = node(file, table, STRINGS);
    if (!p || index >= word(p) >> 8) return 0;
    size_t offset = word(p + 4 + index * 4);
    size_t len = strlen(name) + 1;
    return offset >= 4 + (word(p) >> 8) * 4 && offset <= file.size - table &&
           len <= file.size - table - offset && !memcmp(p + offset, name, len);
}

// The outdoor gate has one placement under a variable map cell name. A NULL key selects
// that sole child. Reject ambiguous placements instead of warming an arbitrary cell.
static const uint8_t *field(Byml file, const uint8_t *dict, const char *key, unsigned type) {
    if (!dict) return NULL;
    unsigned count = word(dict) >> 8;
    if (!key && count != 1) return NULL;
    for (unsigned i = 0; i < count; i++) {
        const uint8_t *entry = dict + 4 + i * 8;
        if (key && !matches(file, word(file.data + 4), word(entry) & 0xffffff, key)) continue;
        if (entry[3] != type) return NULL;
        if (type == STRING) return entry + 4;
        return node(file, word(entry + 4), type);
    }
    return NULL;
}

static int position(const uint8_t *array, float out[3]) {
    if (!array || word(array) >> 8 != 3) return 0;
    for (unsigned i = 0; i < 3; i++) {
        if (array[4 + i] != FLOAT32) return 0;
        if ((word(array + 8 + i * 4) & 0x7f800000) == 0x7f800000) return 0;
    }
    memcpy(out, array + 8, 3 * sizeof(float));
    return 1;
}

static int indoor_exits(Byml file, const uint8_t *root, float anchors[2][3]) {
    const uint8_t *actors = field(file, root, "Actors", ARRAY);
    if (!actors) return 0;
    unsigned count = word(actors) >> 8;
    const uint8_t *values = actors + 4 + ((count + 3) & ~3u);
    unsigned strings = word(file.data + 8), found = 0;
    // BYML can share nodes. Bound the total scan even if many actors refer to one large dictionary.
    size_t remaining = file.size / 8;
    for (unsigned i = 0; i < count; i++) {
        if (actors[4 + i] != DICT) continue;
        const uint8_t *actor = node(file, word(values + i * 4), DICT);
        if (!actor || (word(actor) >> 8) > remaining) return 0;
        remaining -= word(actor) >> 8;
        const uint8_t *name = field(file, actor, "Name", STRING);
        if (!name) continue;
        unsigned slot;
        if (matches(file, strings, word(name), "LeaveSmallDungeonPos")) slot = 0;
        else if (matches(file, strings, word(name), "SmallDungeonExit")) slot = 1;
        else continue;
        const uint8_t *kind = field(file, actor, "Gyaml", STRING);
        if (!kind || !matches(file, strings, word(kind), "DestinationAnchor")) continue;
        if ((found & (1u << slot)) || !position(field(file, actor, "Translate", ARRAY), anchors[slot])) return 0;
        found |= 1u << slot;
    }
    return found == 3;
}

static const uint8_t *load_table(const char *path, Byml *file) {
    size_t size;
    void *packed = romfs_load(path, &size, "skipping shrine exit prefetch");
    if (!packed) return NULL;
    uint8_t *data = romfs_zs_unpack(packed, size, 1024 * 1024, &file->size);
    free(packed);
    if (!data || file->size < 16 || memcmp(data, "YB\x07\x00", 4)) {
        free(data);
        return NULL;
    }
    file->data = data;
    return node(*file, word(data + 12), DICT);
}

int travel_anchors(unsigned id, float anchors[2][3], float outdoor[3]) {
    static unsigned cached_id = UINT_MAX;
    static float cached_anchors[2][3], cached_outdoor[3];
    if (id == cached_id) {
        memcpy(anchors, cached_anchors, sizeof cached_anchors);
        memcpy(outdoor, cached_outdoor, sizeof cached_outdoor);
        return 1;
    }
    if (id > 999) return 0;
    char path[64], key[32];
    snprintf(path, sizeof path, "Banc/SmallDungeon/Dungeon%03u_Static.bcett.byml.zs", id);
    Byml inside = {0}, outside = {0};
    float exits[2][3];
    const uint8_t *root = load_table(path, &inside);
    int ok = indoor_exits(inside, root, exits);
    free(inside.data);
    if (!ok) return 0;

    snprintf(key, sizeof key, "StartPos_CDungeon%03u_Gate", id);
    root = load_table("Banc/MainField/StartPos/MainField.startpos.byml.zs", &outside);
    const uint8_t *gate = field(outside, root, key, DICT);
    const uint8_t *cell = field(outside, gate, NULL, DICT);
    ok = position(field(outside, cell, "Trans", ARRAY), outdoor);
    free(outside.data);
    if (ok) {
        memcpy(anchors, exits, sizeof exits);
        memcpy(cached_anchors, exits, sizeof exits);
        memcpy(cached_outdoor, outdoor, sizeof cached_outdoor);
        cached_id = id;
    }
    return ok;
}
