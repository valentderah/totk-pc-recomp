"""Exercise the production audio-output switch with controlled SDL failures."""
import argparse
import os
from pathlib import Path
import subprocess
import tempfile

ROOT=Path(__file__).resolve().parents[1]
HARNESS=r'''
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#endif
#define SDL_AUDIO_F32 1
typedef unsigned SDL_AudioDeviceID;
typedef struct { int format, channels, freq; } SDL_AudioSpec;
typedef struct { int alive, playing; } SDL_AudioStream;
typedef struct {
    SDL_AudioStream *stream;
    int channels, rate, period, target, ready, frame, prefill;
    SDL_AudioDeviceID open_id, failed_id;
    uint64_t stall_ns;
    _Atomic uint64_t pulled_ns;
    _Atomic int device_ok;
} Mixer;
static SDL_AudioStream old_stream={1,1}, next_stream;
static Mixer *mixer;
static int fail_open, fail_pause, fail_resume, fail_restore, switched, restore_error;
static int playing=1, max_playing=1;
static void sdl_pull(void *a, SDL_AudioStream *b, int c, int d) { (void)a;(void)b;(void)c;(void)d; }
static const char *SDL_GetError(void) { return "injected device error"; }
static const char *SDL_GetAudioDeviceName(SDL_AudioDeviceID id) { (void)id;return "test"; }
static void rt_log(const char *fmt, ...) {
    if (strstr(fmt,"restor") || strstr(fmt,"previous output")) restore_error++;
}
static SDL_AudioStream *SDL_OpenAudioDeviceStream(SDL_AudioDeviceID id,const SDL_AudioSpec *spec,
                                                  void (*callback)(void*,SDL_AudioStream*,int,int),void *user) {
    (void)id;(void)spec;(void)callback;(void)user;
    if (fail_open) return NULL;
    next_stream=(SDL_AudioStream){1,0};return &next_stream;
}
static bool SDL_PauseAudioStreamDevice(SDL_AudioStream *s) {
    assert(s->alive);
    if (fail_pause) return false;
    if (s->playing) playing--;
    s->playing=0;return true;
}
static void SDL_DestroyAudioStream(SDL_AudioStream *s) {
    assert(s && s->alive);
    if (s->playing) playing--;
    s->playing=0;s->alive=0;
}
static bool SDL_ResumeAudioStreamDevice(SDL_AudioStream *s) {
    assert(s->alive);
    if ((s==&next_stream && fail_resume) || (s==&old_stream && fail_restore)) return false;
    if (!s->playing) playing++;
    if (playing>max_playing) max_playing=playing;
    s->playing=1;
    if (s==&next_stream) { mixer->ready=1;atomic_store(&mixer->pulled_ns,999); }
    return true;
}
static void output_timing(Mixer *m,SDL_AudioSpec *dev) {
    dev->channels=6;m->period=512;m->target=1024;m->stall_ns=88000;
}
static void output_log(Mixer *m,const char *what,const SDL_AudioSpec *dev) {
    (void)m;(void)what;(void)dev;switched++;
}
PRODUCTION
int main(int argc,char **argv) {
    assert(argc==2);
#ifdef _WIN32
    SetErrorMode(SEM_FAILCRITICALERRORS|SEM_NOGPFAULTERRORBOX);
#endif
    fail_open=!strcmp(argv[1],"open");fail_pause=!strcmp(argv[1],"pause");
    fail_resume=!strcmp(argv[1],"resume") || !strcmp(argv[1],"restore");
    fail_restore=!strcmp(argv[1],"restore");
    Mixer m={.stream=&old_stream,.channels=2,.rate=48000,.period=240,.target=960,.ready=1,
             .open_id=1,.stall_ns=50000,.pulled_ns=123};mixer=&m;
    output_switch(&m,2);
    if (fail_open || fail_pause || fail_resume) {
        assert(m.stream==&old_stream && old_stream.alive && !next_stream.alive);
        assert(m.open_id==1 && m.failed_id==2 && !switched);
        assert(m.period==240 && m.target==960 && m.stall_ns==50000 && m.ready==1);
        assert(atomic_load(&m.pulled_ns)==123);
        assert(old_stream.playing==!fail_restore);
        if (fail_restore) assert(restore_error);
    } else {
        assert(m.stream==&next_stream && next_stream.alive && next_stream.playing && !old_stream.alive);
        assert(m.open_id==2 && !m.failed_id && switched==1);
        assert(m.period==512 && m.target==1024 && m.stall_ns==88000);
        assert(m.ready==1 && atomic_load(&m.pulled_ns)==999);
    }
    assert(max_playing==1);
    return 0;
}
'''


