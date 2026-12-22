"""Read the private audiod source stream with the Python standard library."""
from contextlib import contextmanager
import json
import socket


def _read(stream, size):
    data = stream.read(size)
    if len(data) != size:
        raise EOFError('truncated audiod audio block')
    return data


def _messages(stream):
    while line := stream.readline(512):
        if not line.endswith(b'\n'):
            raise EOFError('incomplete audiod header')
        message = json.loads(line)
        if message['type'] == 'audio':
            if (message['samples'] != 256 or message['raw_bytes'] != 256*9*3
                    or len(message['sources']) > 3):
                raise ValueError('unexpected audiod block size')
            message['raw'] = _read(stream, message['raw_bytes'])
            for source in message['sources']:
                source['pcm'] = _read(stream, message['samples']*2)
        elif message['type'] not in ('source_added', 'source_removed'):
            raise ValueError('unknown audiod message')
        yield message


@contextmanager
def subscribe(path, timeout=3):
    """Yield an iterator over events and complete, time-aligned audio blocks."""
    with socket.socket(socket.AF_UNIX) as client:
        client.settimeout(timeout)
        client.connect(str(path))
        client.sendall(b'{"v":1,"id":1,"cmd":"stream_sources","args":{}}\n')
        with client.makefile('rb') as stream:
            yield _messages(stream)
