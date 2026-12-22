# audiod · microphone array lab

Use this prototype to hear what each beam picks up, choose the direction that
said a wake word and replay exactly the same microphone data after a DSP change.
All capture, tracking, keyword matching and beamforming run in one native
process on the machine that has the microphones. A browser opens a saved
report offline. Closing the browser has no effect on the audio pipeline.

This is an experimental tool. LibreEcho already has a playback service named
`libreecho-audiod`. Keep it running. This binary has its own path and private
socket and does not replace any installed service. Production daemon changes
belong in LibreEcho-UI.

## Listen to a simulated room

From this directory, build with a C11 compiler, make and Python 3. The scene
generator and tests also need NumPy. The executable itself needs only libc
and libm on a little-endian system.

```sh
make
python3 -B scene.py build/tones --audiod build/audiod
make test
```

Open `build/tones/replay/index.html`. For a speech example on macOS with
Samantha, Daniel, Karen and ffmpeg available, run the following command.

```sh
python3 -B scene.py build/speech --speech --audiod build/audiod
```

Use a fresh output directory each time. The speech example writes synthesised
voices to temporary files. To supply your own mono 16 kHz PCM16 recordings,
replace `--speech` with `--voices DIR` containing `wake.wav`, `target.wav`,
`tv.wav` and `other.wav`.

1. Open `build/speech/replay/index.html`. Press **Next wake** to see which
   direction won. The voice asking about lights and a timer starts at 316°
   and moves clockwise across 0° to 24°. The forecast is already playing.
2. Drag over about 3.3–7.2 seconds and enable **Loop**. Switch between **Array
   mix**, **Delay & sum**, **Beam only** and **Wake target** while playing.
   The last two let you hear the extra suppression and any speech distortion
   from the post-filter.
3. Audition each **Source** and try **Raw mic**. In the reference speech run,
   sources 1, 2 and 3 correspond to the forecast, the wake speaker and the
   visitor, respectively. The numbers are reusable tracking slots. Each
   output can contain other sounds arriving from the same direction.
4. Compare 500 Hz and 2 kHz. Point at the polar plot for gain in dB. The solid
   contour uses the actual linear weights at the selected frequency, before
   the nonlinear filter. The dashed curve is the delay-and-sum reference.
   The blue spokes and timeline show relative evidence for direction.
   The model assumes ideal far-field waves and the configured geometry.
5. Double-click the timeline to clear the selection. **Save WAV** or **Save
   selection** exports the active channel, including individual raw mics.

The generator prints scale-invariant signal-to-distortion ratio (SI-SDR)
against the clean moving voice for the same 3.30–7.20 s interval. Higher is
better. It also saves known angles in `truth.json`. This is a repeatable
algorithm check in an idealised room. It uses the same wake utterance as the
template and in the mixture. Test independent utterances, acoustic reflections,
music and false wakes on real recordings before drawing conclusions about
wake accuracy or room performance.

## Signal path

```mermaid
flowchart LR
  T["tinycap or saved raw"] --> A["Map lanes and apply gains"]
  A --> M["Mic average"]
  A --> F["32 ms FFT every 16 ms"]
  F --> D["Phase votes at 5° intervals"]
  D --> R["Track up to three directions"]
  R --> B["Steer beams and attenuate rivals"]
  F --> B
  B --> W["Match keyword per beam"]
  W --> L["Lock one track ID"]
  E["Optional timed wake marker"] --> L
  B --> P["Soft spectral mask per source"]
  L --> S["Select focused audio"]
  P --> S
  M --> U["Private stream before lock"]
  S --> U
  P --> V["Recording and offline report"]
  S --> V
  T --> V
```

- **Direction** uses coherent bins between 500 Hz and 4 kHz. Circular
  distance keeps a track continuous across north. Peaks closer than about
  40° are difficult to resolve. Sources that cross can swap identities.
- **Interference** is tracked even before wake. Each beam uses loaded
  minimum-variance weights for the other active directions and limits noise
  amplification. A soft mask compares the measured wavefront against each
  direction per frequency bin. There is no semantic TV classifier or playback
  echo cancellation. A TV saying the word can win.
- **Wake** compares 18 spectral bands against an isolated word with dynamic
  time warping. The default similarity threshold is 0.82 with a 0.035 margin
  over the runner-up. Adjust with `--threshold`. This is an acoustic template
  experiment. It provides no identity or authentication guarantee.
- **Lock** follows the chosen track through short pauses. It expires after
  about 2.25 seconds of missed direction updates. A stronger competing peak
  alone cannot take the lock. A new accepted wake can change it. Without a
  keyword or a marker, the individual source outputs still work.

## Record and replay

**Hardware prerequisites.** Use the LibreEcho build of `/sbin/tinycap` with its
raw stdout mode, a configured capture mixer and exclusive access to the
capture PCM. Stock `micd` may already own it. This tool never reconfigures
the mixer or stops other services. Do not run two capture owners. Leave
the privacy latch and playback status service available. The following
examples are for an authorised hardware session with those prerequisites met.

