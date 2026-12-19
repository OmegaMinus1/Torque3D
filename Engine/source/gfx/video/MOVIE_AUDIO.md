# Movie maker: sound in the movie (spec)

Status (2026-12-18): steps 1 to 5 done on Linux (Vulkan, OpenGL) and macOS (Metal, M5): the
loopback device, the movie clock, the mix on each captured frame, the WAV beside the movie, Vorbis
inside the `.ogv`, and the sync test within a frame (0.0 ms) on Vulkan, OpenGL and Metal, raster and
path traced. take003 rendered with sound on Vulkan and, path traced, on the M5 ("Results"). The movie maker now always renders path traced (16 samples a pixel unless asked otherwise) and gives the game's settings back at the end. Still to do: D3D12 (the
Windows session: the sync test and take003), and tests 4 and 5.

## Today

The movie maker records a take (a demo, F6) at full speed, then renders it (F8): the
demo replays with the path tracer, and `VideoCapture::stepTime()` moves game time by
exactly one frame (`1000 / fps` ms) each time a frame is captured. Time stands still
while a frame waits for its samples (1 to 2 s a frame on the M5).

Sound is switched off for the render: `movieMakerReplay()` sets the master volume to
0, because a sound playing on a real device in real time would stutter against a
clock that holds still. The movies have no sound.

## Goal

The movie's sound is the take's sound, in sync, as if it had been played at full
speed:

* every sound the replay plays (weapons, footsteps, impacts, ambience, water, music
  the level starts), positioned for the camera;
* no clicks, gaps or drift, however long each frame takes to render;
* the same on Linux, Windows and macOS, and on every renderer;
* inside the `.ogv` (Theora video + Vorbis audio), and as a WAV beside it;
* nothing changes for games that don't render movies.

## The idea: mix offline, one frame at a time

The engine uses OpenAL Soft 1.24.3 on every platform (`LoadOAL.cpp`: `libopenal.so`,
`@rpath/libopenal.1.24.3.dylib`, the Windows DLL). OpenAL Soft has
**ALC_SOFT_loopback**: a device with no speakers whose mixer runs only when asked,
with `alcRenderSamplesSOFT(device, buffer, samples)`. Everything else (sources,
buffers, 3D positioning, distance models, effects, streaming queues) works as on a
real device.

During a render the SFX system runs on a loopback device, and for each frame the
movie maker steps, it mixes exactly that frame's span of sound:

```
48000 Hz / 24 fps = 2000 samples a frame (30 fps: 1600; 60 fps: 800)
```

While a frame holds, nothing is mixed, so the sound holds with the picture. The mix
is driven by the movie's clock, not the wall clock, so 1.9 s a frame on the M5 and
0.3 s on the RTX 5060 give the same soundtrack.

## Design

### 1. A loopback SFX device

* `SFXALDevice` gets a loopback mode: `alcLoopbackOpenDeviceSOFT(NULL)`, then
  `alcCreateContext` with `ALC_FORMAT_CHANNELS_SOFT = ALC_STEREO_SOFT`,
  `ALC_FORMAT_TYPE_SOFT = ALC_FLOAT_SOFT`, `ALC_FREQUENCY = 48000`, HRTF off.
  Check with `alcIsRenderFormatSupportedSOFT`. Load the three entry points through
  `alcGetProcAddress`, as `sfxALDevice.cpp` already loads its extensions.
* The OpenAL provider lists it as a device of its own, `"Movie (loopback)"`, so it
  is picked with the existing `sfxCreateDevice(provider, device, ...)`. No new
  provider.
* `SFXALDevice::renderSamples(F32* out, U32 frames)` calls `alcRenderSamplesSOFT`.

### 2. Switching device for the render

* `movieMakerReplay()`, **before** `playDemo`: save the current device
  (`sfxGetDeviceInfo()`), delete it, and create the loopback device. Doing it before
  the replay connects means no live sources need moving. Menu music and GUI sounds
  stop with the old device.
* `movieMakerFinish()`: delete the loopback device and create the saved one again,
  as the Options dialog does when the device changes.
* The master volume is no longer set to 0. The mix uses
  `$pref::MovieMaker::audioVolume` (default 1) on the master channel, and the user's
  volume comes back at the end.
* If the loopback device can't be made (no extension, `-nosound`, the null
  provider), the render goes on silent as today, with one warning.

### 3. SFX on the movie's clock

The SFX system reads the wall clock in three places. During a render they must read
the movie clock:

