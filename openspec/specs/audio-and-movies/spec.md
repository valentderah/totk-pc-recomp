# audio-and-movies Specification

## Purpose
The game's sound and pre-rendered movies on the host: the audren:u audio renderer service and its render thread, the
mixer (voice decoding, effects, sinks, stereo and 5.1 output, volumes and sound categories), the SDL output device and
its pacing, the IAudioDevice service, the hardware Opus decoder, the VP9 movie decoder and the movies' shape
(`movie_aspect`). The settings file and the live or restart status of keys are `settings`'s; the Sound tab of the menu
is `settings-ui`'s; `output_res` is `image-quality`'s and the 16:9 fallback at a shape without a UI layout is
`display`'s; the patch-file format is `recompiler`'s; RomFS and zstd file access is `host-runtime`'s; the fatal path
(its log lines, the wait for the loading window and exit code 70), the `--probe-movie` mode and the log file are
`diagnostics`'.

## Requirements

### Requirement: Renderer output rate
The audren:u service SHALL stop the process through the fatal path (`diagnostics`) when GetWorkBufferSize or OpenAudioRenderer is called with an output rate other than 48000 or 32000 Hz.

#### Scenario: Work buffer size at 44100 Hz
- **WHEN** the game asks GetWorkBufferSize for a 44100 Hz renderer
- **THEN** the log has the `ipc request from ...` backtrace lines and then `FATAL: audren: GetWorkBufferSize: unsupported output rate`, and the process stops through the fatal path

#### Scenario: Open at 44100 Hz
- **WHEN** the game calls OpenAudioRenderer with a 44100 Hz rate without asking the work buffer size first
- **THEN** the log has `FATAL: audren: unsupported output rate` after the backtrace lines

#### Scenario: Supported renderer
- **WHEN** the game opens a renderer at 48000 Hz with 240 samples per frame
- **THEN** the log has `audren: renderer open 48000 Hz x240, ...` and a render thread starts

### Requirement: Renderer counts
OpenAudioRenderer SHALL stop the process through the fatal path when the sample count is outside 1..4800, the voice count outside 1..1024, the sink count outside 1..256, the effect count outside 0..4096 or the submix count outside 0..255.

#### Scenario: Too many voices
- **WHEN** the game opens a renderer with 2000 voices
- **THEN** the log has the backtrace lines and then `FATAL: audren: renderer counts`

### Requirement: Mixer frame and buffer limits
When a renderer passes the audren:u checks but has more than 1024 samples per frame or a mix buffer count outside 1..512, the mixer SHALL stop the process through the fatal path with a message that has no `audren:` prefix and no backtrace.

#### Scenario: 2048 samples per frame
- **WHEN** the game opens a 48000 Hz renderer with 2048 samples per frame
- **THEN** the log has `FATAL: audio mixer frame / buffer count` with no `ipc request from` line before it

### Requirement: Update input checks
The audren:u service SHALL stop the process through the fatal path when a RequestUpdate input has a section size that does not match the renderer's counts or sections that do not add up to the input's stated total.

#### Scenario: Wrong voice section
- **WHEN** an update's voice section is not the voice count times the voice record size of its revision
- **THEN** the log has `FATAL: audren: voice section size` after the backtrace lines

### Requirement: Render ticks on the host clock
While no output device paces it (TOTK_AUDIO=none, no device opened, the renderer stopped, a device that has not asked for audio yet, or one that took nothing for the larger of four periods and 50 ms), the render thread SHALL run one tick per sample_count / sample_rate seconds of the host clock.

#### Scenario: No audio device
- **WHEN** the game runs with TOTK_AUDIO=none and a 48000 Hz renderer of 240 samples
- **THEN** the render thread's next deadline advances by 5 ms per tick and the renderer's event is signalled after each tick

#### Scenario: Far behind the clock
- **WHEN** the timer falls more than 100 ms behind (a debugger break)
- **THEN** it restarts from the present time instead of rendering the missed frames back to back

