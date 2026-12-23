# Directional audio on the Echo Dot

The experimental tracking profile is developed in LibreEcho-UI. It is
off by default. The [microphone lab](https://github.com/angusfletcher10/LibreEcho-UI/blob/main/tools/micd/README.md)
covers host simulation, service setup, limitations and rollback.

| Service | Responsibility |
| --- | --- |
| `micd` | Own microphone capture, apply factory calibration, track sources and serve standard and directional audio streams. |
| `waked` | Detect Alexa, report a bearing and pause detection during a call. |
| `agentd` | Own the conversation. Request a directional microphone stream for a wake or the centre mic for an Action press by default. |
| `ringd` | Highlight the selected direction in green against a yellow call background and show other sources in red. |
| `ledd` | Drive the LEDs and arbitrate display requests from the system, music and directional display. |
| `audiod` | Manage playback and software mute. Early tracking experiments also used this name for the microphone prototype. |

The microphone service shares one capture across clients. Muting the Dot
ends capture and discards buffered audio. Tracking uses a reference from
the playback mix for echo cancellation before steering. The hybrid
listener still lacks wake-word and sensitivity controls,
nearest-device arbitration, and clap and smoke alarm detection.

See the [conversation roadmap](../plans/chatgpt/README.md),
[signal path](https://github.com/angusfletcher10/LibreEcho-UI/blob/main/docs/architecture/micd.md),
[Dot Monitor](https://github.com/angusfletcher10/LibreEcho-UI/blob/main/tools/micd/monitor/README.md)
and [original audio comparison](../plans/chatgpt/audio-decision.md).
The earlier experiments describe the prototype. They do not establish
the performance of the integrated services on hardware.
