# GPT-Live voice agent with self-run fast delegation

Design plan, 21 December 2026. Nothing here is built yet. A styled copy of this
plan with the same diagrams is in
[`gpt-live-voice-agent.html`](gpt-live-voice-agent.html).

GPT-Live does the listening and talking. The Echo cleans up the audio before it
leaves and runs its own delegate, which races a tool picker against an argument
writer so most commands finish before GPT-Live would say "one moment". An audio
lab in the control centre shows every stage of the microphone chain so it can
be tuned with evidence.

| Part | Summary |
|---|---|
| Voice layer | `gpt-live-1.2` over a server-side WebSocket from the device, opened by the wake word and closed after a short follow-up window. |
| Delegation | Client delegation. An on-device delegate runs local grammar, the Decisions API and a `gpt-6-luna` function call at the same time. |
| Audio front end | Echo cancel, 12-beam beamformer, optional noise suppression. Echo cancellation is the gate for full duplex. |
| Audio lab | Live taps at every stage, beam and direction view, echo and noise metrics, capture bundles and an offline replay tool. |

## What exists today and what the APIs give us

### On the device (from this repository's release notes and docs)

- Wake engine: openWakeWord on ONNX, 80 ms blocks of 16 kHz mono.
- Echo 2nd Gen pickup: 12 fixed beams over four of the microphones, following
  the strongest talker, with a live direction view at
  `GET /api/v1/microphones/beams` (0.14.4).
- A wake-word echo canceller, selectable microphone mixing, and an experimental
  steady-noise suppressor (0.14.6).
- Service daemons for playback, timers, buttons, lights and Home Assistant in
  LibreEcho-UI.
- The 0.14.0 note says "GPT-Live voice is not part of 0.14 and is hidden in the
  UI", so some GPT-Live code already exists in LibreEcho-UI. That code was not
  read for this plan. Step zero is to read it and decide whether to extend or
  replace it.

### GPT-Live (from OpenAI's developer docs)

- WebSocket at `wss://api.openai.com/v1/live/sessions`. Send `session.start`,
  wait for `session.started`, then stream.
- Audio is mono 16-bit PCM at 24 kHz or 16 kHz, fixed for the session, and
  input and output share the same format.
- Full duplex: it listens while it speaks. The only turn-taking knob is
  `speech_eagerness`. The docs name no echo cancellation or noise reduction
  option, so the device has to supply both.
- No "output finished" event on WebSocket. The device has to track what it has
  actually played.
- Client delegation: `session.delegation.created` arrives with an id and no
  task text. Transcripts are collected from `session.input_transcript.delta`,
  and results go back with `session.commentary.append` (spoken) or
  `session.thinking.append` (silent), each up to 500 tokens.
- Pricing on the 1.2 model page: $0.05 per minute active, $0.02 per minute
  standby. Backend model calls are billed separately.

### Model names

No model called Astra Instant was found. What exists: `gpt-6-luna` (small and
fast, also what the Decisions API runs on), `gpt-6.3-astra` (larger, accepts
audio), and the `chat-latest` alias that tracks ChatGPT's Instant model. The
plan uses Luna for speed and Astra for hard requests, and phase 0 measures all
three from the device before committing.

The Decisions API details below come from press coverage, which disagrees on
latency (150 to 230 ms) and on whether it is beta or GA. No primary OpenAI page
for it was found.

## System overview

![System overview](diagrams/system-overview.svg)

Teal is the voice path, orange is the fast tool path. Everything except the
four OpenAI boxes runs on the Echo, so no extra home server is required. The
API key is the owner's own and stays in device settings.

## Audio front end

![Audio front end signal chain](diagrams/audio-front-end.svg)

One chain feeds both the wake engine and GPT-Live. Every stage exposes a tap,
so a problem can be heard and measured at the stage that caused it.

### Echo cancellation decides whether full duplex is possible

GPT-Live listens while it talks. If the speaker's own output leaks back up the
microphones, it hears itself and cuts itself off. The existing canceller was
built for wake-word detection during music, which is an easier target than
clean double-talk. The plan treats duplex as three modes and ships whichever
the measurements support:

- **Half duplex.** Uplink muted with `session.input_audio.mute` while a reply
  plays. Barge-in by wake word or Action button only. Works on day one.
- **Gated duplex.** Uplink stays muted until a local voice detector on the
  echo-free signal fires, then unmutes and flushes playback. Needs moderate
  echo suppression.
- **Full duplex.** Uplink always open. Needs roughly 30 dB of echo suppression
  during double-talk at normal volume. That figure is a starting target to
  validate, not a measured requirement.

Where to put the canceller matters on a quad Cortex-A53 in 32-bit mode.
Cancelling on the four speech microphones before the beamformer is correct but
costs four filters. Cancelling once on the picked beam is cheap but the filter
has to re-converge every time the beam switches. Phase 0 measures the CPU cost
of the first option before choosing.

