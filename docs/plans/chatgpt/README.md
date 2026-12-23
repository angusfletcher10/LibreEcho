# Standalone voice assistant for the Echo Dot

The goal is a natural multi-turn conversation on a second-generation Echo Dot
with the browser closed. The Dot runs the assistant. OpenAI provides the
speech and language models over the internet. Only the optional Home
Assistant integration requires a home server.

**First milestone** — Say “Alexa” and continue speaking without pausing.
The same `libreecho-agentd` that owns the wake must receive the beginning of
the command and keep listening in the speaker's direction. Mute the Dot
mid-sentence. No audio from that turn may reappear after unmute.

## Implementation order

| Phase | Deliverable | How we check it |
| --- | --- | --- |
| 1. Audio and sessions | C++ session loop in `agentd`, wake or Action, directional pre-roll, live audio, mute and ring feedback. Everything stays local. | Check the first sample, history-to-live handoff, silent frames, capture loss, wrong or expired capture IDs, privacy breaks, shutdown and recovery. No key required. |
| 2. Conversation | Stream the selected audio over WebRTC. GPT-Live handles speech detection and turn-taking. Play replies through `audiod`. | Ask a related question without another wake. Test first-wake silence, idle disconnect, broken connections, invalid credentials and bounded queues. |
| 3. Conversation quality | Echo cancellation, full duplex, barge-in, latency optimisation and speaker tracking throughout playback. | Talk over the reply at several volumes. Measure time to silence, false interruptions, lost words and drift towards a TV. |
| 4. Basic delegation | Let GPT-Live ask a more capable model for help. Pass the relevant transcript and context and return the result for speech. | Interrupt or revise a question while the model is working. Ignore stale answers. No device or external tool calls. |
| 5. Read-only tools | Add a typed tool registry. Use preconfigured Decisions calls on the transcript, local permission checks and verified read-only results. | Ask “How many timers are running?” Compare the spoken answer with the Dot's timer service. |
| 6. Actions | Add state changes such as timers, alarms, playback and optional Home Assistant operations. | Correct ten minutes to fifteen before dispatch. Verify a single fifteen-minute timer, including after a lost reply. |

These are acceptance goals. Host simulations, ARM builds, physical room tests
and live API acceptance establish different things.

