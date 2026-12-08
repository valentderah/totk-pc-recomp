// Host-only EventFlow state tests, built with the 1.4.3 generated headers. No game or save is opened.
#include <assert.h>
#include <stdio.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <sys/mman.h>
#endif
#include "../runtime/streamlined_events.c"
#ifdef RT_PATCH_PAGE
const int rt_game_version = 143;
int rt_patch_set(const char *name) { assert(!strcmp(name, "quickevents")); return 0; }
static int enabled = 1;
int rt_patch_enabled(int set) { return enabled && set == 0; }
void rt_patch_switch(int set, int on) { assert(set == 0); enabled = on; }
static int selected;
void romfs_streamlined_event(char *path, size_t cap, int on) {
    assert(cap == 256 && on == enabled);
    assert(!strcmp(path,"Event/EventFlow/Test.bfevfl"));
    ++selected;
}
void plat_mutex_lock(PlatMutex *m) { (void)m; }
void plat_mutex_unlock(PlatMutex *m) { (void)m; }
static uint64_t test_now;
static int dialogue, hud, modal, fading;
uint64_t plat_now_ns(void) { return test_now; }
int menu_ui_open(const char *layout) {
    return (!strcmp(layout,"MessageDialog_00") && dialogue) ||
           (!strcmp(layout,"PlayerStatus_00") && hud) ||
           (!strcmp(layout,"GetWindow_00") && modal) ||
           (!strcmp(layout,"LoadingFade_00") && fading);
}
void rt_log(const char *fmt, ...) { (void)fmt; }
static unsigned char data[65536];
static size_t used;
static unsigned char *take(size_t n) {
    used = (used + 7) & ~(size_t)7;
    assert(used + n <= sizeof data);
    unsigned char *p = data + used;
    memset(p, 0, n); used += n; return p;
}
static void put16(void *p, uint16_t x) { memcpy(p, &x, 2); }
static void put32(void *p, uint32_t x) { memcpy(p, &x, 4); }
static void pointer(void *p, const void *value) { memcpy(p, &value, sizeof value); }
static uint64_t address(const void *p) { return (uint64_t)(uintptr_t)p; }
int mem_guest_readable(uint64_t a, uint64_t n) {
    return a >= address(data) && a <= address(data + sizeof data) && n <= address(data + sizeof data) - a;
}
void rt_register_host(uint64_t a, GuestFn f) {
    assert((a == RT_PATCH_PAGE + 0xe20 && f == f_7003adfe20) ||
           (a == RT_PATCH_PAGE + 0xe30 && f == f_7003adfe30) ||
           (a == RT_PATCH_PAGE + 0xe40 && f == f_7003adfe40) ||
           (a == RT_PATCH_PAGE + 0xe50 && f == f_7003adfe50) ||
           (a == RT_PATCH_PAGE + 0xe60 && f == f_7003adfe60) ||
           (a == RT_PATCH_PAGE + 0xe70 && f == f_7003adfe70) ||
           (a == RT_PATCH_PAGE + 0xe80 && f == f_7003adfe80) ||
           (a == RT_PATCH_PAGE + 0xe90 && f == f_7003adfe90) ||
           (a == RT_PATCH_PAGE + 0xea0 && f == f_7003adfea0) ||
           (a == RT_PATCH_PAGE + 0xeb0 && f == f_7003adfeb0) ||
           (a == RT_PATCH_PAGE + 0xdc0 && f == f_7003adfdc0) ||
           (a == RT_PATCH_PAGE + 0xdd0 && f == f_7003adfdd0) ||
           (a == RT_PATCH_PAGE + 0xde0 && f == f_7003adfde0) ||
           (a == RT_PATCH_PAGE + 0xdf0 && f == f_7003adfdf0));
}
static int inventory_total, request_ok, open_requests;
static unsigned wake_calls;
static int gauge_stable;
static uint64_t test_special, test_num_display[2];
uint64_t rt_call(Cpu *c, uint64_t fn, int n, ...) {
    if (fn == PICKUP_MAIN + 0x6e7104 || fn == PICKUP_MAIN + 0x3ef9a4) {
        va_list args;
        va_start(args, n);
        uint64_t owner = va_arg(args, uint64_t);
        uint64_t arg = va_arg(args, uint64_t);
        va_end(args);
        assert(n == 2);
        if (fn == PICKUP_MAIN + 0x6e7104) {
            assert(owner == 0);
            put32((void *)(uintptr_t)arg, inventory_total);
            return 1;
        }
        assert(owner && u32(arg) == 2 && u32(arg+4) == 26);
        assert(u32(arg+8) == 1 && u32(arg+12) == 1 && u32(arg+16) == 1);
        ++open_requests;
        return request_ok;
    }
    if (fn == PICKUP_MAIN + 0x20ee8ec) {
        assert(n == 1);
        return gauge_stable;
    }
    if (fn == PICKUP_MAIN + 0x3ef208) {
        va_list args;
        va_start(args, n);
        (void)va_arg(args, uint64_t);
        uint64_t id = va_arg(args, uint64_t);
        va_end(args);
        assert(n == 2 && (id == 0x3e737418 || id == 0xe30cac07));
        return test_num_display[id == 0xe30cac07];
    }
    if (fn == PICKUP_MAIN + 0x28ff680) {
        assert(n == 1);
        const uint8_t *screen = (const uint8_t *)(uintptr_t)c->x[0];
        return screen[0x16e] == 2 && (int8_t)screen[0x16d] >= 0;
    }
    if (fn == PICKUP_MAIN + 0x2392ffc) {
        assert(n == 2 && c->x[1] == 0x0e7f8a58);
        return test_special;
    }
    assert(fn == PICKUP_MAIN + 0x1000 && n == 2);
    ++wake_calls;
    return 0;
}
static void check_pickup_rows(void) {
    used = 0;
    unsigned char *screen = take(0x400), *table = take(0x40);
    pointer(screen, table);
    uint64_t wake = PICKUP_MAIN + 0x1000;
    memcpy(table+0x28, &wake, 8);
    PickupRow *rows = (PickupRow *)(screen + 0x1e0);
    for (unsigned i=0; i<3; ++i) {
        rows[i].actor.text = address(rows[i].actor.storage);
        rows[i].actor.capacity = sizeof rows[i].actor.storage;
        rows[i].attachment.text = address(rows[i].attachment.storage);
        rows[i].attachment.capacity = sizeof rows[i].attachment.storage;
    }
    Cpu cpu = {0};
    assert(queue_pickup(&cpu, address(screen), "Weapon_Sword_001", "Item_Ore_A", 2, 4));
    assert(!strcmp(rows[0].actor.storage, "Weapon_Sword_001") && !strcmp(rows[0].attachment.storage, "Item_Ore_A"));
    assert(rows[0].effect == 2 && rows[0].value == 4 && rows[0].comparison == -1);
    assert(queue_pickup(&cpu, address(screen), "Item_Fruit_A", "", 0, -1));
    rows[2].actor.capacity = 4;
    assert(!queue_pickup(&cpu, address(screen), "Item_Ore_B", "", 0, -1) && u32(address(screen)+0x3f0) == 2);
    rows[2].actor.capacity = sizeof rows[2].actor.storage;
    assert(queue_pickup(&cpu, address(screen), "Item_Ore_B", "", 0, -1));
    assert(!queue_pickup(&cpu, address(screen), "Obj_Rupee_Red", "", 0, -1) && wake_calls == 3);
    assert(u32(address(screen)+0x3f0) == 3 && !strcmp(rows[0].actor.storage, "Weapon_Sword_001"));
    assert(!queue_pickup(&cpu, 0, "Item_Fruit_A", "", 0, -1));
}
static void *strref(const char *s) {
    size_t n = strlen(s); unsigned char *p = take(2+n); put16(p, (uint16_t)n); memcpy(p+2,s,n); return p;
}
static void check_discovery_order(void) {
    used = 0;
    unsigned char *gd = take(0x30), *table = take(16), *values = take(48);
    uint32_t key = 17;
    pointer(gd + 0x18, values); pointer(gd + 0x20, table); put32(gd + 0x10, 2); put32(gd + 0x2c, 2);
    // Force lookup to wrap once on a collision.
    put32(table + 8, 39); put32(table, key); put32(table + 4, 1);
    assert(discovery_slot(address(gd), key) == 1 && discovery_slot(address(gd), 41) == DISCOVERY_SLOTS);
    uint32_t epoch = discovery_epoch;
    Cpu c = {0};
    c.x[0] = address(gd); c.x[10] = address(table); c.x[12] = 1;
    c.x[30] = PICKUP_MAIN + 0x209d13c;
    f_7003adfdf0(&c); assert(discovered[1] == epoch);  // grant before the cutscene
    c.x[30] = PICKUP_MAIN + 0x214d248;
    f_7003adfdf0(&c); assert(discovered[1] == (epoch | 1));
    c.x[30] = PICKUP_MAIN + 0x209d13c;
    f_7003adfdf0(&c); assert(discovered[1] == (epoch | 1));  // queued write in the same frame
    streamlined_reset_discoveries(); assert(discovery_epoch != epoch);
    values[24 + 0x16] = 1;
    f_7003adfdf0(&c); assert(discovered[1] != discovery_epoch);  // known in a different save
    values[24 + 0x16] = 0;
    c.x[30] = PICKUP_MAIN + 0x209d150;  // the separate IsGetAnyway flag
    f_7003adfdf0(&c); assert(discovered[1] != discovery_epoch);
}
static void check_world_pickup(void) {
    used = 0;
    Cpu c = {0};
    unsigned char *node = take(0x20), *runner = take(0x10), *graph = take(0x200);
    unsigned char *actor = take(0x220), *name = take(64);
    c.x[19] = address(node);
    assert(!scripted_reward(&c));
    pointer(node + 8, runner); pointer(runner + 8, graph); pointer(graph + 0x1f8, actor);
    pointer(actor + 0x218, name);
    strcpy((char *)name, "Animal_Fish_A");
    assert(!scripted_reward(&c));
    strcpy((char *)name, "PouchContentGuestPerformer");
    assert(!scripted_reward(&c));
    strcpy((char *)name, "GameSystemActor");
    assert(scripted_reward(&c));
}
static void check_heart_wait(void) {
    used = 0;
    unsigned char *node = take(0x28);
    Cpu wait = {0};
    wait.x[19] = address(node);
    uint64_t counter = wait.x[19]+0x20;
    test_now = UINT64_C(2147482648)*1000000;  // wrap the reserved timestamp bit
    gauge_stable = 0;
    f_7003adfea0(&wait);
    assert(!wait.x[0] && (u32(counter)&UINT32_C(0x80000000)));
    test_now += 2999000000ull;
    f_7003adfea0(&wait);
    assert(!wait.x[0]);
    test_now += 1000000;
    f_7003adfea0(&wait);
    assert(wait.x[0] && u32(counter)==1 && wait.x[30]==PICKUP_MAIN+0x24dc7b4);

    put32(node+0x20,0);
    gauge_stable = 0;
    f_7003adfea0(&wait);
    assert(!wait.x[0]);
    gauge_stable = 1;
    f_7003adfea0(&wait);
    assert(wait.x[0] && !u32(counter));  // native two-frame confirmation starts from zero
    put32(node+0x20,1);
    f_7003adfea0(&wait);
    assert(wait.x[0] && u32(counter)==1);
}
static void check_native_item_window_confirmation(void) {
    used = 0;
    unsigned char *screen = take(0x270), *other = take(0x270), *node = take(0x20);
    unsigned char *runner = take(0x10), *graph = take(0x200), *actor = take(0x220), *name = take(64);
    pointer(node+8, runner); pointer(runner+8, graph); pointer(graph+0x1f8, actor);
    pointer(actor+0x218, name);
    strcpy((char *)name, "Item_Mushroom_M");
    Cpu open = {0}, wait = {0}, input = {0};
    open.x[0] = address(screen); open.x[19] = address(node); open.x[5] = 1;
    wait.x[0] = address(screen); wait.x[19] = address(node);
    f_7003adfe50(&open);
    input.x[0] = address(other); f_7003adfe60(&input);
    f_7003adfe80(&wait); assert(!wait.x[8]);

    // The real input path requests -1; a screen can be in phase 2 and
    // already fail the native open predicate on the same frame.
    screen[0x16e] = 2;
    input.x[0] = address(screen); f_7003adfe60(&input);
    screen[0x16d] = 0xff;
    wait.x[19] = address(other); f_7003adfe80(&wait); assert(!wait.x[8]);
    wait.x[19] = address(node); f_7003adfe80(&wait); assert(wait.x[8]);
    f_7003adfe80(&wait); assert(!wait.x[8]);

    // Event worker sees the opening first, or screen disappears after input.
    f_7003adfe50(&open); screen[0x16d] = 0;
    f_7003adfe80(&wait); assert(wait.x[8] && !pickup_node);
    f_7003adfe60(&input); screen[0x16d] = 0xff;
    f_7003adfe80(&wait); assert(!wait.x[8]);
    f_7003adfe50(&open); f_7003adfe60(&input);
    wait.x[0] = 0; f_7003adfe80(&wait); assert(wait.x[8]);
    f_7003adfe50(&open); f_7003adfe60(&input);
    streamlined_reset_discoveries(); f_7003adfe80(&wait); assert(!wait.x[8]);

    enabled = 0; f_7003adfe50(&open); assert(!pickup_node);
    enabled = 1; open.x[5] = 0; f_7003adfe50(&open); assert(!pickup_node);
    open.x[5] = 1; strcpy((char *)name, "GameSystemActor");

    // GetPouchContent uses the scripted performer for the shrine's Obj_DungeonClearSeal.
    f_7003adfe50(&open);
    screen[0x16e] = 2;
    screen[0x16d] = 0xff;
    f_7003adfe60(&input);
    Cpu ignored = open;
    ignored.x[0] = 0;  // failed window request cannot erase an outstanding confirmation
    f_7003adfe50(&ignored);
    wait.x[0] = address(screen);
    f_7003adfe80(&wait); assert(wait.x[8] && !pickup_node);
    f_7003adfe80(&wait); assert(!wait.x[8]);
}