| Where | Today | During a render |
|---|---|---|
| `SFXSystem::_update()`: the source, parameter and ambience update intervals | `Platform::getRealMilliseconds()` | the movie clock |
| `SFXSource::mPlayTimer` (fades, play position, when a play-once source ends) | `GenericTimeSource<RealMSTimer>` | a timer on the movie clock |
| `SFXSound::mPlayTimer`, `SFXController` delays | real / virtual ms | the movie clock |

The movie clock is a new `SFXSystem::getTimeMs()`: real milliseconds normally, and
during a render the sum of the steps given to `VideoCapture::stepTime()`. A timer
type `SFXClockTimer` reads it and replaces `RealMSTimer` in those timers. Outside a
render it reads real time, so nothing changes.

### 4. When to mix

The order inside one stepped frame:

1. `processTimeEvent()`: `stepTime()` gives `dt = 1000 / fps` ms. The sim advances,
   the demo's events arrive, and sounds start and move.
2. `SFX->_update()` runs (as today, after the sim) on the movie clock.
3. **New:** `MovieAudio::mixStep(dt)` renders the samples for `dt` into the audio
   queue: `round(total_ms * 48) - samples_so_far`, so fractional rates (23.976)
   don't drift.
4. The frame is captured and goes to the encoder.

Audio sample `n` covers movie time `n / 48000`; video frame `k` shows time `k / fps`.
A sound the sim starts during frame `k`'s step starts at the beginning of the mix
for that step: at most one frame (42 ms at 24 fps) early or late. That is under the
lip-sync tolerance (about 45 ms early, 125 ms late). `$pref::MovieMaker::audioOffsetMs`
moves the whole track if a constant shift is measured.

**As built:** the mix is pulled in `VideoCapture::capture()`, before each frame goes to the
encoder, not in a step of its own. A sound starts at whatever sample the loopback device has
mixed to when the sim plays it, so the track's timing is set by how far ahead of the pictures
the device is mixed, not by padding the output (padding moves only the first sound). The device
is mixed 1 frame ahead of the pictures (`1 + getLatencyFrames()`, the extra held back), because a
sound the sim starts during a step comes in at the step's start, the frame before the one that
shows it. `VideoFrameGrabber::getLatencyFrames()` is 0 for every grabber: OpenGL and Metal read the
back buffer at once, and Vulkan and D3D12, which copy it at the present after a capture and hand it
over at the next one, have no picture for the first capture, so every later picture still lands
at its own frame.

Two things make that hold the same on every backend, raster or path traced:

* The canvas asks for a frame before it draws, so the back buffer holds an earlier loop's picture.
  A path traced frame is held for its samples and drawn again meanwhile; a raster frame is not, and
  was read as drawn before its step. So the first loop after each step only draws
  (`VideoCapture::capture()`, `mStepDrawn`): every frame is read as drawn at its own time.
* Each capture is the next frame, one per step of game time. Frames used to be placed by the
  virtual clock, and `getMsPerFrame()` rounds 33.333 ms to steps of 33, 34 and 33 ms, so one frame
  in three repeated the one before and the sound was 0 or 1 frame off depending on the run. Placing
  by the clock is kept only for replaying a journal.