### Requirement: Device-paced rendering
While an output device plays and takes audio, the render thread SHALL render the next frame only when the output ring holds less than the target, the larger of the prefill and two device periods and at most half the ring.

#### Scenario: Device with 1024-frame periods
- **GIVEN** a Windows build, a 48000 Hz renderer of 240 samples, a device that pulls 1024 frames per period and the default prefill
- **WHEN** the game plays
- **THEN** a frame is rendered only while the ring holds fewer than 2048 frames
- **AND** the log has `audio: SDL device '<name>' opened, ...` ending in `the device paces rendering at 42.7 ms queued`

### Requirement: Spacing of device-paced frames on Linux
In a Linux build, the render thread SHALL keep device-paced render frames at least 4/5 of a frame apart, while other builds render them with no minimum gap.

#### Scenario: Device pulls a whole period
- **WHEN** a Linux device takes a 1024-frame period and the ring drops below its target with a 48000 Hz renderer of 240 samples
- **THEN** the frames that refill it start at least 4 ms apart

### Requirement: Stopped voices give back their buffers
When the game stops a voice that is not stopped, the renderer SHALL, at its next render frame while it runs, count each queued wave buffer as consumed, drop the buffers not yet sent to the voice and set its played sample count to 0.

#### Scenario: Stop with buffers queued
- **GIVEN** a voice playing with three wave buffers queued
- **WHEN** an update sets its play state to stopped
- **THEN** after the next render frame the voice's consumed count has grown by three and its played sample count is 0

### Requirement: Empty wave buffers
The renderer SHALL count a wave buffer without samples (no address, no size or an empty range) as played when the voice reaches it, unless it loops endlessly.

#### Scenario: Empty last buffer of a stream
- **WHEN** a playing voice reaches an empty buffer with buffers queued behind it
- **THEN** that buffer is given back as consumed and the next buffer plays in the same frame

### Requirement: Voice decoding
The mixer SHALL decode voices in PCM8, PCM16, PCM24, PCM32, float and mono DSP-ADPCM (a DSP-ADPCM voice of more channels plays silence), resampled linearly by the voice's sample rate times its pitch.

#### Scenario: ADPCM voice at another rate
- **WHEN** a mono DSP-ADPCM voice at 32000 Hz with pitch 1 plays into a 48000 Hz renderer
- **THEN** the mixer decodes it with the voice's coefficient table and reads 2 source samples for each 3 output samples

### Requirement: Voices of unsupported channel counts
The mixer SHALL leave out a voice whose channel count is outside 1..6 and log `audio: voice channel count unsupported (<n>)` once per renderer.

#### Scenario: Eight-channel voice
- **WHEN** a voice has 8 channels
- **THEN** it is not mixed and the log has `audio: voice channel count unsupported (8)` once

### Requirement: Mix effects
The mixer SHALL run each mix's effects in the order the game gives them, for the types buffer mix, auxiliary send and return, delay, reverb, 3D reverb, biquad filter, limiter, capture and compressor, and pass over an enabled effect of any other type with one log line per type below 32.

#### Scenario: Disabled effect
- **WHEN** a delay effect is disabled in an update
- **THEN** its input buffers are copied to its output buffers unchanged

#### Scenario: Unknown effect type
- **WHEN** an enabled effect of type 10 is in a mix
- **THEN** the log has `audio: effect type 10 not implemented` once and the effect does nothing

### Requirement: Output channels
The runtime SHALL decide the output channels once per run: 2 for TOTK_AUDIO_CHANNELS=stereo (the default) or with TOTK_AUDIO=none or TOTK_AUDIO_OFF, 6 for `5.1`, and for any other value 6 when the chosen playback device has at least six channels and 2 otherwise.

