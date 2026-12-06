Source: https://github.com/HookedBehemoth/sys-tune
Revision: 24132cfa26e569011a2028790575cd474f32cf95
GPL-2.0 license and notices retained. Original overlay omitted: Navidrome NX
provides its own Ultrahand frontend.
Local compatibility patch: NPDM keys use current program_id names and version
instead of deprecated title_id/process_category names; IDs are unchanged.
Navidrome NX streaming extension (API 5): local .nxstream queue descriptors,
authenticated HTTP(S) MP3 playback using a bounded 128 KiB curl buffer, cancellable
network reads, and non-seekable MP3 decoding. Existing IPC commands and local-file
playback remain supported. The module mounts SD for account/descriptor access,
initializes network/time services, uses a fixed 4 MiB heap and a 128 KiB playback
thread stack, and links curl/Jansson/mbedTLS. API 4 modules remain usable for
downloaded playback in the frontend but do not support streaming.
