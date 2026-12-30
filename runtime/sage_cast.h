#pragma once
#include <stdint.h>
#include "sage_covenant.h"

// A single prompt update can share the validated manager across all four lookups.
uint64_t sage_manager(void);
uint64_t sage_client_from_manager(uint64_t manager, int dir, uint64_t *sender);
int sage_send_action(void *cpu, uint64_t receiver, uint64_t target, unsigned action);
void sage_cast(void *cpu, int dir);
void sage_cast_poll(void);
void sage_cast_status(SageSlotState slots[SAGE_COUNT]);