static void check_seed_animation(void) {
    used = 0;
    unsigned char *screen = take(0x300), *stack = take(0x40);
    Cpu c = {0};
    c.sp = address(stack); c.x[19] = address(screen);
    screen[0x16e] = 2;
    test_num_display[0] = 0;
    test_num_display[1] = address(screen);
    put32(screen+0x224, 2);  // the seed request is 2, the displayed layout type is 1
    assert(!seed_counter_visible(&c, 1));
    put32(screen+0x224, 1);
    assert(seed_counter_visible(&c, 1));
    test_num_display[0] = address(screen); test_num_display[1] = 0;
    assert(seed_counter_visible(&c, 1));
    for (unsigned gain = 1; gain <= 2; ++gain) {
        seed_before = 12; seed_until = UINT64_MAX;
        float start = 12.0f + gain;
        memcpy(screen+0x21c, &start, sizeof start);
        put32(stack+0x28, 12 + gain); c.x[9] = 12 + gain;
        screen[0x16e] = 2; screen[0x16d] = 0xff; c.x[0] = 1;
        f_7003adfe70(&c); assert(seed_until && c.x[9] == 12 + gain);
        screen[0x16d] = 0; c.x[0] = 0;
        f_7003adfe70(&c); assert(seed_until);
        c.x[0] = 1; put32(stack+0x28, 12);
        f_7003adfe70(&c); assert(seed_until);
        put32(stack+0x28, 12 + gain); f_7003adfe70(&c);
        memcpy(&start, screen+0x21c, sizeof start);
        assert(!seed_until && c.x[9] == 12 && start == 12.0f);
        c.x[9] = 12 + gain;
        f_7003adfe70(&c); assert(c.x[9] == 12 + gain);
    }
}
// Two 64 KiB regions contain the three 1.4.3 globals read by the HUD.
static void guest_globals(uintptr_t base, int reserve) {
#ifdef _WIN32
    if (reserve) assert(VirtualAlloc((void *)base, 65536, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE) == (void *)base);
    else assert(VirtualFree((void *)base, 0, MEM_RELEASE));
#else
    if (reserve) assert(mmap((void *)base, 65536, PROT_READ | PROT_WRITE,
                            MAP_PRIVATE | MAP_ANONYMOUS, -1, 0) == (void *)base);
    else assert(munmap((void *)base, 65536) == 0);
#endif
}

