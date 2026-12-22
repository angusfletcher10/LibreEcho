# Directional audio on the Echo Dot

The experimental tracking profile is developed in LibreEcho-UI. It is
off by default. The [microphone lab](https://github.com/angusfletcher10/LibreEcho-UI/blob/main/tools/micd/README.md)
covers host simulation, service setup, limitations and rollback.

| Service | Responsibility |
| --- | --- |
| `micd` | Own microphone capture, apply factory calibration, track sources and serve standard and directional audio streams. |
| `waked` | Detect Alexa and associate a wake with a source when possible. Use the centre microphone if the source is unknown or disappears. |
| `ringd` | Show directions, flash the ring green on a wake and highlight the selected source. |
| `ledd` | Drive the LEDs and arbitrate display requests from the system, music and directional display. |
| `audiod` | Manage playback and software mute. Early tracking experiments also used this name for the microphone prototype. |

The microphone service shares one capture across clients. Muting the Dot
ends capture and discards buffered audio. The hybrid listener currently
lacks acoustic echo cancellation, wake-word and sensitivity controls,
nearest-device arbitration, and clap and smoke alarm detection.

See the [signal path](https://github.com/angusfletcher10/LibreEcho-UI/blob/main/docs/architecture/micd.md),
[Dot Monitor](https://github.com/angusfletcher10/LibreEcho-UI/blob/main/tools/micd/monitor/README.md)
and [original audio comparison](../plans/chatgpt/audio-decision.md).
The earlier experiments describe the prototype. They do not establish
the performance of the integrated services on hardware.
