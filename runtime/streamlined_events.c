// Optional presentation shortcuts inspired by Bigfish1991's Streamlined Repetitive Events.
#include "host.h"
#include "ui/menu.h"
#include "input.h"
#include "fs.h"
#include "platform/platform.h"
#include <stdio.h>

#if __has_include("patches.h")
#include "patches.h"
#endif
#ifdef RT_PATCH_PAGE
// Read the relocated 1.4.3 EventFlow structures. Check each range before following an asset or caller pointer.
static int valid(uint64_t a, size_t n) { return a && mem_guest_readable(a, n); }
static uint16_t u16(uint64_t a) { uint16_t v; memcpy(&v, (void *)(uintptr_t)a, sizeof v); return v; }
static uint32_t u32(uint64_t a) { uint32_t v; memcpy(&v, (void *)(uintptr_t)a, sizeof v); return v; }
static uint64_t u64(uint64_t a) { uint64_t v; memcpy(&v, (void *)(uintptr_t)a, sizeof v); return v; }

static int prefixed(uint64_t a, const char *prefix) {
    size_t n = strlen(prefix);
    return valid(a, 2 + n) && u16(a) > n && !memcmp((void *)(uintptr_t)(a + 2), prefix, n);
}
// UIPickUpScreen's regular producer (1.4.3 main+0x21681a4) takes a live world
// actor. Scripted rewards arrive by name. Supply the same queued record to its renderer
// (main+0x2167a38), which owns localization, icons, presentation and duration.
#define PICKUP_MAIN UINT64_C(0x7000000000)
typedef struct {
    uint64_t text;
    int32_t capacity;
    char storage[64];
} PickupText;
typedef struct {
    PickupText actor;
    int32_t comparison, padding;
    PickupText attachment;
    int32_t effect, value;
} PickupRow;
_Static_assert(sizeof(PickupRow) == 0xb0 && offsetof(PickupRow, attachment) == 0x58 &&
               offsetof(PickupRow, effect) == 0xa8, "pickup row ABI");

static uint64_t address_of(const void *p) { return (uint64_t)(uintptr_t)p; }

static int pickup_fits(const PickupText *text, size_t length) {
    return text->text == address_of(text->storage) && text->capacity > 0 &&
           (unsigned)text->capacity <= sizeof text->storage && length < (unsigned)text->capacity;
}

enum { ROWS = 3, ROW_OFFSET = 0x1e0, COUNT_OFFSET = ROW_OFFSET + ROWS * sizeof(PickupRow) };

static uint64_t pickup_wake(uint64_t screen) {
    if ((screen & 7) || !valid(screen, COUNT_OFFSET + 4)) return 0;
    uint64_t table = u64(screen);
    if (!valid(table, 0x30)) return 0;
    uint64_t wake = u64(table + 0x28);
    return wake >= PICKUP_MAIN && wake < PICKUP_MAIN + 0x2bba000 && !(wake & 3) ? wake : 0;
}

