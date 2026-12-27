# Navidrome NX pending tasks

This checklist comes from the 2026-12-11 review of `perf/port`, including its staged progressive-streaming changes. Start with playback stability, then add scrobbling. File links point to the entry points reviewed on this branch.

## Pre-merge playback fixes

- [x] **Give active HTTP requests separate connection caches.** Idle easy handles go back into a bounded pool for reuse. DNS and TLS sessions remain shared. The native API test verifies that sequential requests reuse a connection even across worker handoffs. [HTTP handle pool](../src/api.hpp#L82) · [libcurl share API](https://curl.se/libcurl/c/CURLSHOPT_SHARE.html)
- [x] **Keep libcurl lock callbacks valid through cleanup.** The idle handles are destroyed before the share handle, and the callbacks' mutexes outlive both. [Share handle and mutexes](../src/api.hpp#L81)
- [x] **Keep Pause and the UI responsive when network audio stalls.** The UI dispatches streamed mixer controls off-thread, and elapsed time excludes periods when a stream read is waiting for data. Desktop mixers that require a known MP3 length can retry from the completed buffer without another download. Switch verification is listed below. [Pause handler](../src/main.cpp#L347) · [Stream buffer](../src/stream_buffer.hpp)
- [x] **Distinguish failed downloads from natural track completion.** A failed stream displays an error and leaves the current item selected. Press Play to retry it, or skip to another item. [Playback logic](../src/main.cpp)
- [x] **Protect in-progress song cache writes.** Saves serialize across cache instances. The native test covers overlaps for the same track and for different tracks. [Cache commit](../src/song_cache.hpp#L122)

## Fix existing app, overlay, and remote bugs

- [x] **Protect sys-tune decoder lifetime during progress polling.** Progress queries and seeking share the decoder lock with audio reads. The active decoder is cleared on every exit path before it is freed. Switch verification is listed below. [Stats reader](../vendor/sys-tune/sys-tune/source/impl/music_player.cpp#L621)
- [x] **Keep overlay autoplay going when prefetch is late.** The bundled sys-tune advances when a late track arrives after natural queue completion. Pause and Stop cancel the automatic restart. [Prefetch](../overlay/source/main.cpp#L149)
- [x] **Reject invalid overlay cache downloads.** The overlay checks for decodable MP3 audio before caching or queueing a track. The native regression covers an HTTP 200 API error, cache cleanup, queue file protection, and a valid retry. [Overlay cache](../overlay/source/cache.hpp#L74)
- [x] **Retry canceled overlay artwork requests.** Canceling a cover request clears its request marker so the overlay can retry after browsing. The Switch loaded the cover after reentering Favorites without changing tracks. [Artwork polling](../overlay/source/main.cpp#L315)
- [x] **Enforce the artwork cache limit on large playlist grids.** The cache keeps up to 64 entries and evicts the least recently used library cover while preserving the active player cover. [Artwork eviction](../src/main.cpp#L181) · [Grid artwork](../src/main.cpp#L454)
- [x] **Make phone Disconnect survive an in-flight status response.** Disconnect cancels pending requests and invalidates the pairing session. A late response cannot reopen the controls or restore stale credentials. [Remote polling and pairing](../resources/remote/app.js) · [Regression tests](../tests/remote_app_test.js)
- [x] **Make the phone Play button work after Stop or queue completion.** Play starts the selected track and is disabled when the queue is empty. [Phone button state](../resources/remote/app.js) · [Playback command handling](../src/main.cpp#L1009)

## Build new features in this order

1. [ ] **Scrobbling and playback history.** Report qualifying listens from the full-screen app without blocking playback. Verify that played songs update the server history and Home shelves, and that early skips, failures, and retries do not inflate play counts. [Home shelves](../src/home_data.hpp#L17) · [Navidrome play-count rules](https://www.navidrome.org/docs/developers/subsonic-api/#play-counts-and-scrobbling)
2. [ ] **Editable Up Next on Switch and phone.** Add Play Next, Add to Queue, remove, and reorder. Keep both controls in sync, then add phone browsing for albums, artists, and playlists. [App queue selection](../src/main.cpp#L405) · [Remote commands](../src/main.cpp#L961)
3. [ ] **Favorite and playlist edits.** Add star and unstar for songs and albums, with Home and Favorites updating after a successful change. Then add tracks to playlists the account can edit. [Favorites loading](../src/main.cpp#L712) · [Navidrome playlist API](https://www.navidrome.org/docs/developers/subsonic-api/#playlists)
4. [ ] **Playable offline downloads.** Let users play stored tracks without a server connection and pin tracks against eviction. Keep metadata and quota rules account-scoped, then add album and playlist downloads. [Downloads screen](../src/settings_screen.hpp#L40) · [Song cache](../src/song_cache.hpp)
5. [ ] **Expand seek and resume tests.** Verify lyric timing after seeks on SD-cached tracks and compare original and transcoded streams. [Playback limitations](../README.md#limitations) · [Switch MP3 seek handling](../src/switch_mp3_seek.cpp)
6. [ ] **Longer Ultrahand background playback.** After fixing late prefetch, refill the queue while the overlay is open. Continuous playback with the overlay closed requires sysmodule work. The performance checklist marks sys-tune stream buffering complete, but the current overlay still queues downloaded local files. [Performance checklist](performance-tasks.md#low-impact-cleanups) · [Overlay limitations](ultrahand.md)

## Verification baseline

- [x] The native test suite passed in Docker during implementation.
- [x] The English and Spanish desktop UI suites passed on the earlier playback-error implementation.
- [x] Linux checks with a real MP3 verified progressive startup, underrun timing, and truncation handling with SDL_mixer 2.0.4. A separate SDL_mixer 2.6.2 check verified retry from the completed buffer with one HTTP request.
- [x] The Switch app and overlay built, and the overlay passed its header, ExeFS, program ID, and boot flag checks.
- [x] Focused local checks reproduced the phone Disconnect race and overlapping cache-write failure.
- [x] The app and overlay cross-builds, overlay package inspection, native suite, Node remote regressions, and both desktop UI locales passed. The desktop suite verified Pause and retry for a stalled stream, a grid with 72 covers, and remote Play after Stop and queue completion.
- [x] On Switch, real MP3 playback started before the fixture finished sending audio. Controller Pause and resume responded during a network stall. A truncated response showed an error and Play retried the same track successfully.
- [x] On Switch, the overlay advanced from a short track to its delayed successor. Pause held the current track until the next manual Play, and Stop left the queue empty after the delayed response. An API error body left the queue intact, and a valid retry played. Interrupted artwork loaded after browsing.
- [x] On Switch, the playlist grid fetched all 72 distinct covers and reloaded the first covers when revisited. The desktop suite measured the 64-entry limit directly. Live remote commands restarted playback after Stop and queue completion. Disconnect passed with the Switch-served page and a delayed authenticated status response in a simulated browser DOM.
- [x] On Switch with a live library, Guest DJ added two songs in order. The guest could not stop playback, and revocation blocked further requests. Queue move and undo preserved the selected song. Pause held the clock, and artwork and lyrics loaded.
- [x] On Switch, both streams started before buffering finished. After buffering, each accepted seeks to 40, 10, 65 and 0 seconds. A paused seek held at 30 seconds until playback resumed.
- [x] Restoring a saved queue with 30 seconds left advanced to the next song after 30.66 seconds. Seeking to 15 seconds before each track's reported end took 16.34 seconds to advance and 16.28 seconds to finish the queue. The decoder warned about extra data after the declared end on both tracks. Play restarted the last track.
- [ ] Verify on Switch that finishing prefetch during Pause shows “Ready” and leaves the playback indicator and position paused.

See the [README test commands](../README.md#automated-checks-and-validation) and [performance measurements](performance-tasks.md#verification) when validating fixes.