static void check_camp_handover(void) {
    used = 0;
    streamlined_reset_discoveries();
    unsigned char *screen = take(0x300), *stack = take(0xc0) + 64, *actor = take(0x610);
    unsigned char *name = take(64), *event = take(40);
    void *begin = strref("PortCampSeedsBegin"), *show = strref("PortCampSeedsShow");
    guest_globals(PICKUP_MAIN+0x3a80000, 1);
    guest_globals(PICKUP_MAIN+0x3ac0000, 1);
    pointer((void *)(uintptr_t)(PICKUP_MAIN+0x3a81678), actor);
    pointer((void *)(uintptr_t)(PICKUP_MAIN+0x3a82e70), actor);
    pointer((void *)(uintptr_t)(PICKUP_MAIN+0x3acf960), actor);
    pointer(actor+0x608, screen);
    strcpy((char *)name, "KorokSeed");
    pointer(actor, name);
    test_num_display[0] = address(screen);
    test_num_display[1] = 0;
    screen[0x16e] = 2;
    put32(screen+0x224, SEED_DISPLAY);
    Cpu tick = {0}, num = {0}, marker = {0};
    tick.sp = num.sp = address(stack);
    tick.x[19] = address(screen);
    tick.x[0] = 1;
    num.x[0] = address(actor);
    event[8] = 1;
    put16(event+10, 3);
    marker.x[21] = address(event);
    marker.x[9] = 3;
    pointer(event, begin);
    enabled = 0;
    f_7003adfdc0(&marker);
    assert(camp_seed == CAMP_IDLE);
    enabled = 1;
    f_7003adfdc0(&marker);
    assert(camp_seed == CAMP_HANDOVER && marker.x[0] == 0);
    test_now = 1000000000;
    inventory_total = 26;
    f_7003adfe90(&num);
    assert(seed_until && seed_before == 26);
    inventory_total = 28;
    put32(stack+0x28, 28);
    tick.x[9] = 28;
    f_7003adfeb0(&num);
    // NumDisplay is already open and has read 28 just before the camp fades.
    f_7003adfe70(&tick);
    assert(seed_until && tick.x[9] == 28);
    fading = 1;
    pointer(event, show);
    marker.x[0] = 1;
    f_7003adfdc0(&marker);
    assert(camp_seed == CAMP_REOPEN && marker.x[0] == 1);
    publish_seed_counter(&tick);
    assert(!open_requests && seed_until);
    fading = 0;
    test_now += 200000000;
    publish_seed_counter(&tick);
    assert(open_requests == 1 && camp_seed == CAMP_REOPEN);
    f_7003adfe70(&tick);
    assert(seed_until && tick.x[9] == 28);
    request_ok = 1;
    test_now += 1100000000;
    publish_seed_counter(&tick);
    assert(open_requests == 2 && camp_seed == CAMP_ANIMATE && seed_until);
    f_7003adfe70(&tick);
    assert(!seed_until && camp_seed == CAMP_IDLE && tick.x[9] == 26);
    float start;
    memcpy(&start, screen+0x21c, sizeof start);
    assert(start == 26 && inventory_total == 28);
    tick.x[9] = 28;
    f_7003adfe70(&tick);
    publish_seed_counter(&tick);
    assert(tick.x[9] == 28 && open_requests == 2);
    // No award and a reset/load must both release pending presentation state.
    pointer(event, begin);
    f_7003adfdc0(&marker);
    f_7003adfe90(&num);
    f_7003adfeb0(&num);
    pointer(event, show);
    f_7003adfdc0(&marker);
    test_now += 7000000000ull;
    publish_seed_counter(&tick);
    assert(!seed_until && camp_seed == CAMP_IDLE && open_requests == 2);
    pointer(event, begin);
    f_7003adfdc0(&marker);
    streamlined_reset_discoveries();
    assert(camp_seed == CAMP_IDLE);
    guest_globals(PICKUP_MAIN+0x3a80000, 0);
    guest_globals(PICKUP_MAIN+0x3ac0000, 0);
}

