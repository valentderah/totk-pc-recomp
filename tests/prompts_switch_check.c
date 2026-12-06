// The activated-input rule of live button prompts (runtime/prompts_switch.h), without SDL, game files or a controller.
#include <stdio.h>

#include "prompts_switch_selftest.h"

int main(void) {
    int failures = prompts_switch_selftest();
    printf("prompts_switch: %s (%d failures)\n", failures ? "FAILED" : "passed", failures);
    return failures ? 1 : 0;
}
