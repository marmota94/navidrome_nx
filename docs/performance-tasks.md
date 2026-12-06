# Performance tasks

Findings from a code read (not measured on hardware). Ordered by expected impact.

## High impact

- [x] **1. Start playback before the full download finishes**
  - `src/main.cpp` `play()` downloads the entire MP3 (`api->request("stream", ..., 64 MiB)`) before `Mix_LoadMUS_RW`.
  - Feed SDL_mixer from a custom `SDL_RWops` backed by a background download (growing buffer; support seeks within downloaded bytes, block or fail beyond them). `src/http_audio_stream.hpp` is a starting point.
  - Interim: move `SongCache::save` (`src/song_cache.hpp`) off the critical path; start playback first, then write and `fsync` the cache file.
  - On a cache hit, open the file with `SDL_RWFromFile` instead of reading it fully into memory with `SongCache::load`.
  - Done: `src/stream_buffer.hpp` downloads in chunks on its own thread; `src/stream_rwops.hpp` exposes it to SDL with an unknown size, so mpg123 skips its end-of-file tag probe. `Mix_LoadMUS_RW` runs in the job, cached songs open with `SDL_RWFromFile`, and the cache write happens on the download thread after completion. Track end now comes from `Mix_HookMusicFinished`, so polling never waits on the mixer lock while a read waits for data.

- [x] **2. Reuse HTTP connections**
  - `Api::request` (`src/api.hpp`) creates a new `curl_easy` handle per call, so every request pays a TCP connect and an mbedTLS handshake.
  - Use a `thread_local` CURL handle reset with `curl_easy_reset`, or a `CURLSH` sharing `CURL_LOCK_DATA_CONNECT` and `CURL_LOCK_DATA_SSL_SESSION` (with lock callbacks, since the main job and cover job run on different threads).
  - Affects `fetchCatalog` (up to 100 sequential `search3` calls), `fetchHome` (5 calls), and Home covers (up to 60 calls).
  - `authenticatedUrl` creates a throwaway handle just for `curl_easy_escape`; pass `nullptr` on libcurl versions that allow it, or reuse the request handle.
  - Done: each `Api` owns a `CURLSH` sharing DNS, TLS sessions and connections (with mutexes). `std::async` starts a new thread per job, so a `thread_local` handle would not have helped covers. Escaping uses no handle on libcurl 7.82+ and a per-thread handle on older versions (devkitPro ships 7.69.1).

- [x] **3. Request compressed responses**
  - Set `CURLOPT_ACCEPT_ENCODING` to `""` in `Api::request`. zlib is already linked.
  - Large JSON responses (`search3` pages of 500, `getStarred2`, `getPlaylist`) shrink substantially when the server sends gzip.
  - Note: `Transfer::limit` counts decoded bytes, which is the desired behavior.
  - Done. Streams use a 15-second stall limit instead of a fixed 180-second timeout, since playback now reads while downloading.

- [x] **4. Unblock and parallelize cover loading**
  - `pollCovers` (`src/main.cpp`) runs one `coverJob` at a time and skips fetching while `job.valid()`, so no covers load during track buffering.
  - Allow 2–4 concurrent cover fetches and do not gate them on `job`.
  - Done: up to 3 concurrent fetches, deduplicated by key.

## Medium impact (frame hitches)

- [x] **5. Spread JPEG decoding across frames**
  - Every `show()`/`showHome()` rebuilds images; `pollCovers` then calls `setImageFromMemory` for all visible cached covers in a single frame (up to ~60 on Home).
  - Cap decodes per frame (2–4), or decode with `stbi_load_from_memory` on a worker thread and upload RGBA on the main thread.
  - Stop copying `coverTargets` and building `"256:" + id` keys every frame; keep a dirty flag and return early once every target has a texture.
  - Done: at most 3 decodes per frame; keys are built once per target, and polling stops once every target has a texture or a failed fetch.

- [x] **6. Cache lyrics text layout**
  - `src/lyrics_screen.hpp` calls `nvgTextBoxBounds` and `nvgTextBreakLines` for every visible line every frame.
  - Cache row heights and line breaks per lyric line; invalidate on text size or width change.

- [x] **7. Move large sorts off the main thread**
  - `cycleOrder` runs `sortEntries` (`stable_sort`, up to 50,000 entries) on the main thread; `compareNames` lowercases per character on every comparison.
  - Precompute lowercase sort keys once per catalog load, or sort inside a `launch()` job.

## Low impact (cleanups)

- [x] **8. Move instead of copy in completion lambdas**
  - `loadAlbums` search path captures `all` (up to 10,000 entries) by copy, then copies again into `searchAlbums`.
  - Same pattern in `loadHome` (`rows`), `loadFavorites`, `loadArtist`, `loadAlbum`, and remote `search`/`favorites`.
  - Follow `loadCollection`: `entries = std::move(entries)` capture and move into the member.

- [x] **9. Reuse the starred list**
  - `fetchHome` downloads the full `getStarred2` response for 12 songs; Favorites fetches it again. Keep the result and reuse it until refresh.

- [x] **10. Keep the sys-tune stream buffer topped up**
  - `HttpAudioStream::read` (`src/http_audio_stream.hpp`) only drives curl when the ring buffer is empty, so the 128 KB buffer drains fully before refilling and a network stall at that moment causes an underrun.
  - Call `curl_multi_perform` (non-blocking) whenever the buffer is below about half full.

- [x] **11. Drop the invisible bubble stroke**
  - `MusicSurface::draw` strokes each bubble with alpha 5; remove it to save tessellation every frame.

- [x] **12. Build flags**
  - Add `-flto` and `-Wl,--gc-sections` (the build already uses `-ffunction-sections`). Expect modest size and speed gains; verify with Borealis.
  - Done: `-flto=auto`, `-fdata-sections`, `-Wl,--gc-sections`. App, overlay and sys-tune build. The NRO shrinks from 10,574,509 to 10,513,069 bytes (ELF text 8,723,883 to 8,662,643); runtime speed on hardware is not measured.

## Verification

- Measure time from track selection to first audio, before and after tasks 1–3.
- Measure Home load time to all covers visible, before and after tasks 2 and 4.
- Watch for frame drops when returning to Home and on the lyrics screen (tasks 5 and 6).