### Noise suppression is a switch, tested against the model

Speech models often cope better with slightly noisy audio than with heavily
processed audio. The suppressor stays optional, and the audio lab compares
GPT-Live's own transcript accuracy with it on and off using the same recorded
clips.

### Sample rate

The microphone chain is 16 kHz, but GPT-Live uses one format for both
directions. Choosing 16 kHz would make the reply voice sound dull on the Echo's
speaker. Recommendation: run the session at 24 kHz and upsample the uplink. Raw
audio is 48 kB/s each way, about 64 kB/s after base64.

### Playback

Reply audio goes through a short jitter buffer into the playback daemon as a
voice stream, ducking music. The same samples feed the echo reference. Since
the WebSocket gives no end-of-output event, the daemon counts samples played,
treats an empty buffer plus no new deltas as the end of a reply, and on
barge-in drops whatever is still queued.

## Session lifecycle and cost

![Session lifecycle](diagrams/session-lifecycle.svg)

The wake word gates the connection. A session held in standby all day would
cost about $28.80 (1,440 minutes at $0.02), so the device closes it after a
short follow-up window and reseeds the next session with saved text history.

While idle, nothing leaves the device, which keeps the current privacy promise
for everything except an active conversation. The privacy page and setup wizard
need a plain statement that this mode streams microphone audio to OpenAI while
the light ring shows a session is open.

## Fast delegation

Two facts shape this. First, `session.delegation.created` carries no task text,
so the delegate has to read the transcript stream anyway. Second, the Decisions
API picks from a list but does not write arguments. So the delegate does not
wait for GPT-Live. It starts work as the transcript arrives and holds the
result until GPT-Live confirms it wants help.

1. **Speculate.** On each stable transcript segment, run three things at once:
   the existing on-device grammar (stop, volume, simple timers), a Decisions
   API call over the tool list plus `none` and `complex`, and a `gpt-6-luna`
   function call with the full tool schemas.
2. **Resolve.** If the picked tool takes no arguments, the Decisions answer
   alone is enough. If it takes arguments, wait for Luna and require both to
   name the same tool. If they disagree, or Decisions says `complex`, hand over
   to `gpt-6.3-astra`. If Decisions says `none`, cancel the Luna call and let
   GPT-Live answer by itself.
3. **Commit.** Read-only tools run as soon as they resolve. Tools that change
   something wait for `session.delegation.created`.
4. **Report.** Send the raw result with `session.thinking.append` and a
   one-line spoken summary with `session.commentary.append`. Slow work sends
   quiet progress so GPT-Live can keep the conversation going.

![Delegation latency budget](diagrams/delegation-latency-budget.svg)

