// Windows WinRT accelerometer and gyrometer reader for the original ASUS ROG Ally (RC71L, #1796).
// On the RC71L, the built-in controller appears as an Xbox 360 Controller (045e:028e) whose SDL motion sensors
// report no data rate or zeros, while Windows.Devices.Sensors exposes the IMU directly.
// WinRT entry points are resolved from combase.dll at runtime so no extra link library is required and hosts
// without WinRT (such as Wine/Proton) fall back cleanly.
// Adapted from gyro-ally.cpp by alejolahr14 (attached to #1796), used under this project's MIT license with the
// author's permission.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <unknwn.h>
#include <stdint.h>
#include <string.h>

#include "host.h"
#include "sensors_win.h"

#define RC71L_ACCEL_SCALE 9.80665f
#define RC71L_GYRO_SCALE  0.01745329252f
#define RC71L_GYRO_STALE_MS 250ull
#define RC71L_IDLE_UNSUB_MS 1500ull

void win_sensors_rc71l_accel(double wx, double wy, double wz, float out[3]) {
    out[0] = (float)(-wx * RC71L_ACCEL_SCALE);
    out[1] = (float)(-wz * RC71L_ACCEL_SCALE);
    out[2] = (float)(wy * RC71L_ACCEL_SCALE);
}

void win_sensors_rc71l_gyro(double wx, double wy, double wz, float out[3]) {
    out[0] = (float)(-wx * RC71L_GYRO_SCALE);
    out[1] = (float)(-wz * RC71L_GYRO_SCALE);
    out[2] = (float)(wy * RC71L_GYRO_SCALE);
}

int win_sensors_product_is_rc71l(const char *product) {
    return product && strstr(product, "RC71L") != NULL;
}

int win_sensors_gyro_stale(uint64_t now_ms, uint64_t received_ms) {
    return now_ms >= received_ms && (now_ms - received_ms) > RC71L_GYRO_STALE_MS;
}

int win_sensors_pad_needs_fallback(uint16_t vendor, uint16_t product, float gyro_rate, float accel_rate) {
    return vendor == 0x045eu && product == 0x028eu && (gyro_rate <= 0.0f || accel_rate <= 0.0f);
}

// ---- Minimal WinRT ABI definitions (Windows.Devices.Sensors) ------------------------------------------------------
// Defined directly in C because MinGW/llvm-mingw headers do not ship Windows.Devices.Sensors.h.

typedef void *WinHString;
typedef HRESULT (WINAPI *RoInitializeFn)(int);
typedef HRESULT (WINAPI *RoGetActivationFactoryFn)(WinHString, REFIID, void **);
typedef HRESULT (WINAPI *WindowsCreateStringFn)(LPCWSTR, UINT32, WinHString *);
typedef HRESULT (WINAPI *WindowsDeleteStringFn)(WinHString);

typedef struct WinReading WinReading;
typedef struct WinReadingArgs WinReadingArgs;
typedef struct WinReadingHandler WinReadingHandler;
typedef struct WinSensor WinSensor;
typedef struct WinSensorFactory WinSensorFactory;

typedef struct {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(WinReading *, REFIID, void **);
    ULONG   (STDMETHODCALLTYPE *AddRef)(WinReading *);
    ULONG   (STDMETHODCALLTYPE *Release)(WinReading *);
    HRESULT (STDMETHODCALLTYPE *GetIids)(WinReading *, ULONG *, IID **);
    HRESULT (STDMETHODCALLTYPE *GetRuntimeClassName)(WinReading *, WinHString *);
    HRESULT (STDMETHODCALLTYPE *GetTrustLevel)(WinReading *, int *);
    HRESULT (STDMETHODCALLTYPE *Timestamp)(WinReading *, INT64 *);
    HRESULT (STDMETHODCALLTYPE *X)(WinReading *, double *);
    HRESULT (STDMETHODCALLTYPE *Y)(WinReading *, double *);
    HRESULT (STDMETHODCALLTYPE *Z)(WinReading *, double *);
} WinReadingVtbl;
struct WinReading { const WinReadingVtbl *vtbl; };

typedef struct {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(WinReadingArgs *, REFIID, void **);
    ULONG   (STDMETHODCALLTYPE *AddRef)(WinReadingArgs *);
    ULONG   (STDMETHODCALLTYPE *Release)(WinReadingArgs *);
    HRESULT (STDMETHODCALLTYPE *GetIids)(WinReadingArgs *, ULONG *, IID **);
    HRESULT (STDMETHODCALLTYPE *GetRuntimeClassName)(WinReadingArgs *, WinHString *);
    HRESULT (STDMETHODCALLTYPE *GetTrustLevel)(WinReadingArgs *, int *);
    HRESULT (STDMETHODCALLTYPE *GetReading)(WinReadingArgs *, WinReading **);
} WinReadingArgsVtbl;
struct WinReadingArgs { const WinReadingArgsVtbl *vtbl; };

