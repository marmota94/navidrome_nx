// SPDX-License-Identifier: GPL-2.0-or-later
#include <memory>

#define DR_MP3_IMPLEMENTATION
#define DRMP3_DATA_CHUNK_SIZE DRMP3_MIN_DATA_CHUNK_SIZE
#include "../../vendor/sys-tune/sys-tune/source/impl/dr_mp3.h"

namespace overlay {
bool playableMp3(const char* path) {
    auto decoder = std::make_unique<drmp3>();
    if (!drmp3_init_file(decoder.get(), path, nullptr)) return false;
    const bool hasAudio = drmp3_read_pcm_frames_s16(decoder.get(), 1, nullptr) == 1;
    drmp3_uninit(decoder.get());
    return hasAudio;
}
}
