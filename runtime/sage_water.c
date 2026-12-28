// Sidon's avatar and the player's water shield are separate actions. On 1.4.3 ExecutePlayerWrapEquipment
// (main+0x241bb98) sends SageSkillAwake to the avatar and requests the barrier on the player's component.
#include "host.h"
#include "sage_water.h"

static uint64_t player_components(uint64_t player) {
    if (rt_game_version != 143 || !player || !mem_guest_readable(player, 0x230)) return 0;
    uint64_t components = LD64(player + 0x228);
    return components && mem_guest_readable(components, 0x3b0) ? components : 0;
}

static uint64_t barrier_status(uint64_t components) {
    if (!components) return 0;
    uint64_t status = LD64(components + 0x230);
    return status && mem_guest_readable(status, 0x4608) ? status + 0x4600 : 0;
}

int sage_water_active(uint64_t player) {
    uint64_t status = barrier_status(player_components(player));
    return status && (LD64(status) & (1ull << 17));
}

void sage_water_request(uint64_t player) {
    uint64_t components = player_components(player);
    uint64_t status = barrier_status(components);
    if (!status || (LD64(status) & (1ull << 17))) return;
    uint64_t control = LD64(components + 0x3a8);
    if (!control || !mem_guest_readable(control, 0xb04) || LD64(control + 0x18) != player) return;
    // The player update at main+0x4c7450 consumes this bit, runs the delay and sets the barrier's duration
    // from WaterBarrierKeepCount. The game owns the status bit and clears it on a hit or a water attack.
    __atomic_fetch_or((uint32_t *)(uintptr_t)(control + 0xb00), 1u << 6, __ATOMIC_RELAXED);
}