typedef struct {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(WinReadingHandler *, REFIID, void **);
    ULONG   (STDMETHODCALLTYPE *AddRef)(WinReadingHandler *);
    ULONG   (STDMETHODCALLTYPE *Release)(WinReadingHandler *);
    HRESULT (STDMETHODCALLTYPE *Invoke)(WinReadingHandler *, void *, WinReadingArgs *);
} WinReadingHandlerVtbl;
struct WinReadingHandler {
    const WinReadingHandlerVtbl *vtbl;
    int index;
    const GUID *iid;
};

typedef struct {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(WinSensor *, REFIID, void **);
    ULONG   (STDMETHODCALLTYPE *AddRef)(WinSensor *);
    ULONG   (STDMETHODCALLTYPE *Release)(WinSensor *);
    HRESULT (STDMETHODCALLTYPE *GetIids)(WinSensor *, ULONG *, IID **);
    HRESULT (STDMETHODCALLTYPE *GetRuntimeClassName)(WinSensor *, WinHString *);
    HRESULT (STDMETHODCALLTYPE *GetTrustLevel)(WinSensor *, int *);
    HRESULT (STDMETHODCALLTYPE *Current)(WinSensor *, WinReading **);
    HRESULT (STDMETHODCALLTYPE *MinimumInterval)(WinSensor *, UINT32 *);
    HRESULT (STDMETHODCALLTYPE *SetInterval)(WinSensor *, UINT32);
    HRESULT (STDMETHODCALLTYPE *Interval)(WinSensor *, UINT32 *);
    HRESULT (STDMETHODCALLTYPE *Subscribe)(WinSensor *, WinReadingHandler *, INT64 *);
    HRESULT (STDMETHODCALLTYPE *Unsubscribe)(WinSensor *, INT64);
} WinSensorVtbl;
struct WinSensor { const WinSensorVtbl *vtbl; };

typedef struct {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(WinSensorFactory *, REFIID, void **);
    ULONG   (STDMETHODCALLTYPE *AddRef)(WinSensorFactory *);
    ULONG   (STDMETHODCALLTYPE *Release)(WinSensorFactory *);
    HRESULT (STDMETHODCALLTYPE *GetIids)(WinSensorFactory *, ULONG *, IID **);
    HRESULT (STDMETHODCALLTYPE *GetRuntimeClassName)(WinSensorFactory *, WinHString *);
    HRESULT (STDMETHODCALLTYPE *GetTrustLevel)(WinSensorFactory *, int *);
    HRESULT (STDMETHODCALLTYPE *GetDefault)(WinSensorFactory *, WinSensor **);
} WinSensorFactoryVtbl;
struct WinSensorFactory { const WinSensorFactoryVtbl *vtbl; };