A target budget for a command with arguments, such as "set a timer for ten
minutes". These are design targets, not measurements. The aim is to deliver the
result before the acknowledgement delay (the docs' example is 800 ms), so the
user hears the answer and not a filler phrase. Argument-free commands can
resolve at the Decisions step.

| Tool class | Examples | When it runs | Resolved by |
|---|---|---|---|
| Local reflex | stop, cancel, volume up | At once, before any model call. This is today's behaviour and stays. | grammar |
| Read-only | weather, time, timer list, Home Assistant state | Speculatively, as soon as resolved. Result is discarded if GPT-Live never delegates. | Decisions, Luna |
| Reversible change | set timer, play radio, lights on | On `session.delegation.created`, and only when picker and argument writer agree. | Decisions + Luna |
| Risky change | unlock door, delete all alarms | After GPT-Live reads back a confirmation and the user says yes. | Astra |
| Open-ended | multi-step requests, questions needing search | On delegation. Progress sent silently, answer spoken when ready. | Astra |

Each tool is one registry entry: name, argument schema, class from the table
above, whether it needs arguments, and a timeout. The Decisions candidate list
and the Luna tool schemas are both generated from that registry, so they cannot
drift apart.

## Audio lab

A new page in the control centre, built on the existing direction view. It only
streams data while the page is open, so it costs nothing in normal use.

![Audio lab beam view mock-up](diagrams/audio-lab-beam-view-mockup.svg)

Mock-up with example data. Twelve beams, wedge length is speech-band energy,
the highlighted wedge is the picked beam.

| Panel | Shows | Answers |
|---|---|---|
| Beams | Energy per beam, picked beam, a trail of recent picks | Is it locking on to the talker or chasing the TV? |
| Microphones | Level and clipping per capsule, channel mismatch | Is a capsule dead, blocked or far too hot? |
| Echo | Suppression in dB, estimated delay, double-talk flag, reference level | Is duplex safe at this volume? |
| Noise | Noise floor, signal-to-noise before and after, gain per band | Is the suppressor helping or eating speech? |
| Stages | Scrolling spectrogram for any two taps side by side, with listen | Which stage damaged the audio? |
| Turn timeline | Wake score, voice activity, session state, delegate steps with timings | Where did the time go on that slow reply? |

### Capture bundles and offline replay

A capture records a few seconds of all raw channels, the echo reference, every
tap, and the event log into one bundle on the device, downloaded from the page.
A host tool, in the same style as the existing `tools/wakeword` script, replays
a bundle's raw channels through a host build of the same signal-processing
code. That makes tuning repeatable: change a parameter, replay twenty saved
clips, compare echo suppression, wake score and transcript accuracy.

Captures hold household audio, so they follow the near-miss clip rules already
in 0.14.6: opt-in, listed on the Privacy page, playable and deletable there,
and never uploaded.

### Transport

One WebSocket from the web daemon carrying compact frames 10 to 20 times a
second: levels, beam energies, echo and noise metrics, and about 32 spectrum
bands per subscribed tap. Listening to a tap streams compressed audio for that
tap only.

## Build order

| Phase | Work | Done when |
|---|---|---|
| 0. Measure | Read the hidden GPT-Live code in LibreEcho-UI. From a device, time the Decisions API, Luna, `chat-latest` and Astra, and how long after speech ends `session.delegation.created` arrives. Measure current echo suppression and the CPU cost of four cancellers. | A table of real numbers replaces every target in this plan. |
| 1. Talk | Live session daemon: wake-gated session, 24 kHz both ways, playback tracking, half duplex, light ring states, cost guard. | A conversation works end to end on both Echo models. |
| 2. See | Tap bus, audio lab page, capture bundles, host replay tool. | A recorded clip replays on a laptop with matching output. |
| 3. Interrupt | Tune echo cancellation with the lab. Enable gated duplex, then full duplex if the numbers allow. | You can talk over a reply at normal volume and it stops without cutting itself off. |
| 4. Act | Tool registry, delegate with grammar, Decisions and Luna race, commit gate, timers, media, weather. | Common commands finish inside the acknowledgement delay in the turn timeline. |
| 5. Extend | Astra tier, Home Assistant tools, confirmations for risky actions, session reseeding. | Multi-step requests complete with spoken progress. |

Phase 2 comes before duplex and delegation on purpose. Both are tuning
problems, and tuning without the lab means guessing.

### Where the work lands

| Repository | Owns |
|---|---|
| LibreEcho-UI | Live session daemon, delegate, tool registry, tap bus, audio lab page and API. Nearly all of the work. |
| LibreEcho-Linux | Only if phase 0 finds the raw channels or the playback reference are not exposed cleanly. |
| LibreEcho (this repository) | This plan, the host replay tool, privacy page update, release note. Ships as a feature release, off by default and marked experimental. |

## Open decisions

| Question | Recommendation | Alternative |
|---|---|---|
| Where the delegate runs | On the Echo. It is only network calls and keeps the single-box setup. | A home server: easier to iterate on, but a second thing to keep running. |
| Session rate | 24 kHz, for reply voice quality. | 16 kHz: half the bandwidth, no resampling, duller voice. |
| Connection policy | Wake-gated with a follow-up window of 20 to 30 seconds. | Always in standby: no wake word needed, about $29 a day. |
| Side effects before GPT-Live delegates | No. Wait for the commit signal, except local reflexes. | Yes for reversible tools: faster, but risks acting when GPT-Live meant to ask a question. |

## Risks

- Echo suppression may not reach full-duplex quality on this speaker and
  enclosure. Gated duplex is the planned fallback.
- If GPT-Live signals delegation late, the commit gate, not the models, sets
  the floor on latency. Phase 0 measures this first.
- The Decisions API facts here are second-hand. Its limits on candidate count
  and its availability need checking against OpenAI's own reference before
  phase 4.
- There is no session resume. A Wi-Fi drop mid-conversation means a new session
  seeded from saved text.
- Several GPT-Live field names here (`wake_policy`, `idle_timeout_s`,
  `acknowledgement_delay_ms`) came from summarised parts of long doc pages and
  should be confirmed against the reference.

## Sources

- [GPT-Live guide](https://developers.openai.com/api/docs/guides/live), with
  its delegation, WebSocket and conversation pages
- [Introducing GPT-Live-1 in the API](https://openai.com/index/introducing-gpt-live-1-in-the-api/)
- [GPT-6 Astra model page](https://developers.openai.com/api/docs/models/gpt-6-astra)
  and [chat-latest model page](https://developers.openai.com/api/docs/models/chat-latest)
- Decisions API coverage:
  [The New Stack](https://thenewstack.io/openai-decision-api-luna/),
  [StackOne](https://www.stackone.com/blog/openai-decisions-api/),
  [Towards Data Science](https://towardsdatascience.com/a-practical-guide-to-openais-new-decisions-api/)
- This repository: release notes 0.14.0, 0.14.4 and 0.14.6,
  [`docs/wake-word-training.md`](../../wake-word-training.md),
  [`docs/without-home-assistant.md`](../../without-home-assistant.md),
  [`docs/privacy.md`](../../privacy.md)
