// prompts_clear_again (runtime/prompts_clear.h): when a live prompts switch needs its second glyph-cache clear. Built and
// run by tests/prompts_clear_again_check.py; prints the failures and exits 1 on any.
#include <stdio.h>

#include "prompts_clear.h"

static int fails;
static void expect(const char *what, int got, int want) {
    if (got != want) fails++, printf("%s: got %d want %d\n", what, got, want);
}

int main(void) {
    const uint64_t T = 5000000000ull, W = PROMPTS_CLEAR_RECENT_NS;
    expect("the start (no switch tracked) clears twice", prompts_clear_again(0, 0, 0), 1);
    expect("the start clears twice even with no request", prompts_clear_again(0, T, 0), 1);
    expect("quiet: no request ever", prompts_clear_again(T, 0, 0), 0);
    expect("quiet: the last request long before", prompts_clear_again(T, T - W - 1, 0), 0);
    expect("quiet: the last request just outside the window", prompts_clear_again(T, T - W, 0), 0);
    expect("a request ended just inside the window", prompts_clear_again(T, T - W + 1, 0), 1);
    expect("a request ended just before the store", prompts_clear_again(T, T - 1, 0), 1);
    expect("a request ended at the store", prompts_clear_again(T, T, 0), 1);
    expect("a request that ended after the store used the new style", prompts_clear_again(T, T + 1000, 0), 0);
    expect("a request saw the style change under it", prompts_clear_again(T, 0, 1), 1);
    expect("a straddler even with an old last request", prompts_clear_again(T, T - 10 * W, 1), 1);
    printf(fails ? "FAILED\n" : "ok\n");
    return fails != 0;
}
