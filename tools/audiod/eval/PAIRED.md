# Alexa on a second-generation Echo Dot

**Keep LibreEcho installed and use the discovery stream for the next live trial.**
The updated multi-stream listener routed four more commands than discovery
alone on the Mac. It also fired nine more times in error and fell behind on
the Dot. The three borrowed ideas made the system easier to inspect and
control. They did not improve the replay scores.

## Same recordings, original LibreEcho included

The Mac replay used 128 synthetic Alexa attempts and 104 controls. Each
listener saw the same packed microphone bytes. Only the two updated rows
use the new code. The previous and filtered results and Claude's results
are frozen for comparison.

| Listener | Heard / 128 | Change vs stock | Aimed | Routed | Extra events | Controls triggered / 104 | Median delay |
|---|---:|---:|---:|---:|---:|---:|---:|
| Original LibreEcho 0.14.7 | 12 | — | — | — | 3 | 1 | 148 ms |
| Claude’s arrayd and waked.py | 58 | +46 | 55 | 47 | 10 | 4 | 316 ms |
| Previous audiod and waked | 61 | +49 | 55 | 49 | 12 | 5 | 301 ms |
| Updated, combined | 61 | +49 | 55 | 49 | 12 | 5 | 301 ms |
| Updated, discovery alone | 51 | +39 | 51 | 45 | 3 | 2 | 309 ms |
| Experimental extra filter | 72 | +60 | 67 | 61 | 14 | 6 | 295 ms |

A wake must peak at or after onset and arrive by one second after the word ends.
Aimed means within 20° at detection. Routed also requires staying within
20° for at least 80% of the command. Stock emits no direction or ID, so
these columns are unavailable. Delay measures the audio timeline from word
end through lookahead and arbitration. It excludes processor time.

Extra events include early triggers and duplicates on positive recordings.
Stock produced two on positives and one on controls. Discovery produced one
on positives and two on controls. The controls are too short to estimate
false triggers per hour. Several scenes reuse voices and phrases. These
are development results, with no estimate of household accuracy.

### What the changes actually did

- **Rank rising directions.** `audiod` compares about 350 ms of acoustic
  evidence with a delayed background. It reports up to three separated
  peaks. In combined mode `waked` can favor a higher-ranked direction only
  if that source independently detected Alexa within 0.10 of the winning
  score. The first rank agreed with 48 of 61 wakes. No wake time, bearing
  or ID changed on this set. A separate two-stream test demonstrates a
  changed winner and rejects growth without model evidence.
- **Hold the selected ID.** Of 61 hits, 41 retained an ID for up to five
  seconds and 20 had no ID to hold. Four of the 41 held directions were
  outside the 20° tolerance. A held ID can preserve a mistake. The hold
  delays track expiry through pauses. The private conversation beam still
  follows the emitted bearing independently, so its score does not measure
  whether an ID subscription gets better. Release the hold at conversation
  end or renew it if needed.
- **Estimate SNR per tracked source.** The live stream and offline viewer
  show an estimate based on residual noise. The physical Dot running the
  controlled signal test reported 32.11 and 18.15 dB against expected values
  of 32.18 and 18.20 dB. Those are plane waves with independent mic noise.
  Echo, co-located speakers and incorrect calibration can bias the estimate.

### How clean was the actual command?

On the **12 attempts that both stock and combined heard**, the following
beam gave higher median target-to-noise improvement and lower distortion.
For stock, the reference followed the internal selected beam. For our
listener, the reference followed the same filters as the mixture, with
center audio until the wake decision. Each column is a separate median.

| Same 12 commands | Output SNR | SNR gain over center | SI-SDR gain over center |
|---|---:|---:|---:|
| Stock | 4.71 dB | +1.77 dB | −1.79 dB |
| Updated, combined | 8.89 dB | +8.39 dB | +5.72 dB |

