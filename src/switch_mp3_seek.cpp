#include <SDL2/SDL_mixer.h>
#include <mpg123.h>
#include <cstdint>

// StreamBuffer retains every byte, but an unknown length at open disables backward seeks in mpg123.
extern "C" int __real_mpg123_open_handle(mpg123_handle*, void*);
extern "C" int __wrap_mpg123_open_handle(mpg123_handle* decoder, void* source) {
    if (mpg123_param(decoder, MPG123_ADD_FLAGS, MPG123_FORCE_SEEKABLE, 0) != MPG123_OK)
        return MPG123_ERR;
    return __real_mpg123_open_handle(decoder, source);
}

// SDL_mixer 2.0.4 sends mixer frames to mpg123, which seeks in decoded MP3 frames.
static constexpr off_t decodedFrames(off_t frames, long rate, int mixerRate) {
    return static_cast<std::int64_t>(frames) * rate / mixerRate;
}
static_assert(decodedFrames(30 * 48000, 44100, 48000) == 30 * 44100);
static_assert(decodedFrames(48001, 48000, 48000) == 48001);

extern "C" off_t __real_mpg123_seek(mpg123_handle*, off_t, int);
extern "C" off_t __wrap_mpg123_seek(mpg123_handle* decoder, off_t frames, int whence) {
    if (whence == SEEK_SET && frames > 0) {
        int mixerRate;
        long rate;
        // Keep MPG123_NEW_FORMAT pending for the mixer when resuming a saved track.
        if (!Mix_QuerySpec(&mixerRate, nullptr, nullptr) || mixerRate <= 0 ||
            mpg123_getformat2(decoder, &rate, nullptr, nullptr, 0) != MPG123_OK || rate <= 0)
            return MPG123_ERR;
        frames = decodedFrames(frames, rate, mixerRate);
    }
    return __real_mpg123_seek(decoder, frames, whence);
}
