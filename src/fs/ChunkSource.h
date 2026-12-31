#ifndef BUBBLEGUN_CPP_FS_CHUNK_SOURCE_H
#define BUBBLEGUN_CPP_FS_CHUNK_SOURCE_H

#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <zlib.h>

namespace bubblegun::fs {

class BlockInflater;

// Hands out the contents of a plain or gzip file chunk by chunk, decompressed.
// Several threads can read a plain file, and the blocks of a BGZF file (bgzip,
// as the HPRC graphs are), which are independent. Any other gzip file is
// decompressed by one thread at a time, next to the caller's if there is more
// than one.
class ChunkSource {
public:
    ChunkSource();
    ChunkSource(const ChunkSource&) = delete;
    ChunkSource& operator=(const ChunkSource&) = delete;
    ~ChunkSource();

    // Work on a chunk that needs no other chunk, such as finding its lines. It
    // is done by the thread that read the chunk, before next() returns it.
    // `slot`, a number below slot_count(), is where to leave the result: no
    // other chunk has it until the call of next() after that.
    using Prepare = std::function<void(std::string_view chunk, std::size_t slot)>;
    static std::size_t slot_count(unsigned threads) { return threads <= 1 ? 1 : std::size_t{2} * threads; }

    // `threads` counts the caller's thread, so 1 starts none.
    bool open(const std::string& path, std::size_t chunk_size, unsigned threads, Prepare prepare = {});
    void close();

    // The next chunk, never empty and valid until the next call. False at the
    // end of the file and on errors.
    bool next(std::string_view& chunk);

    // The slot of the last chunk.
    [[nodiscard]] std::size_t slot() const { return static_cast<std::size_t>(released_count_ % ring_.size()); }

    [[nodiscard]] bool is_open() const { return fd_ >= 0; }

    // errno of the failure: EIO for corrupt or cut off gzip data.
    [[nodiscard]] int error() const { return error_; }

private:
    struct Block {
        std::size_t begin = 0;
        std::size_t size = 0;
        std::size_t inflated_size = 0;
    };

    struct Batch {
        std::vector<char> data;
        std::size_t size = 0;
        // Of a plain file, still to be read into data.
        std::uint64_t file_offset = 0;
        std::size_t unread = 0;
        // BGZF blocks still to be decompressed into data.
        std::vector<char> compressed;
        std::vector<Block> blocks;
        int error = 0;
        bool last = false;
        bool ready = false;
    };

    bool fill_input(std::size_t wanted);
    void read_batch(Batch& batch);
    void read_plain(Batch& batch);
    bool take_blocks(Batch& batch);
    void inflate_member(Batch& batch);
    void read_unread(Batch& batch) const;
    static void inflate_blocks(Batch& batch, BlockInflater& inflater);
    bool make_batch(BlockInflater& inflater, bool wait);
    const Batch& next_batch();

    int fd_ = -1;
    int error_ = 0;
    std::size_t chunk_size_ = 0;
    Prepare prepare_;
    bool finished_ = false;

    // The file as it is on disk.
    std::vector<char> input_;
    std::size_t input_begin_ = 0;
    std::size_t input_end_ = 0;
    bool input_eof_ = false;
    int input_error_ = 0;

    // For regular files that are not compressed.
    std::uint64_t file_size_ = 0;
    std::uint64_t file_offset_ = 0;
    bool is_regular_ = false;

    bool is_gzip_ = false;
    bool in_member_ = false;
    bool stream_ready_ = false;
    z_stream stream_{};

    std::unique_ptr<BlockInflater> inflater_;
    std::vector<std::thread> workers_;

    // Guards the input above, down to the end of read_batch.
    std::mutex input_mutex_;
    std::uint64_t read_count_ = 0;
    bool all_read_ = false;

    // Batches go around in a ring and are used in file order: number i has the
    // place of number i - size once that one is released.
    std::vector<Batch> ring_;
    std::mutex ring_mutex_;  // for the members below and Batch::ready
    std::condition_variable batch_ready_;
    std::condition_variable batch_released_;
    std::uint64_t released_count_ = 0;
    bool in_use_ = false;
    bool stopping_ = false;
};

}  // namespace bubblegun::fs

#endif  // BUBBLEGUN_CPP_FS_CHUNK_SOURCE_H
