#include <assert.h>
#include "pad_gesture.h"

static PadGesture s;
static PadGestureResult sample(int ms, int raw, int options) {
    return pad_gesture(&s, (uint64_t)ms * 1000000, raw, options, 1, 0);
}
int main(void) {
    for (int opts = 0; opts < 4; ++opts) {
        s = (PadGesture){0}; sample(0,0,opts);
        if (!opts) { assert(sample(1,1,opts).buttons == 1); continue; }
        sample(1,1,opts); assert(!sample(650,1,opts).save);
        assert(sample(651,1,opts).save == !!(opts & 1));
        assert(!sample(850,1,opts).save);
        assert(!sample(860,0,opts).buttons);
        sample(1000,1,opts);
        assert(sample(1090,3,opts).menu == !(opts & 2));
        assert(!sample(1300,2,opts).buttons);
        assert(sample(1350,0,opts).menu == !!(opts & 2));
        sample(2000,2,opts);
        assert(sample(2001,3,opts).menu == !(opts & 2));
        for (int ms=2010; ms<4001; ++ms) { PadGestureResult r=sample(ms,3,opts); assert(!r.menu && !r.save && !r.quit && !r.buttons); }
        assert(sample(4001,3,opts).quit == !!(opts & 2)); assert(!sample(4010,2,opts).quit);
        assert(!sample(4020,0,opts).menu);
        sample(4500,2,opts); assert(sample(4510,0,opts).buttons == 2);
    }
    s=(PadGesture){0}; sample(0,0,3); sample(1,3,3);
    assert(!pad_gesture(&s,2010000000ull,3,3,1,1).quit);
    assert(!pad_gesture(&s,2020000000ull,0,3,1,1).quit);
    assert(sample(2030,0,3).quit); assert(!sample(2040,0,3).quit);
    s=(PadGesture){0}; sample(0,0,3); sample(1,1,3);
    pad_gesture(&s,450000000,1,3,0,0); assert(!sample(900,1,3).save);
    assert(!sample(910,0,3).buttons);
    sample(950,1,3); assert(!sample(960,1,2).buttons); assert(!sample(970,0,2).buttons);
    // With only hold-to-quit enabled, standalone Start and Select stay down across polls.
    for (unsigned button = 1; button <= 2; ++button) {
        s=(PadGesture){0}; sample(0,0,2);
        assert(!sample(10,button,2).buttons && !sample(109,button,2).buttons);
        assert(sample(110,button,2).buttons == button && sample(500,button,2).buttons == button);
        assert(sample(520,3,2).buttons == 3 && !sample(2600,3,2).quit);
        assert(!sample(2700,0,2).buttons);
    }
    s=(PadGesture){0}; sample(0,0,3); sample(2,1,3);
    assert(sample(652,1,3).save && !sample(700,3,3).menu && !sample(2800,3,3).quit);
    assert(!sample(2810,0,3).buttons);
    return 0;
}
