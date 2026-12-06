# Navidrome NX for Ultrahand

Native overlay with album artwork, real playback progress, previous/next,
play/pause, Favorites → songs, Albums → songs, and Artists → albums → songs.
English and Spanish follow the console language. Lists are paged and retain the
selected row when returning from an album or artist.

The overlay uses a Navidrome NX extension of **sys-tune 2.0.0 / IPC API 5** for
background audio. It supports direct HTTP(S) streaming and optional SD downloads
as MP3 up to 192 kbps. Streaming is the default. Closing the overlay leaves
sys-tune playing; its own network connection continues without the frontend.
Library requests and optional downloads run on an overlay worker.

## Build

Docker is the only host build dependency:

```sh
./scripts/build-overlay.sh
```

Output: `dist/NavidromeNX-ultrahand.zip` and the extracted SD layout in
`dist/ultrahand/`. This does not change the regular NRO build.

Equivalent artifact-only build:

```sh
docker build --target overlay-artifact --output type=local,dest=dist/ultrahand .
```

## Install

1. Install a working Atmosphère setup and Ultrahand overlay loader first.
2. Sign in with the normal Navidrome NX app. The overlay reads the existing
   `/switch/navidrome_nx/config.json`; it does not have a separate login.
3. Stop playback and exit the normal app before using this player.
4. Copy `switch/` and `atmosphere/` from the built package to the SD root.
   The overlay goes to `/switch/.overlays/NavidromeNX.ovl` and the audio module
   to `/atmosphere/contents/4200000000000000/`. If sys-tune is already installed,
   back up that folder first: this is the same upstream service and title ID,
   not a second module to install beside it.
5. Reboot the console to start sys-tune, then open Navidrome NX in Ultrahand.

Streaming requires both the updated overlay and the included API 5 audio module.
An older API 4 module can still play downloaded files; the overlay asks you to
update and reboot when you try streaming with it.

If the module prevents booting, remove its `boot2.flag` from that contents
folder on the SD card to disable automatic startup.

## Controls

- A: select a row; the transport row toggles play/pause.
- L / R: previous / next track from any page.
- X: play/pause from any page.
- B: return to the previous list; from Home, close/return to Ultrahand.
- Stop and clear queue: available below the playback controls on every page;
  stops playback and releases the current queue, including its cache protection.
- Playback mode: toggle between **Streaming** (default) and **Download page**.
- Home → Play downloaded songs: browse songs already saved by this overlay and
  play them without downloading or making an audio network request. It lists
  downloads for the currently signed-in account; saved login is still required.

Select a song to queue its **displayed page, up to 10 tracks**, in server order,
starting at that song. In Streaming mode, audio starts as data arrives and needs
Wi-Fi throughout playback. No complete song is downloaded or saved to SD. In
Download page mode, wait until the download counter finishes before closing the
overlay; the page then plays offline. Play downloaded songs always uses existing
SD audio regardless of the mode setting. Previous/next and automatic advancement
work within the queued page. A failed download keeps the previous queue; B
cancels in-progress list/download operations, and Stop cancels pending playback.

## Limits and storage

- This is a separate player from the Borealis app and Android web remote; those
  continue to use the app's own queue. They do not control sys-tune.
- Streaming: fixed 128 KiB audio buffer, TLS certificate verification enabled,
  redirects rejected, and a 15-second no-data timeout. Stop/next interrupt a
  waiting network read. Seeking within a live stream is unsupported.
- The extended module has a fixed 4 MiB heap and 128 KiB playback-thread stack.
  Streaming queue descriptors in `/switch/navidrome_nx/overlay-streams` contain
  account identity and song metadata, never passwords or authenticated URLs.
  The service reads the saved login when opening each stream and rejects a
  descriptor for a different account. Logging out prevents later stream opens;
  an already-open connection may continue until stopped or the track ends.
- Cache: `/switch/navidrome_nx/overlay-cache`, at most 256 MiB of MP3 files,
  maximum 24 MiB per track. Files are written directly to SD using bounded curl
  buffers. No whole song is held in overlay RAM.
- Cache filenames are hashes of the account/server and song ID. Metadata sidecars
  contain titles and cover IDs, never passwords or authenticated URLs.
- Old cache entries are evicted before downloads; current/queued tracks are
  protected. If the protected queue fills the budget, use Stop and clear queue
  before downloading another page. Interrupted partial downloads are cleaned up
  at the next cache reservation.
- Cache persists across reboot/logout. To erase saved music, stop sys-tune and
  delete `overlay-cache` on the SD. Signing out in the app prevents new overlay
  requests; it does not stop an already cached sys-tune queue.
- Artwork: bounded 128 KiB download, at most 256×256 source pixels, rendered at
  128×128. Missing or invalid artwork uses a placeholder and does not interrupt
  music. Artwork requires network access when the current track changes.
- Library responses are downloaded to a temporary SD file (up to 8 MiB) and
  parsed one entry at a time, retaining only the displayed ten-item page.
  This includes Favorites, the complete Artists index, artist albums, and album
  songs. The temporary file is removed on success or failure.

## Validation status

Docker builds the `.ovl` and `exefs.nsp`. Native tests cover authenticated
browsing, pagination, account-separated filenames, streamed writes and byte
limits, cache eviction/protected tracks, metadata, and cancellation cleanup.
Streaming tests cover playback startup before the full response arrives,
reading a response larger than the buffer, cancellation, HTTP failures, redirect
rejection, and decoding an original MP3 test tone without seeking. Downloaded
listing and stream descriptors are tested for account separation.
The package check verifies the NRO magic, ExeFS contents, sysmodule program ID,
and boot flag.

On November 18, 2026, the user confirmed that Favorites opens successfully on
Switch after installing the response-memory fix via FTP. This confirms the
reported Favorites failure is resolved on that console. In-game audio mixing,
broader firmware / Atmosphère / Ultrahand compatibility, suspend/resume,
repeated open/close, artwork, and controller navigation still need dedicated
hardware validation.
Direct streaming, the new audio-module memory budget, and downloaded playback
from the new Home button still require Switch validation after installing both
updated files and rebooting.

## Upstream and licensing

- [libultrahand](https://github.com/ppkantorski/libultrahand), pinned at
  `548e491e19d791120ad3de05b4a7efea4ca00e34` (GPL-2.0 / upstream sub-license).
- [sys-tune](https://github.com/HookedBehemoth/sys-tune), pinned at
  `24132cfa26e569011a2028790575cd474f32cf95` (GPL-2.0).

Source and license notices are in `vendor/libultrahand/` and `vendor/sys-tune/`.
The new overlay sources are GPL-2.0-or-later. The sys-tune NPDM configuration
uses modern key names without changing its title ID or service protocol.
