// The generic gamepad mapping guess (runtime/pad_generic.c), without SDL or a controller.
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "pad_generic.c"

#define GUID "030000001234000056780000cafe0000"

#define UNK PAD_GENERIC_REST_UNKNOWN

static void expect_rest(const char *name, int axes, int buttons, int hats, int rest4, int rest5, const char *want) {
    char out[512];
    size_t n = pad_generic_mapping(out, sizeof out, GUID, name, axes, buttons, hats, rest4, rest5);
    printf("%d axes, %d buttons, %d hats: %s\n", axes, buttons, hats, out);
    assert(n == strlen(want) && !strcmp(out, want));
}

static void expect(const char *name, int axes, int buttons, int hats, const char *want) {
    expect_rest(name, axes, buttons, hats, UNK, UNK, want);
}

// A 6-axis pad with the given rests of axes 4 and 5; t4 and t5 are the trigger forms wanted
static void expect_triggers(int rest4, int rest5, const char *t4, const char *t5) {
    char want[256];
    snprintf(want, sizeof want, GUID ",P (generic),a:b0,b:b1,x:b2,y:b3,leftx:a0,lefty:a1,rightx:a2,righty:a3,"
             "lefttrigger:%s,righttrigger:%s", t4, t5);
    expect_rest("P", 6, 4, 0, rest4, rest5, want);
}

int main(void) {
    expect("USB Pad", 2, 4, 0, GUID ",USB Pad (generic),a:b0,b:b1,x:b2,y:b3,leftx:a0,lefty:a1");
    expect("USB Pad", 4, 12, 1,
           GUID ",USB Pad (generic),a:b0,b:b1,x:b2,y:b3,leftshoulder:b4,rightshoulder:b5,back:b6,start:b7,leftstick:b8,"
                "rightstick:b9,leftx:a0,lefty:a1,rightx:a2,righty:a3,dpup:h0.1,dpright:h0.2,dpdown:h0.4,dpleft:h0.8");
    expect("USB Pad", 6, 10, 0,
           GUID ",USB Pad (generic),a:b0,b:b1,x:b2,y:b3,leftshoulder:b4,rightshoulder:b5,back:b6,start:b7,leftstick:b8,"
                "rightstick:b9,leftx:a0,lefty:a1,rightx:a2,righty:a3,lefttrigger:+a4,righttrigger:+a5");
    // Triggers by resting value: low end whole range, middle half range, high end inverted, the edges at +-16384
    expect_triggers(-32768, -32768, "a4", "a5");
    expect_triggers(0, 0, "+a4", "+a5");
    expect_triggers(32767, 32767, "a4~", "a5~");
    expect_triggers(-32768, 0, "a4", "+a5");
    expect_triggers(0, 32767, "+a4", "a5~");
    expect_triggers(-16384, 16384, "a4", "a5~");
    expect_triggers(-16383, 16383, "+a4", "+a5");
    expect_triggers(UNK, -32768, "+a4", "a5");
    // Only the buttons that exist, three axes (no right stick), a hat on its own
    expect("USB Pad", 3, 5, 1,
           GUID ",USB Pad (generic),a:b0,b:b1,x:b2,y:b3,leftshoulder:b4,leftx:a0,lefty:a1,"
                "dpup:h0.1,dpright:h0.2,dpdown:h0.4,dpleft:h0.8");
    // SDL splits the mapping at commas, so a comma in the name must not survive; a missing name gets a stand-in
    expect("Pad, Rev 2", 2, 4, 0, GUID ",Pad  Rev 2 (generic),a:b0,b:b1,x:b2,y:b3,leftx:a0,lefty:a1");
    expect(NULL, 2, 4, 0, GUID ",Unknown joystick (generic),a:b0,b:b1,x:b2,y:b3,leftx:a0,lefty:a1");

    // The name a mapping gives marks it as generic
    assert(pad_generic_named("USB Pad (generic)") && pad_generic_named(" (generic)"));
    assert(!pad_generic_named("USB Pad") && !pad_generic_named("(generic)") && !pad_generic_named("") && !pad_generic_named(NULL));
    {
        char mapped[512], *name = mapped + 1 + strlen(GUID);
        assert(pad_generic_mapping(mapped, sizeof mapped, GUID, "Pad", 2, 4, 0, UNK, UNK));
        *strchr(name, ',') = 0;
        assert(pad_generic_named(name));
    }

    // Not a gamepad shape, no GUID, or a buffer that cannot hold the text: 0 and an empty string
    char out[512], small[40];
    assert(pad_generic_mapping(out, sizeof out, GUID, "x", 1, 8, 0, UNK, UNK) == 0);
    assert(pad_generic_mapping(out, sizeof out, GUID, "x", 2, 3, 0, UNK, UNK) == 0);
    assert(pad_generic_mapping(out, sizeof out, "", "x", 2, 4, 0, UNK, UNK) == 0);
    assert(pad_generic_mapping(NULL, 10, GUID, "x", 2, 4, 0, UNK, UNK) == 0);
    memset(small, 'z', sizeof small);
    assert(pad_generic_mapping(small, sizeof small, GUID, "x", 2, 4, 0, UNK, UNK) == 0 && !small[0]);
    puts("pad_generic_check: ok");
    return 0;
}