static const GUID kIidUnknown =
    {0x00000000u, 0x0000u, 0x0000u, {0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};
static const GUID kIidAgileObject =
    {0x94ea2b94u, 0xe9ccu, 0x49e0u, {0xc0, 0xff, 0xee, 0x64, 0xca, 0x8f, 0x5b, 0x90}};
static const GUID kIidAccelStatics =
    {0xa5e28b74u, 0x5a87u, 0x4a2du, {0xbe, 0xcc, 0x0f, 0x90, 0x6e, 0xa0, 0x61, 0xdd}};
static const GUID kIidAccelHandler =
    {0xa5e83e40u, 0xb597u, 0x5b83u, {0x92, 0xf5, 0x5b, 0xed, 0x39, 0x26, 0xca, 0x80}};
static const GUID kIidGyroStatics =
    {0x83b6e7c9u, 0xe49du, 0x4b39u, {0x86, 0xe6, 0xcd, 0x55, 0x4b, 0xe4, 0xc5, 0xc1}};
static const GUID kIidGyroHandler =
    {0x15171524u, 0x5786u, 0x59a5u, {0xaf, 0x5b, 0xa0, 0x12, 0x45, 0x72, 0x6c, 0x44}};

typedef struct {
    float xyz[3];
    uint64_t received_ms;
} SensorSample;

static SRWLOCK sample_lock = SRWLOCK_INIT;
static SensorSample samples[2];
static int accepting_samples;
static volatile LONG64 last_request_ms;

// Invalidate both readings before unsubscribing. Ignore callbacks while idle.
static void reset_samples(int accepting) {
    AcquireSRWLockExclusive(&sample_lock);
    accepting_samples = accepting;
    memset(samples, 0, sizeof samples);
    ReleaseSRWLockExclusive(&sample_lock);
}

static HRESULT STDMETHODCALLTYPE handler_qi(WinReadingHandler *self, REFIID riid, void **out) {
    if (!out) return E_POINTER;
    *out = NULL;
    if (!IsEqualGUID(riid, &kIidUnknown) && !IsEqualGUID(riid, &kIidAgileObject) &&
        !IsEqualGUID(riid, self->iid))
        return E_NOINTERFACE;
    *out = self;
    return S_OK;
}

// Handlers are static singletons that live for the lifetime of the process.
static ULONG STDMETHODCALLTYPE handler_addref(WinReadingHandler *self) { (void)self; return 2; }
static ULONG STDMETHODCALLTYPE handler_release(WinReadingHandler *self) { (void)self; return 1; }

static HRESULT STDMETHODCALLTYPE handler_invoke(WinReadingHandler *self, void *sender, WinReadingArgs *args) {
    (void)sender;
    WinReading *reading = NULL;
    if (!args || FAILED(args->vtbl->GetReading(args, &reading)) || !reading) return S_OK;
    double x = 0, y = 0, z = 0;
    if (SUCCEEDED(reading->vtbl->X(reading, &x)) &&
        SUCCEEDED(reading->vtbl->Y(reading, &y)) &&
        SUCCEEDED(reading->vtbl->Z(reading, &z))) {
        SensorSample value;
        if (self->index == 0) win_sensors_rc71l_accel(x, y, z, value.xyz);
        else win_sensors_rc71l_gyro(x, y, z, value.xyz);
        value.received_ms = GetTickCount64();
        AcquireSRWLockExclusive(&sample_lock);
        if (accepting_samples) samples[self->index] = value;
        ReleaseSRWLockExclusive(&sample_lock);
    }
    reading->vtbl->Release(reading);
    return S_OK;
}

static const WinReadingHandlerVtbl handler_vtbl = {
    handler_qi, handler_addref, handler_release, handler_invoke
};
static WinReadingHandler handlers[2] = {
    {&handler_vtbl, 0, &kIidAccelHandler},
    {&handler_vtbl, 1, &kIidGyroHandler}
};

typedef struct {
    RoInitializeFn ro_init;
    RoGetActivationFactoryFn ro_factory;
    WindowsCreateStringFn create_str;
    WindowsDeleteStringFn delete_str;
} WinRtApi;

static int load_winrt(WinRtApi *api) {
    HMODULE combase = LoadLibraryW(L"combase.dll");
    if (!combase) return 0;
    api->ro_init = (RoInitializeFn)(void *)GetProcAddress(combase, "RoInitialize");
    api->ro_factory = (RoGetActivationFactoryFn)(void *)GetProcAddress(combase, "RoGetActivationFactory");
    api->create_str = (WindowsCreateStringFn)(void *)GetProcAddress(combase, "WindowsCreateString");
    api->delete_str = (WindowsDeleteStringFn)(void *)GetProcAddress(combase, "WindowsDeleteString");
    return api->ro_init && api->ro_factory && api->create_str && api->delete_str;
}

typedef struct {
    WinSensor *sensor;
    INT64 token;
    int active;
} SensorSub;

static int sub_open(SensorSub *sub, const WinRtApi *api, int index) {
    static const LPCWSTR class_names[2] = {
        L"Windows.Devices.Sensors.Accelerometer",
        L"Windows.Devices.Sensors.Gyrometer"
    };
    static const GUID *const factory_iids[2] = {&kIidAccelStatics, &kIidGyroStatics};
    sub->sensor = NULL;
    sub->token = 0;
    sub->active = 0;

    WinHString hname = NULL;
    LPCWSTR name = class_names[index];
    if (FAILED(api->create_str(name, (UINT32)wcslen(name), &hname))) return 0;
    WinSensorFactory *factory = NULL;
    HRESULT hr = api->ro_factory(hname, factory_iids[index], (void **)&factory);
    api->delete_str(hname);
    if (FAILED(hr) || !factory) return 0;
    hr = factory->vtbl->GetDefault(factory, &sub->sensor);
    factory->vtbl->Release(factory);
    if (FAILED(hr) || !sub->sensor) return 0;

    UINT32 interval = 0;
    if (SUCCEEDED(sub->sensor->vtbl->MinimumInterval(sub->sensor, &interval)))
        sub->sensor->vtbl->SetInterval(sub->sensor, interval > 10u ? interval : 10u);
    sub->active = SUCCEEDED(sub->sensor->vtbl->Subscribe(sub->sensor, &handlers[index], &sub->token));
    return sub->active;
}

static void sub_close(SensorSub *sub) {
    if (sub->active && sub->sensor) sub->sensor->vtbl->Unsubscribe(sub->sensor, sub->token);
    if (sub->sensor) {
        sub->sensor->vtbl->SetInterval(sub->sensor, 0);
        sub->sensor->vtbl->Release(sub->sensor);
    }
    sub->sensor = NULL;
    sub->token = 0;
    sub->active = 0;
}

static void stop_sensors(SensorSub *accel, SensorSub *gyro) {
    reset_samples(0);
    sub_close(gyro);
    sub_close(accel);
}

static DWORD WINAPI watch_sensors(void *arg) {
    (void)arg;
    WinRtApi api;
    if (!load_winrt(&api) || FAILED(api.ro_init(1))) {
        rt_log("input: ROG Ally RC71L: WinRT sensor runtime unavailable; six-axis sensor reads at rest");
        return 0;
    }
    int logged_fail = 0;
    for (;;) {
        uint64_t now = GetTickCount64();
        uint64_t req = (uint64_t)InterlockedCompareExchange64(&last_request_ms, 0, 0);
        if (req && now >= req && (now - req) < RC71L_IDLE_UNSUB_MS) {
            reset_samples(1);
            SensorSub accel = {0}, gyro = {0};
            if (sub_open(&accel, &api, 0) && sub_open(&gyro, &api, 1)) {
                do {
                    Sleep(250);
                    now = GetTickCount64();
                    req = (uint64_t)InterlockedCompareExchange64(&last_request_ms, 0, 0);
                } while (req && now >= req && (now - req) < RC71L_IDLE_UNSUB_MS);
            } else if (!logged_fail) {
                logged_fail = 1;
                rt_log("input: ROG Ally RC71L: could not subscribe to Windows accelerometer and gyrometer sensors");
            }
            stop_sensors(&accel, &gyro);
        }
        Sleep(250);
    }
}

static BOOL CALLBACK start_watcher(PINIT_ONCE once, void *param, void **ctx) {
    (void)once; (void)param; (void)ctx;
    HANDLE th = CreateThread(NULL, 0, watch_sensors, NULL, 0, NULL);
    if (!th) return FALSE;
    CloseHandle(th);
    return TRUE;
}

static int host_is_rc71l(void) {
    static int checked = -1;
    if (checked >= 0) return checked;
    char product[256] = {0};
    DWORD size = sizeof product;
    LSTATUS st = RegGetValueA(HKEY_LOCAL_MACHINE, "HARDWARE\\DESCRIPTION\\System\\BIOS",
                              "SystemProductName", RRF_RT_REG_SZ, NULL, product, &size);
    checked = (st == ERROR_SUCCESS && win_sensors_product_is_rc71l(product)) ? 1 : 0;
    return checked;
}

int win_sensors_ally_fallback(uint16_t vendor, uint16_t product, float gyro_rate, float accel_rate) {
    return host_is_rc71l() && win_sensors_pad_needs_fallback(vendor, product, gyro_rate, accel_rate);
}

static int read_samples(uint64_t now, float acc[3], float gyro[3]) {
    AcquireSRWLockShared(&sample_lock);
    SensorSample a = samples[0];
    SensorSample g = samples[1];
    ReleaseSRWLockShared(&sample_lock);
    if (!a.received_ms || !g.received_ms) return 0;

    memcpy(acc, a.xyz, sizeof a.xyz);
    // Windows can suppress unchanged readings when the handheld rests: gravity persists,
    // but a stale angular velocity must be zeroed so the camera does not drift.
    if (win_sensors_gyro_stale(now, g.received_ms)) memset(gyro, 0, sizeof g.xyz);
    else memcpy(gyro, g.xyz, sizeof g.xyz);
    return 1;
}

int win_sensors_read(int enabled, float acc[3], float gyro[3]) {
    static INIT_ONCE once = INIT_ONCE_STATIC_INIT;
    if (!enabled) return 0;
    uint64_t now = GetTickCount64();
    InterlockedExchange64(&last_request_ms, (LONG64)now);
    InitOnceExecuteOnce(&once, start_watcher, NULL, NULL);
    return read_samples(now, acc, gyro);
}