#### Scenario: Auto on a 7.1 speaker setup
- **WHEN** the game starts with TOTK_AUDIO_CHANNELS=auto and the default device has eight channels
- **THEN** the log has `audio: TOTK_AUDIO_CHANNELS=auto: device '<name>' has 8 channels, output 5.1`

#### Scenario: Default
- **WHEN** TOTK_AUDIO_CHANNELS is unset
- **THEN** the output is stereo

### Requirement: Channel count reported to the game
The IAudioDevice service SHALL answer GetActiveChannelCount with the output channel count decided for the run.

#### Scenario: 5.1 output
- **WHEN** TOTK_AUDIO_CHANNELS=5.1 and the game calls GetActiveChannelCount
- **THEN** the answer is 6

### Requirement: Stereo downmix
When the device sink has six inputs and the output is stereo, the mixer SHALL fold the 5.1 mix to stereo without the LFE channel, with the sink's downmix coefficients when the game enables them and 1, 0.7071 and 0.7071 for front, centre and surround otherwise.

#### Scenario: Centre channel only
- **WHEN** a six-input sink carries a signal on the centre channel alone and downmix coefficients are not enabled
- **THEN** left and right each get 0.7071 times that signal

#### Scenario: LFE only
- **WHEN** the signal is on the LFE channel alone
- **THEN** the stereo output is silent

### Requirement: Output gain
The mixer SHALL scale the device sink by TOTK_VOLUME (percent, clamped to 0..100, read again when the settings change), the volume the game sets through IAudioDevice and the final mix's volume.

#### Scenario: Half volume
- **WHEN** `volume` changes from 100 to 50 while the game plays
- **THEN** the output samples are half as large from the next render frame on

### Requirement: Output clipping
The mixer SHALL clip each output sample to -1..1 after the gains.

#### Scenario: Loud mix
- **WHEN** the mixed signal reaches 1.5 after the gains
- **THEN** the output sample is 1

### Requirement: Category volumes
While TOTK_VOLUME_MUSIC, TOTK_VOLUME_SFX or TOTK_VOLUME_VOICE is below 100, the mixer SHALL scale each voice by the volume of its category (music, effects or voices), learned from the sound files, banks and Opus packets the game loads, and treat a voice it cannot place as an effect.

#### Scenario: Music off
- **WHEN** volume_music is 0 and the game plays a background music stream loaded after the change
- **THEN** the stream is silent while effects and voices keep their volume

#### Scenario: All at 100
- **WHEN** the three category volumes are 100
- **THEN** no sound is classified and the log has no `audio: categories over the last minute: ...` line

### Requirement: Mixing without a device
With TOTK_AUDIO=none, or TOTK_AUDIO_OFF set to any value, the runtime SHALL mix the game's audio without opening an audio device and log `audio: TOTK_AUDIO=none: mixing without a device`.

#### Scenario: Silent run
- **WHEN** a test run starts with TOTK_AUDIO=none
- **THEN** the log has `audio: TOTK_AUDIO=none: mixing without a device` and no `audio: SDL device ...` line

### Requirement: Output start failures
When SDL audio cannot start, no output device opens, or the opened device does not start, the runtime SHALL go on mixing without sound and log an `audio:` line with SDL's reason.

#### Scenario: No playback device
- **WHEN** SDL can open no playback device
- **THEN** the log has `audio: no output device (<reason>): mixing without sound` and the game keeps running

