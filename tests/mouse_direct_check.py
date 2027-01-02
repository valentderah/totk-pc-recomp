"""Check the direct camera hook's register contract and raw-count routing without game data.

Usage: python tests/mouse_direct_check.py --cc <clang.exe>
"""
import argparse
import os
from pathlib import Path
import re
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
HARNESS = r'''
#include <assert.h>
#include <stdio.h>
#include "mouse_direct.c"
const int rt_game_version = TEST_GAME_VERSION;
static int raw_x, raw_y, takes, captured=1, foreground=1, allowed=1, mode=1, patched=1, selecting;
unsigned cfg_version(void) { return mode + 2 * patched; }
static float ratio=0.5f;
static uint64_t now=1000000000;
static GuestFn hook, activity_hook, begin_hook, angles_hook, hand_hook, load_hook, state_hook;
const char *cfg_get(const char *key) { (void)key; return mode ? "direct" : "stick"; }
const char *cfg_value(const char *key) { return cfg_get(key); }
double cfg_double(const char *key) { (void)key; return 1; }
int rt_patch_set(const char *s) { return strcmp(s,"mouse_direct") ? -1 : 0; }   // no fov / aspect set: 16:9, 50 deg
int rt_patch_enabled(int s) { (void)s; return patched; }
int ikb_captured(void) { return captured; }
int ikb_foreground(void) { return foreground; }
int input_cursor_allowed(void) { return allowed; }
int input_direct_mouse_selector_active(void) { return selecting; }
void ikb_mouse_take(int32_t *x, int32_t *y) { ++takes; *x=raw_x; *y=raw_y; raw_x=raw_y=0; }
void input_direct_mouse_sample(int enabled, int32_t *x, int32_t *y) {
    *x=*y=0;
    if(enabled && captured && foreground && allowed) ikb_mouse_take(x,y);
}
uint64_t plat_now_ns(void) { return now; }
int frame_step_realtime(void) { return 1; }
double frame_step_limit_hz(void) { return 60; }
void *rt_patch_page(void) { return &ratio; }
void rt_register_host(uint64_t addr, GuestFn fn) {
    if(addr==HOST_MOUSE_DIRECT) hook=fn; else if(addr==HOST_MOUSE_ACTIVITY) activity_hook=fn;
    else if(addr==HOST_MOUSE_ORBIT_BEGIN) begin_hook=fn; else if(addr==HOST_MOUSE_ORBIT_ANGLES) angles_hook=fn;
    else if(addr==HOST_MOUSE_ORBIT_STATE) state_hook=fn; else if(addr==HOST_MOUSE_HAND) hand_hook=fn; else if(addr==HOST_MOUSE_LOAD) load_hook=fn; else abort();
}
void plat_mutex_lock(PlatMutex *m) { (void)m; }
void plat_mutex_unlock(PlatMutex *m) { (void)m; }
void rt_log(const char *fmt, ...) { (void)fmt; }
float cam_speed_applied(void) { return 1; }
static uint64_t buttons;
uint64_t input_buttons_last(void) { return buttons; }
int mem_guest_readable(uint64_t a, uint64_t n) { (void)a; (void)n; return 0; }   // no player: on-foot gains
static float scalar(__uint128_t v) { float f; memcpy(&f,&v,4); return f; }
// A camera input step of a camera that ran a direct hook in the step before (camera_unhooked)
#define HOOK(c) (step_mark_hooked(), hook(c))
#if TEST_GAME_VERSION == 143
int main(void) {
    assert(hook && activity_hook);
    Cpu c, expected;
    unsigned char target[0x500] = {0};
    memset(&c, 0x5a, sizeof c);
    c.x[20]=(uintptr_t)target; c.x[21]=0; c.v[9]=c.v[10]=0;
    expected=c;
    raw_x=100; raw_y=-50;
    HOOK(&c);
    // x is STICK_PER_COUNT a count over the frame ratio; y PITCH_GAIN times that, for the cameras' linear pitch
    assert(fabsf(scalar(c.v[9])-100*STICK_PER_COUNT/ratio)<1e-5f);
    assert(fabsf(scalar(c.v[10])-PITCH_GAIN*50*STICK_PER_COUNT/ratio)<1e-5f);
    float stored; memcpy(&stored,target+0x420,4); assert(stored==scalar(c.v[9]));
    expected.v[9]=c.v[9]; expected.v[10]=c.v[10]; assert(!memcmp(&expected,&c,sizeof c));
    assert(input_direct_mouse_active());
    // The next read sees no repeated movement. Gamepad/keyboard input is preserved.
    expected=c; HOOK(&c); assert(!memcmp(&expected,&c,sizeof c));
    // Equal mouse distance turns the camera equally at 30, 60 and 144 Hz, yaw by x and pitch linearly by y, and as
    // many degrees a count on both axes; there is no unit-circle clamp.
    float rates[]={30,60,144};
    for(int i=0;i<3;i++) {
        ratio=30/rates[i]; raw_x=10000; raw_y=10000; c.v[9]=c.v[10]=0; HOOK(&c);
        float y=scalar(c.v[10]);
        assert(fabsf(scalar(c.v[9])*ratio-10000*STICK_PER_COUNT)<0.001f);
        assert(fabsf(y*ratio/PITCH_GAIN+10000*STICK_PER_COUNT)<0.001f);
    }
    // The ability camera's offset mode turns the stored stick at its own scales: they are undone.
    {
        float x=0, y=0; mouse_stick_add(100,-50,0.04f,1,&x,&y);
        assert(fabsf(x-100*0.04f*ABILITY_GAIN_X)<1e-5f && fabsf(y-50*0.04f*ABILITY_GAIN_Y)<1e-5f);
        x=y=0; mouse_stick_add(100,-50,0.04f,0,&x,&y);
        assert(fabsf(x-4)<1e-5f && fabsf(y-PITCH_GAIN*2)<1e-5f);
    }
    // One count is not discarded by a dead zone.
    ratio=0.5f; raw_x=1; raw_y=0; c.v[9]=c.v[10]=0; HOOK(&c); assert(scalar(c.v[9])>0);
    uint64_t stack[4]={0,0x123456789abcdef0ull,0x456789abcdef0123ull,0}; c.sp=(uintptr_t)stack;
    // The flags are in w8 at the site: the game's next instruction stores w8 to +0x418, so memory is not touched.
    uint32_t inactive=0x28, mem=0x77; memcpy(target+0x418,&mem,4);
    c.x[8]=inactive; activity_hook(&c);
    assert((uint32_t)c.x[8]==0x11);
    uint32_t after; memcpy(&after,target+0x418,4); assert(after==mem);
    assert(c.v[9]==stack[1] && c.v[8]==stack[2]);
    // A controller-only update keeps the game's activity bits.
    c.x[8]=inactive; activity_hook(&c); assert((uint32_t)c.x[8]==inactive);
    // Disabled game camera input leaves raw counts for the menu's legacy mouse-to-stick path.
    c.x[21]=1; raw_x=42; int before=takes; HOOK(&c);
    assert(takes==before && raw_x==42 && !input_direct_mouse_active()); c.x[21]=0;
    // A camera that runs no direct hook (Autobuild's placement camera): after UNHOOKED_STEPS steps without one the
    // camera update leaves the raw counts to the stick path, and the next step after a hook takes them again.
    raw_x=0; HOOK(&c);
    for(int i=0;i<UNHOOKED_STEPS;i++) hook(&c);
    raw_x=42; before=takes; hook(&c);
    assert(takes==before && raw_x==42 && !input_direct_mouse_active());
    HOOK(&c); assert(takes==before+1 && raw_x==0 && input_direct_mouse_active());
    // Focus loss and host menus do not move the camera.
    captured=0; before=takes; HOOK(&c); assert(takes==before); captured=1;
    foreground=0; HOOK(&c); assert(takes==before); foreground=1;
    allowed=0; HOOK(&c); assert(takes==before); allowed=1;
    mode=0; HOOK(&c); assert(takes==before && !input_direct_mouse_active()); mode=1;
    patched=0; HOOK(&c); assert(takes==before && !input_direct_mouse_active()); patched=1;
    now+=150000001; assert(!input_direct_mouse_active());
    // Orbit input removes the mouse from the stick path and writes equal degrees per count at the final angles.
    unsigned char camera[0x300]={0}, frame[0x100]={0}, hand[0x300]={0};
    uint64_t input_address=(uintptr_t)target; memcpy(camera+0x20,&input_address,8);
    for(int rate=0;rate<3;rate++) {
        memset(orbit_seen,0,sizeof orbit_seen);
        guest_float_store((uintptr_t)camera+0x15c,0);
        ratio=30/rates[rate]; c.x[20]=(uintptr_t)target; c.x[21]=0; c.v[9]=c.v[10]=0;
        raw_x=100; raw_y=-50; HOOK(&c);
        guest_float_store((uintptr_t)camera+0x108,30); guest_float_store((uintptr_t)camera+0x120,40);
        guest_float_store((uintptr_t)frame+0x44,30); guest_float_store((uintptr_t)frame+0x48,40);
        c.x[0]=(uintptr_t)camera; begin_hook(&c);
        assert(guest_float((uintptr_t)target+0x420)==0 && guest_float((uintptr_t)target+0x424)==0);
        c.x[20]=(uintptr_t)camera; c.sp=(uintptr_t)frame; angles_hook(&c);
        assert(fabsf(guest_float((uintptr_t)frame+0x44)-(30-50*DEG_PER_COUNT))<0.0001f);
        assert(fabsf(guest_float((uintptr_t)frame+0x48)-(40-100*DEG_PER_COUNT))<0.0001f);
        assert(guest_float((uintptr_t)camera+0x15c)==0);
        c.x[0]=(uintptr_t)camera; begin_hook(&c); angles_hook(&c);
        assert(fabsf(guest_float((uintptr_t)frame+0x48)-(40-100*DEG_PER_COUNT))<0.0001f); // one sample cannot repeat next update
        // The native target remains available for the distance controller.
        // Holding pitch happens at the final output, after the native filter.
        c.x[20]=(uintptr_t)target; c.v[9]=c.v[10]=0; raw_x=raw_y=0; HOOK(&c);
        guest_float_store((uintptr_t)camera+0x15c,0);
        c.x[0]=(uintptr_t)camera; begin_hook(&c);
        float current=guest_float((uintptr_t)camera+0x108), goal=guest_float((uintptr_t)camera+0x15c);
        assert(goal==0 && fabsf(current-(30-50*DEG_PER_COUNT))<0.0001f);
        // A later game filter overwrites the pitch after the begin hook. Neither a stationary frame nor the next
        // tiny mouse delta may integrate from that recentered result.
        guest_float_store((uintptr_t)camera+0x108,0);
        guest_float_store((uintptr_t)camera+0x11c,5);
        guest_float_store((uintptr_t)camera+0x10c,20);
        guest_float_store((uintptr_t)camera+0x88,0.3f);
        guest_float_store((uintptr_t)frame+0x44,0);
        c.x[20]=(uintptr_t)camera; angles_hook(&c);
        assert(fabsf(guest_float((uintptr_t)frame+0x44)-(30-50*DEG_PER_COUNT))<0.0001f);
        assert(guest_float((uintptr_t)camera+0x15c)==0);
        assert(fabsf(guest_float((uintptr_t)camera+0x108)-((30-50*DEG_PER_COUNT)-14))<0.0001f);
        for(int i=0;i<100;i++) {
            guest_float_store((uintptr_t)frame+0x44,0); angles_hook(&c);
            assert(fabsf(guest_float((uintptr_t)camera+0x108)-((30-50*DEG_PER_COUNT)-14))<0.0001f);
        }
        c.x[20]=(uintptr_t)target; c.v[9]=c.v[10]=0; raw_y=1; HOOK(&c);
        c.x[0]=(uintptr_t)camera; begin_hook(&c);
        guest_float_store((uintptr_t)frame+0x44,0);
        c.x[20]=(uintptr_t)camera; angles_hook(&c);
        assert(fabsf(guest_float((uintptr_t)frame+0x44)-((30-50*DEG_PER_COUNT)+DEG_PER_COUNT))<0.0001f);
        // An explicit controller recenter still hands pitch back to the game.
        uint64_t recenter=0x20; memcpy(target+0x148,&recenter,8);
        c.x[20]=(uintptr_t)target; c.v[9]=c.v[10]=0; HOOK(&c);
        c.x[0]=(uintptr_t)camera; begin_hook(&c);
        guest_float_store((uintptr_t)frame+0x44,5);
        c.x[20]=(uintptr_t)camera; angles_hook(&c);
        assert(guest_float((uintptr_t)frame+0x44)==5);
        memset(target+0x148,0,8);
        // When the game lets go (the recenter or an aim ends), the mouse holds the pitch the camera has then: neither its
        // target from before nor the game's default target pulls the camera back.
        guest_float_store((uintptr_t)camera+0x108,3);   // the game left the pitch at 3 + the offset 14
        c.x[20]=(uintptr_t)target; c.v[9]=c.v[10]=0; HOOK(&c);
        c.x[0]=(uintptr_t)camera; begin_hook(&c);
        assert(guest_float((uintptr_t)camera+0x15c)==0);
        guest_float_store((uintptr_t)frame+0x44,0);
        c.x[20]=(uintptr_t)camera; angles_hook(&c);
        assert(fabsf(guest_float((uintptr_t)frame+0x44)-17)<0.0001f);
        guest_float_store((uintptr_t)camera+0x15c,0);   // the game's parameter update writes its default target
        c.x[20]=(uintptr_t)target; HOOK(&c);
        c.x[0]=(uintptr_t)camera; begin_hook(&c);
        assert(guest_float((uintptr_t)camera+0x15c)==0);
        // Aim/close-up handoff: the native camera can replace its parameter
        // reference on every frame. Mouse pitch hold must never overwrite it,
        // nor restore a stale reference when a controller takes over later.
        for(int i=0;i<20;i++) {
            float native_target=5+i, native_radius=2+i*0.1f;
            guest_float_store((uintptr_t)camera+0x15c,native_target);
            guest_float_store((uintptr_t)camera+0x164,native_radius);
            guest_float_store((uintptr_t)camera+0x130,native_radius-0.5f);
            c.x[20]=(uintptr_t)target; c.v[9]=c.v[10]=0; HOOK(&c);
            c.x[0]=(uintptr_t)camera; begin_hook(&c);
            assert(guest_float((uintptr_t)camera+0x15c)==native_target);
            guest_float_store((uintptr_t)frame+0x44,0); // native pitch filter
            c.x[20]=(uintptr_t)camera; angles_hook(&c);
            assert(fabsf(guest_float((uintptr_t)frame+0x44)-17)<0.0001f);
            assert(guest_float((uintptr_t)camera+0x15c)==native_target);
            assert(guest_float((uintptr_t)camera+0x164)==native_radius);
            assert(guest_float((uintptr_t)camera+0x130)==native_radius-0.5f);
        }
        float pad_pitch=0.5f; c.x[20]=(uintptr_t)target;
        memcpy(&c.v[10],&pad_pitch,4); HOOK(&c);
        c.x[0]=(uintptr_t)camera; begin_hook(&c);
        assert(guest_float((uintptr_t)camera+0x15c)==24);
        c.v[10]=0;
        memset(camera+0x88,0,4); memset(camera+0x10c,0,4); memset(camera+0x11c,0,4);
    }
    // The native manual-orbit branch keeps the distance it inherited from
    // aiming. Mouse-owned orbit must select the native automatic-distance
    // transition, before initialization; controller and scripted modes keep
    // their own state. The host hook never writes a distance or position.
    {
        assert(state_hook);
        c.x[20]=(uintptr_t)target; c.x[21]=0; c.v[9]=c.v[10]=0;
        raw_x=1; raw_y=0; HOOK(&c);
        c.x[0]=(uintptr_t)camera; begin_hook(&c);
        c.x[20]=(uintptr_t)camera; angles_hook(&c);
        uint32_t manual=4, override=0;
        memcpy(camera+0x180,&manual,4); memcpy(camera+0x188,&override,4);
        c.x[10]=4; expected=c; state_hook(&c);
        expected.x[8]=0; expected.x[10]=3;
        assert(!memcmp(&expected,&c,sizeof c));
        uint32_t unchanged; memcpy(&unchanged,camera+0x180,4); assert(unchanged==4);
        // The game's transition initializer, rather than this hook, owns the state.
        for(int state=0;state<=5;state++) if(state!=4) {
            c.x[10]=state; state_hook(&c); assert(c.x[10]==(uint64_t)state);
        }
        buttons=1ull<<B_ZR; c.x[10]=4; state_hook(&c); assert(c.x[10]==4);
        buttons=1ull<<B_R; state_hook(&c); assert(c.x[10]==4); buttons=0;
        uint8_t forced=0x40; memcpy(target+0x15c,&forced,1);
        state_hook(&c); assert(c.x[10]==4); forced=0; memcpy(target+0x15c,&forced,1);
        uint64_t recenter=0x20; memcpy(target+0x148,&recenter,8);
        state_hook(&c); assert(c.x[10]==4); recenter=0; memcpy(target+0x148,&recenter,8);
        override=1; memcpy(camera+0x188,&override,4);
        state_hook(&c); assert(c.x[10]==4 && c.x[8]==1);
        override=0; memcpy(camera+0x188,&override,4);
        // Any real controller input retains the native manual-distance behaviour.
        c.x[20]=(uintptr_t)target; float pad=0.25f;
        memcpy(&c.v[9],&pad,4); c.v[10]=0; HOOK(&c);
        c.x[20]=(uintptr_t)camera; c.x[10]=4; state_hook(&c); assert(c.x[10]==4);
        c.x[20]=(uintptr_t)target; c.v[9]=c.v[10]=0; HOOK(&c);
        c.x[20]=(uintptr_t)camera; c.x[10]=4; now+=150000000ull;
        state_hook(&c); assert(c.x[10]==4); now++;
    }
    // A gamepad-only step (no mouse motion, no pitch hold) leaves the camera input and the angles as the game made them.
    memset(orbit_seen,0,sizeof orbit_seen);
    c.x[20]=(uintptr_t)target; c.x[21]=0; raw_x=raw_y=0; c.v[9]=c.v[10]=0;
    { float px=0.25f, py=-0.5f; memcpy(&c.v[9],&px,4); memcpy(&c.v[10],&py,4); }
    HOOK(&c);
    guest_float_store((uintptr_t)target+0x420,0.25f); guest_float_store((uintptr_t)target+0x424,0.75f);
    guest_float_store((uintptr_t)frame+0x44,11); guest_float_store((uintptr_t)frame+0x48,22);
    guest_float_store((uintptr_t)camera+0x15c,3);
    c.x[0]=(uintptr_t)camera; begin_hook(&c);
    assert(guest_float((uintptr_t)target+0x420)==0.25f && guest_float((uintptr_t)target+0x424)==0.75f);
    c.x[20]=(uintptr_t)camera; c.sp=(uintptr_t)frame; angles_hook(&c);
    assert(guest_float((uintptr_t)frame+0x44)==11 && guest_float((uintptr_t)frame+0x48)==22);
    assert(guest_float((uintptr_t)camera+0x15c)==3);
    guest_float_store((uintptr_t)camera+0x108,30); guest_float_store((uintptr_t)camera+0x120,40);
    for(int count=0;count<100;count++) {
        c.x[20]=(uintptr_t)target; c.x[21]=0; c.v[9]=c.v[10]=0; raw_x=1; raw_y=0; HOOK(&c);
        c.x[0]=(uintptr_t)camera; begin_hook(&c); c.x[20]=(uintptr_t)camera;
        guest_float_store((uintptr_t)frame+0x44,guest_float((uintptr_t)camera+0x108));
        guest_float_store((uintptr_t)frame+0x48,guest_float((uintptr_t)camera+0x120));
        angles_hook(&c);
    }
    assert(fabsf(guest_float((uintptr_t)camera+0x120)-(40-100*DEG_PER_COUNT))<0.001f);
    // A held object receives mouse deltas after its own curves at HAND_PER_COUNT a count, at most HAND_MAX full
    // tilts a step, once per sample, including with camera input off.
    c.x[20]=(uintptr_t)target; c.v[9]=c.v[10]=0; raw_x=200; raw_y=50; ratio=0.5f; HOOK(&c);
    c.x[19]=(uintptr_t)hand; c.x[8]=0x12345678; c.v[15]=0;
    guest_float_store((uintptr_t)frame+0x60,0); hand_hook(&c);
    assert(200*HAND_PER_COUNT/ratio>HAND_MAX && fabsf(guest_float((uintptr_t)frame+0x60)-HAND_MAX)<0.00001f);
    assert(fabsf(scalar(c.v[15])+50*HAND_PER_COUNT/ratio)<0.00001f);
    hand_hook(&c); assert(fabsf(scalar(c.v[15])+50*HAND_PER_COUNT/ratio)<0.00001f);
    c.x[21]=1; raw_x=5; raw_y=6; HOOK(&c); assert(raw_x==0 && raw_y==0 && input_direct_mouse_active());
    // A radial selector retains its virtual cursor between mouse packets, including repeated HID polls.
    float cursor[2]={0}; int32_t selector[2], held_selector[2];
    input_direct_mouse_radial(100,50,1,cursor,selector);
    held_selector[0]=selector[0]; held_selector[1]=selector[1];
    for(int i=0;i<100;i++) {
        input_direct_mouse_radial(0,0,1,cursor,selector);
        assert(selector[0]==held_selector[0] && selector[1]==held_selector[1]);
    }
    input_direct_mouse_radial(-100,-50,1,cursor,selector); assert(!selector[0] && !selector[1]);
    input_direct_mouse_radial(100000,100000,1,cursor,selector);
    assert((int64_t)selector[0]*selector[0]+(int64_t)selector[1]*selector[1]<=32768ll*32768);
    // Quick lists must not latch a wheel direction or automatically drain a large flick after the mouse stops.
    InputMouseRow row={0}; uint64_t row_time=0;
    input_direct_mouse_row(10000,0,1,row_time,&row,selector); assert(selector[0]==32767 && !selector[1]);
    input_direct_mouse_row(0,0,1,row_time+10000000,&row,selector); assert(selector[0]==32767 && !selector[1]);
    for(int i=1;i<=100;i++) {
        input_direct_mouse_row(0,0,1,row_time+i*100000000ull,&row,selector); assert(!selector[0] && !selector[1]);
    }
    // Repeated HID polls do not rearm a pulse; a frame that skips its deadline must still observe neutral first.
    row=(InputMouseRow){0};
    for(int i=0;i<31;i++) { input_direct_mouse_row(1,0,1,0,&row,selector); assert(!selector[0] && !selector[1]); }
    input_direct_mouse_row(1,0,1,0,&row,selector); assert(selector[0]==32767 && !selector[1]);
    input_direct_mouse_row(1000,0,1,100000000,&row,selector); assert(!selector[0] && !selector[1]);
    input_direct_mouse_row(1000,0,1,110000000,&row,selector); assert(!selector[0] && !selector[1]);
    input_direct_mouse_row(1000,0,1,140000000,&row,selector); assert(selector[0]==32767 && !selector[1]);
    input_direct_mouse_row(-1000,0,1,141000000,&row,selector); assert(!selector[0] && !selector[1]);
    input_direct_mouse_row(-1,0,1,180000000,&row,selector); assert(selector[0]==-32767 && !selector[1]);
    // Vertical quick-list steps map -dy to Right Stick Y with the same pulse/neutral timing and dominant-axis locking.
    row=(InputMouseRow){0};
    for(int i=0;i<31;i++) { input_direct_mouse_row(0,-1,1,0,&row,selector); assert(!selector[0] && !selector[1]); }
    input_direct_mouse_row(0,-1,1,0,&row,selector); assert(!selector[0] && selector[1]==32767);
    input_direct_mouse_row(2,0,1,10000000,&row,selector); assert(!selector[0] && selector[1]==32767);   // minor X jitter keeps Y pulse
    input_direct_mouse_row(0,1000,1,11000000,&row,selector); assert(!selector[0] && !selector[1]);       // Y reversal cuts pulse short
    input_direct_mouse_row(0,1,1,45000000,&row,selector); assert(!selector[0] && selector[1]==-32767);
    for(int i=1;i<=10;i++) {
        input_direct_mouse_row(0,0,1,45000000+i*100000000ull,&row,selector); assert(!selector[0] && !selector[1]);
    }
    // Slight diagonal wobble while scrolling vertically must not accumulate into accidental horizontal column jumps.
    row=(InputMouseRow){0}; uint64_t t2d=0; int y_steps=0;
    for(int i=0;i<40;i++) {
        t2d+=35000000ull;
        input_direct_mouse_row(4,-12,1,t2d,&row,selector);
        assert(!selector[0]);
        if(selector[1]==32767) y_steps++;
    }
    assert(y_steps>=4);
    // Fast diagonal flicks pick the dominant axis even when both axes exceed the clamp.
    row=(InputMouseRow){0};
    input_direct_mouse_row(100,-200,1,0,&row,selector); assert(!selector[0] && selector[1]==32767);
    row=(InputMouseRow){0};
    input_direct_mouse_row(200,-100,1,0,&row,selector); assert(selector[0]==32767 && !selector[1]);
    // Switching cleanly from a clamped X drag during neutral to pure Y motion must step Y without deadlocking.
    row=(InputMouseRow){0};
    input_direct_mouse_row(100,0,1,0,&row,selector); assert(selector[0]==32767 && !selector[1]);
    input_direct_mouse_row(100,0,1,40000000,&row,selector); assert(!selector[0] && !selector[1]);
    input_direct_mouse_row(0,-32,1,80000000,&row,selector); assert(!selector[0] && selector[1]==32767);
    input_direct_mouse_row(10,-10,0,90000000,&row,selector); assert(!selector[0] && !selector[1] && !row.direction);
    selecting=1; c.x[20]=(uintptr_t)target; raw_x=42; raw_y=0; before=takes; HOOK(&c);
    assert(takes==before && raw_x==42); selecting=0; raw_x=0;
    puts("direct mouse: register contract, routing, linearity, frame ratio and capture checks passed");
    puts("direct mouse: final orbit angles, single-count motion, equal axes and held-object routing passed");
    puts("direct mouse: pitch hold with native distance reference, radial cursor hold and gamepad-only steps untouched passed");
    puts("direct mouse: final-pitch recenter rejection, explicit handoff and bounded quick-list steps passed");
    // A shake: two direction changes of swings of at least 10 degrees within 0.35 s, then the stick follows the mouse
    // side by side and lets go when it rests; nothing plays on after the mouse
    {
        MouseShake s={0}; uint64_t t=0;
        assert(mouse_shake_step(&s,12,t+=100000000ull)==0);
        assert(mouse_shake_step(&s,-12,t+=100000000ull)==0);   // one change: not yet a shake
        assert(mouse_shake_step(&s,12,t+=100000000ull)==1);    // the second: the stick takes the mouse's side
        assert(mouse_shake_step(&s,-12,t+=100000000ull)==-1);  // and follows it
        assert(mouse_shake_step(&s,0,t+=30000000ull)==-1);     // a side is held two frames, so it is read
        assert(mouse_shake_step(&s,0,t+=40000000ull)==0);      // the mouse rests: neutral, no swing of its own
        for(int i=0;i<10;i++) assert(mouse_shake_step(&s,0,t+=50000000ull)==0);
        assert(!s.turns);                                       // and the shake is over
        // Fast reversals: a side never lasts less than two frames
        s=(MouseShake){0}; t=0; int side=0, flips=0; uint64_t last=0, shortest=~0ull;
        for(int i=0;i<20;i++) {
            int now_side=mouse_shake_step(&s,(i&1)?-12.f:12.f,t+=30000000ull);
            if(now_side!=side) { if(side&&now_side&&last) shortest=t-last<shortest?t-last:shortest; side=now_side; last=t; flips++; }
        }
        assert(flips>3 && shortest>=SHAKE_SIDE_NS);
        // A swing made of several small steps counts as one
        s=(MouseShake){0}; t=0; int got=0;
        for(int i=0;i<8;i++) got|=mouse_shake_step(&s,(i/2&1)?-6.f:6.f,t+=50000000ull)!=0;
        assert(got);
        s=(MouseShake){0}; t=0; got=0;   // the same swings 0.4 s apart: a held object turned back and forth
        for(int i=0;i<6;i++) got|=mouse_shake_step(&s,(i&1)?-12.f:12.f,t+=400000000ull)!=0;
        assert(!got);
        s=(MouseShake){0}; t=0; got=0;   // swings under 10 degrees
        for(int i=0;i<8;i++) got|=mouse_shake_step(&s,(i&1)?-4.f:4.f,t+=50000000ull)!=0;
        assert(!got);
    }
    // The aiming, scope, ability and horse cameras: the stick loads give the gamepad's part, the angle loads the
    // mouse's degrees, once per sample
    {
        assert(load_hook);
        unsigned char input[0x500]={0}, cam[0x200]={0}; float frame[0x20]={0};
        float pad_x=0.25f, pad_y=-0.5f;
        #define LOAD(site,reg) (c.x[30]=MOD_MAIN_BASE+(site)+4, load_hook(&c), scalar(c.v[reg]))
        #define SAMPLE(dx,dy) do { c.x[20]=(uintptr_t)input; c.x[21]=0; c.v[9]=0; c.v[10]=0; \
            memcpy(&c.v[9],&pad_x,4); memcpy(&c.v[10],&pad_y,4); raw_x=(dx); raw_y=(dy); HOOK(&c); \
            guest_float_store((uintptr_t)input+0x424,scalar(c.v[10])); } while(0)
        ratio=0.5f;
        SAMPLE(100,-50);
        float stick_x=guest_float((uintptr_t)input+0x420), stick_y=guest_float((uintptr_t)input+0x424);
        assert(stick_x!=pad_x && stick_y!=pad_y);   // the stick the game stored has the mouse in it
        c.x[19]=(uintptr_t)cam; c.x[22]=(uintptr_t)input; c.x[29]=(uintptr_t)(frame+0x18);
        guest_float_store((uintptr_t)cam+0x15c,10); frame[0x18-0x12]=40;   // [x29-0x48]
        // Aiming pitch: stick y is the pad's, the pitch target base gets dy counts of degrees
        assert(LOAD(0x23beb94,1)==pad_y);
        assert(fabsf(LOAD(0x23bebc8,1)-(10-50*DEG_PER_COUNT))<1e-5f);
        assert(LOAD(0x23bebc8,1)==10);   // a base load with no stick load before it is the game's own
        assert(LOAD(0x23beb94,1)==pad_y && LOAD(0x23bebc8,1)==10);   // the same sample turns the camera once
        // Aiming yaw: the base yaw on the frame gets dx counts
        assert(LOAD(0x23bee2c,1)==pad_x);
        assert(fabsf(LOAD(0x23beeec,1)-(40-100*DEG_PER_COUNT))<1e-5f);
        // A step without mouse motion keeps every load as the game made it: a stick value something else changed
        // after the input update stays, and so does a -0 base angle (bit for bit)
        {
            SAMPLE(0,0);
            guest_float_store((uintptr_t)input+0x420,pad_x+0.125f);
            assert(LOAD(0x23bee2c,1)==pad_x+0.125f);
            float neg_zero=-0.0f; memcpy(&frame[0x18-0x12],&neg_zero,4);
            float got=LOAD(0x23beeec,1); assert(!memcmp(&got,&neg_zero,4));
            frame[0x18-0x12]=40;
        }
        // Scope pitch near its lower limit: degrees up to the limit, the rest of the mouse's stick stays
        SAMPLE(0,-50);
        float mouse_y=guest_float((uintptr_t)input+0x424)-pad_y, want=-39-50*DEG_PER_COUNT;
        guest_float_store((uintptr_t)cam+0x160,-39); guest_float_store((uintptr_t)cam+0x1ac,-40);
        guest_float_store((uintptr_t)cam+0x1b0,40); c.x[23]=(uintptr_t)input;
        float y=LOAD(0x23c0a1c,11);
        assert(fabsf(y-(pad_y+mouse_y*((want+40)/(want+39))))<1e-5f);
        assert(fabsf(LOAD(0x23c0b00,0)-(-40))<1e-5f);
        // Inside the limits all of it is degrees
        SAMPLE(0,-50); guest_float_store((uintptr_t)cam+0x160,0);
        assert(LOAD(0x23c0a1c,11)==pad_y && fabsf(LOAD(0x23c0b00,0)+50*DEG_PER_COUNT)<1e-5f);
        // The ability camera's offset mode (input +0x15c bit 8) keeps the mouse in the stick and adds no degrees
        SAMPLE(100,0); uint32_t offset_mode=0x100; memcpy(input+0x15c,&offset_mode,4);
        assert(LOAD(0x23d2eec,8)==guest_float((uintptr_t)input+0x420));
        frame[0x18-0x14]=7; assert(LOAD(0x23d34cc,1)==7);   // [x29-0x50]
        offset_mode=0; memcpy(input+0x15c,&offset_mode,4);
        // Horse: the input is x20 / x21; another camera's input or a stale sample is left alone
        SAMPLE(100,-50); c.x[20]=(uintptr_t)input; c.x[21]=(uintptr_t)input;
        guest_float_store((uintptr_t)cam+0x68,5); guest_float_store((uintptr_t)cam+0x64,6);
        assert(LOAD(0x23cb274,8)==pad_x && fabsf(LOAD(0x23cb2a0,1)-(5-100*DEG_PER_COUNT))<1e-5f);
        assert(LOAD(0x23cb3f8,8)==pad_y && fabsf(LOAD(0x23cb424,1)-(6-50*DEG_PER_COUNT))<1e-5f);
        SAMPLE(100,-50); unsigned char other[0x500]; memcpy(other,input,sizeof other); c.x[20]=(uintptr_t)other;
        assert(LOAD(0x23cb274,8)==guest_float((uintptr_t)other+0x420) && LOAD(0x23cb2a0,1)==5);
        c.x[20]=(uintptr_t)input; now+=150000000ull;
        assert(LOAD(0x23cb274,8)==guest_float((uintptr_t)input+0x420) && LOAD(0x23cb2a0,1)==5);
        // The ability camera's offset mode (Recall's cursor): before its scale was read the mouse stays in the stick;
        // then the offset moves so that the aim, o * P + atan(o * tan(half view angle)), moves by the mouse's degrees
        now+=1; SAMPLE(100,-50); c.x[23]=(uintptr_t)input; offset_mode=0x100; memcpy(input+0x15c,&offset_mode,4);
        guest_float_store((uintptr_t)cam+0x1d8,1); guest_float_store((uintptr_t)cam+0x1dc,0);
        assert(LOAD(0x23d2f30,8)==guest_float((uintptr_t)input+0x420) && LOAD(0x23d2f5c,2)==1);
        float scale_p[2]={2,4}; c.x[0]=(uintptr_t)scale_p;
        assert(LOAD(0x23d3210,0)==4);
        SAMPLE(100,-50); c.x[23]=(uintptr_t)input;
        {
            float ty=tanf(25*RECALL_PI/180), tx=ty*16/9, k=180/RECALL_PI;
            #define AIM(o,r,t) ((o)*(r)+atanf((o)*(t))*k)
            assert(LOAD(0x23d2f30,8)==pad_x);
            float ox=LOAD(0x23d2f5c,2);
            assert(fabsf(AIM(ox,2,tx)-AIM(1,2,tx)-100*DEG_PER_COUNT)<1e-3f);
            assert(LOAD(0x23d2f6c,8)==pad_y);
            float oy=LOAD(0x23d2f98,2);
            assert(fabsf(AIM(oy,4,ty)-50*DEG_PER_COUNT)<1e-3f);
            assert(ox>1 && ox-1<100*DEG_PER_COUNT/2 && oy>0 && oy<50*DEG_PER_COUNT/4);   // slower than the camera alone
            #undef AIM
        }
        // outside the offset mode these sites are the game's
        offset_mode=0; memcpy(input+0x15c,&offset_mode,4); SAMPLE(100,-50); c.x[23]=(uintptr_t)input;
        assert(LOAD(0x23d2f30,8)==guest_float((uintptr_t)input+0x420) && LOAD(0x23d2f5c,2)==1);
        // The Purah Pad camera: pitch +0x50, yaw [sp+0x48]
        uint64_t spbuf[0x10]={0}; uint64_t old_sp=c.sp; c.sp=(uintptr_t)spbuf;
        SAMPLE(100,-50); c.x[21]=(uintptr_t)input;
        guest_float_store((uintptr_t)cam+0x50,3); guest_float_store((uintptr_t)spbuf+0x48,9);
        assert(LOAD(0x23c2890,13)==pad_y && fabsf(LOAD(0x23c28b4,1)-(3-50*DEG_PER_COUNT))<1e-5f);
        assert(LOAD(0x23c2934,13)==pad_x && fabsf(LOAD(0x23c2964,1)-(9-100*DEG_PER_COUNT))<1e-5f);
        c.sp=old_sp;
        // Lock-on: the stick gives the pad's part, both reads of the step's turn ([sp+0x20]) get the mouse's degrees
        {
            uint64_t lock_sp[0x10]={0}, keep_sp=c.sp; c.sp=(uintptr_t)lock_sp;
            SAMPLE(100,-50); c.x[24]=(uintptr_t)input; guest_float_store((uintptr_t)lock_sp+0x20,0.5f);
            assert(LOAD(0x23d756c,0)==guest_float((uintptr_t)input+0x420));   // the input test keeps the mouse
            assert(LOAD(0x23d7594,1)==pad_x);
            assert(fabsf(LOAD(0x23d75b4,0)-(0.5f-100*DEG_PER_COUNT))<1e-5f);
            assert(fabsf(LOAD(0x23d75c4,9)-(0.5f-100*DEG_PER_COUNT))<1e-5f);
            assert(LOAD(0x23d75c4,9)==0.5f);   // once both reads took them, the degrees are spent
            assert(LOAD(0x23d7998,1)==pad_y);
            assert(fabsf(LOAD(0x23d79b8,0)-(0.5f-50*DEG_PER_COUNT))<1e-5f);
            assert(fabsf(LOAD(0x23d79c8,10)-(0.5f-50*DEG_PER_COUNT))<1e-5f);
            c.sp=keep_sp;
        }
        // The bow drawn while locked on: the pad's stick, the offsets +0x198 (pitch) and +0x19c (yaw) get the degrees
        SAMPLE(100,-50); c.x[21]=(uintptr_t)input;
        guest_float_store((uintptr_t)cam+0x198,2); guest_float_store((uintptr_t)cam+0x19c,3);
        assert(LOAD(0x23cecb4,9)==pad_y && fabsf(LOAD(0x23cecf8,1)-(2-50*DEG_PER_COUNT))<1e-5f);
        assert(LOAD(0x23ced0c,9)==pad_x && fabsf(LOAD(0x23ced4c,1)-(3-100*DEG_PER_COUNT))<1e-5f);
        assert(LOAD(0x23ced4c,1)==3);   // the gyro path's join reads the offset with no stick load before it
        // Climbing (Tail): the pad's stick on both loads, yaw +0xc0 and pitch +0xb4 get the degrees
        SAMPLE(100,-50); c.x[20]=(uintptr_t)input;
        guest_float_store((uintptr_t)cam+0xc0,7); guest_float_store((uintptr_t)cam+0xb4,8);
        assert(LOAD(0x23d4b14,12)==pad_x && LOAD(0x23d4b1c,13)==pad_y);
        assert(fabsf(LOAD(0x23d4f34,0)-(7-100*DEG_PER_COUNT))<1e-5f && fabsf(LOAD(0x23d5028,1)-(8-50*DEG_PER_COUNT))<1e-5f);
        // Climbing an object: the patched mov has set x22 = x19 + 0x88; the pitch load writes no register but s1
        SAMPLE(100,-50); c.x[24]=(uintptr_t)input; c.x[22]=(uintptr_t)cam+0x88;
        guest_float_store((uintptr_t)cam+0x88,4); guest_float_store((uintptr_t)cam+0x90,5);
        assert(LOAD(0x23c3d64,1)==pad_y && fabsf(LOAD(0x23c3d70,1)-(4-50*DEG_PER_COUNT))<1e-5f);
        assert(c.x[22]==(uintptr_t)cam+0x88);
        assert(LOAD(0x23c3dd0,1)==pad_x && fabsf(LOAD(0x23c3dd8,1)-(5-100*DEG_PER_COUNT))<1e-5f);
        // Waterfall climbing: the yaw is loaded into w8 as bits; the height (stick y) stays the game's
        {
            float wf[0x20]={0}; uint64_t keep29=c.x[29]; c.x[29]=(uintptr_t)(wf+0x10);
            SAMPLE(100,-50); c.x[22]=(uintptr_t)input; wf[0x10-0x0d]=11;   // [x29-0x34]
            assert(LOAD(0x23dced8,13)==pad_x);
            c.x[30]=MOD_MAIN_BASE+0x23dd070+4; c.x[8]=~0ull; load_hook(&c);
            float w; uint32_t wb=(uint32_t)c.x[8]; memcpy(&w,&wb,4);
            assert(c.x[8]>>32==0 && fabsf(w-(11-100*DEG_PER_COUNT))<1e-5f);
            assert(LOAD(0x23dd008,9)==guest_float((uintptr_t)input+0x424));
            assert(sample_watched==sample.generation && sample_watched_mode==MODE_WATERFALL);
            c.x[29]=keep29;
        }
        // Dialogue: the yaw stick load is also the input test, so with the pad's x at rest it gives a tiny value in the
        // mouse's direction (input, no turn) and the yaw gets the degrees
        {
            float keep_x=pad_x; pad_x=0;
            SAMPLE(100,-50); c.x[23]=(uintptr_t)input;
            guest_float_store((uintptr_t)cam+0x5c,1); guest_float_store((uintptr_t)cam+0x64,2);
            float tx=LOAD(0x23c54d4,11);
            assert(tx>0 && tx<1e-9f && fabsf(LOAD(0x23c5554,1)-(2-100*DEG_PER_COUNT))<1e-5f);
            assert(LOAD(0x23c542c,11)==pad_y && fabsf(LOAD(0x23c546c,1)-(1-50*DEG_PER_COUNT))<1e-5f);
            SAMPLE(0,-50); c.x[23]=(uintptr_t)input; assert(LOAD(0x23c54d4,11)==0);   // no mouse x: the pad's 0
            pad_x=keep_x;
        }
        // Shield surfing: stick y keeps the mouse (other parameters follow it), the pitch +0xdc gets the degrees and the
        // pitch turn the game made from y is cut to the pad's share (the turn squares y)
        {
            uint64_t ssp[0x10]={0}, keep_sp=c.sp; c.sp=(uintptr_t)ssp;
            SAMPLE(100,-50); c.x[22]=(uintptr_t)input;
            float total=guest_float((uintptr_t)input+0x424);
            guest_float_store((uintptr_t)cam+0xdc,12); guest_float_store((uintptr_t)ssp+0x10,0.3f);
            guest_float_store((uintptr_t)ssp+0x3c,20);
            assert(LOAD(0x23d0100,1)==pad_x && LOAD(0x23d0104,0)==total);
            assert(fabsf(LOAD(0x23d02ac,0)-(12-50*DEG_PER_COUNT))<1e-5f);
            float cut=LOAD(0x23d0a34,0);
            assert(fabsf(cut-0.3f*(pad_y*fabsf(pad_y))/(total*fabsf(total)))<1e-6f);
            assert(LOAD(0x23d0a34,0)==0.3f);   // once
            assert(fabsf(LOAD(0x23d087c,9)-(20-100*DEG_PER_COUNT))<1e-5f);
            c.sp=keep_sp;
        }
        // The stick mode leaves every load to the game
        mode=0; c.x[20]=(uintptr_t)input; assert(LOAD(0x23cb274,8)==guest_float((uintptr_t)input+0x420)); mode=1;
        #undef LOAD
        #undef SAMPLE
    }
    puts("direct mouse: aiming, scope, ability, Recall cursor, horse, Purah Pad, lock-on, bow lock-on, climbing, waterfall, dialogue and shield cameras in degrees passed");
    puts("direct mouse: one turn rate, linear pitch, ability gains and the hold after a handoff passed");
    puts("direct mouse: a mouse shake followed side by side and released at rest, not a slow turn nor small swings passed");
}
#elif TEST_GAME_VERSION == 121
// 1.2.1: the same hooks with that version's registers and stack slots (MouseLayout layout_121) and its load sites
int main(void) {
    assert(hook && activity_hook && begin_hook && angles_hook && hand_hook && load_hook && !state_hook);
    (void)takes;
    Cpu c, expected;
    unsigned char target[0x500]={0}, camera[0x300]={0}, hand[0x300]={0};
    uint64_t frame[0x20]={0};
    memset(&c,0x5a,sizeof c);
    // The camera input update keeps x in s11 (y in s10) and stores s11 at +0x420; s9 is not the update's
    c.x[20]=(uintptr_t)target; c.x[21]=0; c.v[11]=c.v[10]=0; expected=c;
    raw_x=100; raw_y=-50; ratio=0.5f; HOOK(&c);
    assert(fabsf(scalar(c.v[11])-100*STICK_PER_COUNT/ratio)<1e-5f);
    assert(fabsf(scalar(c.v[10])-PITCH_GAIN*50*STICK_PER_COUNT/ratio)<1e-5f);
    float stored; memcpy(&stored,target+0x420,4); assert(stored==scalar(c.v[11]));
    expected.v[11]=c.v[11]; expected.v[10]=c.v[10]; assert(!memcmp(&expected,&c,sizeof c));
    // The activity hook: flags in w8, the displaced ldp d9, d8, [sp, #0x10]
    uint64_t stack[4]={0,0,0x123456789abcdef0ull,0x456789abcdef0123ull}; c.sp=(uintptr_t)stack;
    c.x[8]=0x28; activity_hook(&c); assert((uint32_t)c.x[8]==0x11 && c.v[9]==stack[2] && c.v[8]==stack[3]);
    // The free orbit: the final pitch and yaw at [sp+0x3c] / [sp+0x40], the displaced ldr s13, [sp, #0x3c]
    uint64_t input_address=(uintptr_t)target; memcpy(camera+0x20,&input_address,8);
    c.x[20]=(uintptr_t)target; c.v[11]=c.v[10]=0; raw_x=100; raw_y=-50; HOOK(&c);
    guest_float_store((uintptr_t)camera+0x108,30); guest_float_store((uintptr_t)camera+0x120,40);
    guest_float_store((uintptr_t)frame+0x3c,30); guest_float_store((uintptr_t)frame+0x40,40);
    c.x[0]=(uintptr_t)camera; begin_hook(&c);
    assert(guest_float((uintptr_t)target+0x420)==0 && guest_float((uintptr_t)target+0x424)==0);
    c.x[20]=(uintptr_t)camera; c.sp=(uintptr_t)frame; angles_hook(&c);
    assert(fabsf(guest_float((uintptr_t)frame+0x3c)-(30-50*DEG_PER_COUNT))<0.0001f);
    assert(fabsf(guest_float((uintptr_t)frame+0x40)-(40-100*DEG_PER_COUNT))<0.0001f);
    assert(scalar(c.v[13])==guest_float((uintptr_t)frame+0x3c));
    // Ultrahand: x in s9, y in s15, the displaced str w9, [sp, #0x18]
    c.x[20]=(uintptr_t)target; c.v[11]=c.v[10]=0; raw_x=20; raw_y=10; HOOK(&c);
    c.x[19]=(uintptr_t)hand; c.x[9]=0x12345678; c.v[9]=0; c.v[15]=0; hand_hook(&c);
    assert(fabsf(scalar(c.v[9])-20*HAND_PER_COUNT/ratio)<1e-5f && fabsf(scalar(c.v[15])+10*HAND_PER_COUNT/ratio)<1e-5f);
    uint32_t w9; memcpy(&w9,(unsigned char *)frame+0x18,4); assert(w9==0x12345678);
    // Load sites
    {
        unsigned char input[0x500]={0}, cam[0x200]={0}; uint64_t lsp[0x10]={0}, fp[0x20]={0};
        float pad_x=0.25f, pad_y=-0.5f;
        #define LOAD(site,reg) (c.x[30]=MOD_MAIN_BASE+(site)+4, load_hook(&c), scalar(c.v[reg]))
        #define SAMPLE(dx,dy) do { c.x[20]=(uintptr_t)input; c.x[21]=0; c.v[11]=0; c.v[10]=0; \
            memcpy(&c.v[11],&pad_x,4); memcpy(&c.v[10],&pad_y,4); raw_x=(dx); raw_y=(dy); HOOK(&c); \
            guest_float_store((uintptr_t)input+0x424,scalar(c.v[10])); } while(0)
        c.x[19]=(uintptr_t)cam; c.sp=(uintptr_t)lsp; c.x[29]=(uintptr_t)(fp+0x10);
        // Aiming: the pitch target the helper computed (+0x15c + turn) is stored with the degrees, and s0 holds it
        SAMPLE(100,-50); c.x[22]=(uintptr_t)input;
        assert(LOAD(0x1d34338,1)==pad_y);
        float target_pitch=12; c.v[0]=0; memcpy(&c.v[0],&target_pitch,4);
        c.x[30]=MOD_MAIN_BASE+0x1d34374+4; load_hook(&c);
        assert(fabsf(scalar(c.v[0])-(12-50*DEG_PER_COUNT))<1e-5f && guest_float((uintptr_t)cam+0x154)==scalar(c.v[0]));
        // with no stick load before it the store is the game's, bit for bit
        float neg_zero=-0.0f; memcpy(&c.v[0],&neg_zero,4); c.x[30]=MOD_MAIN_BASE+0x1d34374+4; load_hook(&c);
        float got=guest_float((uintptr_t)cam+0x154); assert(!memcmp(&got,&neg_zero,4));
        assert(LOAD(0x1d34584,1)==pad_x);
        guest_float_store((uintptr_t)(fp+0x10)-0x48,40);
        assert(fabsf(LOAD(0x1d345d0,1)-(40-100*DEG_PER_COUNT))<1e-5f);
        // Horse yaw: the turn ([sp+0x18]) the helper adds to +0x68 gets the degrees
        SAMPLE(100,-50); c.x[20]=(uintptr_t)input; guest_float_store((uintptr_t)lsp+0x18,0.5f);
        assert(LOAD(0x1d4070c,8)==pad_x && fabsf(LOAD(0x1d40740,0)-(0.5f-100*DEG_PER_COUNT))<1e-5f);
        // Wakeboard reads each axis twice: the first reads give the same values and leave the degrees to the second
        SAMPLE(100,-50); c.x[22]=(uintptr_t)input;
        float total=guest_float((uintptr_t)input+0x424);
        guest_float_store((uintptr_t)cam+0xd8,12); guest_float_store((uintptr_t)lsp+0x38,20);
        assert(LOAD(0x1d50738,0)==pad_x && LOAD(0x1d50740,1)==total);
        assert(LOAD(0x1d50768,0)==total && LOAD(0x1d5076c,1)==pad_x);
        assert(fabsf(LOAD(0x1d50e5c,0)-(12-50*DEG_PER_COUNT))<1e-5f);
        assert(fabsf(LOAD(0x1d50f20,12)-(20-100*DEG_PER_COUNT))<1e-5f);
        assert(LOAD(0x1d50f20,12)==20);   // once
        // Waterfall climbing: the yaw is loaded into w8 as bits by ldr w8, [sp, #0x38]
        SAMPLE(100,-50); c.x[22]=(uintptr_t)input; guest_float_store((uintptr_t)lsp+0x38,11);
        assert(LOAD(0x1d51e10,13)==pad_x);
        c.x[30]=MOD_MAIN_BASE+0x1d51fb8+4; c.x[8]=~0ull; load_hook(&c);
        float w; uint32_t wb=(uint32_t)c.x[8]; memcpy(&w,&wb,4);
        assert(c.x[8]>>32==0 && fabsf(w-(11-100*DEG_PER_COUNT))<1e-5f);
        // Dialogue: the patched mov set x23 = x19 + 0x5c; the pitch load is ldr s1, [x23]
        SAMPLE(100,-50); c.x[24]=(uintptr_t)input; c.x[23]=(uintptr_t)cam+0x5c; guest_float_store((uintptr_t)cam+0x5c,1);
        assert(LOAD(0x1d3a3f8,11)==pad_y && fabsf(LOAD(0x1d3a420,1)-(1-50*DEG_PER_COUNT))<1e-5f);
        assert(c.x[23]==(uintptr_t)cam+0x5c);
        #undef LOAD
        #undef SAMPLE
    }
    puts("direct mouse 1.2.1: camera input in s11, activity, orbit angles at sp+0x3c/0x40, Ultrahand in s9 passed");
    puts("direct mouse 1.2.1: aiming pitch store, horse turn, repeated stick reads, w8 yaw and dialogue loads passed");
}
#else
// 1.1.0 and 1.1.1: the same hooks with that version's registers and stack slots (MouseLayout layout_110, layout_111)
// and its load sites; 1.1.1's are 1.1.0's, 0x55d0 lower
#if TEST_GAME_VERSION == 111
#define S(a) ((a)-0x55d0)
#else
#define S(a) (a)
#endif
int main(void) {
    assert(hook && activity_hook && begin_hook && angles_hook && hand_hook && load_hook && !state_hook);
    (void)takes;
    Cpu c, expected;
    unsigned char target[0x500]={0}, camera[0x300]={0}, hand[0x300]={0};
    uint64_t frame[0x20]={0};
    memset(&c,0x5a,sizeof c);
    assert(input_camera_context()==INPUT_CAM_UNCLASSIFIED);
    // The camera input update keeps x in s11 (y in s10) and stores s11 at +0x420; s9 is not the update's
    c.x[20]=(uintptr_t)target; c.x[21]=0; c.v[11]=c.v[10]=0; expected=c;
    raw_x=100; raw_y=-50; ratio=0.5f; HOOK(&c);
    assert(fabsf(scalar(c.v[11])-100*STICK_PER_COUNT/ratio)<1e-5f);
    assert(fabsf(scalar(c.v[10])-PITCH_GAIN*50*STICK_PER_COUNT/ratio)<1e-5f);
    float stored; memcpy(&stored,target+0x420,4); assert(stored==scalar(c.v[11]));
    expected.v[11]=c.v[11]; expected.v[10]=c.v[10]; assert(!memcmp(&expected,&c,sizeof c));
    // The activity hook: flags in w8, the displaced ldp d9, d8, [sp, #0x10]
    uint64_t stack[4]={0,0,0x123456789abcdef0ull,0x456789abcdef0123ull}; c.sp=(uintptr_t)stack;
    c.x[8]=0x28; activity_hook(&c); assert((uint32_t)c.x[8]==0x11 && c.v[9]==stack[2] && c.v[8]==stack[3]);
    // The free orbit: the final pitch and yaw at [sp+0x3c] / [sp+0x40], the displaced ldr s13, [sp, #0x3c]
    uint64_t input_address=(uintptr_t)target; memcpy(camera+0x20,&input_address,8);
    c.x[20]=(uintptr_t)target; c.v[11]=c.v[10]=0; raw_x=100; raw_y=-50; HOOK(&c);
    guest_float_store((uintptr_t)camera+0x108,30); guest_float_store((uintptr_t)camera+0x120,40);
    guest_float_store((uintptr_t)frame+0x3c,30); guest_float_store((uintptr_t)frame+0x40,40);
    c.x[0]=(uintptr_t)camera; begin_hook(&c);
    assert(guest_float((uintptr_t)target+0x420)==0 && guest_float((uintptr_t)target+0x424)==0);
    c.x[20]=(uintptr_t)camera; c.sp=(uintptr_t)frame; angles_hook(&c);
    assert(fabsf(guest_float((uintptr_t)frame+0x3c)-(30-50*DEG_PER_COUNT))<0.0001f);
    assert(fabsf(guest_float((uintptr_t)frame+0x40)-(40-100*DEG_PER_COUNT))<0.0001f);
    assert(scalar(c.v[13])==guest_float((uintptr_t)frame+0x3c));
    assert(input_camera_context()==INPUT_CAM_FREE_ROAM);
    // Ultrahand: x in s9, y in s15, the displaced str w9, [sp, #0x10] (1.1.1: ldrb w22, [x8, #0x23])
    c.x[20]=(uintptr_t)target; c.v[11]=c.v[10]=0; raw_x=20; raw_y=10; HOOK(&c);
    c.x[19]=(uintptr_t)hand; c.x[9]=0x12345678; c.v[9]=0; c.v[15]=0;
#if TEST_GAME_VERSION == 111
    unsigned char flags[0x40]; memset(flags,0,sizeof flags); flags[0x23]=0x5a; c.x[8]=(uintptr_t)flags; c.x[22]=~0ull;
    uint64_t before[0x20]; memcpy(before,frame,sizeof before);
#endif
    hand_hook(&c);
    assert(fabsf(scalar(c.v[9])-20*HAND_PER_COUNT/ratio)<1e-5f && fabsf(scalar(c.v[15])+10*HAND_PER_COUNT/ratio)<1e-5f);
#if TEST_GAME_VERSION == 111
    assert(c.x[22]==0x5a && !memcmp(before,frame,sizeof before));
#else
    uint32_t w9; memcpy(&w9,(unsigned char *)frame+0x10,4); assert(w9==0x12345678);
#endif
    assert(input_camera_context()==INPUT_CAM_ULTRAHAND_OBJECT);
    patched=0;
    assert(input_camera_context()==INPUT_CAM_UNCLASSIFIED);
    patched=1;
    now+=149999999ull;
    assert(input_camera_context()==INPUT_CAM_ULTRAHAND_OBJECT);
    now++;
    assert(input_camera_context()==INPUT_CAM_UNCLASSIFIED);
    // Load sites
    {
        unsigned char input[0x500]={0}, cam[0x200]={0}; uint64_t lsp[0x10]={0}, fp[0x20]={0};
        float pad_x=0.25f, pad_y=-0.5f;
        #define LOAD(site,reg) (c.x[30]=MOD_MAIN_BASE+S(site)+4, load_hook(&c), scalar(c.v[reg]))
        #define SAMPLE(dx,dy) do { c.x[20]=(uintptr_t)input; c.x[21]=0; c.v[11]=0; c.v[10]=0; \
            memcpy(&c.v[11],&pad_x,4); memcpy(&c.v[10],&pad_y,4); raw_x=(dx); raw_y=(dy); HOOK(&c); \
            guest_float_store((uintptr_t)input+0x424,scalar(c.v[10])); } while(0)
        c.x[19]=(uintptr_t)cam; c.sp=(uintptr_t)lsp; c.x[29]=(uintptr_t)(fp+0x10);
        // Aiming: the pitch target the helper computed (+0x15c + turn) is stored with the degrees, and s0 holds it
        SAMPLE(100,-50); c.x[22]=(uintptr_t)input;
        assert(LOAD(0x1d41658,1)==pad_y);
        float target_pitch=12; c.v[0]=0; memcpy(&c.v[0],&target_pitch,4);
        c.x[30]=MOD_MAIN_BASE+S(0x1d41694)+4; load_hook(&c);
        assert(fabsf(scalar(c.v[0])-(12-50*DEG_PER_COUNT))<1e-5f && guest_float((uintptr_t)cam+0x154)==scalar(c.v[0]));
        // with no stick load before it the store is the game's, bit for bit
        float neg_zero=-0.0f; memcpy(&c.v[0],&neg_zero,4); c.x[30]=MOD_MAIN_BASE+S(0x1d41694)+4; load_hook(&c);
        float got=guest_float((uintptr_t)cam+0x154); assert(!memcmp(&got,&neg_zero,4));
        assert(LOAD(0x1d418a4,1)==pad_x);
        guest_float_store((uintptr_t)(fp+0x10)-0x48,40);
        assert(fabsf(LOAD(0x1d418f0,1)-(40-100*DEG_PER_COUNT))<1e-5f);
        assert(input_camera_context()==INPUT_CAM_AIM);
        // The telescope transfers mouse movement into pitch, bounded by its own camera limits.
        SAMPLE(0,-50); c.x[23]=(uintptr_t)input;
        guest_float_store((uintptr_t)cam+0x160,0);
        guest_float_store((uintptr_t)cam+0x1ac,-40); guest_float_store((uintptr_t)cam+0x1b0,40);
        assert(LOAD(0x1d43198,9)==pad_y && fabsf(LOAD(0x1d43438,0)+50*DEG_PER_COUNT)<1e-5f);
        assert(input_camera_context()==INPUT_CAM_SCOPE);
        mode=0;   // gameplay tweaks also consume camera context when the mouse uses stick mode
        now+=150000000ull;
        c.x[21]=1; HOOK(&c);
        assert(input_camera_context()==INPUT_CAM_MENU_WHEEL);
        float stick_pitch=guest_float((uintptr_t)input+0x424);
        assert(LOAD(0x1d43198,9)==stick_pitch);
        assert(input_camera_context()==INPUT_CAM_SCOPE);
        mode=1;
        // CameraFinder: yaw at [x29-0x40]
        SAMPLE(100,-50); c.x[21]=(uintptr_t)input;
        guest_float_store((uintptr_t)cam+0x50,3); guest_float_store((uintptr_t)(fp+0x10)-0x40,9);
        assert(LOAD(0x1d44cfc,13)==pad_y && fabsf(LOAD(0x1d44d20,1)-(3-50*DEG_PER_COUNT))<1e-5f);
        assert(LOAD(0x1d44d84,13)==pad_x && fabsf(LOAD(0x1d44dac,1)-(9-100*DEG_PER_COUNT))<1e-5f);
        assert(input_camera_context()==INPUT_CAM_SCOPE);
        // Ability turning and Recall's offset mode share a context but send mouse counts to different outputs.
        SAMPLE(100,-50); c.x[22]=(uintptr_t)input;
        guest_float_store((uintptr_t)(fp+0x10)-0x58,7);
        assert(LOAD(0x1d55638,15)==pad_x && fabsf(LOAD(0x1d55cf8,1)-(7-100*DEG_PER_COUNT))<1e-5f);
        assert(input_camera_context()==INPUT_CAM_ABILITY);
        uint32_t offset_mode=0x100; memcpy(input+0x15c,&offset_mode,4);
        SAMPLE(100,-50); c.x[22]=(uintptr_t)input;
        assert(LOAD(0x1d55638,15)==guest_float((uintptr_t)input+0x420));
        assert(LOAD(0x1d55e8c,9)==guest_float((uintptr_t)input+0x420));
        assert(input_camera_context()==INPUT_CAM_ABILITY);
        float scale[2]={2,4}; c.x[0]=(uintptr_t)scale;
        assert(LOAD(0x1d557b8,0)==4);
        SAMPLE(100,-50); c.x[22]=(uintptr_t)input;
        guest_float_store((uintptr_t)cam+0x1d8,0);
        assert(LOAD(0x1d55e8c,9)==pad_x);
        float offset=LOAD(0x1d55eb0,1);
        float yaw=2*offset+atanf(offset*tanf(25*RECALL_PI/180)*16/9)*180/RECALL_PI;
        assert(fabsf(yaw-100*DEG_PER_COUNT)<1e-3f);
        offset_mode=0; memcpy(input+0x15c,&offset_mode,4);
        // Both lock-on yaw reads get the same turn, then the per-step mouse delta is spent.
        SAMPLE(100,-50); c.x[25]=(uintptr_t)input;
        guest_float_store((uintptr_t)lsp+0x28,0.5f);
        assert(LOAD(0x1d59af0,0)==guest_float((uintptr_t)input+0x420));
        assert(input_camera_context()==INPUT_CAM_LOCK_ON);
        assert(LOAD(0x1d59b18,1)==pad_x);
        assert(fabsf(LOAD(0x1d59b3c,0)-(0.5f-100*DEG_PER_COUNT))<1e-5f);
        assert(fabsf(LOAD(0x1d59b4c,9)-(0.5f-100*DEG_PER_COUNT))<1e-5f);
        assert(LOAD(0x1d59b4c,9)==0.5f);
        SAMPLE(100,-50); c.x[21]=(uintptr_t)input;
        guest_float_store((uintptr_t)cam+0x198,2);
        assert(LOAD(0x1d515a8,9)==pad_y && fabsf(LOAD(0x1d515f0,1)-(2-50*DEG_PER_COUNT))<1e-5f);
        assert(input_camera_context()==INPUT_CAM_AIM);
        // Horse yaw: the turn ([sp+0x18]) the helper adds to +0x68 gets the degrees
        SAMPLE(100,-50); c.x[20]=(uintptr_t)input; guest_float_store((uintptr_t)lsp+0x18,0.5f);
        assert(LOAD(0x1d4d8cc,8)==pad_x && fabsf(LOAD(0x1d4d900,0)-(0.5f-100*DEG_PER_COUNT))<1e-5f);
        c.x[21]=(uintptr_t)input; guest_float_store((uintptr_t)cam+0x64,6);
        assert(LOAD(0x1d4dab8,8)==pad_y && fabsf(LOAD(0x1d4db6c,1)-(6-50*DEG_PER_COUNT))<1e-5f);
        assert(LOAD(0x1d4db6c,1)==6);
        assert(input_camera_context()==INPUT_CAM_VEHICLE);
        // HorseLockOnEmpty observes the stick without taking its motion.
        SAMPLE(100,-50); c.x[26]=(uintptr_t)input;
        assert(LOAD(0x1d4ea9c,11)==guest_float((uintptr_t)input+0x420));
        assert(sample_watched==sample.generation && sample_watched_mode==MODE_HORSE_LOCKON);
        assert(input_camera_context()==INPUT_CAM_VEHICLE);
        // The climbing pitch load relies on the patched mov having computed x22 = x19 + 0x88.
        SAMPLE(100,-50); c.x[24]=(uintptr_t)input; c.x[22]=(uintptr_t)cam+0x88;
        guest_float_store((uintptr_t)cam+0x88,4); guest_float_store((uintptr_t)cam+0x90,5);
        assert(LOAD(0x1d45f70,1)==pad_y && fabsf(LOAD(0x1d45f7c,1)-(4-50*DEG_PER_COUNT))<1e-5f);
        assert(LOAD(0x1d45fcc,1)==pad_x && fabsf(LOAD(0x1d45fd4,1)-(5-100*DEG_PER_COUNT))<1e-5f);
        assert(c.x[22]==(uintptr_t)cam+0x88 && input_camera_context()==INPUT_CAM_FREE_ROAM);
        // Wakeboard reads each axis twice: the first reads give the same values and leave the degrees to the second
        SAMPLE(100,-50); c.x[22]=(uintptr_t)input;
        float total=guest_float((uintptr_t)input+0x424);
        guest_float_store((uintptr_t)cam+0xd8,12); guest_float_store((uintptr_t)lsp+0x38,20);
        assert(LOAD(0x1d5d8f8,0)==pad_x && LOAD(0x1d5d900,1)==total);
        assert(LOAD(0x1d5d928,0)==total && LOAD(0x1d5d92c,1)==pad_x);
        assert(fabsf(LOAD(0x1d5e01c,0)-(12-50*DEG_PER_COUNT))<1e-5f);
        guest_float_store((uintptr_t)(fp+0x10)+0x1c,0.3f);
        assert(fabsf(LOAD(0x1d5da7c,0)-0.3f*(pad_y*fabsf(pad_y))/(total*fabsf(total)))<1e-6f);
        assert(LOAD(0x1d5da7c,0)==0.3f);
        assert(fabsf(LOAD(0x1d5e0e0,12)-(20-100*DEG_PER_COUNT))<1e-5f);
        assert(LOAD(0x1d5e0e0,12)==20);   // once
        assert(input_camera_context()==INPUT_CAM_FREE_ROAM);
        // Shield surfing keeps the full pitch stick for other parameters and removes its mouse share from the turn.
        SAMPLE(100,-50); c.x[23]=(uintptr_t)input;
        total=guest_float((uintptr_t)input+0x424);
        guest_float_store((uintptr_t)cam+0xdc,12);
        assert(LOAD(0x1d532c8,0)==pad_x && LOAD(0x1d532d0,1)==total);
        assert(LOAD(0x1d532f8,0)==total && LOAD(0x1d532fc,1)==pad_x);
        assert(fabsf(LOAD(0x1d53948,0)-(12-50*DEG_PER_COUNT))<1e-5f);
        assert(fabsf(LOAD(0x1d53ad0,0)-0.3f*(pad_y*fabsf(pad_y))/(total*fabsf(total)))<1e-6f);
        assert(LOAD(0x1d53ad0,0)==0.3f);
        assert(fabsf(LOAD(0x1d53974,12)-(20-100*DEG_PER_COUNT))<1e-5f);
        SAMPLE(0,0);
        assert(LOAD(0x1d532f8,0)==pad_y && LOAD(0x1d532fc,1)==pad_x);
        assert(LOAD(0x1d53948,0)==12 && LOAD(0x1d53974,12)==20);
        assert(input_camera_context()==INPUT_CAM_FREE_ROAM);
        // Waterfall climbing: the yaw is loaded into w8 as bits by ldr w8, [sp, #0x38]
        SAMPLE(100,-50); c.x[22]=(uintptr_t)input; guest_float_store((uintptr_t)lsp+0x38,11);
        assert(LOAD(0x1d5efd0,13)==pad_x);
        c.x[30]=MOD_MAIN_BASE+S(0x1d5f178)+4; c.x[8]=~0ull; load_hook(&c);
        float w; uint32_t wb=(uint32_t)c.x[8]; memcpy(&w,&wb,4);
        assert(c.x[8]>>32==0 && fabsf(w-(11-100*DEG_PER_COUNT))<1e-5f);
        assert(LOAD(0x1d5f108,9)==guest_float((uintptr_t)input+0x424));
        assert(sample_watched==sample.generation && sample_watched_mode==MODE_WATERFALL);
        // Dialogue: the patched mov set x23 = x19 + 0x5c; the pitch load is ldr s1, [x23]
        SAMPLE(100,-50); c.x[24]=(uintptr_t)input; c.x[23]=(uintptr_t)cam+0x5c; guest_float_store((uintptr_t)cam+0x5c,1);
        assert(LOAD(0x1d475bc,11)==pad_y && fabsf(LOAD(0x1d475e4,1)-(1-50*DEG_PER_COUNT))<1e-5f);
        assert(c.x[23]==(uintptr_t)cam+0x5c);
        assert(input_camera_context()==INPUT_CAM_DISABLED);
        SAMPLE(100,-50); c.x[25]=(uintptr_t)input; c.x[24]=(uintptr_t)cam+0x74;
        guest_float_store((uintptr_t)cam+0x74,2);
        assert(LOAD(0x1d4b470,9)==pad_y && fabsf(LOAD(0x1d4b498,1)-(2-50*DEG_PER_COUNT))<1e-5f);
        assert(input_camera_context()==INPUT_CAM_DISABLED);
        now+=149999999ull;
        assert(input_camera_context()==INPUT_CAM_DISABLED);
        c.x[20]=(uintptr_t)input; c.x[21]=0; HOOK(&c);
        now++;
        assert(input_camera_context()==INPUT_CAM_FREE_ROAM);   // the camera input is fresh, its classification expired
        now+=150000000ull;
        assert(input_camera_context()==INPUT_CAM_UNCLASSIFIED);
        #undef LOAD
        #undef SAMPLE
    }
    printf("direct mouse %s: camera input in s11, activity, orbit angles at sp+0x3c/0x40, Ultrahand in s9 (displaced store or byte load) passed\n", TEST_GAME_VERSION == 111 ? "1.1.1" : "1.1.0");
    printf("direct mouse %s: aiming pitch store, CameraFinder x29-0x40, horse turn, repeated stick reads, w8 yaw and dialogue loads passed\n", TEST_GAME_VERSION == 111 ? "1.1.1" : "1.1.0");
    printf("direct mouse %s: scope, ability/Recall, lock-on and climbing motion, camera contexts, expiry and patch-off passed\n", TEST_GAME_VERSION == 111 ? "1.1.1" : "1.1.0");
    printf("direct mouse %s: horse pitch and lock-on, waterfall height, wakeboard pitch share and shield surfing passed\n", TEST_GAME_VERSION == 111 ? "1.1.1" : "1.1.0");
}
#endif
'''

