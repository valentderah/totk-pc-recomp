// NpcGoronSage_SageSkill checks IsPlayerShootMode on every update. A DoAction alone is cancelled
// immediately. The player's shoot action sends an additional begin message, then a charge or an end.
#include "host.h"
#include "input_map.h"
#include "layout.h"
#include "platform/platform.h"
#include "sage_cast.h"
#include "sage_fire.h"

enum { SHOOT_BEGIN = 0x56860000, SHOOT_END = 0x56860001, DO_CHARGE = 0x2f };
enum { IDLE, WAITING, AIMING, LAUNCH, FIRED, CANCEL };
static int phase;
static uint64_t player_receiver, player, yunobo, pressed;
static uint32_t player_id, avatar_id;
static uint64_t started;

// 1.4.3 main+0x23fbc48 and +0x23fc330 address the player's shoot-mode messages to this transceiver.
// QueryReceiveMessagePlayerSageShootMode in Yunobo's follow utility consumes the header alone.
static int shoot_mode(Cpu *c, uint32_t message) {
    if (!mem_guest_readable(c->sp - 16, 16)) return 0;
    c->sp -= 16;
    ST32(c->sp, LD32(yunobo + 0x380));
    ST32(c->sp + 4, message);
    ST64(c->sp + 8, 0);
    uint64_t result = rt_call(c, MOD_MAIN_BASE + 0x23fc568, 4, LD64(player_receiver + 0x120), 0ull, c->sp, c->sp + 12);
    c->sp += 16;
    return (uint32_t)result != UINT32_MAX;
}

void sage_fire_begin(void *cpu, uint64_t receiver, uint64_t target) {
    player_receiver = receiver;
    player = LD64(receiver + 0x18);
    player_id = LD32(player + 0x10);
    yunobo = target;
    avatar_id = LD32(target + 0x10);
    started = plat_now_ms();
    phase = shoot_mode(cpu, SHOOT_BEGIN) ? WAITING : IDLE;
    rt_log("sage: Yunobo shoot mode %s", phase ? "requested" : "rejected");
}

void sage_fire_input(uint64_t *buttons, int enabled) {
    static uint64_t previous;
    uint64_t raw = *buttons;
    uint64_t taps = raw & ~previous;
    previous = raw;
    if (!enabled) {
        // Release the buttons immediately. The guest poll validates the actors and ride state before
        // sending End. A charge already sent must still finish its normal FIRED delay.
        pressed = 0;
        if (phase == WAITING || phase == AIMING || phase == LAUNCH) phase = CANCEL;
        return;
    }
    pressed &= raw;
    if (phase == AIMING || phase == WAITING) {
        if (taps & (1ull << B_B)) {
            pressed |= 1ull << B_B;
            phase = CANCEL;
        } else if (taps & ((1ull << B_L) | (1ull << B_PLUS) | (1ull << B_MINUS))) {
            phase = CANCEL;
        } else if (phase == AIMING && (taps & (1ull << B_A))) {
            pressed |= 1ull << B_A;
            phase = LAUNCH;
        }
    }
    *buttons &= ~pressed;
}

void sage_fire_poll(void *cpu) {
    if (phase == IDLE) return;
    uint64_t sender = 0;
    uint64_t awake = sage_client_from_manager(sage_manager(), SAGE_DIR_DOWN, &sender);
    if (!awake || LD64(awake + 8) != yunobo || LD32(yunobo + 0x10) != avatar_id ||
        !mem_guest_readable(player_receiver, 0x198) || LD64(player_receiver) != MOD_MAIN_BASE + 0x366d3e0 ||
        LD64(player_receiver + 0x18) != player || LD64(player_receiver + 0x120) != player + 0x378 ||
        !mem_guest_readable(player, 0x384) || LD32(player + 0x10) != player_id) {
        phase = IDLE;
        return;
    }
    // Charge and ChargeRide share action 0x2f. Both clients may be marked valid in the same update.
    // Only a live on-foot Charge client lets the wheel take the second A press.
    int charge = 0, ride = 0;
    unsigned count = LD32(sender + 0x98);
    uint64_t clients = LD64(sender + 0xa0);
    if (count > 64 || !mem_guest_readable(clients, 0x88 * count)) {
        phase = IDLE;
        return;
    }
    for (unsigned i = 0; i < count; i++) {
        uint64_t client = clients + 0x88 * i;
        if (LD32(client + 0x34) != DO_CHARGE || !(LD16(client + 0x20) & 1)) continue;
        uint64_t name = LD64(client + 0x28);
        if (!name || !mem_guest_readable(name, 11)) continue;
        if (!memcmp((const void *)(uintptr_t)name, "ChargeRide", 11)) ride = 1;
        if (!memcmp((const void *)(uintptr_t)name, "Charge", 7)) charge = 1;
    }
    if (ride && !charge) {
        phase = IDLE;
        return;
    }
    // The action-level enable mask can be cleared before the individual client flags change.
    if (LD8(sender + 0x24 + DO_CHARGE)) charge = 0;
    if (phase == WAITING && charge) {
        rt_log("sage: Yunobo ready to launch");
        phase = AIMING;
    }
    if (phase == LAUNCH && charge) {
        int sent = sage_send_action(cpu, player_receiver, yunobo, DO_CHARGE);
        rt_log("sage: Yunobo charge %s", sent ? "queued" : "rejected");
        // Match the player's shoot action exit after the avatar has consumed Charge. Sending End
        // too early would let the follow utility cancel the pending roll.
        phase = sent ? FIRED : AIMING;
        started = plat_now_ms();
    } else if (phase == CANCEL || (phase == WAITING && plat_now_ms() - started > 2500) ||
               (phase == FIRED && plat_now_ms() - started > 1000) ||
               (phase != WAITING && !charge)) {
        int sent = shoot_mode(cpu, SHOOT_END);
        rt_log("sage: Yunobo aim %s", sent ? "ended" : "end rejected");
        phase = IDLE;
    }
}
