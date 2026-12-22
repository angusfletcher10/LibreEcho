"""Exercise native audiod with generated wavefronts and a fake capture device."""
import base64
from contextlib import contextmanager
import io
import json
from pathlib import Path
import socket
import subprocess
import sys
import tempfile
import threading
import time
import unittest

import numpy as np

from tools.audiod import client as source_client, scene
from tools.audiod.eval import compare

SOURCE = Path(__file__).resolve().parent / 'audiod'
RATE = scene.RATE
HOP = 256


def invoke(*args, success=True):
    result = subprocess.run(args, capture_output=True, timeout=20)
    if (result.returncode == 0) != success or result.returncode < 0:
        raise AssertionError(f'{args} returned {result.returncode}\n{result.stderr.decode()}')
    return result


def sdr(clean, actual):
    projected = clean * (clean @ actual) / (clean @ clean)
    return 10 * np.log10(np.sum(projected**2) / np.sum((actual-projected)**2))


class Evaluation(unittest.TestCase):
    def test_level_changes_are_not_noise_reduction(self):
        rng = np.random.default_rng(53)
        voice, noise = rng.standard_normal((2, 16000))
        mix = voice+noise
        quiet = compare.score(voice, mix, .25*mix, .25*voice)
        self.assertAlmostEqual(quiet['snr_gain'], 0)
        self.assertAlmostEqual(quiet['sdr_gain'], 0)
        clean = compare.score(voice, mix, voice+.5*noise, voice)
        self.assertAlmostEqual(clean['snr_gain'], 6.0206, places=4)
        # Time distortion can leave power SNR intact while hurting similarity.
        shifted = np.roll(voice, 80)
        delayed = compare.score(voice, mix, shifted+noise, shifted)
        self.assertAlmostEqual(delayed['snr_gain'], 0)
        self.assertLess(delayed['sdr_gain'], -10)

    def test_direction_matching_is_circular_and_one_to_one(self):
        truth = np.array([[359, 5, 201]])
        tracks = np.array([[[1., 1.], [2., 210.], [0., 5.], [3., 55.]]])
        slots, distance = compare.match(truth, tracks)
        self.assertEqual(len(set(slots[0])), 3)
        self.assertEqual((distance <= 20).sum(), 2)
        self.assertEqual(distance[0, 0], 2)
        self.assertEqual(distance[0, 2], 9)