INPUT_HARNESS = r'''
#include <assert.h>
#include "input.c"
GfxStats gfx_counters;
InputMap input_map;
int freecam_state(void) { return FREECAM_OFF; }
// Other input entry points are linked by PE unwind metadata; reaching them is outside this script-only test.
int input_pad_id(const char *name) { (void)name; abort(); }
int motion_calibration_enabled(void) { abort(); }
PlatThread *plat_thread_new(PlatThreadFn fn, void *arg, const char *name) {
    (void)fn; (void)arg; (void)name; abort();
}
int plat_thread_spawn(PlatThreadFn fn,void *arg,const char *name,size_t stack) { (void)fn;(void)arg;(void)name;(void)stack;abort(); }
int plat_thread_join_ns(PlatThread *t, uint64_t ns) { (void)t; (void)ns; abort(); }
void plat_cond_wait(PlatCond *c, PlatMutex *m) { (void)c; (void)m; abort(); }
void plat_cond_signal(PlatCond *c) { (void)c; abort(); }
void rt_fatal(const char *fmt, ...) { (void)fmt; abort(); }
static int only_setting, cursor_updates, wheel, press;
void ikb_cursor_update(void) { cursor_updates++; }
void ikb_menu_closed(void) { abort(); }
static int item_key, item_mode, item_wheel, strip_vertical;
int input_camera_context(void) { return item_mode ? INPUT_CAM_MENU_WHEEL : INPUT_CAM_UNCLASSIFIED; }
int cfg_bool(const char *key) {
    if (!strcmp(key,"TOTK_GAMEPAD_ONLY")) return only_setting;
    if (!strcmp(key,"TOTK_MOUSE_STRIP_VERTICAL")) return strip_vertical;
    if (!strcmp(key,"TOTK_GAMEPLAY_ITEM_WHEEL")) return item_wheel;
    return item_mode && (!strcmp(key,"TOTK_GAMEPLAY_TWEAKS_ENABLED") || !strcmp(key,"TOTK_GAMEPLAY_ITEM_AD"));
}
int quicksave_on(void) { return 0; }
void quicksave_keys(uint8_t *d, int act) { (void)d; (void)act; abort(); }
void quicksave_request(int load) { (void)load; abort(); }
int quicksave_poll(uint64_t *b, int32_t *lx, int32_t *ly, int32_t *rx, int32_t *ry) { (void)b;(void)lx;(void)ly;(void)rx;(void)ry; abort(); }
int quicksave_busy(void) { return 0; }
int input_menu_gate(int *h,int open,uint64_t *b,int32_t s[4]) { (void)h;(void)open;(void)b;(void)s;return 0; }
int input_overlay_gate(int *h,uint64_t *b) { (void)h;(void)b;return 0; }
int menu_is_open(void) { return 0; }
void menu_toggle(void) { abort(); }
void menu_perf_cycle(void) { abort(); }
const char *input_action_name(int action) { (void)action;abort(); }
void input_map_configure(void) { abort(); }
int input_direct_mouse_active(void) { return 1; }
int input_direct_mouse_enabled(void) { return 1; }
static int row_calls, radial_calls, live_mouse, row_was_clear;
static int32_t row_last_dx, row_last_dy, mock_dx, mock_dy;
void input_direct_mouse_row(int32_t dx,int32_t dy,float sensitivity,uint64_t now,InputMouseRow *row,int32_t out[2]) {
    (void)sensitivity;(void)now; row_calls++; row_was_clear=!row->direction; row_last_dx=dx; row_last_dy=dy;
    out[0]=123; out[1]=dy ? -456 : 0; row->direction=1;
}
void input_direct_mouse_radial(int32_t dx,int32_t dy,float sensitivity,float cursor[2],int32_t out[2]) {
    (void)dx;(void)dy;(void)sensitivity;radial_calls++;cursor[0]=1;out[0]=456;out[1]=789;
}
static const char *script_path, *record_path;
// These dependencies belong to pad, gyro and free-camera paths. The merge fixture uses state=2 (keyboard only);
// keep them fail-fast so accidentally entering a different path cannot turn this into a passing mock test.
bool SDL_GamepadConnected(SDL_Gamepad *g) { (void)g; abort(); }
Sint16 SDL_GetGamepadAxis(SDL_Gamepad *g, SDL_GamepadAxis a) { (void)g;(void)a;abort(); }
bool SDL_GetGamepadButton(SDL_Gamepad *g, SDL_GamepadButton b) { (void)g;(void)b;abort(); }
const char *SDL_GetGamepadName(SDL_Gamepad *g) { (void)g;abort(); }
const char *SDL_GetGamepadSerial(SDL_Gamepad *g) { (void)g;abort(); }
Uint16 SDL_GetGamepadVendor(SDL_Gamepad *g) { (void)g;abort(); }
Uint16 SDL_GetGamepadProduct(SDL_Gamepad *g) { (void)g;abort(); }
SDL_JoystickID SDL_GetGamepadID(SDL_Gamepad *g) { (void)g;abort(); }
SDL_JoystickID *SDL_GetGamepads(int *count) { (void)count;abort(); }
SDL_Gamepad *SDL_OpenGamepad(SDL_JoystickID id) { (void)id;abort(); }
void SDL_CloseGamepad(SDL_Gamepad *g) { (void)g;abort(); }
void SDL_UpdateGamepads(void) { abort(); }
SDL_GUID SDL_GetGamepadGUIDForID(SDL_JoystickID id) { (void)id;abort(); }
void SDL_GetJoystickGUIDInfo(SDL_GUID g, Uint16 *v, Uint16 *p, Uint16 *ver, Uint16 *crc) {
    (void)g;(void)v;(void)p;(void)ver;(void)crc;abort();
}
SDL_GamepadButtonLabel SDL_GetGamepadButtonLabel(SDL_Gamepad *g, SDL_GamepadButton b) {
    (void)g;(void)b;abort();
}
SDL_PropertiesID SDL_GetGamepadProperties(SDL_Gamepad *g) { (void)g;abort(); }
bool SDL_GetBooleanProperty(SDL_PropertiesID p, const char *name, bool fallback) {
    (void)p;(void)name;(void)fallback;abort();
}
bool SDL_GamepadHasSensor(SDL_Gamepad *g, SDL_SensorType t) { (void)g;(void)t;abort(); }
bool SDL_SetGamepadSensorEnabled(SDL_Gamepad *g, SDL_SensorType t, bool on) { (void)g;(void)t;(void)on;abort(); }
bool SDL_GetGamepadSensorData(SDL_Gamepad *g, SDL_SensorType t, float *data, int n) {
    (void)g;(void)t;(void)data;(void)n;abort();
}
float SDL_GetGamepadSensorDataRate(SDL_Gamepad *g, SDL_SensorType t) { (void)g;(void)t;abort(); }
void SDL_SetEventEnabled(Uint32 type, bool on) { (void)type;(void)on;abort(); }
bool SDL_SetHint(const char *name, const char *value) { (void)name;(void)value;abort(); }
bool SDL_SetHintWithPriority(const char *name, const char *value, SDL_HintPriority priority) {
    (void)name;(void)value;(void)priority;abort();
}
bool SDL_Init(SDL_InitFlags flags) { (void)flags;abort(); }
const char *SDL_GetError(void) { abort(); }
void SDL_free(void *p) { (void)p;abort(); }
SDL_JoystickID SDL_AttachVirtualJoystick(const SDL_VirtualJoystickDesc *d) { (void)d;abort(); }
SDL_Joystick *SDL_OpenJoystick(SDL_JoystickID id) { (void)id;abort(); }
bool SDL_SetJoystickVirtualAxis(SDL_Joystick *j, int axis, Sint16 value) { (void)j;(void)axis;(void)value;abort(); }
bool SDL_RumbleGamepad(SDL_Gamepad *g, Uint16 low, Uint16 high, Uint32 ms) { (void)g;(void)low;(void)high;(void)ms;abort(); }
bool SDL_RumbleGamepadTriggers(SDL_Gamepad *g, Uint16 low, Uint16 high, Uint32 ms) {
    (void)g;(void)low;(void)high;(void)ms;abort();
}
double input_stick_percent(int32_t x, int32_t y) { (void)x;(void)y;abort(); }
float input_pad_deadzone(int stick) { (void)stick;return 0; }
void input_pad_stick(int32_t x,int32_t y,float dead,int32_t out[2]) { (void)dead;out[0]=x;out[1]=y; }
int input_pad_background_pick(const char *setting,int steam) { (void)setting;(void)steam;abort(); }
void input_pad_pause_gate(int paused,uint8_t *d,uint8_t *h,int n) { (void)paused;(void)d;(void)h;(void)n;abort(); }
int ikb_other_program(void) { abort(); }
int input_pad_layout_pick(const char *setting,int east) { (void)setting;(void)east;return PAD_LAYOUT_XBOX; }
uint64_t input_map_pad_buttons(const uint8_t d[PAD_COUNT],int layout) { (void)layout;return d[PAD_SOUTH] ? 1ull<<B_A : 0; }
int input_key_id(const char *name) { (void)name;abort(); }
const char *input_key_name(int key) { (void)key;abort(); }
const char *cfg_value(const char *key) { return !strcmp(key,"TOTK_WALK_SCALE") ? "0.51" : "none"; }
const CfgMeta *cfg_meta(const char *key) { (void)key;abort(); }
MotionFusion *motion_global(void) { abort(); }
int motion_calib_poll(MotionFusion *m,uint64_t ns) { (void)m;(void)ns;abort(); }
void motion_bias_reset(MotionFusion *m) { (void)m;abort(); }
void motion_bias_load(MotionFusion *m) { (void)m;abort(); }
void motion_restart(MotionFusion *m) { (void)m;abort(); }
void motion_feed(MotionFusion *m,const double a[3],const double g[3],uint64_t ns) {
    (void)m;(void)a;(void)g;(void)ns;abort();
}
void motion_calibrate_start(MotionFusion *m,const char *pad,uint64_t ns) { (void)m;(void)pad;(void)ns;abort(); }
uint64_t kern_now_ns(void) { abort(); }
void plat_wait_ns(uint64_t ns) { (void)ns;abort(); }
void plat_thread_priority(int priority) { (void)priority;abort(); }
void menu_cursor_poll(uint64_t *b) { (void)b;abort(); }
int ikb_escape(void) { abort(); }
int menu_cursor_strip(void) { return 0; }
int menu_cursor_camera(void) { return 0; }
int menu_cursor_menu(void) { return 0; }
int freecam_available(void) { return 0; }
void freecam_cycle(void) { abort(); }
void freecam_pad(const FreecamPad *p) { (void)p;abort(); }
void freecam_speed_click(int faster) { (void)faster;abort(); }
void freecam_mouse(double x,double y) { (void)x;(void)y;abort(); }
static int capture_test;
static uint64_t test_tick;
static int64_t test_world=-1;
const char *cfg_get(const char *key) {
    if (!strcmp(key,"TOTK_INPUT_SCRIPT")) return script_path;
    if (!strcmp(key,"TOTK_INPUT_RECORD")) return record_path;
    if (!strcmp(key,"TOTK_INPUT")) return capture_test ? "auto" : "none";
    return NULL;
}
unsigned cfg_version(void) { return item_mode + 2 * item_wheel + 4 * strip_vertical + 8 * only_setting; }
double cfg_double(const char *key) { return item_mode && !strcmp(key,"TOTK_MOUSE_SENS") ? 0 : 1; }
uint64_t frame_step_ticks(void) { return test_tick; }
int64_t frame_step_world_us(void) { return test_world; }
void rt_log(const char *fmt, ...) { (void)fmt; }
void plat_mutex_lock(PlatMutex *m) { (void)m; }
void plat_mutex_unlock(PlatMutex *m) { (void)m; }
int ikb_captured(void) { return live_mouse; }
static int live_foreground, live_click, capture_during_sample;
static unsigned capture_generation=1;
int ikb_foreground(void) { return live_foreground; }
unsigned ikb_capture_generation(void) { return capture_generation; }
int ikb_down(int key) {
    if(key==KEY_MOUSE_L && capture_during_sample) { capture_generation++; capture_during_sample=0; }
    return (key==KEY_A && press) || (item_key && key==item_key) || (key==KEY_MOUSE_L && live_click);
}
int ikb_sample(int key, int taps) { (void)taps; return ikb_down(key); }
int ikb_pointer(float *x,float *y) { (void)x;(void)y;return 0; }
uint32_t ikb_mouse_travel(void) { return 0; }
int32_t ikb_wheel_take(void) { int n=wheel; wheel=0; return n; }
int menu_cursor_pointer(void) { return 0; }
int menu_cursor_map(void) { return 0; }
int menu_cursor_dialogue(void) { return 0; }
int menu_cursor_shortcut(void) { return 0; }
int menu_cursor_shortcut_kind(void) { return 0; }
int input_direct_mouse_shake(void) { return 0; }
uint64_t input_map_buttons(const uint8_t d[KEY_COUNT]) { return (d[KEY_MOUSE_L] ? 1ull<<B_Y : 0) | (d[KEY_A] ? 1ull<<B_X : 0); }
int input_map_held(const uint8_t d[KEY_COUNT],int a) { (void)d;(void)a;return 0; }
void input_map_stick(const uint8_t d[KEY_COUNT],int stick,int32_t out[2]) { (void)d;(void)stick;out[0]=out[1]=0; }
void ikb_mouse_take(int32_t *x,int32_t *y) { *x=mock_dx; *y=mock_dy; mock_dx=mock_dy=0; }
uint64_t plat_now_ns(void) { return 1000000000ull; }
int main(int argc,char **argv) {
    assert(argc==2); script_path=argv[1];
    uint64_t buttons=0; int32_t left[2]={0},right[2]={0},dx,dy;
    test_tick=10;
    for(int i=0;i<3;i++) script_apply(&buttons,left,right);
    input_direct_mouse_sample(1,&dx,&dy);
    assert(dx==123 && dy==-45 && !buttons && !right[0] && !right[1]);
    input_direct_mouse_sample(1,&dx,&dy); assert(!dx && !dy);
    test_tick=20; script_apply(&buttons,left,right);
    g_menu=1; input_direct_mouse_sample(1,&dx,&dy); assert(!dx && !dy);
    g_menu=0; input_direct_mouse_sample(1,&dx,&dy); assert(!dx && !dy);
    test_world=100000;
    for(int i=0;i<3;i++) script_apply(&buttons,left,right);
    rec=tmpfile(); assert(rec); rec_state=1;
    input_direct_mouse_sample(1,&dx,&dy); assert(dx==-100 && dy==50);
    rewind(rec); char line[128]; assert(fgets(line,sizeof line,rec));
    assert(strstr(line,"MOUSE -100 50")); assert(!fgets(line,sizeof line,rec));
    fclose(rec); rec_state=-1;
    live_mouse=1;
    mouse_camera(right,1); assert(radial_calls==1 && !row_calls && right[0]==456 && right[1]==789);
    assert(input_direct_mouse_selector_active());
    mock_dx=10; mock_dy=-40;
    mouse_camera(right,2); assert(row_calls==1 && radial_calls==1 && row_was_clear && row_last_dx==10 && !row_last_dy && right[0]==123 && !right[1]);
    strip_vertical=1; mock_dx=10; mock_dy=-40;
    mouse_camera(right,2); assert(row_calls==2 && row_was_clear && row_last_dx==10 && row_last_dy==-40 && right[0]==123 && right[1]==-456);
    strip_vertical=0; mock_dx=5; mock_dy=-20;
    mouse_camera(right,2); assert(row_calls==3 && row_was_clear && row_last_dx==5 && !row_last_dy && right[0]==123 && !right[1]);
    mouse_camera(right,0); assert(!input_direct_mouse_selector_active() && !right[0] && !right[1]);
    strip_vertical=1; mock_dx=0; mock_dy=30;
    mouse_camera(right,3); assert(row_calls==4 && row_last_dy==30 && right[0]==123 && right[1]==-456);
    strip_vertical=0;
    live_mouse=0; mouse_camera(right,3);
    assert(!input_direct_mouse_selector_active() && !right[0] && !right[1]);
    char record_name[2048]; snprintf(record_name,sizeof record_name,"%s.record",script_path);
    record_path=record_name; rec_state=0;
    int32_t held_left[2]={32767,0},held_right[2]={0,-32767};
    // Release B and reverse the right stick on the first world poll. A and the left stick stay held.
    test_tick=25; test_world=-1;
    int32_t reversed[2]={0,32767};
    rec_apply(3,held_left,reversed);
    test_tick=30; test_world=100000;
    rec_apply(1,held_left,held_right);
    test_tick=40; test_world=200000;
    input_record_save();
    assert(!rec && rec_state==-1);
    input_record_save();   // a second shutdown path or atexit cannot duplicate segments
    rec_apply(1,held_left,held_right); assert(!rec && rec_state==-1);
    FILE *recorded=fopen(record_path,"r"); assert(recorded);
    char recorded_text[1024]={0}; size_t recorded_n=fread(recorded_text,1,sizeof recorded_text-1,recorded);
    fclose(recorded);
    assert(strstr(recorded_text,"25 B 5\n") && !strstr(recorded_text,"@100.0 B "));
    assert(strstr(recorded_text,"25 RSTICK 0 32767 5\n") && !strstr(recorded_text,"@100.0 RSTICK 0 32767 "));
    assert(strstr(recorded_text,"@100.0 A 100.0\n"));
    assert(strstr(recorded_text,"@100.0 LSTICK 32767 0 100.0\n"));
    assert(strstr(recorded_text,"@100.0 RSTICK 0 -32767 100.0\n"));
    assert(recorded_n==strlen(recorded_text));
    // With no timed actions, replay on a faster load must still stop the menu stick.
    rec_state=0; rec_last_w=-1; memset(rec_stick,0,sizeof rec_stick);
    test_tick=50; test_world=-1;
    int32_t neutral[2]={0};
    rec_apply(0,held_left,neutral);
    test_tick=60; test_world=20000;
    rec_apply(0,neutral,neutral);
    input_record_save();
    free(script_ev); script_ev=NULL; script_n=script_state=script_mixed=0; script_path=record_path;
    test_tick=51; test_world=-1;
    script_apply(&buttons,left,right); assert(left[0]==32767 && script_n==1);
    test_tick=52; test_world=20000; left[0]=0;
    script_apply(&buttons,left,right); assert(!left[0]);
    puts("input recording: held button and both sticks saved once at shutdown; late polls stay disabled");
    // A small reversal must survive recording even when both samples fit inside the coalescing step.
    rec_state=0; rec_last_w=-1; memset(rec_stick,0,sizeof rec_stick);
    int32_t west[2]={-900,0},east[2]={900,0},north[2]={0,1000},south[2]={0,-1000};
    int32_t drift[2]={-950,10};
    test_world=100000; rec_apply(0,west,north);
    test_world=110000; rec_apply(0,drift,north);
    test_world=120000; rec_apply(0,east,south);
    test_world=140000; rec_apply(0,neutral,neutral);
    input_record_save();
    free(script_ev); script_ev=NULL; script_n=script_state=script_mixed=0;
    test_world=115000; script_apply(&buttons,left,right);
    assert(script_n==4 && left[0]==-900 && right[1]==1000);
    test_world=125000; script_apply(&buttons,left,right);
    assert(left[0]==900 && right[1]==-1000);
    // A backend reports a new capture even if the foreground/capture loss fell between polls.
    state=2; capture_test=1; script_state=1; script_n=0; binds_ready=1; binds_seen=cfg_version();
    live_foreground=1; live_mouse=1; live_click=0;
    uint64_t merged=0; int32_t axes[4];
    poll_merged(&merged,&axes[0],&axes[1],&axes[2],&axes[3]);
    live_foreground=0; live_mouse=0;
    poll_merged(&merged,&axes[0],&axes[1],&axes[2],&axes[3]);
    live_foreground=1; live_mouse=1; live_click=1; capture_generation++;
    poll_merged(&merged,&axes[0],&axes[1],&axes[2],&axes[3]);
    assert(!merged);   // the activation click must not attack
    poll_merged(&merged,&axes[0],&axes[1],&axes[2],&axes[3]); assert(!merged);
    live_click=0; poll_merged(&merged,&axes[0],&axes[1],&axes[2],&axes[3]);
    live_click=1; poll_merged(&merged,&axes[0],&axes[1],&axes[2],&axes[3]); assert(merged==(1ull<<B_Y));
    live_click=0; poll_merged(&merged,&axes[0],&axes[1],&axes[2],&axes[3]);
    // No poll at all during focus loss, as with paused background input.
    capture_generation++; live_click=1;
    poll_merged(&merged,&axes[0],&axes[1],&axes[2],&axes[3]); assert(!merged);
    live_click=0; poll_merged(&merged,&axes[0],&axes[1],&axes[2],&axes[3]);
    live_click=1; poll_merged(&merged,&axes[0],&axes[1],&axes[2],&axes[3]); assert(merged==(1ull<<B_Y));
    live_click=0; poll_merged(&merged,&axes[0],&axes[1],&axes[2],&axes[3]);
    capture_during_sample=1; live_click=1;
    poll_merged(&merged,&axes[0],&axes[1],&axes[2],&axes[3]); assert(!merged);
    poll_merged(&merged,&axes[0],&axes[1],&axes[2],&axes[3]); assert(!merged);
    live_click=0; poll_merged(&merged,&axes[0],&axes[1],&axes[2],&axes[3]);
    live_click=1; poll_merged(&merged,&axes[0],&axes[1],&axes[2],&axes[3]); assert(merged==(1ull<<B_Y));
    live_click=live_mouse=0; item_mode=1; item_key=KEY_A; binds_seen=cfg_version();
    assert(!input_cursor_allowed());
    poll_merged(&merged,&axes[0],&axes[1],&axes[2],&axes[3]); assert(axes[2]==-32767);
    item_key=KEY_D;
    poll_merged(&merged,&axes[0],&axes[1],&axes[2],&axes[3]); assert(axes[2]==32767);
    live_foreground=0;
    poll_merged(&merged,&axes[0],&axes[1],&axes[2],&axes[3]); assert(!axes[2]);
    live_foreground=1; g_menu=1;
    poll_merged(&merged,&axes[0],&axes[1],&axes[2],&axes[3]); assert(!axes[2]);
    g_menu=0; g_block=1;
    poll_merged(&merged,&axes[0],&axes[1],&axes[2],&axes[3]); assert(!axes[2]);
    g_block=0; item_wheel=1;
    assert(input_cursor_allowed());
    puts("input: A/D selection without mouse capture passed");
    puts("input: recapture during button sampling is deferred until a stable poll");
    item_key=item_mode=item_wheel=0; binds_seen=cfg_version(); live_mouse=live_click=1;
    state=1; pad_now_on=1; pad_now.pd[PAD_SOUTH]=1; press=1;
    pad_now.axis[SDL_GAMEPAD_AXIS_LEFTX]=12345;
    const uint64_t kb=(1ull<<B_X)|(1ull<<B_Y), pad=1ull<<B_A;
    poll_merged(&merged,&axes[0],&axes[1],&axes[2],&axes[3]);
    assert((merged & (kb|pad))==(kb|pad) && axes[0]==12345);
    only_setting=1; binds_seen=cfg_version(); wheel=2;
    poll_merged(&merged,&axes[0],&axes[1],&axes[2],&axes[3]);
    assert((merged & (kb|pad))==pad && axes[0]==12345 && !wheel);
    assert(!input_cursor_allowed() && !input_kbm_last() && cursor_updates==1);
    pad_now_on=0;
    poll_merged(&merged,&axes[0],&axes[1],&axes[2],&axes[3]);
    assert((merged & (kb|pad))==kb && input_cursor_allowed() && cursor_updates==2);
    pad_now_on=1;
    poll_merged(&merged,&axes[0],&axes[1],&axes[2],&axes[3]);
    assert((merged & (kb|pad))==pad && cursor_updates==3);
    only_setting=0; binds_seen=cfg_version();
    poll_merged(&merged,&axes[0],&axes[1],&axes[2],&axes[3]);
    assert((merged & (kb|pad))==(kb|pad) && input_cursor_allowed() && cursor_updates==4);
    puts("input: gamepad only follows live toggles, disconnect and reconnect");
    puts("input: activation clicks suppressed through background polls and focus changes between polls");
    puts("direct mouse: one-shot script replay, host-menu blocking and raw-count recording passed");
    puts("direct mouse: separate wheel/list routing, selector ownership and release passed");
}
'''