static int queue_pickup(Cpu *c, uint64_t screen, const char *actor, const char *attachment,
                        int32_t effect, int32_t value) {
    uint64_t wake = pickup_wake(screen);
    if (!wake) return 0;
    size_t n = strlen(actor), m = strlen(attachment);
    PickupRow *rows = (PickupRow *)(uintptr_t)(screen + ROW_OFFSET);
    int32_t *count = (int32_t *)(uintptr_t)(screen + COUNT_OFFSET);
    int32_t index = __atomic_load_n(count, __ATOMIC_ACQUIRE);
    for (;;) {
        if ((unsigned)index >= ROWS || !pickup_fits(&rows[index].actor, n) ||
            !pickup_fits(&rows[index].attachment, m)) return 0;
        // Same per-frame reservation as the world pickup producer. Busy slots belong
        // to the game. A saturated queue is retried on a later update.
        if (__atomic_compare_exchange_n(count, &index, index + 1, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) break;
    }
    PickupRow *row = &rows[index];
    memcpy(row->actor.storage, actor, n + 1);
    memcpy(row->attachment.storage, attachment, m + 1);
    row->comparison = -1;  // no live actor-specific attack comparison
    row->effect = effect;
    row->value = effect ? value : 0;
    rt_call(c, wake, 2, screen, UINT64_C(3));
    return 1;
}

// These are the same ActorInfo, PouchActorInfo and GameData lookups used by the
// 1.4.3 UI. In particular a prepared NPC meal shares its recipe's discovery flag.
static const char *guest_text(uint64_t a) {
    return valid(a, 64) && memchr((void *)(uintptr_t)a, 0, 64) ? (const char *)(uintptr_t)a : NULL;
}

typedef struct {
    uint64_t text;
    int32_t units, reserved;
    uint64_t index;
} GuestMessage;

// The game's item labels are already formatted for the selected language. Only
// a plain name is needed here, so the lookup leaves naming-related GameData alone.
static int copy_label(char out[ITEM_RECEIPT_BYTES],const GuestMessage *msg) {
    if(msg->units<=0 || msg->units>192 || !valid(msg->text,2*(size_t)msg->units)) return 0;
    const uint16_t *text=(const uint16_t *)(uintptr_t)msg->text;
    size_t n=0;
    for(int i=0;i<msg->units;i++) {
        uint32_t cp=text[i];
        if(!cp) break;
        if(cp==14 || cp==15) {   // MSBT inline formatting, including Spanish grammatical tags
            int tag_units = cp==14 ? 3 : 2;
            if(i+tag_units>=msg->units) return 0;
            if(cp==14) tag_units += (text[i+tag_units]+1)/2;
            if(i+tag_units>=msg->units) return 0;
            i+=tag_units;
            continue;
        }
        if(cp<32) continue;
        if(cp>=0xd800 && cp<=0xdbff) {
            if(i+1>=msg->units || text[i+1]<0xdc00 || text[i+1]>0xdfff) return 0;
            cp=0x10000+((cp-0xd800)<<10)+(text[++i]-0xdc00);
        } else if(cp>=0xdc00 && cp<=0xdfff) return 0;
        unsigned bytes=cp<0x80?1:cp<0x800?2:cp<0x10000?3:4;
        if(n+bytes>=ITEM_RECEIPT_BYTES) break;
        static const unsigned lead[]={0,0,0xc0,0xe0,0xf0};
        unsigned shift=(bytes-1)*6;
        out[n++]=(char)(lead[bytes] | (cp>>shift));
        while(shift) {
            shift-=6;
            out[n++]=(char)(0x80 | ((cp>>shift)&0x3f));
        }
    }
    out[n]=0;
    return n!=0;
}

static int seen_flag(Cpu *c, uint32_t hash, uint8_t *value) {
    uint64_t game_data = u64(PICKUP_MAIN + 0x3ad66b0);
    *value = 0;
    return game_data && (rt_call(c, PICKUP_MAIN + 0x8a1964, 3, game_data,
                                address_of(value), (uint64_t)hash) & 1) && *value;
}

// A scripted outfit or treasure can be committed several scenes before its author
// explicitly presents it. Keep the distinction between "just added" and "already
// discovered" until the native first-time window has actually handled that item.
// Index by the game's own scalar-bool row, shared by aliases of the same item.
enum { DISCOVERY_SLOTS = 32768 };  // 21,414 scalar bools in the supported 1.4.3 list
static uint32_t discovered[DISCOVERY_SLOTS], discovery_epoch = 2;

// EventFlow can grant several rewards with the gameplay HUD hidden. Store values, never
// guest pointers, until the regular pickup screen can display each one.
typedef struct {
    char actor[64], attachment[64], label[ITEM_RECEIPT_BYTES];
    int32_t effect, value;
    int in_dialogue;
    uint64_t accepted_at;
} PendingPickup;
enum { PENDING_PICKUPS = 16 };
static PendingPickup pending[PENDING_PICKUPS];
static PlatMutex receipt_lock = PLAT_MUTEX_INIT;
static unsigned head, queued;
static int publishing;
static uint64_t next_notice;
static int quick_events_set = -1;
static int disable_after_reward;
static uint64_t seed_until, seed_poll_at, seed_retry_at;
static unsigned seed_generation;
enum { CAMP_IDLE, CAMP_HANDOVER, CAMP_REOPEN, CAMP_ANIMATE };
static int camp_seed;  // protected by receipt_lock
static uint64_t pickup_node, pickup_window;
static int pickup_confirmed;
static int32_t seed_before;
enum { SEED_DISPLAY = 1, SEED_REQUEST = 2 };

static ItemReceipt displayed[ITEM_RECEIPT_ROWS];
static uint64_t last_display_until;

int streamlined_item_receipts(ItemReceipt out[ITEM_RECEIPT_ROWS], uint64_t now) {
    uint64_t until = __atomic_load_n(&last_display_until, __ATOMIC_ACQUIRE);
    if (!until) return 0;
    if (!now) now = plat_now_ns();
    if (now >= until) {
        __atomic_compare_exchange_n(&last_display_until, &until, 0, 0, __ATOMIC_RELAXED, __ATOMIC_RELAXED);
        return 0;
    }
    int count=0;
    plat_mutex_lock(&receipt_lock);
    for(unsigned i=0;i<ITEM_RECEIPT_ROWS;i++)
        if(now<displayed[i].until) out[count++]=displayed[i];
    plat_mutex_unlock(&receipt_lock);
    return count;
}

static int display_receipt(const char *label, uint64_t now) {
    if(!*label) return 0;
    for(unsigned i=0;i<ITEM_RECEIPT_ROWS;i++) {
        if(now<displayed[i].until) continue;
        displayed[i].until=now+3500000000ull;
        strcpy(displayed[i].label,label);
        __atomic_store_n(&last_display_until,displayed[i].until,__ATOMIC_RELEASE);
        return 1;
    }
    return 0;
}

static int hold_pickup(const char *actor, const char *attachment, const char *label,
                       int effect, int value, int in_dialogue) {
    plat_mutex_lock(&receipt_lock);
    unsigned n = queued;
    if (n < PENDING_PICKUPS) {
        PendingPickup *p = &pending[(head + n) % PENDING_PICKUPS];
        strcpy(p->actor, actor);
        strcpy(p->attachment, attachment);
        strcpy(p->label, label);
        p->in_dialogue = in_dialogue;
        p->accepted_at = plat_now_ns();
        p->effect = effect;
        p->value = value;
        if (!n) next_notice = p->accepted_at + 180000000;
        __atomic_store_n(&queued, n + 1, __ATOMIC_RELEASE);
    }
    plat_mutex_unlock(&receipt_lock);
    return n < PENDING_PICKUPS;
}

static void publish_pickup(Cpu *c) {
    uint64_t now = plat_now_ns();
    plat_mutex_lock(&receipt_lock);
    if (!queued || now < next_notice) {
        plat_mutex_unlock(&receipt_lock);
        return;
    }
    next_notice = now + 250000000;
    unsigned first = head;
    uint32_t epoch = __atomic_load_n(&discovery_epoch, __ATOMIC_ACQUIRE);
    PendingPickup p = pending[first];
    plat_mutex_unlock(&receipt_lock);
    if (menu_ui_open("LoadingFade_00") || menu_ui_open("EventFade_00") ||
        menu_ui_open("AppMenuBG_00") || menu_ui_open("GetWindow_00")) return;
    int dialogue = menu_ui_open("MessageDialog_00");
    int hud = menu_ui_open("PlayerStatus_00");
    int overlay = p.label[0] && (p.in_dialogue || dialogue || (!hud && now-p.accepted_at>=650000000));
    if (!overlay) {
        if (!hud || dialogue) return;
        uint64_t ui = u64(PICKUP_MAIN + 0x3acf960);
        if (!ui) return;
        Cpu local = *c;
        uint64_t screen = rt_call(&local, PICKUP_MAIN + 0x1bdabe0, 2, ui, UINT64_C(0x3f4f927f));
        if (!queue_pickup(&local, screen, p.actor, p.attachment, p.effect, p.value)) return;
    }
    plat_mutex_lock(&receipt_lock);
    if (queued && head == first && __atomic_load_n(&discovery_epoch, __ATOMIC_ACQUIRE) == epoch &&
        (!overlay || display_receipt(p.label, now))) {
        head = (head + 1) % PENDING_PICKUPS;
        __atomic_sub_fetch(&queued, 1, __ATOMIC_RELEASE);
        rt_log("pickup: %s notice posted for %s", overlay ? "overlay" : "HUD", p.actor);
    }
    plat_mutex_unlock(&receipt_lock);
}

static void publish_seed_counter(Cpu *c);

// A window acknowledgement or seed delta belongs to the event that opened it.
static int settling_reward(void) {
    return camp_seed || pickup_node || __atomic_load_n(&seed_until, __ATOMIC_RELAXED) || __atomic_load_n(&queued, __ATOMIC_RELAXED);
}

void streamlined_configure(int on) {
    if (quick_events_set < 0) return;
    plat_mutex_lock(&receipt_lock);
    int wait = !on && rt_patch_enabled(quick_events_set) && settling_reward();
    __atomic_store_n(&disable_after_reward, wait, __ATOMIC_RELEASE);
    if (!wait && !!rt_patch_enabled(quick_events_set) != !!on) {
        rt_patch_switch(quick_events_set, on);
        __atomic_add_fetch(&discovery_epoch, 2, __ATOMIC_ACQ_REL);
    }
    plat_mutex_unlock(&receipt_lock);
}

void streamlined_pickup_tick(Cpu *c) {
    if (__atomic_load_n(&disable_after_reward, __ATOMIC_ACQUIRE)) {
        plat_mutex_lock(&receipt_lock);
        if (__atomic_load_n(&disable_after_reward, __ATOMIC_RELAXED) && !settling_reward()) {
            rt_patch_switch(quick_events_set, 0);
            __atomic_store_n(&disable_after_reward, 0, __ATOMIC_RELEASE);
        }
        plat_mutex_unlock(&receipt_lock);
    }
    if ((!__atomic_load_n(&queued, __ATOMIC_ACQUIRE) && !__atomic_load_n(&seed_until, __ATOMIC_ACQUIRE)) ||
        __atomic_exchange_n(&publishing, 1, __ATOMIC_ACQUIRE)) return;
    if (__atomic_load_n(&queued, __ATOMIC_ACQUIRE)) publish_pickup(c);
    if (__atomic_load_n(&seed_until, __ATOMIC_ACQUIRE)) publish_seed_counter(c);
    __atomic_store_n(&publishing, 0, __ATOMIC_RELEASE);
}

void streamlined_reset_discoveries(void) {
    plat_mutex_lock(&receipt_lock);
    __atomic_add_fetch(&discovery_epoch, 2, __ATOMIC_ACQ_REL);
    __atomic_store_n(&queued, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&seed_until, 0, __ATOMIC_RELEASE);
    ++seed_generation;
    camp_seed = CAMP_IDLE;
    pickup_node = pickup_window = 0;
    pickup_confirmed = 0;
    head = 0;
    memset(displayed, 0, sizeof displayed);
    __atomic_store_n(&last_display_until, 0, __ATOMIC_RELEASE);
    plat_mutex_unlock(&receipt_lock);
}

static uint32_t discovery_slot(uint64_t gd, uint32_t key) {
    if (!valid(gd, 0x30)) return DISCOVERY_SLOTS;
    uint64_t table = u64(gd + 0x20);
    uint32_t size = u32(gd + 0x2c);
    if (!size || !valid(table, (uint64_t)size * 8)) return DISCOVERY_SLOTS;
    uint32_t slot = key % size;
    for (uint32_t n = 0; n < size; ++n) {
        uint64_t entry = table + (uint64_t)slot * 8;
        uint32_t h = u32(entry);
        if (h == key) return u32(entry + 4);
        if (!h) break;
        if (++slot == size) slot = 0;
    }
    return DISCOVERY_SLOTS;
}

// 1.4.3 SetStructBool has resolved a scalar row. The three return addresses are
// the pouch's IsGet write and the two native inventory-window acknowledgements.
void f_7003adfdf0(Cpu *c) {
    uint64_t caller = c->x[30] - PICKUP_MAIN;
    int window = caller == 0x214d248 || caller == 0x214d314;
    if ((!window && caller != 0x209d13c) || !(c->x[12] & 1)) return;
    uint64_t gd = c->x[0], entry = c->x[10] + 8 * (uint32_t)c->x[14];
    if (!valid(gd, 0x30) || !valid(entry, 8)) return;
    uint32_t slot = u32(entry + 4);
    if (slot >= DISCOVERY_SLOTS || slot >= u32(gd + 0x10)) return;
    uint32_t epoch = __atomic_load_n(&discovery_epoch, __ATOMIC_ACQUIRE);
    if (window) {
        __atomic_store_n(&discovered[slot], epoch | 1, __ATOMIC_RELEASE);
    } else {
        uint64_t value = u64(gd + 0x18) + 24 * (uint64_t)slot + 0x16;
        if (!valid(value, 1) || (*(const uint8_t *)(uintptr_t)value & 1)) return;
        uint32_t last = __atomic_load_n(&discovered[slot], __ATOMIC_ACQUIRE);
        if (last != (epoch | 1))
            __atomic_compare_exchange_n(&discovered[slot], &last, epoch, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
    }
}

static int ordinary_pouch_row(uint64_t row) {
    if (!valid(row, 0x98)) return 0;
    const char *category = guest_text(u64(row + 0x80));
    const char *type = guest_text(u64(row + 0x88));
    const char *deal = guest_text(u64(row + 0x90));
    static const char *const ordinary[] = {"Material", "Food", "Weapon", "Bow", "Shield", "Arrow", "Armor", "Rupee", "SpecialParts"};
    if (!category || !type || !deal) return 0;
    size_t i = 0;
    while (i < sizeof ordinary / sizeof *ordinary && strcmp(category, ordinary[i])) ++i;
    return i < sizeof ordinary / sizeof *ordinary && (!strcmp(type, "Small") || !strcmp(type, "Medium")) &&
           (!strcmp(deal, "None") || !strcmp(deal, "Medicine") ||
            !strcmp(deal, "Zonanium") || !strcmp(deal, "BigZonanium"));
}

typedef struct {
    uint64_t name_view;
    GuestMessage message;
    char name[sizeof("IsGet.") + 64];
    uint8_t seen;
} DiscoveryQuery;

static uint32_t discovery_hash(Cpu *c, DiscoveryQuery *q, const char *name) {
    snprintf(q->name, sizeof q->name, "IsGet.%s", name);
    q->name_view = address_of(q->name);
    return (uint32_t)rt_call(c, PICKUP_MAIN + 0x66e010, 1, address_of(&q->name_view));
}

// Cooking grants before its results panel. Remember eligibility when the single
// native current dish is replaced, including a failed recipe or an unknown item.
static uint32_t known_cook;
void f_7003adfde0(Cpu *c) {
    const char *name = guest_text(c->x[8]);
    uint64_t stack = (c->sp - sizeof(DiscoveryQuery)) & ~UINT64_C(15);
    uint32_t known = 0;
    if (name && *name && valid(stack, sizeof(DiscoveryQuery))) {
        Cpu saved = *c;
        c->sp = stack;
        DiscoveryQuery *q = (DiscoveryQuery *)(uintptr_t)stack;
        uint32_t hash = discovery_hash(c, q, name);
        if (seen_flag(c, hash, &q->seen)) known = hash;
        *c = saved;
    }
    __atomic_store_n(&known_cook, known, __ATOMIC_RELEASE);
}

static uint64_t member_ptr(uint64_t owner,size_t offset) {
    return owner && valid(owner + offset, 8) ? u64(owner + offset) : 0;
}

// DmF_SY_Get pauses the world, waits for GetWindow to close, then releases Player.
// Its performer is the item itself. Only GameSystemActor's scripted presentations
// can be replaced independently of that item's pickup animation.
static const char *reward_performer(uint64_t node) {
    uint64_t graph = member_ptr(member_ptr(node, 8), 8);
    return guest_text(member_ptr(member_ptr(graph, 0x1f8), 0x218));
}
static int scripted_reward(const Cpu *args) {
    const char *name = reward_performer(args->x[19]);
    if (name && !strcmp(name, "GameSystemActor")) return 1;
    const char *item = guest_text(member_ptr(args->x[1], 0));
    if (item) rt_log("pickup: native item window for %s, performer=%s", item, name ? name : "unknown");
    return 0;
}

static int show_known_reward(Cpu *c, const Cpu *args, DiscoveryQuery *q) {
    uint64_t actor = args->x[1], attachment = args->x[2];
    if (!valid(actor, 8) || !valid(attachment, 8)) return 0;
    const char *fuse = guest_text(u64(attachment));
    uint64_t actor_db = u64(PICKUP_MAIN + 0x3adc580), pouch_db = u64(PICKUP_MAIN + 0x3a6f678);
    if (!fuse || !valid(actor_db, 0x48) || !valid(pouch_db, 0x68)) return 0;
    uint64_t actors = u64(actor_db + 0x40), items = u64(pouch_db + 0x60);
    if (!actors || !items) return 0;
    uint64_t info = rt_call(c, PICKUP_MAIN + 0x5107c4, 2, actors, actor);
    const char *name = valid(info, 16) ? guest_text(u64(info + 8)) : NULL;
    if (!name || !*name) return 0;
    int seeds = !strcmp(name, "Obj_KorokNuts") ? 1 : !strcmp(name, "Obj_KorokNuts_Bundle_A") ? 2 : 0;
    if (!seeds && !ordinary_pouch_row(rt_call(c, PICKUP_MAIN + 0x63307c, 2, items, actor))) return 0;
    uint32_t hash = discovery_hash(c, q, seeds ? "Obj_KorokNuts" : name);
    if (!hash) return 0;
    uint32_t slot = discovery_slot(u64(PICKUP_MAIN + 0x3ad66b0), hash);
    if (slot >= DISCOVERY_SLOTS) return 0;
    uint32_t epoch = __atomic_load_n(&discovery_epoch, __ATOMIC_ACQUIRE);
    if (!seen_flag(c, hash, &q->seen) || __atomic_load_n(&discovered[slot], __ATOMIC_ACQUIRE) == epoch) {
        __atomic_store_n(&discovered[slot], epoch | 1, __ATOMIC_RELEASE);
        return 0;
    }
    if (args->x[7] && __atomic_exchange_n(&known_cook, 0, __ATOMIC_ACQ_REL) != hash) return 0;
    uint64_t pouch = u64(PICKUP_MAIN + 0x3a81678), ui = u64(PICKUP_MAIN + 0x3acf960);
    // Cooking has already used the last free slot when its results panel opens.
    if (!pouch || !ui || (!args->x[7] && !(rt_call(c, PICKUP_MAIN + 0x20ae25c, 5, pouch, actor,
                                     UINT64_C(1), UINT64_C(0), UINT64_C(0)) & 1))) return 0;
    if (seeds) return 1;  // EventOpenKorokSeedDisplay presents the native counter.
    char label[ITEM_RECEIPT_BYTES] = {0};
    int dialogue = menu_ui_open("MessageDialog_00");
    if (u64(PICKUP_MAIN + 0x3acf7e8)) {
        q->message = (GuestMessage){.index=UINT64_MAX};
        q->name_view = address_of(name);
        if (rt_call(c, PICKUP_MAIN + 0x2193220, 3, address_of(&q->message),
                    address_of(&q->name_view), UINT64_C(0)) & 1) {
            if (!copy_label(label, &q->message)) label[0]=0;
        }
    }
    if (dialogue) {
        if (!label[0]) return 0;
    } else {
        uint64_t screen = rt_call(c, PICKUP_MAIN + 0x1bdabe0, 2, ui, UINT64_C(0x3f4f927f));
        // Unsupported or missing screens keep the retail window. A full live queue can drain later.
        if (!pickup_wake(screen)) return 0;
        PickupRow *row = (PickupRow *)(uintptr_t)(screen + ROW_OFFSET);
        if (!pickup_fits(&row->actor, strlen(name)) || !pickup_fits(&row->attachment, strlen(fuse))) return 0;
    }
    return hold_pickup(name, fuse, label, (int32_t)args->x[3], (int32_t)args->x[4], dialogue);
}

// ExecuteOpenGetUI has resolved the event's actor, name or GameData key. Only
// finish this presentation action once its HUD receipt has been reserved.
void f_7003adfdd0(Cpu *c) {
    uint64_t ai = c->x[19], stack = (c->sp - sizeof(DiscoveryQuery)) & ~UINT64_C(15);
    c->x[8] = 0;
    if (!valid(ai + 0x18, 4) || !scripted_reward(c) || !(c->x[5] & 1) ||
        (uint32_t)c->x[3] > 12 || !valid(stack, sizeof(DiscoveryQuery))) return;
    Cpu saved = *c;
    c->sp = stack;
    int shown = show_known_reward(c, &saved, (DiscoveryQuery *)(uintptr_t)stack);
    *c = saved;
    if (shown) {
        uint32_t *state = (uint32_t *)(uintptr_t)(ai + 0x18);
        *state = (*state & 0x3fffffff) | 0x80000000;
        c->x[8] = 1;
    }
}

// Both retail paths look for the special-power panel first. An allocated but
// closed panel must not intercept an ordinary pickup's open or close operation.
static int screen_in_use(uint64_t screen) {
    return valid(screen + 0x16d, 2) &&
           (*(const uint8_t *)(uintptr_t)(screen+0x16e) != 0 ||
            *(const int8_t *)(uintptr_t)(screen+0x16d) > 0);
}
void f_7003adfe30(Cpu *c) {
    if (c->x[0] && !screen_in_use(c->x[0])) c->x[0] = 0;
}
void f_7003adfe40(Cpu *c) {
    uint64_t special = rt_call(c, PICKUP_MAIN+0x2392ffc, 2, c->x[0], c->x[1]);
    c->x[0] = screen_in_use(special) ? special : 0;
    c->x[30] = PICKUP_MAIN+0x2549384;
}

// The UI and the event worker run separately. Remember an accepted dismissal
// until the owning OpenGetUI action observes it, even if the screen is idle by then.
void f_7003adfe50(Cpu *c) {
    // Scripted rewards use this same modal window when they keep their native presentation.
    uint64_t screen = c->x[0], node = c->x[19];
    if (!rt_patch_enabled(quick_events_set) || !(c->x[5] & 1) ||
        !valid(screen, 0x170) || !valid(node, 0x1c)) return;
    plat_mutex_lock(&receipt_lock);
    pickup_window = screen;
    pickup_node = node;
    pickup_confirmed = 0;
    plat_mutex_unlock(&receipt_lock);
}

void f_7003adfe60(Cpu *c) {
    plat_mutex_lock(&receipt_lock);
    if (pickup_window && pickup_window == c->x[0]) pickup_confirmed = 1;
    plat_mutex_unlock(&receipt_lock);
}

void f_7003adfe80(Cpu *c) {
    uint64_t screen = c->x[0], node = c->x[19];
    int opened = screen && (rt_call(c, PICKUP_MAIN + 0x28ff680, 1, screen) & 1);
    plat_mutex_lock(&receipt_lock);
    int acknowledged = pickup_node && pickup_node == node && pickup_confirmed;
    if (pickup_node == node && (opened || acknowledged)) {
        pickup_node = pickup_window = 0;
        pickup_confirmed = 0;
    }
    plat_mutex_unlock(&receipt_lock);
    if (acknowledged && !opened) rt_log("pickup: item confirmed before its event sampled the open window");
    c->x[8] = opened || acknowledged;
}

static int32_t korok_seed_count(Cpu *c) {
    Cpu local = *c;
    local.sp = (c->sp - 16) & ~UINT64_C(15);
    if (!valid(local.sp, 16) || !u64(PICKUP_MAIN+0x3a81678)) return -1;
    int32_t *count = (int32_t *)(uintptr_t)local.sp;
    *count = -1;
    return rt_call(&local,PICKUP_MAIN+0x6e7104,2,UINT64_C(0),local.sp)&1 ? *count : -1;
}

void f_7003adfe90(Cpu *c) {
    const char *name = guest_text(member_ptr(c->x[0], 0));
    if (!name || strcmp(name, "KorokSeed") || !rt_patch_enabled(quick_events_set)) return;
    int32_t before = korok_seed_count(c);
    plat_mutex_lock(&receipt_lock);
    ++seed_generation;
    seed_before = before;
    seed_poll_at = seed_retry_at = 0;
    // A first discovery can leave the native description open for as long as
    // the player wants. Only expire an unawarded request after its native close.
    __atomic_store_n(&seed_until, before >= 0 ? UINT64_MAX : 0, __ATOMIC_RELEASE);
    plat_mutex_unlock(&receipt_lock);
}

static int seed_hud_obscured(void) {
    return menu_ui_open("LoadingFade_00") || menu_ui_open("EventFade_00") ||
           menu_ui_open("GetWindow_00") || menu_ui_open("MessageDialog_00") || menu_ui_open("AppMenuBG_00");
}

// The regular seed tick has just read the inventory. Restore its visual
// comparison and animation start, then let NumDisplay animate the real delta.
void f_7003adfe70(Cpu *c) {
    if (!__atomic_load_n(&seed_until, __ATOMIC_ACQUIRE) || !(c->x[0] & 1) ||
        !rt_patch_enabled(quick_events_set)) return;
    uint64_t screen = c->x[19];
    if (!valid(screen, 0x230) || u32(screen + 0x224) != SEED_DISPLAY || !valid(c->sp + 0x28, 4) ||
        *(const uint8_t *)(uintptr_t)(screen + 0x16e) != 2 ||
        *(const int8_t *)(uintptr_t)(screen + 0x16d) < 0) return;
    int32_t total = (int32_t)u32(c->sp + 0x28);
    if (seed_hud_obscured()) return;
    plat_mutex_lock(&receipt_lock);
    if (camp_seed != CAMP_HANDOVER && camp_seed != CAMP_REOPEN &&
        __atomic_load_n(&seed_until, __ATOMIC_RELAXED) && total > seed_before) {
        camp_seed = CAMP_IDLE;
        float start = (float)seed_before;
        memcpy((void *)(uintptr_t)(screen + 0x21c), &start, sizeof start);
        c->x[9] = (uint32_t)seed_before;
        __atomic_store_n(&seed_until, 0, __ATOMIC_RELEASE);
        rt_log("pickup: native Korok seed animation +%d (%d to %d)", total - seed_before, seed_before, total);
    }
    plat_mutex_unlock(&receipt_lock);
}

// A shortened reward may already be closing its counter on the frame the
// inventory changes. Ask NumDisplay to use its normal delayed dismissal.
void f_7003adfeb0(Cpu *c) {
    const char *name = guest_text(member_ptr(c->x[0], 0));
    if (!name || strcmp(name, "KorokSeed")) return;
    c->x[1] = 1;
    plat_mutex_lock(&receipt_lock);
    if (__atomic_load_n(&seed_until, __ATOMIC_RELAXED) == UINT64_MAX)
        __atomic_store_n(&seed_until, plat_now_ns() + 6000000000ull, __ATOMIC_RELEASE);
    plat_mutex_unlock(&receipt_lock);
}

static int seed_counter_visible(Cpu *c, uint64_t ui) {
    const uint64_t screens[] = {0x3e737418, 0xe30cac07};
    Cpu local = *c;
    for (unsigned i=0; i<sizeof screens/sizeof *screens; ++i) {
        uint64_t screen = rt_call(&local,PICKUP_MAIN+0x3ef208,2,ui,screens[i]);
        if (valid(screen,0x228) && u32(screen+0x224)==SEED_DISPLAY &&
            *(const uint8_t *)(uintptr_t)(screen+0x16e)==2 &&
            *(const int8_t *)(uintptr_t)(screen+0x16d)>=0) return 1;
    }
    return 0;
}

static int reopen_seed_counter(Cpu *c, int32_t before) {
    uint64_t manager = member_ptr(u64(PICKUP_MAIN+0x3a82e70),0x608);
    Cpu local = *c;
    local.sp = (c->sp - 32) & ~UINT64_C(15);
    if (!manager || !valid(local.sp,32)) return 0;
    // Same NumDisplay request as ExecuteOpenNumDisplay, with the original
    // seed count as its animation start and the native automatic dismissal.
    const uint32_t request[] = {SEED_REQUEST, (uint32_t)before, 1, 1, 1};
    memcpy((void *)(uintptr_t)local.sp, request, sizeof request);
    return rt_call(&local,PICKUP_MAIN+0x3ef9a4,2,manager,local.sp)&1;
}

static void publish_seed_counter(Cpu *c) {
    uint64_t now = plat_now_ns();
    plat_mutex_lock(&receipt_lock);
    uint64_t deadline = __atomic_load_n(&seed_until, __ATOMIC_RELAXED);
    if (!deadline || !rt_patch_enabled(quick_events_set)) {
        camp_seed = CAMP_IDLE;
        __atomic_store_n(&seed_until, 0, __ATOMIC_RELEASE);
        plat_mutex_unlock(&receipt_lock);
        return;
    }
    int due = camp_seed != CAMP_HANDOVER && now >= seed_poll_at;
    int32_t before = seed_before;
    unsigned generation = seed_generation;
    if (due) seed_poll_at = now + 100000000;
    plat_mutex_unlock(&receipt_lock);
    if (!due) return;
    int32_t total = korok_seed_count(c);

    plat_mutex_lock(&receipt_lock);
    if (generation != seed_generation || !__atomic_load_n(&seed_until, __ATOMIC_RELAXED)) {
        plat_mutex_unlock(&receipt_lock);
        return;
    }
    if (total <= before) {
        if (now >= deadline) {
            camp_seed = CAMP_IDLE;
            __atomic_store_n(&seed_until, 0, __ATOMIC_RELEASE);
        }
        plat_mutex_unlock(&receipt_lock);
        return;
    }
    int reopen = camp_seed == CAMP_REOPEN;
    if (!seed_retry_at) seed_retry_at = reopen ? now : now + 350000000;
    int retry = now >= seed_retry_at;
    plat_mutex_unlock(&receipt_lock);
    if (!retry || seed_hud_obscured()) return;
    uint64_t ui = u64(PICKUP_MAIN + 0x3acf960);
    if (!ui || (!reopen && seed_counter_visible(c, ui))) return;
    // An accepted open request is not yet a displayed delta. Leave it pending
    // until the panel itself consumes it, and give the request time to open.
    plat_mutex_lock(&receipt_lock);
    int pending_grant = generation == seed_generation && __atomic_load_n(&seed_until, __ATOMIC_RELAXED);
    if (pending_grant) seed_retry_at = now + 1000000000;
    plat_mutex_unlock(&receipt_lock);
    if (pending_grant && reopen_seed_counter(c, before) && reopen) {
        plat_mutex_lock(&receipt_lock);
        if (generation == seed_generation && camp_seed == CAMP_REOPEN) camp_seed = CAMP_ANIMATE;
        plat_mutex_unlock(&receipt_lock);
    }
}

void f_7003adfea0(Cpu *c) {
    uint64_t node = c->x[19];
    int stable = rt_call(c,PICKUP_MAIN+0x20ee8ec,1,c->x[0])&1;
    uint32_t state = u32(node+0x20), next = state;
    const uint32_t waiting = UINT32_C(0x80000000);
    if (stable) {
        if (state&waiting) next = 0;  // the native action still needs two stable samples
    } else {
        uint32_t now = (uint32_t)(plat_now_ns()/1000000);
        if (!(state&waiting)) next = now|waiting;
        else if (((now-state)&~waiting)>=3000) {
            // Only the visual wait is released. The event performs the actual
            // healing and MaxLife changes and restores the normal gauge.
            next = 1;
            stable = 1;
            rt_log("pickup: heart gauge stalled, continuing the native reward");
        }
    }
    if (next!=state) memcpy((void *)(uintptr_t)(node+0x20),&next,sizeof next);
    c->x[0] = (uint64_t)stable;
    c->x[30] = PICKUP_MAIN+0x24dc7b4;
}

// The four main/subflow requests have finished formatting the path in a local
// BufferedSafeString. The original guest instruction already terminated the buffer.
void f_7003adfe20(Cpu *c) {
    uint64_t str = c->x[1];
    if (!valid(str, 12)) return;
    uint64_t text = u64(str);
    unsigned cap = u32(str + 8);
    if (cap && cap <= 256 && valid(text, cap) && memchr((const void *)(uintptr_t)text, 0, cap))
        romfs_streamlined_event((char *)(uintptr_t)text, cap, rt_patch_enabled(quick_events_set) &&
                               !__atomic_load_n(&disable_after_reward, __ATOMIC_ACQUIRE));
}

void f_7003adfdc0(Cpu *c) {
    if ((uint32_t)c->x[9] != 3 || !rt_patch_enabled(quick_events_set)) return;
    uint64_t event = c->x[21];
    if (!valid(event, 40) || *(uint8_t *)(uintptr_t)(event + 8) != 1 || u16(event + 10) != 3) return;
    uint64_t name = u64(event);
    if (prefixed(name, "PortCampSeeds")) {
        uint16_t n = u16(name);
        if (!valid(name + 2, n)) return;
        const char *label = (const char *)(uintptr_t)(name + 2);
        plat_mutex_lock(&receipt_lock);
        if (n == sizeof("PortCampSeedsBegin")-1 && !memcmp(label, "PortCampSeedsBegin", n)) {
            camp_seed = CAMP_HANDOVER;
        } else if (n == sizeof("PortCampSeedsShow")-1 && !memcmp(label, "PortCampSeedsShow", n) &&
                   camp_seed == CAMP_HANDOVER) {
            camp_seed = __atomic_load_n(&seed_until, __ATOMIC_RELAXED) ? CAMP_REOPEN : CAMP_IDLE;
            seed_poll_at = seed_retry_at = 0;
        }
        plat_mutex_unlock(&receipt_lock);
        return;  // all three native branches have the same continuation
    }
    if (c->x[0] || !prefixed(name, "QuickReceiptRouteEvent")) return;
    uint64_t cases = u64(event + 24);
    if (valid(cases, 24) && u32(cases) == 0 && u32(cases + 8) == 1 && u32(cases + 16) == 2 &&
        u16(cases + 4) == u16(cases + 12))
        c->x[0] = 2;
}
__attribute__((constructor)) static void register_quick_events(void) {
    if (rt_game_version == 143) {
        quick_events_set = rt_patch_set("quickevents");
        rt_register_host(RT_PATCH_PAGE + 0xe20, f_7003adfe20);
        rt_register_host(RT_PATCH_PAGE + 0xe30, f_7003adfe30);
        rt_register_host(RT_PATCH_PAGE + 0xe40, f_7003adfe40);
        rt_register_host(RT_PATCH_PAGE + 0xe50, f_7003adfe50);
        rt_register_host(RT_PATCH_PAGE + 0xe60, f_7003adfe60);
        rt_register_host(RT_PATCH_PAGE + 0xe70, f_7003adfe70);
        rt_register_host(RT_PATCH_PAGE + 0xe80, f_7003adfe80);
        rt_register_host(RT_PATCH_PAGE + 0xe90, f_7003adfe90);
        rt_register_host(RT_PATCH_PAGE + 0xea0, f_7003adfea0);
        rt_register_host(RT_PATCH_PAGE + 0xeb0, f_7003adfeb0);
        rt_register_host(RT_PATCH_PAGE + 0xdc0, f_7003adfdc0);
        rt_register_host(RT_PATCH_PAGE + 0xdd0, f_7003adfdd0);
        rt_register_host(RT_PATCH_PAGE + 0xde0, f_7003adfde0);
        rt_register_host(RT_PATCH_PAGE + 0xdf0, f_7003adfdf0);
    }
}
#else
int streamlined_item_receipts(ItemReceipt out[ITEM_RECEIPT_ROWS], uint64_t now) { (void)out; (void)now; return 0; }
void streamlined_configure(int on) { (void)on; }
void streamlined_reset_discoveries(void) {}
void streamlined_pickup_tick(Cpu *c) { (void)c; }
#endif