REAL_HARNESS=r"""
#include <SDL3/SDL.h>
#ifdef _WIN32
#include <windows.h>
#endif
#include <assert.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
typedef struct {
    SDL_AudioStream *stream;
    int channels,rate,period,target,ready;
    SDL_AudioDeviceID open_id,failed_id;
    uint64_t stall_ns;
    _Atomic uint64_t pulled_ns;
    _Atomic int device_ok;
} Mixer;
static SDL_AudioStream *old_stream;
static int old_closed,fail_open,fail_pause,fail_resume,fail_restore,switched;
static _Atomic unsigned old_calls,new_calls,inside,overlap;
static void sdl_pull(void *user,SDL_AudioStream *s,int additional,int total) {
    (void)user;(void)total;
    if (atomic_fetch_add(&inside,1)) atomic_fetch_add(&overlap,1);
    float samples[256];
    for(unsigned i=0;i<sizeof samples/sizeof *samples;i++) samples[i]=0.1f;
    while(additional>0) {
        int bytes=additional>(int)sizeof samples?(int)sizeof samples:additional;
        assert(SDL_PutAudioStreamData(s,samples,bytes));additional-=bytes;
    }
    if(s==old_stream) atomic_fetch_add(&old_calls,1);else atomic_fetch_add(&new_calls,1);
    atomic_fetch_sub(&inside,1);
}
static SDL_AudioStream *test_open(SDL_AudioDeviceID id,const SDL_AudioSpec *spec,
                                SDL_AudioStreamCallback callback,void *user) {
    if(fail_open) {SDL_SetError("injected open failure");return NULL;}
    return SDL_OpenAudioDeviceStream(id,spec,callback,user);
}
static bool test_pause(SDL_AudioStream *s) {
    if(fail_pause) return SDL_SetError("injected pause failure");
    return SDL_PauseAudioStreamDevice(s);
}
static bool test_resume(SDL_AudioStream *s) {
    if((s!=old_stream && fail_resume)||(s==old_stream && fail_restore))
        return SDL_SetError("injected resume failure");
    return SDL_ResumeAudioStreamDevice(s);
}
static void test_destroy(SDL_AudioStream *s) {if(s==old_stream) old_closed=1;SDL_DestroyAudioStream(s);}
static void rt_log(const char *fmt,...) {(void)fmt;}
static void output_timing(Mixer *m,SDL_AudioSpec *dev) {
    dev->channels=2;m->period=512;m->target=1024;m->stall_ns=88000;
}
static void output_log(Mixer *m,const char *what,const SDL_AudioSpec *dev) {
    (void)m;(void)what;(void)dev;switched++;
}
#define SDL_OpenAudioDeviceStream test_open
#define SDL_PauseAudioStreamDevice test_pause
#define SDL_ResumeAudioStreamDevice test_resume
#define SDL_DestroyAudioStream test_destroy
PRODUCTION
#undef SDL_OpenAudioDeviceStream
#undef SDL_PauseAudioStreamDevice
#undef SDL_ResumeAudioStreamDevice
#undef SDL_DestroyAudioStream
static void wait_calls(_Atomic unsigned *counter,unsigned before) {
    Uint64 until=SDL_GetTicksNS()+1000000000ull;
    while(atomic_load(counter)<=before && SDL_GetTicksNS()<until) SDL_Delay(1);
    assert(atomic_load(counter)>before);
}
int main(int argc,char **argv) {
    assert(argc==2);
#ifdef _WIN32
    SetErrorMode(SEM_FAILCRITICALERRORS|SEM_NOGPFAULTERRORBOX);
#endif
    assert(SDL_SetHint(SDL_HINT_AUDIO_DRIVER,"dummy"));assert(SDL_Init(SDL_INIT_AUDIO));
    Mixer m={.channels=2,.rate=48000,.period=240,.target=960,.ready=1,.open_id=SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK,
             .stall_ns=50000,.pulled_ns=123};
    SDL_AudioSpec spec={SDL_AUDIO_F32,2,48000};
    old_stream=SDL_OpenAudioDeviceStream(m.open_id,&spec,sdl_pull,&m);assert(old_stream);
    m.stream=old_stream;assert(SDL_ResumeAudioStreamDevice(old_stream));wait_calls(&old_calls,1);
    int count=0;SDL_AudioDeviceID *ids=SDL_GetAudioPlaybackDevices(&count);assert(ids && count>0);
    SDL_AudioDeviceID target=ids[0];SDL_free(ids);
    fail_open=!strcmp(argv[1],"open");fail_pause=!strcmp(argv[1],"pause");
    fail_resume=!strcmp(argv[1],"resume")||!strcmp(argv[1],"restore");
    fail_restore=!strcmp(argv[1],"restore");
    output_switch(&m,target);
    if(fail_open||fail_pause||fail_resume) {
        assert(!old_closed && m.stream==old_stream && m.open_id==SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK);
        assert(m.failed_id==target && !switched);
        assert(SDL_AudioStreamDevicePaused(old_stream)==(bool)fail_restore);
        if(!fail_restore) wait_calls(&old_calls,atomic_load(&old_calls));
    } else {
        assert(old_closed && m.stream!=old_stream && m.open_id==target && switched==1);
        wait_calls(&new_calls,1);
    }
    assert(!atomic_load(&overlap));
    SDL_DestroyAudioStream(m.stream);SDL_Quit();return 0;
}
"""

