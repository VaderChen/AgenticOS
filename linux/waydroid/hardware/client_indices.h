#pragma once
#include <cstdint>
#include <cstring>
#include <unordered_map>
#include <vector>

namespace aos_gl {
// GLES 2 允許索引留在 GPU，頂點卻在程式端。繪製前必須依實際索引範圍
// 上傳這批頂點，不能沿用上一次由其他網格設定的指標。
inline int vertexCount(const void *data, size_t count, size_t width) {
    if (!count)
        return 0;
    if (!data || (width != 1 && width != 2 && width != 4))
        return -1;
    const auto *src = static_cast<const uint8_t *>(data);
    uint32_t highest = 0;
    for (size_t i = 0; i < count; ++i) {
        uint32_t item = 0;
        memcpy(&item, src + i * width, width);
        if (item > highest)
            highest = item;
    }
    return highest < INT32_MAX ? int(highest + 1) : -1;
}

class ClientIndices {
    static constexpr size_t limit = 4 * 1024 * 1024;
    std::unordered_map<uint32_t, std::vector<uint8_t>> buffers;
    size_t allocated = 0;
public:
    void forget(uint32_t id) {
        auto entry = buffers.find(id);
        if (entry != buffers.end()) {
            allocated -= entry->second.size();
            buffers.erase(entry);
        }
    }
    void set(uint32_t id, const void *data, size_t size) {
        forget(id);
        if (!id || !size || size > limit - allocated)
            return;
        auto &bytes = buffers[id];
        bytes.resize(size);
        if (data)
            memcpy(bytes.data(), data, size);
        allocated += size;
    }
    void update(uint32_t id, size_t offset, const void *data, size_t size) {
        auto entry = buffers.find(id);
        if (entry == buffers.end() || !data)
            return;
        auto &bytes = entry->second;
        if (offset <= bytes.size() && size <= bytes.size() - offset)
            memcpy(bytes.data() + offset, data, size);
    }
    int vertices(uint32_t id, size_t offset, size_t count, size_t width) const {
        auto entry = buffers.find(id);
        if (entry == buffers.end() || !width || offset % width)
            return -1;
        const auto &bytes = entry->second;
        if (offset > bytes.size() || count > (bytes.size() - offset) / width)
            return -1;
        return vertexCount(bytes.data() + offset, count, width);
    }
};
} // namespace aos_gl
