#pragma once
#include <SDL2/SDL.h>
#include "stream_buffer.hpp"

// SDL reader over a track that is still downloading. The size stays unknown until the
// download completes, so decoders skip end-of-file tag probes instead of waiting for the tail.
inline SDL_RWops* streamRWops(std::shared_ptr<StreamBuffer> stream) {
    struct State { std::shared_ptr<StreamBuffer> stream; size_t position = 0; };
    auto rw = SDL_AllocRW();
    if (!rw) return nullptr;
    rw->type = SDL_RWOPS_UNKNOWN;
    rw->hidden.unknown.data1 = new State{std::move(stream)};
    rw->size = [](SDL_RWops* rw) -> Sint64 { return static_cast<State*>(rw->hidden.unknown.data1)->stream->size(); };
    rw->seek = [](SDL_RWops* rw, Sint64 offset, int whence) -> Sint64 {
        auto& state = *static_cast<State*>(rw->hidden.unknown.data1);
        const auto size = state.stream->size();
        const Sint64 base = whence == RW_SEEK_SET ? 0 : whence == RW_SEEK_CUR ? static_cast<Sint64>(state.position)
            : whence == RW_SEEK_END && size >= 0 ? size : -1;
        if (base < 0 || base + offset < 0) return SDL_SetError("Unsupported seek in streamed track");
        state.position = static_cast<size_t>(base + offset);
        return base + offset;
    };
    rw->read = [](SDL_RWops* rw, void* output, size_t size, size_t count) -> size_t {
        auto& state = *static_cast<State*>(rw->hidden.unknown.data1);
        if (!size) return 0;
        const auto requested = size * count;
        size_t copied = 0;
        while (copied < requested) {
            const auto amount = state.stream->read(state.position, static_cast<char*>(output) + copied, requested - copied);
            if (!amount) break;
            copied += amount; state.position += amount;
        }
        return copied / size;
    };
    rw->write = [](SDL_RWops*, const void*, size_t, size_t) -> size_t { return 0; };
    rw->close = [](SDL_RWops* rw) -> int {
        delete static_cast<State*>(rw->hidden.unknown.data1);
        SDL_FreeRW(rw);
        return 0;
    };
    return rw;
}
