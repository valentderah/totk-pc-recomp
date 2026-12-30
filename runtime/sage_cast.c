// The ordinary SageSkillAwake interaction is a DoAction message sent from the player's attention receiver to
// the chosen avatar. Address the avatar's transceiver directly so another nearby interaction cannot take the press.
#include <float.h>
#include "host.h"
#include "layout.h"
#include "sage_cast.h"
#include "sage_fire.h"
#include "sage_water.h"
#include "sage_covenant.h"
#include "platform/platform.h"

enum { DO_SAGE_AWAKE = 0x2e, CLIENT_SIZE = 0x88 };

static int readable(uint64_t address, uint64_t size) {
    return address >= 0x10000 && address < (1ull << 39) && mem_guest_readable(address, size);
}

static uint64_t ptr(uint64_t address) {
    return readable(address, 8) ? LD64(address) : 0;
}

static int named(uint64_t address, const char *name) {
    size_t n = strlen(name) + 1;
    return readable(address, n) && !memcmp((const void *)(uintptr_t)address, name, n);
}

// Same scene and resident actor tables as frame_rate.c player_pos. Component 22 holds the avatar links.
static uint64_t scene_component(unsigned index) {
    if (rt_game_version != 143) return 0;
    uint64_t scene = ptr(ptr(MOD_MAIN_BASE + 0x3add238) + 0x1e8);
    if (!readable(scene, 0x60) || LD32(scene + 0x50) <= index || LD32(scene + 0x50) > 256) return 0;
    return ptr(LD64(scene + 0x58) + 8 * index);
}

// Direction order is wind, lightning, fire, water. Manager records and skill type IDs use two other orders.
static const unsigned records[SAGE_COUNT] = {0, 3, 1, 2};
static const uint64_t types[] = {0, 4, 3, 2, 1};

static uint64_t avatar(uint64_t record, int index) {
    static const char *const names[] = {"Sage_Soul_Rito", "Sage_Soul_Gerudo", "Sage_Soul_Goron", "Sage_Soul_Zora"};
    uint64_t actor = ptr(LD64(record + 0x68) + 0x40);
    if (!readable(actor, 0x384) || LD32(actor + 0x10) != LD32(record + 0x70)) return 0;
    return named(LD64(actor + 0x218), names[index]) ? actor : 0;
}

uint64_t sage_manager(void) {
    uint64_t mgr = scene_component(22);
    if (!readable(mgr, 0x10d4) || LD64(mgr) != MOD_MAIN_BASE + 0x36d6238) return 0;
    return mgr;
}

static uint64_t manager_actor(uint64_t mgr, int dir) {
    if (!mgr || dir < SAGE_DIR_UP || dir > SAGE_DIR_LEFT) return 0;
    return avatar(mgr + 0x168 + records[dir - 1] * 0x120, dir - 1);
}

// Mirror main+0x634330 on the render thread, where calling the guest would be unsafe. The native recharge
// meter (main+0x1f98838) divides remaining ticks by the original duration. Both are in 30 Hz game time.
void sage_cast_status(SageSlotState slots[SAGE_COUNT]) {
    uint64_t mgr = sage_manager();
    if (!mgr) return;
    uint32_t active = LD32(mgr + 0x10d0);
    for (int i = 0; i < SAGE_COUNT; i++) {
        if (!slots[i].summoned) continue;
        uint64_t record = mgr + 0x168 + records[i] * 0x120;
        float ticks, duration;
        memcpy(&ticks, (const void *)(uintptr_t)(record + 0xe0), sizeof ticks);
        memcpy(&duration, (const void *)(uintptr_t)(record + 0x10), sizeof duration);
        if (ticks > FLT_EPSILON) {
            slots[i].cooldown = ticks / 30.0f;
            slots[i].remaining_fraction = duration > ticks ? ticks / duration : 1.0f;
            continue;
        }
        uint64_t actor = avatar(record, i);
        if (!actor || (active & (1u << types[i + 1])) || (LD32(record + 0x118) & 0x400000)) continue;
        uint32_t state = LD32(actor + 0x24);
        slots[i].ready = state < 7 || state > 11;
    }
}

uint64_t sage_client_from_manager(uint64_t manager, int dir, uint64_t *sender) {
    uint64_t actor = manager_actor(manager, dir);
    if (!actor) return 0;
    uint64_t component = ptr(LD64(actor + 0x228) + 0x130);
    if (!readable(component, 0xa8) || LD64(component) != MOD_MAIN_BASE + 0x366d528 ||
        LD64(component + 0x18) != actor) return 0;
    unsigned count = LD32(component + 0x98);
    uint64_t clients = LD64(component + 0xa0);
    if (!count || count > 64 || !readable(clients, count * CLIENT_SIZE)) return 0;
    for (unsigned i = 0; i < count; i++) {
        uint64_t client = clients + i * CLIENT_SIZE;
        if (LD64(client + 8) == actor && LD32(client + 0x34) == DO_SAGE_AWAKE &&
            named(LD64(client + 0x28), "SageSkillAwake")) {
            *sender = component;
            return client;
        }
    }
    return 0;
}