static void check_receipt_gate(void) {
    used = 0;
    unsigned char *event = take(40), *cases = take(24);
    pointer(event, strref("QuickReceiptRouteEvent9"));
    event[8] = 1;
    put16(event + 10, 3);
    pointer(event + 24, cases);
    for (int k = 0; k < 3; ++k) {
        put32(cases + 8*k, k);
        put16(cases + 8*k + 4, k == 2 ? 18 : 17);
    }
    Cpu c = {0};
    c.x[9] = 3;
    c.x[21] = address(event);
    for (int on = 0; on <= 1; ++on) {
        enabled = on;
        for (int capacity = 0; capacity <= 1; ++capacity) {
            c.x[0] = capacity;
            f_7003adfdc0(&c);
            assert(c.x[0] == (uint64_t)(on && !capacity ? 2 : capacity));
        }
    }
    c.x[0] = 0;
    put16(cases + 12, 19);
    f_7003adfdc0(&c);
    assert(c.x[0] == 0);
}
static void check_event_path(void) {
    used = 0;
    unsigned char *str = take(16), *path = take(256);
    pointer(str, path);
    put32(str + 8, 256);
    strcpy((char *)path, "Event/EventFlow/Test.bfevfl");
    Cpu c = {0};
    c.x[1] = address(str);
    f_7003adfe20(&c);
    assert(selected == 1);
    enabled = 0;
    f_7003adfe20(&c);
    assert(selected == 2);
    enabled = 1;
    put32(str + 8, 4);
    f_7003adfe20(&c);
    c.x[1] = 1;
    f_7003adfe20(&c);
    assert(selected == 2);
}