### Requirement: Output prefill
The output SHALL start playing only once the ring holds the prefill, TOTK_AUDIO_PREFILL_MS divided by 5 and rounded up, in render frames (at least the device's request, at most the ring), at start, after each underrun, after a renderer stop and after a device switch.

#### Scenario: Rounding
- **WHEN** TOTK_AUDIO_PREFILL_MS=12 with a 48000 Hz renderer of 240 samples
- **THEN** the output waits for 3 render frames, 15 ms of audio

#### Scenario: Other frame length
- **WHEN** TOTK_AUDIO_PREFILL_MS=20 with a 32000 Hz renderer of 240 samples
- **THEN** the output waits for 4 render frames, 30 ms of audio

### Requirement: Prefill default
Without a TOTK_AUDIO_PREFILL_MS value, or with one that is not a number from 0 to 500, the prefill SHALL be 20 ms in Windows builds and 60 ms in Linux builds, and a value it cannot use is logged.

#### Scenario: Value out of range
- **WHEN** the game starts with TOTK_AUDIO_PREFILL_MS=900 on Windows
- **THEN** the log has `audio: TOTK_AUDIO_PREFILL_MS=900 is not 0..500 ms: using 20`

#### Scenario: Linux default
- **WHEN** a Linux build starts without TOTK_AUDIO_PREFILL_MS and with a device
- **THEN** the log's `audio: SDL device ...` line has `prefill 60 ms`

### Requirement: Underrun handling
When the output ring holds less than the device asks for, the output SHALL play the missing frames as silence, count an underrun and the missing frames, and wait for the prefill again before playing.

#### Scenario: Render thread late
- **WHEN** the device asks for 480 frames and the ring holds 200
- **THEN** 200 frames play followed by 280 frames of silence, and the next audio plays after the prefill has queued up

### Requirement: Catch-up after a device stall
The output SHALL skip the oldest queued audio when the ring holds more than the larger of the output target and the prefill, plus the device's request, plus 40 ms, keeping that larger value plus the request.

#### Scenario: Device resumes
- **WHEN** the device resumes with 300 ms of audio queued and a target of 40 ms
- **THEN** the oldest audio is skipped down to the target plus the request, and the skipped frames are counted

### Requirement: Renderer stop drops queued audio
When the game stops the audio renderer, the output SHALL drop the audio queued before the stop and play silence until the renderer starts again.

#### Scenario: Stop while audio is queued
- **WHEN** the game stops the renderer with 50 ms of audio in the ring
- **THEN** the device's next request plays silence instead of those 50 ms

### Requirement: Choosing the output device
At start the runtime SHALL play on the playback device whose SDL name equals TOTK_AUDIO_DEVICE, or on the system default for an unset, empty or `default` value or a device that is not connected.

#### Scenario: Named device unplugged
- **GIVEN** TOTK_AUDIO_DEVICE names a headset that is not connected
- **WHEN** the game starts
- **THEN** the log has `audio: TOTK_AUDIO_DEVICE '<name>' is not connected: the system default plays` and the default device plays

### Requirement: Following the output device
Once a device opened and a device name has been set, the runtime SHALL check TOTK_AUDIO_DEVICE and the connected devices once a second and at each settings change, and move the output to the device the setting now resolves to.

#### Scenario: Device plugged in again
- **GIVEN** TOTK_AUDIO_DEVICE names a headset that was not connected at start
- **WHEN** that headset is connected while the game runs
- **THEN** at the next check, at most one second later, the log has `audio: SDL device '<name>' switched to, ...` and the headset plays

### Requirement: Sink dump
With TOTK_AUDIO_DUMP=<path>, the mixer SHALL write the device sink's front pair after the gains and before clipping as raw interleaved float32 stereo to that file.

#### Scenario: Dump on a 5.1 output
- **WHEN** the game runs with TOTK_AUDIO_DUMP set and 5.1 output
- **THEN** the file holds the front left and right channels only, two float32 values per frame

### Requirement: Sink dump burst count
While TOTK_AUDIO_DUMP writes, the mixer SHALL log once at least 5 s have passed since the last such line the render frames dumped and how many were rendered less than 1 ms after the previous one.

#### Scenario: Dump running
- **WHEN** the game plays for 10 s with TOTK_AUDIO_DUMP set
- **THEN** the log has `audio: dump: <n> frames in <s> s, <m> rendered under 1 ms after the previous` lines

### Requirement: Audio level trace
With TOTK_TRACE=audio, the mixer SHALL log per 5 s of output a level line with RMS and peak, frames written, underruns, overruns, missing frames, the queued ms and the skipped frames.

#### Scenario: Trace on
- **WHEN** the game plays sound with TOTK_TRACE=audio
- **THEN** the log has an `audio: level rms ...` line per 5 s of output

### Requirement: First sound trace
With TOTK_TRACE=audio, the mixer SHALL log the render frame count at the first output frame that is not silent, once per renderer.

#### Scenario: First sound
- **WHEN** the game starts with TOTK_TRACE=audio and plays its first sound
- **THEN** the log has `audio: first nonzero output after <n> frames` once

### Requirement: Opus decoder formats
The host Opus decoder SHALL accept 48000, 24000, 16000, 12000 and 8000 Hz with one or two channels, answering any other format with a work buffer size of 0 and an initialisation result of 0x1fcd1.

#### Scenario: Unsupported rate
- **WHEN** the game asks the work buffer size for 44100 Hz stereo
- **THEN** the answer is 0

#### Scenario: Supported format
- **WHEN** the game initialises a decoder for 48000 Hz stereo with a work buffer of at least 0x9000 bytes
- **THEN** the result is 0 and the decoder state lives in libopus on the host

### Requirement: Opus packet decoding
The host Opus decoder SHALL decode the packet that follows Nintendo's 8-byte big-endian header (payload size, final range) with libopus, answering 0x1fcd1 for an input shorter than 8 bytes, a payload past the input's end, a missing argument pointer or a libopus error.

#### Scenario: Corrupt packet
- **WHEN** libopus rejects a packet
- **THEN** the log has `nn::codec: opus_decode: <reason>` and the call returns 0x1fcd1

#### Scenario: Short input
- **WHEN** the input is 6 bytes long
- **THEN** the call returns 0x1fcd1

### Requirement: Opus final range mismatch kept
When a packet's header range is nonzero and differs from libopus's final range, the host Opus decoder SHALL return the decoded samples and log the mismatch once per run.

#### Scenario: Range mismatch
- **WHEN** a packet's header range is nonzero and differs from libopus's final range
- **THEN** the decoded samples are returned and the log has `nn::codec: Opus final range <a> != stream <b> (logged once)` once for the run

### Requirement: Audio drain fix set
The switch TOTK_AUDIO_DRAIN_FIX (default 1, read at start) SHALL switch the patch set audiodrain on 1.1.0, 1.2.1 and 1.4.3, which sends the game's audio thread back to its command ring after each list.

#### Scenario: Fix off
- **WHEN** a 1.4.3 build starts with TOTK_AUDIO_DRAIN_FIX=0
- **THEN** the log's `patches: ...` line has `audiodrain off`

#### Scenario: Default
- **WHEN** a 1.2.1 build starts without TOTK_AUDIO_DRAIN_FIX
- **THEN** the log's `patches: ...` line has `audiodrain on`

### Requirement: Movies decoded on the host
The runtime SHALL decode the movies of a VP9 movie::Decoder in buffer mode on the host with libvpx, on a worker thread of its own per decoder, and leave any other decoder type or mode, and every decoder when TOTK_MOVIE_HOST=0, to the game's movie library.

#### Scenario: Movie starts
- **WHEN** the game constructs a VP9 buffer-mode decoder
- **THEN** the log has `movie: VP9 decoder <address> on the host (libvpx <version>), output format <n>`

#### Scenario: Host decoder off
- **WHEN** the game constructs a decoder with TOTK_MOVIE_HOST=0
- **THEN** the log has `movie: decoder type <t> mode <m> format <f> left to the library (TOTK_MOVIE_HOST=0)`

### Requirement: Movie configuration checks
The host movie decoder SHALL answer Configure with status 0x2001 (unsupported) for an output format other than packed NV12 (4), a mime other than VP9, or a width or height that is not positive, is odd, or is above 8192.

#### Scenario: Other output format
- **WHEN** a host decoder created for output format 2 is configured
- **THEN** Configure returns 0x2001 and the log has `movie: output format 2 not implemented on the host (NV12 = 4 only)`

### Requirement: Movie pacing
Unless TOTK_MOVIE_PACE=0, the host movie decoder SHALL hand a decoded frame to the game at its presentation time counted from the first frame, at most one frame per present, dropping a frame more than 1.5 frame periods late when the next one is due too.

#### Scenario: Game at 60 fps
- **WHEN** a 30 fps movie plays while the game presents exactly every 1/60 s of the movie clock
- **THEN** a new movie frame is handed over at every second present and none is dropped

#### Scenario: Game at 15 fps
- **WHEN** the game presents every 1/15 s during a 30 fps movie
- **THEN** frames more than 1.5 periods late are dropped, and the decoder's stop or destruction log line counts them as `dropped to keep time`

#### Scenario: Pacing off
- **WHEN** TOTK_MOVIE_PACE=0
- **THEN** every decoded frame is handed over at the next present

### Requirement: Movie shape on other screen shapes
When a movie starts on a game resolution in effect whose shape differs from the movie's by more than 1 percent and `movie_aspect` is not `stretch`, the host movie decoder SHALL shrink the picture inside each decoded frame and fill the rest with black, so the game's full-canvas stretch shows the movie in its own shape.

#### Scenario: Ultrawide output
- **WHEN** a 1920x1080 movie starts with a 2560x1080 game resolution and `movie_aspect = keep`
- **THEN** the log has `movie: 1920x1080 picture kept in shape on the 2560x1080 output (1440x1080 inside the frame)` and the picture fills the middle of the frame with black at the left and right

#### Scenario: Stretch
- **WHEN** `movie_aspect = stretch`
- **THEN** the decoded frames are copied whole and the game stretches them over the output

#### Scenario: Shape without a UI layout
- **WHEN** `output_res = 2560x1080` but the game draws 1920x1080 because no layout folder serves that shape (`display`)
- **THEN** the movie frames are copied whole

### Requirement: Movie decode errors
When a VP9 frame fails to decode, the host movie decoder SHALL set its last error, signal the game's error event and go on with the next input, logging the first four errors of the decoder.

#### Scenario: Corrupt frame
- **WHEN** libvpx rejects a frame of a playing movie
- **THEN** the log has `movie: VP9 decode error on a <n>-byte frame at <t> us: <detail>` and GetLastError returns 0x1000

## Open Questions
- totk.ini.example says `audio_prefill_ms = 20`, while runtime/audio_mixer.c `PREFILL_DEFAULT_MS` is 60 in Linux builds; should the example name the Linux default?
- runtime/audio_mixer.c `audio_device_handler` never signals the device-change events, while `output_worker` moves the output to another device while the game runs (TOTK_AUDIO_DEVICE, a device unplugged); is it intended that the game is never told (the channel count stays the one decided at start)?
- TOTK_AUDIO_DUMP writes only the front pair as stereo (runtime/audio_mixer.c `sink_dump`, `raw` in `audio_mixer_render`) even with 5.1 output; is a dump of all six channels wanted for 5.1 checks?
- TOTK_AUDIO_DUMP is read by runtime/audio_mixer.c `sink_dump` but is missing from the `known[]` list of runtime/cfg.c and from docs/settings.md and totk.ini.example; is it meant to stay an undocumented diagnostic variable (an ini key logs as unknown)?
- docs/settings.md (`audio_drain_fix`) says the game's guard that switches sound off has not been read in a run and that the Windows burst pacing (`gap_ns = 0` in runtime/audren.c `render_thread`) was read from the code, not measured; both remain unverified.
- runtime/audren.c `renderer_new` accepts up to 4800 samples per frame, but runtime/audio_mixer.c `audio_mixer_open` stops at more than 1024 (`MAX_FRAME`), and only the latter checks the mix buffer count; is one limit in one place intended?
