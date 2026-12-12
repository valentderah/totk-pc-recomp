#include <assert.h>
#include <stdio.h>
#include "stick_sprint.h"
static StickSprint pad;
static unsigned sample(int ms,int circle,int l3,float magnitude,int allowed) {
    uint64_t time = (uint64_t)ms * 1000000, key = 0, held = 0;
    stick_sprint_sample(&pad,circle,l3,magnitude,allowed,time);
    stick_sprint_apply(&pad,&key,&held,magnitude,allowed,time);
    return (unsigned)(key|held);
}
int main(void) {
    sample(1,0,0,0,1); sample(70,0,0,0,1); sample(210,0,0,0,1);
    assert(!sample(230,0,1,1,1)); assert(sample(308,0,0,1,1)==8); assert(!sample(315,0,0,1,1));
    assert(!sample(350,0,1,1,1)); assert(!sample(500,0,1,1,1));
    assert(!sample(599,0,1,1,1)); assert(sample(600,0,1,1,1)==2);
    assert(sample(640,0,0,1,1)==2); assert(sample(700,0,0,.8f,1)==2);
    assert(!sample(760,0,0,.74f,1)); assert(!sample(810,0,0,1,1));
    sample(900,0,1,1,1); sample(1060,0,1,1,1); assert(sample(1160,0,0,1,1)==2);
    assert(!sample(1200,1,0,1,1)); assert(!sample(1240,0,0,1,1));
    sample(1300,0,1,1,1); assert(!sample(1330,0,1,1,0));
    assert(!sample(1390,0,0,1,1)); assert(!sample(1550,0,0,1,1));
    assert(!sample(1600,0,1,1,1)); assert(sample(1670,0,0,1,1)==8);
    puts("L3 short crouch once, held latch, stick release, native cancel and menu transition OK.");
}