static void check_inactive_special_panel(void) {
    used = 0;
    unsigned char *screen = take(0x180);
    test_special = address(screen);
    for (unsigned phase=0;phase<4;phase++) {
        screen[0x16e] = phase;
        for (int request=-1;request<=1;request++) {
            screen[0x16d] = (unsigned char)request;
            uint64_t expected = phase || request>0 ? test_special : 0;
            Cpu open = {0}, close = {0};
            open.x[0]=test_special;
            f_7003adfe30(&open);
            close.x[1]=0x0e7f8a58;
            f_7003adfe40(&close);
            assert(open.x[0]==expected && close.x[0]==expected);
        }
    }
}

static void check_dialogue_receipts(void) {
    used = 0;
    const uint16_t sample[]={14,201,0,4,0x0102,1,'C',0x00e1,'l','i','z',14,2,7,0,0};
    uint16_t *label=(uint16_t *)take(sizeof sample);
    memcpy(label,sample,sizeof sample);
    GuestMessage message={.text=address(label),.units=sizeof sample/sizeof *sample};
    char utf8[ITEM_RECEIPT_BYTES];
    assert(copy_label(utf8,&message) && !strcmp(utf8,"C\xc3\xa1liz"));
    Cpu c = {0};
    ItemReceipt visible[ITEM_RECEIPT_ROWS];
    streamlined_reset_discoveries();
    unsigned previous_wakes = wake_calls;
    // The first reward arrives during a line, with no HUD. The next one
    // arrives between lines; a modal must delay it until the line is visible.
    dialogue=1;hud=0;test_now=1000000000;
    assert(hold_pickup("Reward_A","",utf8,0,0,dialogue));
    test_now+=180000000;
    streamlined_pickup_tick(&c);
    assert(!queued && streamlined_item_receipts(visible,test_now)==1);
    assert(!strcmp(visible[0].label,utf8));
    dialogue=0;
    assert(hold_pickup("Reward_B","","Second award",0,0,dialogue));
    modal=1; dialogue=1; test_now+=300000000;
    streamlined_pickup_tick(&c);
    assert(queued==1 && streamlined_item_receipts(visible,test_now)==1);
    modal=0; test_now+=300000000;
    streamlined_pickup_tick(&c);
    assert(!queued && streamlined_item_receipts(visible,test_now)==2);
    assert(!strcmp(visible[1].label,"Second award"));
    assert(wake_calls==previous_wakes);
    test_now+=4000000000ull;
    assert(!streamlined_item_receipts(visible,test_now));
    streamlined_reset_discoveries();
    assert(!streamlined_item_receipts(visible,test_now));
    dialogue=0;
}

static void check_live_toggle(void) {
    Cpu c = {0};
    streamlined_reset_discoveries();
    enabled = 1;
    pickup_node = 1;
    streamlined_configure(0);
    assert(enabled && disable_after_reward);
    streamlined_pickup_tick(&c);
    assert(enabled);
    streamlined_configure(1);
    assert(enabled && !disable_after_reward);
    streamlined_configure(0);
    pickup_node = 0;
    streamlined_pickup_tick(&c);
    assert(!enabled && !disable_after_reward);
    streamlined_configure(1);
    assert(enabled);
}

int main(void) {
    check_live_toggle();
    check_dialogue_receipts();
    check_inactive_special_panel();
    check_world_pickup();
    check_native_item_window_confirmation();
    check_seed_animation();
    check_camp_handover();
    check_heart_wait();
    check_event_path();
    check_discovery_order();
    check_receipt_gate();
    check_pickup_rows();
    puts("Event path, discovery and receipt checks passed.");
    return 0;
}
#else
#error Requires the 1.4.3 generated patch header
#endif