def bl_target(address, word):
    """The target of a bl at address, None for another instruction."""
    if word >> 26 != 0x25:
        return None
    imm = word & 0x3ffffff
    return address + 4 * (imm - (1 << 26) if imm & (1 << 25) else imm)


def check_tables():
    """Each version's load-site table (runtime/mouse_direct.c) against its patch file: one bl to page +0xf80 a site, the
    same original word (a pre-indexed ldr s<t>, [x<n>, #imm]! is the plain ldr s<t>, [x<n>] after its patched mov)."""
    source = (ROOT / 'runtime' / 'mouse_direct.c').read_text()
    for version, page in (('143', 0x3adf000), ('121', 0x472b000), ('110', 0x472d000), ('111', 0x4735000)):
        block = re.search(r'load_sites_%s\[\] = \{(.*?)\n\};' % version, source, re.S)[1]
        table = {int(a, 16): int(w, 16) for a, w in re.findall(r'\{0x([0-9a-f]+), 0x([0-9a-f]+),', block)}
        assert len(table) == block.count('{0x'), f'v{version}: a site twice in the table'
        sites = {}
        for line in (ROOT / 'recomp' / f'patches-v{version}.txt').read_text().splitlines():
            m = re.match(r'site mouse_direct main ([0-9a-f]+) ([0-9a-f]+) ([0-9a-f]+)', line)
            if m and bl_target(int(m[1], 16), int(m[3], 16)) == page + 0xf80:
                assert int(m[1], 16) not in sites, f'v{version} {m[1]} twice in the patch file'
                sites[int(m[1], 16)] = int(m[2], 16)
        assert sites.keys() == table.keys(), (version, sorted(hex(a) for a in set(sites) ^ set(table)))
        for a, orig in sites.items():
            # ldr s<t>, [x<n>, #imm]! -> ldr s<t>, [x<n>]
            plain = 0xbd400000 | (orig & 0x3ff) if (orig & 0xffe00c00) == 0xbc400c00 else orig
            assert table[a] == plain, f'v{version} {a:x}: table {table[a]:08x}, patch file {orig:08x}'
        print(f'direct mouse: the v{version} load-site table matches recomp/patches-v{version}.txt ({len(table)} sites)')


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--cc', required=True)
    ap.add_argument('--deps', type=Path, help='dependency include directory (SDL3/Vulkan), to also check input scripts')
    args = ap.parse_args()
    with tempfile.TemporaryDirectory(prefix='totk-mouse-') as tmp:
        folder = Path(tmp)
        (folder / 'patches.h').write_text('#define RT_PATCH_PAGE 0x7003adf000ull\n')
        (folder / 'layout.h').write_text('#define MOD_MAIN_BASE 0x7000000000ull\n')
        source = folder / 'check.c'
        source.write_text(HARNESS)
        exe = folder / ('check.exe' if os.name == 'nt' else 'check')
        link = [] if os.name == 'nt' else ['-lm']
        for version in (143, 121, 110, 111):
            subprocess.run([args.cc, '-O2', '-Wall', '-Wextra', f'-DTEST_GAME_VERSION={version}', '-I', str(folder),
                            '-I', str(ROOT/'runtime'), str(source), *link, '-o', str(exe)], check=True)
            subprocess.run([str(exe)], check=True)
        check_tables()
        if args.deps:
            source.write_text(INPUT_HARNESS)
            script = folder / 'input.txt'
            script.write_text('10 MOUSE 123 -45\n20 MOUSE 1000 0\n@100 MOUSE -100 50\n')
            subprocess.run([args.cc, '-O2', '-flto', '-ffunction-sections', '-fdata-sections', '-Wl,--gc-sections', *(['-fuse-ld=lld', '-Wl,--exclude-all-symbols'] if os.name == 'nt' else []),
                            '-I', str(ROOT/'runtime'), '-I', str(args.deps), '-I', str(args.deps/'vma'),
                            str(source), str(ROOT/'runtime'/'gameplay_tweaks.c'), *link, '-o', str(exe)], check=True)
            for encoding in ('utf-8', 'utf-8-sig'):
                script.write_text('10 MOUSE 123 -45\n20 MOUSE 1000 0\n@100 MOUSE -100 50\n', encoding=encoding)
                subprocess.run([str(exe), str(script)], check=True)

if __name__ == '__main__':
    main()
