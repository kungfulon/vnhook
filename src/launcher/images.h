// Cover art: images decoded on a background thread and uploaded as textures
// by the renderer (main_win32.cpp or main_glfw.cpp implements the two
// texture functions).
#pragma once

#include <condition_variable>
#include <deque>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "imgui.h"

namespace vnhook::launcher {

struct Texture {
    ImTextureID id = ImTextureID_Invalid;
    int width = 0, height = 0;
};

// Implemented by the renderer. Pixels are 8-bit RGBA, rows top to bottom.
bool create_texture(const unsigned char* rgba, int width, int height, Texture& out);
void destroy_texture(Texture& tex);

class ImageCache {
public:
    ImageCache();
    ~ImageCache();

    // The image at `path`, or nullptr while it loads or if it can't be read.
    const Texture* get(const std::string& path);
    // Uploads what the background thread decoded; call once a frame.
    void update();
    // Frees every texture (before the renderer goes away).
    void clear();

private:
    struct Entry {
        enum State { Queued, Decoded, Ready, Failed } state = Queued;
        Texture tex;
        std::vector<unsigned char> pixels;
        int width = 0, height = 0;
    };
    void work();

    std::mutex mu_;
    std::condition_variable cv_;
    std::map<std::string, Entry> entries_;
    std::deque<std::string> queue_;
    bool quit_ = false;
    std::thread worker_;
};

} // namespace vnhook::launcher