The [agentd implementation guide](https://github.com/angusfletcher10/LibreEcho-UI/blob/main/docs/architecture/micd.md#agentd-conversation-audio)
describes build options, service permissions and supported requests. The
experimental tracking profile is off by default. Device actions require
explicit permissions on the Dot. Anyone the microphone hears during a
call can request enabled actions.

## Who owns the conversation?

```mermaid
flowchart LR
    M["micd · one capture, history and beams"] --> W["waked · local wake word"]
    W -->|"wake, sample clock and bearing"| A["agentd · C++ conversation session"]
    M -->|"selected mono audio"| A
    W --> R["ringd · wake direction"]
    A --> L["ledd · listening feedback"]
    R --> L
    A <-->|"Phase 2 · WebRTC"| G["GPT-Live · speech detection and turn-taking"]
    A --> P["audiod · reply playback"]
    P -.->|"Phase 3 · echo reference"| M
    A <-->|"Phase 4 · question and answer"| D["Smarter model"]
    A -.->|"Phase 5 · transcript"| C["Decisions"]
    C -.-> T["Local tool registry and executor"]
    T -.-> A
```

LibreEcho-UI owns the existing `libreecho-agentd` executable and its
[tracking audio stack](../../architecture/micd.md). Replace the conversation
path in that executable. There is one wake owner, no parallel assistant
and no extra voice-mode selector. Keep the service control socket. The
legacy listener protocol remains compatible during the transition.
LibreEcho-Platform owns image packaging and supervision.

### Local handoff

```mermaid
sequenceDiagram
    participant M as micd
    participant W as waked
    participant A as agentd
    M->>W: Capture ID and indexed mono beams
    W->>A: Wake with trigger, delivery sample, bearing and optional source ID
    A->>M: Request turn from trigger minus 160 ms on this capture
    M->>M: Reject stale clock or unavailable history
    M->>A: Steered history through the current sample boundary
    M->>A: Continuous following beam from the next sample
    A->>A: Indicate active after the first complete audio frame
    M-->>A: Close on mute or capture failure
    A->>A: Clear PCM and release the indicator
```

* `micd` owns the only microphone capture and keeps up to three seconds
  in RAM. Recover speech during wake arbitration. Join 16 kHz mono PCM16
  history to live audio without counting the filter's overlap twice.
* Select by wake bearing even if the source ID is unknown. A wake without
  a usable direction must not silently forward the room mix. The physical
  Action button is an explicit manual start, using centre audio from the
  press onwards. A second press ends the turn.
* Phase 1 drains the selected frames locally. It reports session boundaries
  and sample counts, with no recordings or provider requests. The WebRTC
  worker requires the call ring. The ring shows the current direction and
  stays active until the call ends.
* The [audio comparison](audio-decision.md) records why we chose a following
  beam. Verify movement, microphone geometry and activation direction on
  hardware before judging separation quality.

## Lifecycle

```mermaid
stateDiagram-v2
    [*] --> Idle
    Idle --> Connecting: Local wake or Action
    Connecting --> Active: Audio ready and transport ready when required
    Connecting --> Idle: Setup failure or timeout
    Active --> Idle: Stop, session cap, capture loss or disconnect
    Active --> Idle: Phase 2 idle close after playback and pending work finish
    Idle --> Muted: Privacy switch
    Connecting --> Muted: Privacy switch
    Active --> Muted: Privacy switch
    Muted --> Idle: Fresh capture after unmute
```

Listening, thinking and speaking can overlap within **Active**. The C++
session loop performs no local voice activity detection (VAD). Every
complete 16 ms frame counts as live capture, including silence. End the
session after 1.2 seconds without a complete frame or two minutes total.
Phase 1 has no speech-based timeout. Start a fresh session after failure.
Never replay interrupted requests.

Mute is enforced at capture. A closed stream invalidates the current turn
and clears buffered audio. Once WebRTC is present, also close media and
control channels, stop playback and invalidate pending work on mute. Keep
physical controls and already-running timers independent of connectivity.

### Phase 2 speech and inactivity

After a local wake or Action press, stream the selected microphone track
continuously, including pauses. [GPT-Live decides when to speak](https://developers.openai.com/api/docs/guides/live-migration).
Do not gate audio by volume, commit turns manually or wait for per-utterance
speech events. Drive speaking feedback from actual playback.

Use [GPT-Live standby](https://developers.openai.com/api/docs/guides/live-conversations#managing-idle-sessions)
with `session.wake_policy.type = "speech"`, the default VAD threshold
of 0.5 and `session.idle_timeout_s = 20`. Enable these session events on
the WebRTC data channel.

* `session.resumed` means inference is ready. Cancel the local first-speech
  deadline and any pending idle close. If the first resume never arrives,
  close after a bounded wait so an accidental wake cannot stream indefinitely.
* `session.paused` means 20 seconds elapsed without an input or output
  transcript. Close the session once playback drains and pending work
  finishes, provided it is still paused. Standby keeps sending microphone
  audio, so disconnect WebRTC before returning to local **Idle**.

Test resumption during playback drain and verify zero microphone traffic
after disconnect. Keep the local capture watchdog and session cap in force.

## Credentials and transport

Phase 1 needs no credential. For Phase 2, verify WebRTC signalling,
audio negotiation, authentication and event delivery on ARM. Keep up to
six seconds of audio during setup. Prepare Opus while connecting and
send the buffered audio in order as soon as the track opens and the
parent confirms the call is still active. Discard a turn if its
beginning can no longer be recovered.

For development on a Mac, create a dedicated
[1Password Environment](https://www.1password.dev/environments) with
`OPENAI_API_KEY`. Mount its local `.env` in the LibreEcho-UI checkout.
Load it only in the authorised development or provisioning process.
Keep the mount ignored by Git. Never source it as a shell script or use
it as a compiler input. Builds, tests and CI must work without a key.

The Mac mount cannot serve a standalone Dot after the Mac disconnects.
Provision a separate restricted credential for the owner's device at
runtime over an authenticated channel. Keep it outside web content and
the image in service-private storage with mode 0600, rotation and deletion.
A user with root access to the Dot could still extract a persistent key.
Keep secrets out of the browser, process arguments, logs, diagnostic
exports and backups. Follow [OpenAI key safety guidance](https://help.openai.com/en/articles/5112595-best-practices-for-api-key-safety).
Provisioning and cloud traffic start in Phase 2.

## Conversation quality and delegation

In Phase 3 send the final playback mix back as the echo reference. Verify
full duplex by testing that GPT-Live hears interruptions and ignores the
Dot's own voice during playback. Stop queued output locally on
interruption, invalidate the old reply ID and reject late media. Measure
the delay until the speaker actually goes quiet. Aim for p95 under 150 ms.

Keep model and tool work off the audio loop. Phase 4 uses the stronger
model only to answer delegated questions. Phase 5 uses the transcript and
preconfigured Decisions requests directly. There is no local command
grammar or intermediate routing model in this path. Treat model output
as a proposal. Bind work to a session, request and transcript revision.

* Permit read-only lookups early. Only expose tools the owner permits.
* In Phase 6 require a current delegation, settled transcript, valid
  arguments and permission before a write. Cancel proposals on correction.
* Record a stable operation ID before dispatch. If the reply is lost,
  reconcile with the owning service before retrying. Speak only verified
  outcomes and explain uncertainty when reconciliation fails.

## Conversation history

[Dot Monitor](https://github.com/angusfletcher10/LibreEcho-UI/blob/main/tools/micd/monitor/README.md)
shows speaker turns, optional events and separate microphone and speaker
tracks. The Dot stores call summaries, transcripts and events privately.
For connected calls it can also save a two-channel WAV starting at wake
delivery. A mute or capture failure discards that recording. Text and
events already received can remain in history.

The Dot limits audio to 64 MiB and reserves space for the system. With
the USB monitor running, the Mac copies completed recordings, verifies
the local files against the originals, then removes only the verified
WAV from the Dot. Mac copies remain until the owner removes them.
Opening saved conversations directly leaves the live feed disconnected.
Microphone overrides expire automatically after 12 seconds without renewal.

## Audio lab and replay

Extend Dot Monitor with a shared sample timeline for wake, audio,
transcript revisions, delegation, playback and interruption. Keep the
browser optional. Report median and p95 separately for cold starts and
later turns. Track memory, CPU, queue overruns, false wakes and missed words.
Idle cloud audio transmission must remain zero.

| View | Show | Diagnostic question |
| --- | --- | --- |
| Capture | Per-lane level, clipping, noise floor and missing frames | Is a microphone blocked or overloaded? |
| Beamforming | Polar plot of all beams, selected direction and recent changes | Does selection follow the speaker or a TV? |
| Echo | Playback reference, delay, gaps and pre/post-AEC levels | Did an echo follow a beam switch or a missing reference? |
| Noise | Two synchronised waveforms, spectrograms and per-band attenuation | Did suppression remove speech with the noise? |
| Turn timeline | Wake, speech, transcript revisions, routing, tool result and speaker output | Did the delay come from capture, the model, a tool or playback? |

### Capture once and compare locally

Add non-blocking diagnostic taps inside `micd` and `waked`. The final mono
stream cannot recover individual channels. A short, explicitly requested
capture should include synchronised raw lanes, the final playback reference,
intermediate samples, settings, software version and redacted events.

Keep clips in bounded RAM by default. Show capture status, expiry and
delete controls. Stop capture and clear temporary audio on mute. Make
export a separate user action. Never upload a diagnostic bundle. Comparing
selected clips through GPT-Live requires separate opt-in for sending audio.

Replay locally on the Echo with the same processing code and isolated
state. Feed the recorded reference alongside the recorded microphones.
The replay worker has no access to tools, speaker output or the network.
Run one variant at a time at low priority, pause for a real wake and
clear replay buffers on mute. Keep live services available throughout.
First reproduce the baseline within a documented tolerance.

### Room tests and offline comparisons

Use physical tests to measure steering and the time until the speaker
actually goes quiet. Use replay to isolate one processing change at a time.

1. Play the same speech from four directions at two distances in quiet,
   fan noise, music and simultaneous assistant speech. Compare beamforming
   with a simple channel average.
2. Measure echo reduction in quiet speaker-only segments. During overlapping
   speech, score missed words, false cutoffs and interruption delay.
   Check that per-microphone echo cancellation can keep up with capture
   during beam changes.
3. Compare suppression off, the existing Wiener filter
   (about 16 ms additional delay) and an optional on-device neural filter
   such as RNNoise if resources allow. The existing filter lives in
   `agentd` and `esphomed`. Integrate it after AEC on the Live branch so
   the wake detector hears the same signal throughout the comparison.