def main():
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--cc',default=os.environ.get('CC','clang'))
    ap.add_argument('--source',type=Path,default=ROOT/'runtime/audio_mixer.c')
    ap.add_argument('--sdl',action='store_true',help='also exercise real SDL dummy-device callbacks')
    args=ap.parse_args()
    source=args.source.read_text(encoding='utf-8')
    start=source.index('static void output_switch(')
    end=source.index('static void output_worker(',start)
    with tempfile.TemporaryDirectory(prefix='totk-audio-switch-') as temp:
        folder=Path(temp);driver=folder/'check.c';exe=folder/'check.exe'
        driver.write_text(HARNESS.replace('PRODUCTION',source[start:end]),encoding='utf-8')
        subprocess.run([args.cc,'-std=c11','-O1','-Wall','-Wextra','-Wno-unused-function',str(driver),'-o',str(exe)],check=True)
        failed=[]
        variants=[('stub',exe)]
        if args.sdl:
            import shlex
            flags=shlex.split(subprocess.check_output(['pkg-config','--cflags','--libs','sdl3'],text=True))
            real=folder/'real.exe';real_driver=folder/'real.c'
            real_driver.write_text(REAL_HARNESS.replace('PRODUCTION',source[start:end]),encoding='utf-8')
            subprocess.run([args.cc,'-std=c11','-O1','-Wall','-Wextra',str(real_driver),*flags,'-o',str(real)],check=True)
            variants.append(('sdl',real))
        for variant,executable in variants:
            for case in ('success','open','pause','resume','restore'):
                r=subprocess.run([str(executable),case],timeout=10)
                print(variant,case,r.returncode,flush=True)
                if r.returncode:failed.append(variant+'/'+case)
        if failed:raise SystemExit('Failed cases: '+', '.join(failed))

if __name__=='__main__':main()