These numbers use known clean speech and noise, independent of the live
estimate. The shared hits favor easier rooms. Across all 61 combined hits,
median SNR gain fell to +4.92 dB and SI-SDR gain to −0.12 dB. Suppressing
noise can also distort speech. Discovery and stock shared 11 hits, with
median SNR gains of +10.03 and +1.71 dB respectively. That smaller subset
cannot be used to rank discovery above combined.

## What actually ran on the Dot

The tests used private temporary files, ARMv7 binaries, ONNX Runtime
1.30.0 and the Dot's three installed Alexa model files verified against
the host hashes. Wake events stayed local. No agent or playback was
triggered by the prototype.

| Test | Observation |
|---|---|
| Unpaced combined replay, A00 | Correct 310° and ID 2, confidence 0.991492. Processing 9.6 seconds took 34.83 seconds with stock services running. |
| Paced combined replay, A00 | The 64-hop inference queue overflowed about 1.79 seconds into the replay. The listener closed the stream without emitting a late wake. |
| Paced discovery, A00 | Detected 310° and held ID 2 for 313 hops. The event arrived about 380 ms after the word ended. |
| Paced discovery, moving speaker 4703-19 | Detected 90° about 311 ms after word end. No unique ID was available. |
| Paced discovery, matched control 4703-43 | No wake. All three paced discovery runs completed without a reported overflow. |
| Physical tinycap, discovery listener | Verified exclusive ownership and 440 microphone hops, 7.04 seconds of room audio. The listener ran for six seconds. No confirmed source or wake. No audio was saved. |

The paced tests fed the native processes one 256-sample hop every 16 ms
over the capture pipe. The event times above use the device uptime clock
and include compute and delivery. Sampled resident memory was about 4 MiB
for capture and 23 MiB for discovery. These short observations do not
establish sustained operation under playback or networking load.

The stock listener exited when the stock microphone worker released tinycap for the
microphone trial. Starting it through its original init script restored
the stock capture chain. The service was running and its tinycap owned
the PCM after cleanup. No firmware, boot settings or installed service
configuration changed. The physical microphone geometry remains provisional.
A spoken Alexa test at known angles and a longer TV and playback test are
still needed. Keep all per-source model histories in combined mode for
research. Discovery alone runs one trained Alexa stream and loses ten hits.

## Repeat and audit

From `tools/audiod` run the following checks.

```sh
make scorecard
make test test-waked
make evaluate
```

`scorecard` uses the [saved candidate rows](paired-results.csv),
[stock reference](stock.csv) and [earlier results](../../../docs/plans/chatgpt/audio-replay.csv).
It needs Python and NumPy. `evaluate` rebuilds the host replay binary,
runs both listeners on every clip and writes `build/comparison.csv`. Both
commands refuse missing, duplicate, relabeled or mismatched raw inputs.
Stock and prior scores always come from the reference files. A different
corpus needs a new paired stock run before comparing scores.

Full replay uses Python 3.14, NumPy, a C compiler and the existing local
evaluation cache. That cache contains `build/paired-voice/replay.zip`
(the pinned fixture generator), `frozen/arrayd`, `alexa-voices`,
`hello-voices`, `wake-check`, `stock-comparison/results.json`,
`miss-analysis/results.json`, `oww` and `ort` under `build/`.
The Mac used ONNX Runtime 1.20.1. Set `ORT_LIB` and `ORT_INCLUDE`
for other locations. Input labels and clean stems are used only to grade
the resulting events and audio.

Stock was replayed serially with LibreEcho-UI
`4f4026689c78df305fc32c9a67ac84bd551c3f40`, lanes 0, 1, 3 and 4, identity
calibration, 12 beams, 80 Hz high-pass, 4× digital gain and the original
0.55 Alexa decoder. All 232 input hashes, the 88 earlier stock decisions
and five archived shared audio scores matched. This exercises the stock
signal path without a playback reference or the daemon scheduler. The
local rebuild kit is `build/stock-comparison/replay-232.zip`. The timed
synthetic device probes and host diagnostics are in `build/dot-trial.zip`.
These local artifacts and generated voices are excluded from Git.
