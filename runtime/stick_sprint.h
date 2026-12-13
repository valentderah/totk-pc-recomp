#pragma once
#include <stdint.h>

typedef struct {
    int initialized, l3_down, l3_armed, long_fired, blocked, sprint;
    uint64_t l3_started_ns, neutral_since_ns, sampled_ns, pending_ns;
    uint64_t gesture, pending_gesture, consumed_gesture;
} StickSprint;
#define STICK_L3_HOLD_NS 250000000ull
#define STICK_MENU_NEUTRAL_NS 120000000ull
#define STICK_INPUT_STALE_NS 250000000ull
#define STICK_TAP_PENDING_NS 120000000ull

// Circle stays native. Only L3 is classified: a short release toggles posture;
// a 250 ms hold toggles latched sprint, once per press. Releasing L3 keeps sprint.
// Reducing stick travel or pressing Circle gives control back to the native game.
static inline void stick_sprint_sample(StickSprint *s, int circle, int l3,
                                        float stick, int allowed, uint64_t now) {
    const int stale=s->initialized && (now<s->sampled_ns || now-s->sampled_ns>STICK_INPUT_STALE_NS);
    const int first=!s->initialized || stale;
    const int down=!first && l3 && !s->l3_down;
    const int up=!first && !l3 && s->l3_down;
    s->initialized=1; s->sampled_ns=now; s->l3_down=l3;
    if (first) {
        s->sprint=0; s->l3_armed=0; s->pending_gesture=0; s->long_fired=0;
        s->blocked=l3 || !allowed; s->neutral_since_ns=0;
        return;
    }
    if (!allowed) {
        s->sprint=0; s->l3_armed=0; s->pending_gesture=0;
        s->blocked=1; s->neutral_since_ns=0;
        return;
    }
    if (s->blocked) {
        if (l3) s->neutral_since_ns=0;
        else if (!s->neutral_since_ns) s->neutral_since_ns=now;
        else if (now-s->neutral_since_ns>=STICK_MENU_NEUTRAL_NS) s->blocked=0;
        return;
    }
    if (down) { s->l3_started_ns=now; s->l3_armed=1; s->long_fired=0; ++s->gesture; }
    if ((l3 || up) && s->l3_armed && !s->long_fired && now>=s->l3_started_ns &&
        now-s->l3_started_ns>=STICK_L3_HOLD_NS) {
        s->long_fired=1;
        if (stick>=.85f) s->sprint=!s->sprint;
    }
    if (up && s->l3_armed && !s->long_fired && now>=s->l3_started_ns &&
        now-s->l3_started_ns<STICK_L3_HOLD_NS) {
        s->pending_gesture=s->gesture; s->pending_ns=now; s->sprint=0;
    }
    if (!l3) s->l3_armed=0;
    if (!(stick>=.75f) || circle) s->sprint=0;
    if (circle) { s->l3_armed=0; s->pending_gesture=0; }
}

// Delay only L3's semantic Crouch until its release is classified. Never clear
// native Dash/Cancel or synthesize Cancel: Circle, menus, abilities and sheathing
// keep their original paths. A stale/blocked L3 cannot leak through a menu close.
static inline uint64_t stick_sprint_apply(StickSprint *s, uint64_t *key, uint64_t *hold,
                                           float stick, int allowed, uint64_t now) {
    *key &= ~8ull; *hold &= ~8ull;
    if (!allowed || !s->initialized || now<s->sampled_ns || now-s->sampled_ns>STICK_INPUT_STALE_NS) {
        s->pending_gesture=0; s->l3_armed=0; s->sprint=0;
        s->blocked=1; s->neutral_since_ns=0;
        return 0;
    }
    if (s->blocked) return 0;
    if (!(stick>=.75f)) s->sprint=0;
    uint64_t event=0;
    if (s->pending_gesture && s->pending_gesture!=s->consumed_gesture &&
        now>=s->pending_ns && now-s->pending_ns<=STICK_TAP_PENDING_NS) {
        event=s->pending_gesture; s->consumed_gesture=event; *key |= 8;
    }
    s->pending_gesture=0;
    if (s->sprint) { *key |= 2; *hold |= 2; }
    return event;
}
