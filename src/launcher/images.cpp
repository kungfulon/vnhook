#include "images.h"

#include "fs.h"

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_JPEG
#define STBI_ONLY_PNG
#define STBI_ONLY_BMP
#define STBI_NO_STDIO  // files are read through fs::read_file, which takes UTF-8 paths
#ifdef _MSC_VER
#  pragma warning(push, 0)
#endif
#include "stb_image.h"
#ifdef _MSC_VER
#  pragma warning(pop)
#endif

namespace vnhook::launcher {

ImageCache::ImageCache() : worker_([this] { work(); }) {}

ImageCache::~ImageCache() {
    {
        std::lock_guard<std::mutex> lock(mu_);
        quit_ = true;
    }
    cv_.notify_all();
    worker_.join();
}

const Texture* ImageCache::get(const std::string& path) {
    if (path.empty()) return nullptr;
    std::lock_guard<std::mutex> lock(mu_);
    auto it = entries_.find(path);
    if (it == entries_.end()) {
        entries_[path];
        queue_.push_back(path);
        cv_.notify_one();
        return nullptr;
    }
    return it->second.state == Entry::Ready ? &it->second.tex : nullptr;
}

void ImageCache::update() {
    std::lock_guard<std::mutex> lock(mu_);
    int uploads = 0;
    for (auto& kv : entries_) {
        Entry& e = kv.second;
        if (e.state != Entry::Decoded) continue;
        // A few a frame keeps the first frames smooth.
        if (++uploads > 4) break;
        e.state = create_texture(e.pixels.data(), e.width, e.height, e.tex) ? Entry::Ready : Entry::Failed;
        e.pixels.clear();
        e.pixels.shrink_to_fit();
    }
}

void ImageCache::clear() {
    std::lock_guard<std::mutex> lock(mu_);
    for (auto& kv : entries_) {
        if (kv.second.state == Entry::Ready) destroy_texture(kv.second.tex);
    }
    entries_.clear();
    queue_.clear();
}

void ImageCache::work() {
    for (;;) {
        std::string path;
        {
            std::unique_lock<std::mutex> lock(mu_);
            cv_.wait(lock, [&] { return quit_ || !queue_.empty(); });
            if (quit_) return;
            path = queue_.front();
            queue_.pop_front();
        }
        std::string bytes;
        int w = 0, h = 0, channels = 0;
        unsigned char* px = nullptr;
        if (fs::read_file(path, bytes) && !bytes.empty()) {
            px = stbi_load_from_memory(reinterpret_cast<const stbi_uc*>(bytes.data()), static_cast<int>(bytes.size()),
                                       &w, &h, &channels, 4);
        }
        std::lock_guard<std::mutex> lock(mu_);
        auto it = entries_.find(path);
        if (it == entries_.end()) {
            stbi_image_free(px);
            continue;
        }
        if (px) {
            it->second.pixels.assign(px, px + static_cast<size_t>(w) * h * 4);
            it->second.width = w;
            it->second.height = h;
            it->second.state = Entry::Decoded;
            stbi_image_free(px);
        } else {
            it->second.state = Entry::Failed;
        }
    }
}

} // namespace vnhook::launcher