class Audiod(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        # AF_UNIX paths on macOS are limited to 104 bytes.
        temp = tempfile.TemporaryDirectory(dir='/tmp')
        cls.addClassCleanup(temp.cleanup)
        cls.base = Path(temp.name)
        cls.bin = cls.base / 'bin/audiod'
        invoke('make', '-C', SOURCE, f'DIR={cls.bin.parent}')
        cls.mock = cls.base / 'fake-device'
        invoke('cc', '-std=c11', '-O2', '-Wall', '-Wextra', '-Werror',
               f'-DPATH_ROOT="{cls.base}"', '-I', cls.bin.parent,
               *sorted(SOURCE.glob('*.c')), '-lm', '-o', cls.mock)
        cls.room = cls.base / 'room'
        cls.signals = scene.generate(cls.room)
        cls.raw = cls.room / 'scene.raw'
        cls.word = cls.room / 'word.wav'
        cls.latch = cls.base / 'sys/devices/platform/amz_privacy/privacy_state'
        cls.latch.parent.mkdir(parents=True)
        cls.control = cls.base / 'run/libreecho/audio.sock'
        cls.control.parent.mkdir(parents=True)

    def setUp(self):
        self.work = self.base / self._testMethodName
        self.work.mkdir(mode=0o700)
        self.out = self.work / 'session'

    def replay(self, *options, raw=None):
        invoke(self.bin, 'replay', '--raw', raw or self.raw, '--out', self.out, *options)
        return json.loads((self.out / 'analysis.json').read_text())['frames']

    def test_moving_wake_speaker_and_two_interferers(self):
        frames = self.replay('--keyword', self.word)
        hits = [(i, f) for i, f in enumerate(frames) if f['wake']]
        self.assertEqual(len(hits), 1)
        i, wake = hits[0]
        self.assertTrue(1.32 < i*HOP/RATE < 2.2)
        self.assertEqual(wake['wake'], 2)
        slot = wake['lock']
        self.assertGreaterEqual(slot, 0)
        self.assertLessEqual(abs(wake['tracks'][slot]['deg']-316), 5)
        # Track IDs must survive wrap at 0 degrees, even when the TV is louder.
        tracks = frames[225:445]
        self.assertTrue(all(f['lock'] == slot for f in tracks))
        self.assertEqual(len({f['tracks'][slot]['id'] for f in tracks}), 1)
        angles = np.array([[t['deg'] for t in f['tracks']] for f in tracks])
        for _, truth in self.signals:
            degrees = truth[225*HOP:445*HOP:HOP, None]
            error = np.abs((degrees-angles+180) % 360-180)
            self.assertLessEqual(np.min(np.percentile(error, 90, axis=0)), 10)
        for frame in tracks:
            gain = np.frombuffer(base64.b64decode(frame['gain']), 'u1').reshape(3, 5, 72)
            aim = frame['tracks'][slot]['deg']//5
            self.assertTrue(np.all(gain[slot, :, aim] == 64))  # unity gain
        part = slice(4*RATE, 7*RATE)
        clean = self.signals[0][0][part]
        scores = {name: sdr(clean, scene.load(self.out / (name+'.wav'))[part])
                  for name in ('mix', 'delay-sum', 'beam', 'target')}
        self.assertGreater(scores['beam'], scores['delay-sum'] + 3)
        self.assertGreater(scores['target'], scores['mix'] + 8)
        self.assertGreater(scores['target'], scores['beam'] + 2)
        self.assertEqual((self.out / 'capture.raw').read_bytes(), self.raw.read_bytes())
        html = (self.out / 'index.html').read_text()
        audio = json.loads(html.split('const audioData=')[1].split(';\n')[0])
        self.assertEqual(len(audio), 14)
        for i, name in enumerate(('mix', 'target', 'delay-sum', 'source-1', 'source-2',
                                  'source-3', 'beam')):
            self.assertEqual(base64.b64decode(audio[i]), (self.out / (name+'.wav')).read_bytes()[44:])
        lanes = np.frombuffer(self.raw.read_bytes(), 'u1').reshape(-1, 9, 3)
        for mic in range(7):
            self.assertEqual(base64.b64decode(audio[7+mic]), lanes[:, mic, 1:].tobytes())

    def test_manual_marker_and_expiry(self):
        raw = self.work / 'raw'
        t = np.zeros(5*RATE)
        t[:2*RATE] = scene.tone(2, 139, 1.65)*.06
        raw.write_bytes(scene.pack(scene.project([(t, 0)])))
        frames = self.replay('--wake', '1.024:0', '--wake', '2.944:0', raw=raw)
        self.assertTrue(all(f['lock'] < 0 for f in frames[:64]))
        self.assertEqual(frames[64]['wake'], 1)
        self.assertGreaterEqual(frames[64]['lock'], 0)
        self.assertGreaterEqual(frames[154]['lock'], 0)  # coast through pause
        self.assertEqual(frames[184]['lock'], -1)  # don't relock onto silence
        self.assertTrue(all(t['id'] == 0 for t in frames[-1]['tracks']))
        target = scene.load(self.out / 'target.wav')
        self.assertTrue(np.all(target[:64*HOP] == 0))
        self.assertGreater(np.max(np.abs(target[65*HOP:80*HOP])), .01)

    def test_timing_only_uses_recent_activity(self):
        frames = self.replay('--wake', '1.95')
        hit, = [f for f in frames if f['wake']]
        self.assertGreaterEqual(hit['lock'], 0)
        self.assertLessEqual(abs(hit['tracks'][hit['lock']]['deg']-316), 5)

    def test_partial_hop_lane_mapping_and_calibrated_mix(self):
        data = np.zeros((HOP+11, 9))
        data[:, 0] = -.5
        data[:, 1] = .75
        data[-1, 8] = -.25
        raw, config = self.work / 'raw', self.work / 'array'
        raw.write_bytes(scene.pack(data))
        config.write_text('8 0 30 1\n0 20 -10 .5\n3 -20 -10 1\n')
        frames = self.replay('--array', config, raw=raw)
        self.assertEqual(len(frames), 2)
        pcm = scene.load(self.out / 'mix.wav')
        np.testing.assert_allclose(pcm, (-.25 + data[:, 8])/3, atol=1/32768)
        self.assertFalse(np.any(scene.load(self.out / 'target.wav')))
        self.assertEqual(self.out.stat().st_mode & 0o077, 0)
        invoke(self.bin, 'replay', '--raw', raw, '--out', self.out, success=False)

    def test_invalid_inputs(self):
        raw = self.work / 'short'
        raw.write_bytes(bytes(HOP*27+1))
        config = self.work / 'bad'
        config.write_text('0 0 0 1\n1 1 1 1\n1 0 2 1\n')
        for opts in [('--raw', raw), ('--array', config), ('--keyword', raw),
                     ('--wake', '11'), ('--wake', 'nan')]:
            invoke(self.bin, 'replay', '--raw', self.raw, '--out', self.out,
                   *opts, success=False)
            self.assertFalse(self.out.exists())

    def device(self, mute_after=None, payload=None):
        self.latch.write_text('0\n')
        self.log = self.work / 'args'
        self.fake = self.work / 'tinycap'
        self.source = self.work / 'source'
        self.source.write_bytes(self.raw.read_bytes()[:RATE*27])
        self.fake.write_text(f"""#!{sys.executable}
from pathlib import Path
import sys
Path({str(self.log)!r}).write_text(' '.join(sys.argv[1:]))
data = Path({str(self.source)!r}).read_bytes()
for i in range(0, len(data), 1723):
    sys.stdout.buffer.write(data[i:i+1723])
    sys.stdout.buffer.flush()
""")
        self.fake.chmod(0o700)
        server = socket.socket(socket.AF_UNIX)
        self.addCleanup(server.close)
        server.bind(str(self.control))
        server.listen()
        server.settimeout(.05)
        stop = threading.Event()
        self.queries = []

        def respond():
            while not stop.is_set():
                try:
                    client, _ = server.accept()
                except socket.timeout:
                    continue
                with client:
                    client.settimeout(.5)
                    query = client.recv(512)
                    if not query:
                        continue
                    self.queries.append(json.loads(query)['cmd'])
                    muted = mute_after is not None and len(self.queries) > mute_after
                    response = {'v': 1, 'id': 1, 'ok': True, 'data': {'muted': muted}}
                    try:
                        client.sendall(payload or (json.dumps(response, separators=(',', ':'))+'\n').encode())
                    except BrokenPipeError:
                        # A SIGTERM can interrupt an in-flight status poll.
                        continue

        listener = threading.Thread(target=respond, daemon=True)
        listener.start()

        def cleanup():
            stop.set()
            listener.join(timeout=1)
            server.close()
            self.control.unlink()
            self.assertFalse(listener.is_alive())

        self.addCleanup(cleanup)
        return [self.mock, 'record', '--seconds', '1', '--out', self.out, '--tinycap', self.fake]

    def test_capture_with_fake_tinycap_and_replay(self):
        invoke(*self.device())
        self.assertEqual(self.log.read_text(), '-- -D 0 -d 24 -c 9 -r 16000 -b 24 -p 640 -n 4')
        self.assertGreater(len(self.queries), 2)
        self.assertEqual(set(self.queries), {'status'})
        self.assertEqual(self.source.read_bytes(), (self.out / 'capture.raw').read_bytes())
        second = self.work / 'replay'
        invoke(self.bin, 'replay', '--raw', self.out / 'capture.raw', '--out', second,
               '--array', self.out / 'array.txt')
        for wav in self.out.glob('*.wav'):
            self.assertEqual(wav.read_bytes(), (second / wav.name).read_bytes())

    def test_latch_and_software_mute(self):
        cmd = self.device(mute_after=0)
        for state in ('1\n', 'unknown\n', '0\n'):
            self.latch.write_text(state)
            invoke(*cmd, success=False)
            self.assertFalse(self.log.exists())
            self.assertFalse(self.out.exists())
        self.assertEqual(self.queries, ['status'])

    def test_mute_mid_recording_discards_all_audio(self):
        invoke(*self.device(mute_after=4), success=False)
        self.assertTrue(self.log.exists())
        self.assertFalse(self.out.exists())

    def test_truncated_mute_status(self):
        invoke(*self.device(payload=b'{"ok":true,"muted":false\n'), success=False)
        self.assertFalse(self.log.exists())

    def test_tinycap_eof_and_wav_header(self):
        cmd = self.device()
        for data in (bytes(19000), b'RIFF'+bytes(27200)):
            self.source.write_bytes(data)
            invoke(*cmd, success=False)
            self.assertFalse(self.out.exists())

    @contextmanager
    def serving(self, *options):
        path = self.work / 'mic.sock'
        with subprocess.Popen([self.mock, 'serve', '--socket', path, '--tinycap', self.fake,
                               *options], stderr=subprocess.PIPE) as proc:
            try:
                for _ in range(200):
                    if path.exists() or proc.poll() is not None:
                        break
                    time.sleep(.01)
                self.assertTrue(path.exists())
                self.assertFalse(self.log.exists())
                yield path
            finally:
                proc.terminate()
                try:
                    proc.wait(timeout=3)
                except subprocess.TimeoutExpired:
                    proc.kill()
                    proc.wait(timeout=3)
                    raise
            self.assertEqual(proc.returncode, 0, proc.stderr.read())
        self.assertFalse(path.exists())
        self.assertFalse(list(self.work.glob('*.wav')))

    def check_lifecycle(self, messages):
        active, seen, blocks = set(), set(), []
        for message in messages:
            self.assertEqual(message['sample'], len(blocks)*HOP)
            if message['type'] == 'source_added':
                self.assertNotIn(message['id'], seen)
                active.add(message['id'])
                seen.add(message['id'])
            elif message['type'] == 'source_removed':
                self.assertIn(message['id'], active)
                active.remove(message['id'])
            else:
                self.assertEqual(message['type'], 'audio')
                ids = [s['id'] for s in message['sources']]
                self.assertCountEqual(ids, active)
                blocks.append(message)
        self.assertFalse(active)
        return blocks

    def test_stream_on_demand(self):
        self.device()
        raw = bytearray(self.raw.read_bytes())
        # Preserve all nine lanes, including bytes the DSP never uses and
        # newline characters that must not be interpreted as JSON boundaries.
        raw[::3] = b'\n' * (len(raw)//3)
        self.source.write_bytes(raw)
        frames = self.replay('--keyword', self.word, raw=self.source)
        with self.serving('--keyword', self.word) as path:
            with source_client.subscribe(path) as messages:
                blocks = self.check_lifecycle(list(messages))
        # The final hop needs lookahead and must not be flushed on capture loss.
        self.assertEqual(len(blocks), len(raw)//(HOP*27)-1)
        self.assertEqual(b''.join(b['raw'] for b in blocks), raw[:len(blocks)*HOP*27])
        self.assertEqual(max(len(b['sources']) for b in blocks), 3)
        self.assertFalse(blocks[0]['sources'])
        outputs = [(self.out / f'source-{i}.wav').read_bytes()[44:] for i in (1, 2, 3)]
        target = (self.out / 'target.wav').read_bytes()[44:]
        locked = set()
        for block, frame in zip(blocks, frames):
            begin = block['sample'] * 2
            end = begin + HOP * 2
            expected = {t['id']: (slot, t['deg']) for slot, t in enumerate(frame['tracks'])
                        if t['deg'] >= 0}
            self.assertCountEqual([s['id'] for s in block['sources']], expected.keys())
            for source in block['sources']:
                slot, bearing = expected[source['id']]
                self.assertEqual(source['azimuth_deg'], bearing)
                self.assertEqual(source['pcm'], outputs[slot][begin:end])
                if slot == frame['lock']:
                    self.assertEqual(source['pcm'], target[begin:end])
                    locked.add(source['id'])
        self.assertEqual(len(locked), 1)

    def test_stream_slot_reuse_and_reconnect(self):
        self.device()
        sound = scene.tone(.6, 139, 1.65)*.06
        signal = np.zeros(4*RATE)
        signal[:len(sound)] = sound
        signal[2*RATE:2*RATE+len(sound)] = sound
        self.source.write_bytes(scene.pack(scene.project([(signal, 40)])))
        with self.serving() as path:
            # A stock mono consumer must never be handed multiplexed audio.
            with socket.socket(socket.AF_UNIX) as peer:
                peer.settimeout(2)
                peer.connect(str(path))
                peer.sendall(b'{"v":1,"id":1,"cmd":"stream_mono","args":{}}\n')
                self.assertEqual(peer.recv(1), b'')
            self.assertFalse(self.log.exists())
            for _ in range(2):
                with source_client.subscribe(path) as messages:
                    items = list(messages)
                self.check_lifecycle(items)
                events = [m for m in items if m['type'] != 'audio']
                self.assertEqual([e['type'] for e in events], ['source_added', 'source_removed']*2)
                self.assertNotEqual(events[0]['id'], events[2]['id'])
                self.assertLess(events[1]['sample'], 2*RATE)
                self.assertLess(events[3]['sample'], 4*RATE-HOP)

    def test_stream_mute_discards_pending_audio(self):
        self.device(mute_after=50)
        with self.serving() as path:
            with source_client.subscribe(path) as messages:
                items = list(messages)
        blocks = self.check_lifecycle(items)
        self.assertTrue(blocks)
        self.assertEqual(items[-1]['type'], 'source_removed')
        # First query precedes launch, then at most one full hop per allowed
        # read. The priming hop plus any partial input must stay private.
        self.assertLessEqual(len(blocks), 48)
        self.assertEqual(len(self.queries), 51)

    def test_stalled_reader_does_not_hold_capture(self):
        self.device()
        self.source.write_bytes(self.raw.read_bytes())
        with self.serving() as path, socket.socket(socket.AF_UNIX) as stalled:
            stalled.settimeout(3)
            stalled.connect(str(path))
            stalled.sendall(b'{"v":1,"id":1,"cmd":"stream_sources","args":{}}\n')
            # Leave the first connection open and unread. The next client must
            # still receive a fresh stream starting at sample zero.
            with source_client.subscribe(path) as messages:
                first = next(messages)
                self.assertEqual(first['sample'], 0)
                self.assertEqual(first['raw'], self.raw.read_bytes()[:HOP*27])
            with stalled.makefile('rb') as stream:
                partial = stream.read()
            self.assertGreater(len(partial), 0)
            self.assertLess(len(partial), self.raw.stat().st_size)

    def test_reader_rejects_truncated_audio(self):
        header = b'{"type":"audio","sample":0,"samples":256,"raw_bytes":6912,"sources":[{"id":1}]}\n'
        for payload in (header[:-1], header+bytes(6911), header+bytes(6912+511)):
            with self.assertRaises(EOFError):
                list(source_client._messages(io.BytesIO(payload)))
