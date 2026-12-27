"""Local Navidrome fixture for the actual Aurore app screens; no real account."""
import hashlib
import http.server
import io
import json
import math
import os
import struct
import subprocess
import threading
import urllib.parse
import wave
import zlib

ARTISTS = [{'id': f'artist-{i}', 'name': f'Artist {i}'} for i in range(3)]
ALBUMS = [{'id': f'album-{i}', 'name': f'Album {i:02}', 'artist': f'Artist {i % 3}', 'coverArt': f'cover-{i}', 'created': '2026-11-01'} for i in range(56)]
SONGS = [{'id': f'song-{i}', 'title': f'Track {i:02}', 'artist': f'Artist {i % 3}', 'album': f'Album {i // 2:02}', 'coverArt': f'cover-{i // 2}', 'duration': 20, 'suffix': 'flac', 'bitRate': 900, 'samplingRate': 44100, 'bitDepth': 16, 'channelCount': 2} for i in range(12)]
PLAYLIST = [dict(SONGS[i % len(SONGS)], id=f'song-{i}', title=f'Track {i:02}', coverArt=f'playlist-cover-{i}') for i in range(72)]

PLAYLIST_INFO = {'id': 'playlist-0', 'name': 'Evening playlist', 'songCount': len(PLAYLIST), 'coverArt': 'playlist-cover'}

def png(seed):
    color = hashlib.sha256(seed.encode()).digest()
    def chunk(kind, data):
        return struct.pack('>I', len(data)) + kind + data + struct.pack('>I', zlib.crc32(kind + data))
    rows = b''.join(b'\0' + bytes(channel for x in range(64) for channel in (30 + (color[0] + x * 2) % 170, 25 + (color[1] + y * 2) % 170, 50 + color[2] % 150)) for y in range(64))
    return b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', 64, 64, 8, 2, 0, 0, 0)) + chunk(b'IDAT', zlib.compress(rows)) + chunk(b'IEND', b'')

frame = b''.join(struct.pack('<hh', int(6000 * math.sin(i * math.tau * 440 / 22050)), int(3000 * math.sin(i * math.tau * 220 / 22050))) for i in range(22050))

def tone(seconds):
    wav = io.BytesIO()
    with wave.open(wav, 'wb') as output:
        output.setparams((2, 2, 22050, 0, 'NONE', 'not compressed'))
        output.writeframes(frame * seconds)
    return wav.getvalue()

wav = tone(20)
short_wav = tone(2)