```sh
mkdir -p sessions
./audiod record --seconds 8 --out sessions/first
```

Open `sessions/first/index.html`, choose a clean mic or source and select one
isolated wake word of roughly 0.25–2 seconds. Save that selection as
`word.wav`. Keep the next recording independent of the enrolment clip.

```sh
./audiod record --seconds 10 --keyword word.wav --out sessions/second
./audiod replay --raw sessions/second/capture.raw --array sessions/second/array.txt \
  --keyword word.wav --out sessions/reprocessed
```

To evaluate a detector separately, replace `--keyword word.wav` in replay
with `--wake 1.95` for a known wake end in seconds. This estimates the
direction from recent activity relative to the preceding background.
`--wake 1.95:315` selects a nearby active track using a supplied bearing.
Markers apply at the first output hop at or after the time supplied. Supply
them in increasing order, at least one hop apart, before the last hop starts.

The default profile assumes lanes 0–5 at 150°, 210°, 270°, 330°, 30° and
90° on a 36 mm radius ring, with lane 6 at the centre. The
[porting guide](../../docs/porting/README.md#microphones) describes the
Radar measurement. **The Dot lane order, orientation and radius still need
measurement.** In live mode the default profile reads Q14 gains from
`/proc/idme/miccal.N` when available and otherwise uses unity. Pass
`--array FILE` to override the entire profile. Each of 3–7 distinct rows
contains a zero-based lane (0–8), x in mm right, y in mm forward and a linear
gain. Angles increase clockwise from forward. Replay with the saved array
to reproduce calibration.

| File | Contents |
| --- | --- |
| `capture.raw` | All nine interleaved S24_3LE lanes at 16 kHz. The decoder uses the high 16 bits of each three-byte word. |
| `array.txt` | Effective lane order, coordinates and gains |
| `mix.wav` | Average of the calibrated channels |
| `source-1.wav` … `source-3.wav` | Filtered output for each tracking slot |
| `delay-sum.wav`, `beam.wav`, `target.wav` | Reference, adaptive and post-filtered target, silent without lock |
| `analysis.json` | Per-hop tracks, wake type, zero-based lock slot or −1, base64 direction votes and modelled gain |
| `index.html` | Self-contained viewer with all selected microphone channels and derived audio embedded |

Gain bytes have shape `[3 slots][5 bands][72 bearings]` in row-major order.
Decode as `byte / 2 - 32` dB. Ignore slots with negative bearing. Wake codes
are 0 for none, 1 for a marker and 2 for a template match.

Capture is limited to 1–30 seconds. Keep all session files private, including
the HTML. Budget roughly 1.4 MB of storage per second for the full seven-mic
report. A 30 s capture buffers roughly 23 MB in RAM before export. Use a
fresh directory on storage with enough space. Ctrl-C during acquisition,
short reads ending in EOF, mute or loss of mute status abort the recording
before export. Capture checks the hardware privacy state and the compact
`audio.sock` status reply before launching the child and after each read.

## Serve live audio without recording

```sh
mkdir -m 700 sessions/private
./audiod serve --socket sessions/private/mic.sock --keyword word.wav
```

The foreground service accepts one client at a time from its owner-only
directory. It starts capture on the exact compact LibreEcho
[`stream_mono` request](https://github.com/aslater3/LibreEcho-UI/blob/4f4026689c78df305fc32c9a67ac84bd551c3f40/src/adapter/waked.c#L196-L237)
followed by a newline.

```json
{"v":1,"id":1,"cmd":"stream_mono","args":{}}
```

After a successful JSON header the client receives headerless 16 kHz mono
PCM16LE. The calibrated mix plays until lock, then the focused output takes
over on the same sample clock. Mute, lost status, client disconnect, blocked
output or capture failure terminates that stream. Reconnecting starts fresh.
No recording is written. Use Ctrl-C to stop. This implements only the mono
stream request. It has no subscription to a running `waked` and does not
implement the full stock microphone API.

## Build and validation

`make test` runs `python3 -B -m unittest tools.test_audiod -v` from the
repository root. It uses a fake tinycap, a temporary Unix status socket and
generated wavefronts. No microphone access is needed. For a standalone
32-bit ARM Linux build with Zig 0.14.1 on the host, use the following command.

```sh
make DIR=build/arm CC="zig cc -target arm-linux-musleabihf -mcpu=cortex_a53 -static"
```

Before a device trial, verify the mixer and lane map. Record isolated taps
and speech from known angles, then a stationary TV plus a moving talker.
Compare independent wake clips, misses, false triggers, circular bearing error,
leakage, speech quality, CPU and dropped periods. Test physical and software
mute during capture and streaming. Measure playback echo separately before
using this path for full-duplex conversations.
