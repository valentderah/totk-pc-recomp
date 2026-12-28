// The ordinary SageSkillAwake attention client supplies both the A prompt and its interaction. The air, ride and
// follow-up clients have their own names. sage_cast.c's sage_client_from_manager matches the exact name.
#include "sage_prompt.h"
#include "host.h"
#include "sage_cast.h"
#include "sage_covenant.h"

// OneShotAttentionSenderChangeClientValidByName (1.4.3 main+0xf549fc) calls main+0xab56d8 to clear bit 0 of
// client flags, or main+0xab5840 to set bits 0 and 2. The sender separately tracks blocked clients and actions.
// Leave those masks to the game so a cooldown or a change of context takes precedence over the user's switch.
int sage_client_available(uint64_t sender, uint64_t client) {
    if (!sender || !client || rt_game_version != 143) return 0;
    uint64_t offset = client - LD64(sender + 0xa0);
    uint64_t index = offset / 0x88;
    if (offset % 0x88 || index >= 64 || index >= LD32(sender + 0x98)) return 0;
    if (LD32(sender + 0x20) || (LD64(sender + 0x68) & (1ull << index))) return 0;
    uint32_t action = LD32(client + 0x34);
    return action < 64 && !LD8(sender + 0x24 + action) && !LD8(sender + 0x64);
}

void sage_prompt_update(int show) {
    // Remember only clients we actually disabled. Re-resolve them before restoring so dismissing or reloading a
    // sage cannot leave us writing through an old address. With the default setting, skip all four lookups.
    static struct { uint64_t client; uint32_t actor_id; } hidden[SAGE_COUNT];
    if (rt_game_version != 143) return;
    uint64_t manager = 0;
    for (int i = 0; i < SAGE_COUNT; i++) {
        if (show && !hidden[i].client) continue;
        if (!manager) {
            manager = sage_manager();
            if (!manager) {
                memset(hidden, 0, sizeof hidden);
                return;
            }
        }
        uint64_t sender = 0;
        uint64_t client = sage_client_from_manager(manager, i + 1, &sender);
        if (!client) {
            hidden[i].client = 0;
            continue;
        }
        uint32_t actor_id = LD32(LD64(client + 8) + 0x10);
        if (hidden[i].client != client || hidden[i].actor_id != actor_id) hidden[i].client = 0;
        // A temporary sender mask can outlive the option change. Retry restoration once it clears.
        if (!sage_client_available(sender, client)) continue;
        uint16_t *flags = (uint16_t *)(uintptr_t)(client + 0x20);
        if (show) {
            if (hidden[i].client) __atomic_fetch_or(flags, 5, __ATOMIC_RELAXED);
            hidden[i].client = 0;
        } else if (__atomic_load_n(flags, __ATOMIC_RELAXED) & 1) {
            __atomic_fetch_and(flags, (uint16_t)~1u, __ATOMIC_RELAXED);
            hidden[i].client = client;
            hidden[i].actor_id = actor_id;
        }
    }
}