class Server(http.server.BaseHTTPRequestHandler):
    def log_message(self, *_):
        pass
    def do_POST(self):
        endpoint = urllib.parse.urlsplit(self.path).path.split('/')[-1]
        if endpoint not in ('createPlaylist.view', 'updatePlaylist.view'):
            self.send_error(405)
            return
        if self.headers.get_content_type() != 'application/x-www-form-urlencoded':
            self.send_error(415)
            return
        form = urllib.parse.parse_qs(self.rfile.read(int(self.headers.get('Content-Length', '0'))).decode())
        self.serve(form)

    def do_GET(self):
        self.serve()

    def serve(self, form=None):
        url = urllib.parse.urlsplit(self.path)
        if url.path == '/end-stalled-stream':
            self.server.end_stall.set()
            self.send_response(204)
            self.end_headers()
            return
        query = urllib.parse.parse_qs(url.query)
        expected = hashlib.md5(('test-secret' + query.get('s', [''])[0]).encode()).hexdigest()
        if query.get('u') != ['test-user'] or query.get('t') != [expected]:
            self.send_error(401); return
        query.update(form or {})
        endpoint = url.path.split('/')[-1].removesuffix('.view')
        body = {'status': 'ok'}
        if endpoint == 'getAlbumList2':
            offset = int(query.get('offset', ['0'])[0]); size = int(query.get('size', ['50'])[0])
            body['albumList2'] = {'album': ALBUMS[offset:offset+size]}
        elif endpoint == 'search3':
            term = query.get('query', [''])[0].lower().strip('"')
            result = {}
            for kind, values in [('artist', ARTISTS), ('song', SONGS), ('album', ALBUMS)]:
                matches = [item for item in values if term in ' '.join(
                    (item.get('title', item.get('name', '')), item.get('artist', ''))).lower()]
                offset = int(query.get(kind+'Offset', ['0'])[0]); count = int(query.get(kind+'Count', ['0'])[0])
                result[kind] = matches[offset:offset+count]
            body['searchResult3'] = result
        elif endpoint == 'getStarred2': body['starred2'] = {'song': PLAYLIST, 'album': ALBUMS[:3]}
        elif endpoint == 'getRandomSongs': body['randomSongs'] = {'song': SONGS[:int(query.get('size', ['12'])[0])]}
        elif endpoint == 'getAlbum':
            entry = next((album for album in ALBUMS if [album['id']] == query.get('id')), ALBUMS[0])
            body['album'] = dict(entry, song=SONGS[:6])
        elif endpoint == 'getArtist':
            entry = next((artist for artist in ARTISTS if [artist['id']] == query.get('id')), ARTISTS[0])
            body['artist'] = dict(entry, album=ALBUMS[:4])
        elif endpoint == 'getSong':
            body['song'] = next((song for song in PLAYLIST if [song['id']] == query.get('id')), {})
        elif endpoint == 'getSimilarSongs2':
            body['similarSongs2'] = {'song': [PLAYLIST[i] for i in (0, 3, 6, 3)]} if query.get('id') == ['song-0'] else {'song': []}
        elif endpoint == 'getPlaylists':
            playlists = {'playlist-0': PLAYLIST_INFO, **self.server.saved_playlists}
            body['playlists'] = {'playlist': [{field: value for field, value in entry.items() if field != 'entry'}
                                             for entry in playlists.values()]}
        elif endpoint == 'getPlaylist':
            key = query.get('id', [''])[0]
            body['playlist'] = self.server.saved_playlists.get(key, dict(PLAYLIST_INFO, entry=PLAYLIST))
            if key == 'partial':
                body['playlist'] = dict(PLAYLIST_INFO, id=key, entry=PLAYLIST[:2])
        elif endpoint in ('createPlaylist', 'updatePlaylist'):
            tracks = {song['id']: song for song in PLAYLIST}
            name = query.get('name', [''])[0]
            key = query.get('playlistId', [''])[0]
            playlist = self.server.saved_playlists.get(key)
            if key == 'playlist-0' and playlist is None:
                playlist = dict(PLAYLIST_INFO, entry=PLAYLIST)
            song_ids = query.get('songIdToAdd' if endpoint == 'updatePlaylist' else 'songId', [])
            if (key and playlist is None or not key and (endpoint == 'updatePlaylist' or not name)
                    or any(song_id not in tracks for song_id in song_ids)):
                self.send_error(400)
                return
            updated = [tracks[song_id] for song_id in song_ids]
            if endpoint == 'updatePlaylist':
                updated = playlist['entry'] + updated
            if not key:
                number = sum(key.startswith('saved-playlist-') for key in self.server.saved_playlists)
                key = f'saved-playlist-{number}'
            elif endpoint == 'createPlaylist':
                name = playlist['name']
            self.server.saved_playlists[key] = dict(playlist or {}, id=key, name=name or playlist['name'],
                                                    songCount=len(updated), entry=updated)
            if endpoint == 'createPlaylist':
                body['playlist'] = self.server.saved_playlists[key]
        elif endpoint == 'getLyricsBySongId' and query.get('id') != ['song-2']:
            body['lyricsList'] = {'structuredLyrics': [{'synced': True, 'line': [{'start': i * 1000, 'value': f'Lyrics line {i+1}'} for i in range(24)]}]}
        elif endpoint == 'getLyrics' and query.get('title') == ['Track 02']:
            body['lyrics'] = {'value': 'Plain line one\nPlain line two'}
        raw = json.dumps({'subsonic-response': body}).encode()
        if endpoint == 'getCoverArt': raw = png(query.get('id', ['cover'])[0])
        elif endpoint == 'stream':
            if query.get('id') == ['song-3'] and self.server.fail_next_song:
                self.server.fail_next_song = False
                raw = b'{"subsonic-response":{"status":"failed","error":{"code":70}}}'
            else:
                raw = short_wav if query.get('id') == ['song-11'] else wav
        self.send_response(200); self.send_header('Content-Length', str(len(raw))); self.end_headers()
        try:
            if endpoint == 'stream' and query.get('id') == ['song-1'] and self.server.stall_next_song:
                self.server.stall_next_song = False
                # Play the prefix, then close the response before its declared end.
                self.wfile.write(raw[:44144])
                self.wfile.flush()
                self.server.end_stall.wait(timeout=12)
            else:
                self.wfile.write(raw)
        except (BrokenPipeError, ConnectionResetError): pass

with http.server.ThreadingHTTPServer(('127.0.0.1', 0), Server) as server:
    threading.Thread(target=server.serve_forever, daemon=True).start()
    env = dict(os.environ, NAVIDROME_UI_SERVER=f'http://127.0.0.1:{server.server_port}')
    binary = os.path.abspath('build.ui/navidrome_ui_tests')
    try:
        for locale in ['en-US', 'es-419']:
            server.saved_playlists = {}
            server.stall_next_song = True
            server.fail_next_song = True
            server.end_stall = threading.Event()
            subprocess.run([binary], env=dict(env, NAVIDROME_UI_LANG=locale), check=True)
    finally:
        server.shutdown()
