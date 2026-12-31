// Whether the live prompts' second glyph-cache clear is needed after a style switch (prompts_live.c).
//
// A switch stores the new style, then asks the game's glyph cache to clear (the cache holds glyphs of the old style), and
// the clear redraws every text on screen. A glyph request that read the old style just before the store can still put
// its glyph in the cache after that clear, so the clear is run a second time 150 ms later. The second clear is a second
// redraw, and the text on screen flashes twice. It is needed only if such a request can exist: one that began before the
// store and ended after it (straddled), or one that ended shortly before it, its glyph perhaps not yet in the cache.
// Otherwise the first clear is all a switch needs.
#pragma once
#include <stdint.h>

enum { PROMPTS_CLEAR_RECENT_NS = 150000000ull };   // a request this close to the store may still be putting its glyph in

// switched_ns: when the style was stored, 0 if no switch is being tracked (the clear at start: always run twice).
// request_end_ns: when the last glyph request ended, 0 if none yet. straddled: a request saw the style change under it.
static inline int prompts_clear_again(uint64_t switched_ns, uint64_t request_end_ns, int straddled) {
    if (!switched_ns || straddled) return 1;
    return request_end_ns && request_end_ns <= switched_ns && switched_ns - request_end_ns < PROMPTS_CLEAR_RECENT_NS;
}
