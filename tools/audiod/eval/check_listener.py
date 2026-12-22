"""Host integration checks with the real, pinned Alexa networks."""
import os
import subprocess
import unittest

import numpy as np

from .. import scene
from . import compare, rooms, wakes


class Listener(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        build = compare.HERE.parent / 'build'
        cls.cmd = [build/'wake-replay', '--models', build/'oww', '--runtime', os.environ['ORT_LIB']]
        for name, sha in wakes.MODELS.items():
            if compare.digest((build/'oww'/name).read_bytes()) != sha:
                raise ValueError(f'unexpected model: {name}')
        cls.word = rooms.read(build/'alexa-voices/Samantha-wake.wav').astype('<i2')

    def setUp(self):
        self.length = 6*rooms.RATE
        self.pcm = np.zeros(self.length, '<i2')
        start = 2*rooms.RATE
        self.pcm[start:start+len(self.word)] = self.word
        self.data = np.zeros(self.length//rooms.HOP, compare.RESULT)
        self.raw = np.frombuffer(scene.pack(scene.project([(self.pcm/32768., 145)])),
                                 'u1').reshape(-1, 9, 3)

    def listen(self, mode):
        return wakes.detect(self.cmd, mode, wakes.wire(self.raw, self.data))

    def test_untracked_and_duplicate_suppression(self):
        self.assertEqual(self.listen('tracks'), [])
        event, = self.listen('combined')
        self.assertIsNone(event['source_id'])
        self.assertLessEqual(compare.error(event['azimuth_deg'], 145), 20)
        self.assertGreaterEqual(event['emitted_sample'], event['sample'])
        self.data['tracks'][:, 0, 1] = (30, 145)
        self.data['audio'][:, 0, 0] = self.pcm.reshape(-1, rooms.HOP)
        event, = self.listen('combined')
        self.assertEqual(event['source_id'], 30)

    def test_replay_after_the_word_and_expired_evidence(self):
        # A silent track opens after the final phoneme. Its only positive
        # evidence must come from the requested directional prefix.
        self.data['tracks'][170:, 0, 1] = (15, 145)
        self.assertFalse(self.listen('tracks'))
        event, = self.listen('replay')
        self.assertEqual(event['source_id'], 15)
        self.assertGreaterEqual(event['emitted_sample'], 170*rooms.HOP)
        self.data['tracks'][:240] = 0
        self.assertFalse(self.listen('replay'))

    def test_id_replacement_and_slot_reordering(self):
        # Silence on every other stream so the raw channels cannot help.
        self.raw = np.zeros_like(self.raw)
        self.data['tracks'][:, 0, 1:3] = [(10, 20), (17, 145)]
        self.data['audio'][:, 1, 0] = self.pcm.reshape(-1, rooms.HOP)
        self.data['tracks'][140:, 0, 1:3] = [(17, 145), (10, 20)]
        self.data['audio'][140:, :2, 0] = self.data['audio'][140:, 1::-1, 0].copy()
        event, = self.listen('tracks')
        self.assertEqual(event['source_id'], 17)
        self.data['tracks'][140:, 0, 1, 0] = 99
        self.assertFalse(self.listen('tracks'))

    def test_transport_fails_closed(self):
        block = wakes.wire(self.raw, self.data[:1])
        for bad in [block[:-1], block*2, block.replace(b'6912', b'6911'),
                    block.replace(b'"sources"', b'"growth_deg":[360],"sources"')]:
            with self.assertRaises(subprocess.CalledProcessError):
                wakes.detect(self.cmd, 'tracks', bad)

    def test_growth_only_breaks_a_tie_between_alexa_detections(self):
        self.raw = np.zeros_like(self.raw)
        self.data['tracks'][:, 0, 1:3] = [(10, 90), (17, 355)]

        def ranked():
            wire = wakes.wire(self.raw, self.data)
            wire = wire.replace(b'"sources"', b'"growth_deg":[0,90],"sources"')
            for angle in (90, 355):
                key = f'"azimuth_deg":{angle}'.encode()
                wire = wire.replace(key+b'}', key+b',"snr_db":7.3,"held":false}')
            return wakes.detect(self.cmd, 'combined', wire)

        self.assertFalse(ranked())
        self.data['audio'][:, 0, 0] = self.pcm.reshape(-1, rooms.HOP)
        event, = ranked()
        self.assertEqual((event['source_id'], event['growth_rank']), (10, 2))
        self.data['audio'][:, 1, 0] = self.pcm.reshape(-1, rooms.HOP)
        event, = ranked()
        self.assertEqual((event['source_id'], event['growth_rank']), (17, 1))

    def test_causal_scoring(self):
        tracks = np.zeros((5, 4, 2))
        tracks[2, 0] = (1, 145)
        onset = 3*rooms.HOP
        self.assertEqual(wakes.availability(tracks, 145, 0, onset, onset+512), 'during')
        self.assertEqual(wakes.availability(tracks, 145, 1, onset, onset+512), 'present')
        event = dict(sample=onset, emitted_sample=onset+2*rooms.RATE,
                     source_id=1, azimuth_deg=145)
        self.assertFalse(wakes.score([event], onset, onset+512, 145, 0)['hit'])
