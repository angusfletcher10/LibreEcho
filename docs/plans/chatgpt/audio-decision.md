# Which audio system should the Echo Dot use?

The microphone prototype called `audiod` in this comparison now lives in
LibreEcho-UI as part of [`micd`](../../architecture/micd.md).
`libreecho-audiod` remains the playback service.

**Update after testing on the Dot** — [Implementation, stock comparison and device results](https://github.com/angusfletcher10/LibreEcho-UI/blob/main/tools/micd/eval/PAIRED.md).
The hybrid listener keeps discovery active and runs one more Alexa detector
when sources compete. In the paired replay it routed 52 commands, compared
with 49 for full and 45 for discovery alone. Stock heard 12 of 128 wakes.
Keep stock enabled while testing hybrid in the room. The rest of this
document records the original decision.

**Recommendation for the next prototype** — Build on the native `audiod` and `waked` pair. Keep its direction-following beam for conversation. Borrow Claude’s idea of ranking where sound just appeared and test whether it helps locate the speaker. Run the extra noise filter in parallel for measurement only until it passes a longer false-wake test.

**Decision status** — Proposed for the second-generation Dot. No device change. All results below come from synthetic seven-microphone recordings replayed on a Mac. Neither implementation is ready for unattended use.

## What should decide this?

The listener has to hear **Alexa**, point at the person who said it, then stay with that person through the request. A loud TV can defeat any one of those steps. I would count a command as successfully routed only when all three pass.

| System | Heard Alexa | Correct initial direction | Successfully routed | False triggers | Median delay |
|---|---:|---:|---:|---:|---:|
| Claude · `arrayd` + `waked.py` | 58 | 55 | 47 | **10** | 316 ms |
| Codex · current `audiod` + `waked` | 61 | 55 | 49 | 12 | 301 ms |
| Codex · add filtered discovery audio | **72** | **67** | **61** | 14 | 295 ms |
| Claude wakes → Codex command beam | 58 | 55 | 48 | 10 | 316 ms |

The first three counts are out of **128 wake attempts**. False triggers include every extra event across those recordings and 104 controls. Correct direction means within 20° of the speaker. Successful routing also requires staying within 20° for at least 80% of the command. This measures tracking, not whether speech was transcribed correctly. A clip can contain a successful command and a separate false trigger.

**The two current implementations are close.** Claude routed two fewer commands and produced two fewer false triggers. It identified the right direction on 55 of its 58 detections and supplied an ID on all 58. Its global hold can create an ID on demand. I favor the native pair because each consumer can steer its own beam, capture checks both mute states, and the listener already runs in C. These advantages matter on a single Dot.

**The filter has the highest upside and an unresolved cost.** Against Claude, it routed 26 commands that Claude missed or lost, and Claude routed 12 it missed or lost. It also fired four more times in error. On the 104 controls alone, Claude fired in 4 clips, current Codex in 5 and filtered Codex in 6. The controls total only 19.5 minutes and reuse backgrounds.

## Where the difference comes from

| Test set | Current Codex | Filtered Codex | Claude |
|---|---:|---:|---:|
| Original 56 wakes | 31 / 21 | 38 / 29 | 29 / 24 |
| 48 previously tested room variations | 18 / 17 | 22 / 21 | 20 / 16 |
| 24 new rooms, seed 4703 | 12 / 11 | 12 / 11 | 9 / 7 |

Each entry shows **heard / successfully routed**. All three rows use the same model files. The fresh set changes room geometry, levels and timing but reuses synthetic speech. It tests sensitivity to room changes, not generalization to new human voices.

- **The original 25 misses.** Claude recovered A07, B04 and B20. The filter recovered seven, including A07 and B04. Claude alone recovered B20. It also missed five of the original 31 hits. Across all 128 attempts, filtered Codex and Claude both heard 52, only Codex heard 20, only Claude heard six, and both missed 50.
- **The new false wakes.** In 4703-19 and its control 4703-43, the added listener produced the same 0.704 score at 1.28 seconds, before the speaker began. The filter gained no detections over current Codex in this set. This is why I would log its decisions without letting it open a conversation yet.
- **Loud TV.** Across 16 loud-TV attempts, Claude heard 0, current Codex 2 and filtered Codex 3. All three need better suppression of competing speech.
- **Crossing speakers.** All three heard all four wakes. Claude successfully routed none and each Codex variant routed one. A longer-lived direction ID alone cannot establish who is speaking after two paths cross.

### Which command stream sounds cleaner?

On the **45 clips where both filtered Codex and Claude aimed correctly**, the Codex beam preserved more of the target voice. The extra discovery filter was used only to listen for Alexa. Conversation audio came from the ordinary following beam.

| Command audio on those same 45 clips | Mean SNR gain | Mean SI-SDR gain | Change in target level |
|---|---:|---:|---:|
| Claude held source | +6.11 dB | +1.25 dB | −5.42 dB |
| Codex following beam | +6.80 dB | +3.14 dB | −2.13 dB |
| Claude wake → Codex following beam | +6.73 dB | +3.29 dB | −2.02 dB |

SNR measures target energy against residual noise. SI-SDR also penalizes distortion of the target after allowing for an overall level change. The last row holds Claude’s wake decision fixed and changes how the request is captured. That swap improved the audio metrics but added only one successfully routed command across all 128 attempts. Running two capture daemons would add complexity for little benefit.

## Proposed design on the Dot

```mermaid
flowchart TD
    T["tinycap · 7 microphones in 9 lanes"] --> A["audiod · one capture owner"]
    A --> S["Isolated mono stream per source ID"]
    A --> D["Discovery beam and center microphone"]
    A --> H["3 seconds of raw audio in memory"]
    A -.-> F["Filtered discovery copy · evaluation only"]
    S --> W["waked · independent Alexa state per stream"]
    D --> W
    F -.-> L["Local scores only"]
    W -->|"request earlier audio by direction and time"| H
    H -->|"audiod returns focused mono"| W
    W -->|"one wake with bearing and optional ID"| G["agentd · conversation owner"]
    G -->|"subscribe at wake bearing"| A
    A -->|"private following beam plus buffered command onset"| G
    G -->|"selected command audio"| R["GPT Realtime"]
```

Everything through `agentd` runs locally. Only the selected conversation needs the remote speech service. The diagram includes proposed integration work. The current prototypes stop at a wake event and local audio.

### What to keep and what to borrow

| Decision | Current Codex | Claude’s current implementation | Proposed choice |
|---|---|---|---|
| Capture and privacy | 16 ms hops, checks latch and software mute, discards queued audio on exit | 8 ms hops, recorder and stock-style mono socket. No equivalent mute checks found in the capture daemon | Keep Codex capture. Preserve one owner of the microphone and the existing LibreEcho playback service. |
| Source lifecycle | Three slots. Ordinary tracks expire after about half a second without updates | Four slots. Ordinary and held timeouts of 8 and 30 seconds, subject to eviction rules | Keep IDs scoped to one capture session. Evaluate a temporary hold for a conversation with an explicit release. |
| A speaker appears late | Center mic and continuous discovery beam. Requests focused history when an ID appears | Center mic plus up to three seconds of beamformed history pushed on source creation | Keep discovery and time-addressable history. Bound replay age so stale detections cannot wake the device. |
| Who said Alexa? | Prefers discovery, then a source, then center with a directional scan | Ranks directions by recent sound growth and adopts the first, even if another stream fired | Test growth ranking as a tiebreaker, with independent Alexa evidence on the candidate audio. |
| Conversation | A private following beam can start at any angle before a source exists | A global hold moves a nearby track to the requested angle or starts one | Keep private focus. Expose held status, stream quality and source changes in the lab. |

### Handoff when the first word arrives before a track

1. **`audiod`** owns all array processing, including historical beamforming. It emits source additions and removals, offers raw and isolated audio, and keeps a rolling memory buffer. It never decides that someone said Alexa.
2. **`waked`** runs the trained model independently on each source and fallback stream. It requests past mono audio when a source arrives late. Merge competing detections once. Never combine weak scores from different streams to satisfy the same-stream support rule.
3. **`agentd`** receives the capture session, trigger and delivery sample numbers, bearing, confidence and nullable source ID. Start a private following beam even when the ID is missing. Recover any command onset that arrived during arbitration, then join live audio at the next sample. Reject a stale session. If no bearing is trustworthy, ask for a repeat locally instead of forwarding the room mix.
4. **On mute, capture gaps or restart**, stop forwarding audio, discard queued history and model state, and invalidate old IDs. On timeout or cancellation, release the conversation beam. Keep raw recordings opt-in and local.

## What would change this decision?

1. **Try the filtered listener in shadow mode.** Compare it with the current listener on real Dot recordings from several voices and distances, including TV speech, overlapping talkers and the Dot’s own playback. Promote it only if it routes more real commands without raising false wakes beyond the agreed household tolerance.
2. **Measure the device budget.** Filtered Codex processed 78.7 model blocks per audio second against 58.0 for Claude, including replay and excluding model initialization. That is about 36% more scored blocks. Measure actual CPU, memory, missed capture deadlines and wake latency alongside playback and networking. Prefer the lighter path if the Dot cannot sustain the extra listener.
3. **Test the two hard cases separately.** Sweep TV level and speaker separation. For crossing speakers, measure ID swaps and time spent following the wrong voice. Test a synchronized playback reference for echo cancellation separately from suppression of an external TV.
4. **Before any live substitution**, verify Dot microphone geometry, mute and reconnect behavior, exclusive capture, and a way back to stock capture. The current service names and sockets differ. Production daemon integration belongs in LibreEcho-UI. Keep the existing playback daemon `libreecho-audiod` intact.

## Evidence and limits

[Paired results for 232 recordings](https://github.com/angusfletcher10/LibreEcho-UI/blob/main/tools/micd/eval/audio-replay.csv) · [Codex capture API](https://github.com/angusfletcher10/LibreEcho-UI/blob/main/tools/micd/README.md) · [Earlier Alexa evaluation](https://github.com/angusfletcher10/LibreEcho-UI/blob/main/tools/micd/eval/ALEXA.md)

- Codex source was `8c6643314968bc8424fb6aff83d7a29a09a87c0e`. The filtered version adds a second discovery stream that attenuates frequency bins inconsistent with the selected direction. It remains a host experiment outside that commit. All 184 previous filtered event lists matched exactly on replay.
- Claude source was `f631b10669c6f6ff106218d2c35dbf1ca09a8a83` plus local changes in `arrayd/waked.py` and `arrayd/src/ar_array.c`. Their SHA-256 prefixes were `ae7b94363e7e` and `1b98ce2982bc`. The changes select the top recent direction and move an adopted track onto it. The comparison used the actual listener and default source filters.
- The same input bytes and trained Alexa ONNX files went to both. Codex used native ONNX Runtime 1.20.1 and Claude used Python ONNX Runtime 1.23.2. Codex requires a 0.55 peak with speech and two of three scores at least 0.20 on that stream, then merges for 160 ms. Claude accepts a 0.63 score and settles for 240 ms. No clean wake template, target angle or wake timestamp was supplied to either detector.
- A hit requires a model trigger at or after onset and an event delivered within one second after word end. Delay runs from word end to availability, including lookahead and arbitration, excluding host compute time. Each clip has at most one expected wake. For multi-wake scenes only the first 12 seconds were scored.
- For SNR, the clean target passed through the weights learned on the mixture. Claude’s replayed held IDs and PCM matched the live-path replay on every hit, and a mixture-as-reference check reconstructed each held output. The command window uses center audio until focus is available. The cross-system test rounds the bearing to whole degrees and aligns the handoff to the next 16 ms output boundary.
- In the CSV, `base`, `filter` and `array` identify the three listeners. `coverage` is the fraction of the command within 20°. Count a routed command when `aim = 1` and `coverage >= 0.8`. Empty audio metrics indicate a miss. `array_follow` is the offline handoff test. The row identifiers preserve the original A and B indices, N denotes “Hello” controls, and numbered sets pair each wake with a control 24 indices later.