static uint64_t player_receiver(void) {
    uint64_t resident = scene_component(13);
    if (!readable(resident, 0x30)) return 0;
    unsigned count = LD32(resident + 0x20);
    uint64_t links = LD64(resident + 0x28);
    if (!count || count > 64 || !readable(links, count * 0x70)) return 0;
    for (unsigned i = 0; i < count; i++) {
        uint64_t actor = ptr(LD64(links + i * 0x70 + 8) + 0x40);
        if (!readable(actor, 0x384) || !named(LD64(actor + 0x218), "Player")) continue;
        uint64_t receiver = ptr(ptr(actor + 0x228) + 0x128);
        if (readable(receiver, 0x198) && LD64(receiver) == MOD_MAIN_BASE + 0x366d3e0 &&
            LD64(receiver + 0x18) == actor && LD64(receiver + 0x120) == actor + 0x378) return receiver;
    }
    return 0;
}

// 1.4.3 main+0x1b273e4 builds an ActorLink, position and receiver status. Its dispatch helper at +0x1b274c8
// uses the destination's transceiver ID and DoAction type. Build these on the guest stack: +0x1958920 copies
// the payload before returning, leaving the player's normal attention target and pending input alone.
int sage_send_action(void *cpu, uint64_t receiver, uint64_t target, unsigned action) {
    Cpu *c = cpu;
    uint64_t player = LD64(receiver + 0x18), context = LD64(receiver + 0x20);
    uint32_t recipient = LD32(target + 0x380);
    if (recipient == UINT32_MAX || !readable(context, 0xa2) || !readable(c->sp - 0x40, 0x40)) return 0;
    uint64_t status = rt_call(c, MOD_MAIN_BASE + 0x1992b78, 1, context);
    if (!readable(status, 1)) return 0;
    c->sp -= 0x40;
    uint64_t payload = c->sp, header = payload + 0x30;
    memset((void *)(uintptr_t)payload, 0, 0x40);
    ST64(payload, MOD_MAIN_BASE + 0x361dbf8);
    ST32(payload + 0x10, UINT32_MAX);
    ST8(payload + 0x14, 1);
    int sent = 0;
    if (rt_call(c, MOD_MAIN_BASE + 0x155ec, 3, payload, player, 0ull) & 1) {
        memcpy((void *)(uintptr_t)(payload + 0x18), (const void *)(uintptr_t)(player + 0x2b4), 12);
        ST8(payload + 0x28, LD8(status));
        ST32(header, recipient);
        ST32(header + 4, 0x09ab0000 + action);
        sent = (uint32_t)rt_call(c, MOD_MAIN_BASE + 0x1958920, 4, LD64(receiver + 0x120), 0ull, header, payload) != UINT32_MAX;
    }
    rt_call(c, MOD_MAIN_BASE + 0x1aff9c, 1, payload);
    c->sp += 0x40;
    return sent;
}

// A distant avatar can take several seconds to respond. Observe only, never resend the action.
static const char *const names[] = {"", "Tulin", "Riju", "Yunobo", "Sidon"};
static uint64_t requested_at[SAGE_COUNT + 1];
static uint64_t next_wind_check;

void sage_cast_poll(void) {
    for (int dir = 1; dir <= SAGE_COUNT; dir++) {
        if (!requested_at[dir]) continue;
        uint64_t now = plat_now_ms();
        uint64_t elapsed = now - requested_at[dir];
        // Limit the extended Tulin check to one per 30 Hz game tick.
        if (dir == SAGE_DIR_UP && elapsed >= 2000) {
            if (now < next_wind_check) continue;
            next_wind_check = now + 33;
        }
        int active;
        if (dir == SAGE_DIR_LEFT) {
            uint64_t receiver = player_receiver();
            active = receiver && sage_water_active(LD64(receiver + 0x18));
        } else {
            uint64_t mgr = sage_manager();
            active = mgr && (LD32(mgr + 0x10d0) & (1u << types[dir]));
        }
        if (!active && elapsed < (dir == SAGE_DIR_UP ? 15000 : 2000)) continue;
        rt_log("sage: %s activation %s after %llu ms", names[dir], active ? "observed" : "not observed",
               (unsigned long long)elapsed);
        requested_at[dir] = 0;
    }
}

void sage_cast(void *cpu, int dir) {
    // ExecutePlayerCommonDo checks this sage's link, actor state and cooldown. Proximity and facing
    // belong to the ordinary A prompt and must not prevent the player selecting a distant avatar.
    uint64_t mgr = sage_manager();
    uint64_t target = manager_actor(mgr, dir);
    if (!target) {
        rt_log("sage: direction %d has no active avatar", dir);
        return;
    }
    uint64_t type = types[dir];
    if ((LD32(mgr + 0x10d0) & (1u << type)) ||
        !(rt_call(cpu, MOD_MAIN_BASE + 0x1d06390, 1, type) & 1)) {
        rt_log("sage: direction %d unavailable or on cooldown", dir);
        return;
    }
    uint64_t receiver = player_receiver();
    int sent = receiver && sage_send_action(cpu, receiver, target, DO_SAGE_AWAKE);
    if (sent && dir == SAGE_DIR_DOWN) sage_fire_begin(cpu, receiver, target);
    if (sent && dir == SAGE_DIR_LEFT) sage_water_request(LD64(receiver + 0x18));
    if (sent) requested_at[dir] = plat_now_ms();
    rt_log("sage: %s SageSkillAwake message %s", names[dir], sent ? "queued" : "rejected");
}