`$pref::MovieMaker::audioOffsetMs` adds to that (negative: earlier). At the end the device is
mixed out to the last picture, so the track is exactly as long as the video: the encoder finishes
its pictures first and says how many frames the video holds (`VideoEncoder::finishFrames()`; Theora
encodes on its own thread and adds the last frame again to mark the stream's end).

**Later, if needed:** split each step's mix at the sim's tick boundaries (32 ms), so
sounds start within a tick instead of within a frame.

### 5. Streaming sounds

Streamed sounds (music, long ambience) are fed to OpenAL's buffer queues by the SFX
thread pool, which polls in real time. A render uses at most one frame's worth of
sound per real frame (usually far less than real time), so the queues stay full.
To be safe, `mixStep` first calls a synchronous top-up: every playing streamed voice
has at least `dt + 100 ms` queued. If a stream still runs short, `mixStep` waits for
it (up to 2 s, then mixes and logs it). The take's time holds meanwhile, so the
wait shows up only in the render time.

### 6. Encoding

* **The `.ogv` (THEORA encoder):** `VideoEncoderTheora` gains a Vorbis stream
  (libvorbis from vcpkg; the engine now links `Vorbis::vorbisenc` too): 48 kHz stereo, VBR
  quality 0.6 (about 160 kb/s). The pages are interleaved by time as the Ogg spec
  requires: before writing a video page, write every audio page whose granule
  time is earlier. The Vorbis headers go after Theora's first header page.
  Encoding stays on the encoder's own thread. Audio comes in through
  `pushAudio(const F32*, U32 frames)`, queued like the bitmaps.
* **A WAV beside it, always:** `<movie>.wav`, 48 kHz stereo 16-bit (or float with
  `$pref::MovieMaker::audioFloat`). It needs no library, and it's what goes to an
  editor or to ffmpeg for YouTube.
* **The PNG encoder:** `<movie>/audio.wav` beside the frames. To an mp4:

```
ffmpeg -framerate 30 -i <movie>/%06d.png -i <movie>/audio.wav -c:v libx264 -crf 16 -pix_fmt yuv420p -c:a aac -b:a 256k -shortest movie.mp4
```
* `$pref::MovieMaker::audio` (default on) turns all of it off.

For YouTube, the README's ffmpeg line becomes:

```
ffmpeg -i take003_24fps.ogv -c:v libx264 -crf 16 -pix_fmt yuv420p -c:a aac -b:a 256k take003.mp4
```

### 7. What isn't in the movie

* GUI and menu sounds: the device switch happens before the replay, and the
  render hides every dialog.
* Sounds the player's client made only locally while recording and that aren't in
  the demo stream. The client plays everything the server sends, so weapons,
  footsteps and impacts are all in the demo stream. Purely client-side prediction
  sounds may differ slightly from what was heard live; acceptable.

## Script surface

| Name | Default | Meaning |
|---|---|---|
| `$pref::MovieMaker::audio` | `1` | Record sound into the movie |
| `$pref::MovieMaker::audioRate` | `48000` | Sample rate |
| `$pref::MovieMaker::audioVolume` | `1` | Master volume of the mix |
| `$pref::MovieMaker::audioQuality` | `0.6` | Vorbis VBR quality (-0.1 .. 1) |
| `$pref::MovieMaker::audioFloat` | `0` | 32-bit float WAV instead of 16-bit |
| `$pref::MovieMaker::audioOffsetMs` | `0` | Shift the track (+ later) |
| `getVideoCaptureAudioStats()` | | Samples mixed, peak level, stream waits |

The movie maker's log adds one line at the end: audio seconds, peak dB and the
number of stream waits.

## Files

* `sfx/openal/sfxALDevice.{h,cpp}`, `sfxALProvider` and `LoadOAL.{h,cpp}`: the
  loopback device, and the render entry points.
* `sfx/sfxSystem.{h,cpp}`, `sfxSource.h`, `sfxSound.cpp`, `sfxController.cpp`: the
  movie clock.
* `gfx/video/movieAudio.{h,cpp}` (new): the step mixer, sample accounting, WAV
  writer, stats.
* `gfx/video/videoCapture.{h,cpp}`: mix on each stepped frame; `pushAudio` to the
  encoder.
* `gfx/video/videoEncoderTheora.cpp`: the Vorbis stream and the interleaving.
* `gfx/video/videoEncoderPNG.cpp`: `audio.wav`.
* `core/clientServer/scripts/client/movieMaker.tscript`: the device switch in
  place of the mute, the prefs, and the log line.

## Tests

1. **Self-test, no rendering:** `movieAudioSelfTest()`, run from a script with the
   OpenAL provider loaded (no level, no GPU work), plays a 1 kHz sine source on the loopback device,
   mixes 48 frames at 24 fps with random hold times between them, and checks the WAV
   is exactly 96,000 samples a channel, the sine has no discontinuity at frame edges,
   and the level matches a straight 2 s mix.
2. **Sync:** a take that fires a weapon at a wall. Each shot's muzzle flash frame and
   its sound onset in the WAV must be within one frame. Render it at 4 and 64
   samples a frame: the two WAVs must be identical.
3. **take003** on Vulkan (RTX 5060), D3D12 and Metal (M5): the WAVs are identical or
   differ only within float rounding; the `.ogv` plays in VLC, mpv and the browser
   with sound in sync; ffmpeg converts it to mp4 without warnings.
4. **No change outside a render:** a level played with the patch sounds the same,
   and the SFX update counts per second are unchanged.
5. **Fallbacks:** `-nosound` or the null provider render silently with one warning;
   F8 mid-render keeps the frames and the sound so far, closed properly.

## Results (2026-12-18)

The sync take: Pacific, 30 fps, 10 s; a full-screen white flash and a 1 kHz click (`sfxPlayOnce`)
in the same call every 0.9 s, ten times (0.9 s is not a whole number of frames). Each click onset is
compared with its flash frame's time; raster and path traced (2 samples a frame), PNG and Theora
(decoded by ffmpeg).

| Backend | Runs | Flash frames vs click onsets | Track length |
| --- | --- | --- | --- |
| Vulkan, RTX 5060, Linux | raster PNG, path traced PNG twice, raster THEORA | all 10 at 0.0 ms in every run | PNG: WAV = the 299 frames, 9.967 s; THEORA: Theora = Vorbis = WAV, 10.000 s |
| OpenGL, RTX 5060, Linux | raster PNG three times, raster THEORA | all 10 at 0.0 ms in every run | PNG: 10.000 s; THEORA: Theora = Vorbis = WAV, 10.033 s |
| Metal, M5, macOS | raster PNG, path traced PNG twice, path traced THEORA | all 10 at 0.0 ms in every run | PNG: WAV = the frames (300, 299, 297); THEORA: Theora = Vorbis = WAV, 10.033 s |

Before the fixes the sound was 0 or 1 frame (33 ms) off from run to run (frames placed by the
virtual clock, see "As built"), and raster a frame earlier than path traced. 2 and 16 samples a
frame gave byte-identical WAVs. 0 Vulkan validation errors in every run.

**take003** (the published take, `$NetConnection::demoPredates "HairStrands WeatherState
AmbientLife"`, 24 fps THEORA; Vulkan with ray traced lighting, made before every movie was path traced; the M5
path traced at 16 samples):

| Backend | Size | Lengths | Rendered in |
| --- | --- | --- | --- |
| Vulkan, RTX 5060, Linux | 1856x1056 | Theora = Vorbis = WAV = 166.417 s (3994 frames) | 2 min 57 s |
| Metal, M5, macOS, path traced 16 samples | 1600x912 | Theora = Vorbis = WAV = 166.458 s (3994 frames drawn, 3995 in the Theora stream) | 138 min 21 s (2.08 s a frame) |

Vorbis 48 kHz stereo, peak -10.6 dB. The M5 WAV (31,960,044 bytes) is one frame (2000 samples) longer than the Vulkan one (31,952,044) at the end, the Theora stream's repeated last frame; the two sound tracks line up from the first sample (best match at an offset of 0). The weapon
switches at 93.1 s and 97.5 s sound on the frame the new weapon appears (within one frame). ffmpeg
converts the `.ogv` to mp4 with one warning, "keyframe not correctly marked", which the Theora
movies made before the sound also give.

**F8 mid-render** (part of test 5): the frames and the sound so far are kept and closed (the WAV as long as the
frames), and the game's settings come back. Leaving the level after it crashed now and then ("double free or
corruption"): a terrain block stayed on the zoning signal after it was deleted (fixed in `terrData.cpp`); 8 runs
out of 8 clean since, with glibc's malloc checks.

Not done yet: D3D12 (the sync test and take003, in the Windows session); test 4, and test 5's `-nosound` and
null provider fallbacks.

Left as they are:

* ffmpeg's "keyframe not correctly marked" converting the `.ogv`: the Theora movies made before the sound give it
  too. Its granule positions are right (keyframes every 64 frames, shift 6, frames 1 to the last in order).
* Theora encodes on its own thread and adds the last frame again to mark the stream's end; encoding it once
  instead crashed at the end of take003 twice in three runs (before the terrain fix, so perhaps not its fault).
  The sound is mixed to the frame count the encoder reports, whichever it is.
* A replay can start a few frames apart from run to run on this branch (5 frames in one test); the fix that
  starts every replay on the same tick is on another branch.

## Order of work

1. The loopback device and `renderSamples`, with the self-test (WAV only).
2. The movie clock in the SFX system.
3. Device switch and step mixing in the movie maker; WAV beside the movie.
4. Vorbis inside the `.ogv`.
5. Sync test, then take003 on all three platforms.

## Risks

* **Old takes:** takes recorded before the sound existed play the same. Sound comes
  only from what the replay plays.
* **Device switch on Windows:** some drivers take a moment to reopen. The switch is
  before the replay starts and after it ends, so it costs a second, not sync.
* **Very loud mixes clip in 16-bit:** the stats line reports the peak, and the float
  WAV keeps the full range.
