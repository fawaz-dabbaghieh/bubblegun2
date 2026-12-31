#include "fs/ChunkSource.h"

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <stdexcept>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>

#ifdef BUBBLEGUN_WITH_LIBDEFLATE
#include <libdeflate.h>
#endif

namespace bubblegun::fs {

namespace {

constexpr int gzip_format = 15 + 16;
constexpr std::size_t gzip_header_size = 12;  // up to the length of the extra field
constexpr std::size_t gzip_footer_size = 8;
constexpr std::size_t bgzf_header_size = 18;
constexpr std::size_t max_bgzf_block = 64 * 1024;

std::uint32_t little_endian(const char* bytes, int count) {
    std::uint32_t value = 0;
    for (int i = count - 1; i >= 0; --i) {
        value = (value << 8U) | static_cast<unsigned char>(bytes[i]);
    }
    return value;
}

bool is_gzip_magic(const char* bytes) {
    return little_endian(bytes, 2) == 0x8b1f;
}

// The size of the BGZF block that starts here, or 0 if it is not one.
std::size_t bgzf_block_size(const char* header) {
    const bool has_extra = (header[3] & 4) != 0;
    if (!is_gzip_magic(header) || header[2] != 8 || !has_extra || little_endian(header + 10, 2) != 6 ||
        header[12] != 'B' || header[13] != 'C' || little_endian(header + 14, 2) != 2) {
        return 0;
    }
    const std::size_t size = little_endian(header + 16, 2) + std::size_t{1};
    return size > bgzf_header_size + gzip_footer_size ? size : 0;
}

}  // namespace

// Decompresses single gzip members whose decompressed size is known.
class BlockInflater {
public:
#ifdef BUBBLEGUN_WITH_LIBDEFLATE
    BlockInflater() : decompressor_(libdeflate_alloc_decompressor()) {
        if (decompressor_ == nullptr) {
            throw std::bad_alloc();
        }
    }
    ~BlockInflater() { libdeflate_free_decompressor(decompressor_); }

    bool inflate_block(const char* block, std::size_t size, char* out, std::size_t out_size) {
        return libdeflate_gzip_decompress(decompressor_, block, size, out, out_size, nullptr) == LIBDEFLATE_SUCCESS;
    }
#else
    BlockInflater() {
        if (inflateInit2(&stream_, gzip_format) != Z_OK) {
            throw std::bad_alloc();
        }
    }
    ~BlockInflater() { inflateEnd(&stream_); }

    bool inflate_block(const char* block, std::size_t size, char* out, std::size_t out_size) {
        inflateReset(&stream_);
        stream_.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(block));
        stream_.avail_in = static_cast<uInt>(size);
        stream_.next_out = reinterpret_cast<Bytef*>(out);
        stream_.avail_out = static_cast<uInt>(out_size);
        return inflate(&stream_, Z_FINISH) == Z_STREAM_END && stream_.avail_out == 0;
    }
#endif
    BlockInflater(const BlockInflater&) = delete;
    BlockInflater& operator=(const BlockInflater&) = delete;

private:
#ifdef BUBBLEGUN_WITH_LIBDEFLATE
    libdeflate_decompressor* decompressor_;
#else
    z_stream stream_{};
#endif
};

ChunkSource::ChunkSource() = default;

ChunkSource::~ChunkSource() {
    close();
}

bool ChunkSource::open(const std::string& path, std::size_t chunk_size, unsigned threads, Prepare prepare) {
    close();
    error_ = 0;
    prepare_ = std::move(prepare);
    chunk_size_ = std::max<std::size_t>(chunk_size, 1);

    fd_ = ::open(path.c_str(), O_RDONLY);
    if (fd_ < 0) {
        error_ = errno;
        return false;
    }

#ifdef POSIX_FADV_SEQUENTIAL
    // Lets the system read further ahead, for files that are not in memory yet.
    ::posix_fadvise(fd_, 0, 0, POSIX_FADV_SEQUENTIAL);
#endif

    // The first bytes are kept, so that pipes can be read too.
    input_.resize(std::max<std::size_t>(chunk_size_, 2));
    if (!fill_input(2)) {
        error_ = input_error_;
        close();
        return false;
    }
    is_gzip_ = input_end_ >= 2 && is_gzip_magic(input_.data());
    if (is_gzip_) {
        input_.resize(std::max(chunk_size_, 2 * max_bgzf_block));
        if (inflateInit2(&stream_, gzip_format) != Z_OK) {
            error_ = ENOMEM;
            close();
            return false;
        }
        stream_ready_ = true;
    } else {
        struct stat status {};
        is_regular_ = ::fstat(fd_, &status) == 0 && S_ISREG(status.st_mode);
        file_size_ = is_regular_ ? static_cast<std::uint64_t>(status.st_size) : 0;
    }

    ring_.resize(slot_count(threads));
    inflater_ = std::make_unique<BlockInflater>();
    for (unsigned i = 1; i < threads; ++i) {
        workers_.emplace_back([this] {
            BlockInflater inflater;
            while (make_batch(inflater, true)) {
            }
        });
    }
    return true;
}

void ChunkSource::close() {
    if (!workers_.empty()) {
        {
            const std::lock_guard<std::mutex> lock(ring_mutex_);
            stopping_ = true;
        }
        batch_released_.notify_all();
        for (std::thread& worker : workers_) {
            worker.join();
        }
        workers_.clear();
    }
    if (stream_ready_) {
        inflateEnd(&stream_);
        stream_ready_ = false;
    }
    if (fd_ >= 0) {
        ::close(fd_);
        fd_ = -1;
    }
    stream_ = {};
    inflater_.reset();
    ring_.clear();
    read_count_ = 0;
    released_count_ = 0;
    in_use_ = false;
    all_read_ = false;
    stopping_ = false;
    finished_ = false;
    in_member_ = false;
    is_gzip_ = false;
    is_regular_ = false;
    file_offset_ = 0;
    input_begin_ = 0;
    input_end_ = 0;
    input_eof_ = false;
    input_error_ = 0;
}

// Reads until `wanted` bytes are there or the file ends. False on errors.
bool ChunkSource::fill_input(std::size_t wanted) {
    while (input_end_ - input_begin_ < wanted && !input_eof_) {
        if (input_begin_ != 0) {
            std::memmove(input_.data(), input_.data() + input_begin_, input_end_ - input_begin_);
            input_end_ -= input_begin_;
            input_begin_ = 0;
        }
        const ssize_t count = ::read(fd_, input_.data() + input_end_, input_.size() - input_end_);
        if (count < 0) {
            if (errno == EINTR) {
                continue;
            }
            input_error_ = errno;
            return false;
        }
        input_end_ += static_cast<std::size_t>(count);
        input_eof_ = count == 0;
    }
    return true;
}

// Moves the BGZF blocks that come next into the batch, as many as fit. False
// if the next member is not a BGZF block.
bool ChunkSource::take_blocks(Batch& batch) {
    const std::size_t capacity = std::max(chunk_size_, max_bgzf_block);
    std::size_t inflated_size = 0;
    while (fill_input(bgzf_header_size) && input_end_ - input_begin_ >= bgzf_header_size) {
        const std::size_t size = bgzf_block_size(input_.data() + input_begin_);
        if (size == 0) {
            break;
        }
        if (!fill_input(size)) {
            break;
        }
        const char* block = input_.data() + input_begin_;
        if (input_end_ - input_begin_ < size || little_endian(block + size - 4, 4) > max_bgzf_block) {
            batch.error = EIO;
            break;
        }
        const std::size_t block_inflated_size = little_endian(block + size - 4, 4);
        if (inflated_size + block_inflated_size > capacity) {
            break;
        }
        batch.blocks.push_back({batch.compressed.size(), size, block_inflated_size});
        batch.compressed.insert(batch.compressed.end(), block, block + size);
        inflated_size += block_inflated_size;
        input_begin_ += size;
    }
    if (batch.data.size() < capacity) {
        batch.data.resize(capacity);
    }
    return !batch.blocks.empty() || batch.error != 0;
}

// Decompresses more of the member the input is in, up to its end.
void ChunkSource::inflate_member(Batch& batch) {
    batch.data.resize(chunk_size_);
    while (in_member_ && batch.size < batch.data.size()) {
        if (!fill_input(1)) {
            return;
        }
        if (input_begin_ == input_end_) {
            batch.error = EIO;  // the file ends inside a member
            return;
        }
        stream_.next_in = reinterpret_cast<Bytef*>(input_.data() + input_begin_);
        stream_.avail_in = static_cast<uInt>(input_end_ - input_begin_);
        stream_.next_out = reinterpret_cast<Bytef*>(batch.data.data() + batch.size);
        stream_.avail_out = static_cast<uInt>(batch.data.size() - batch.size);
        const int code = inflate(&stream_, Z_NO_FLUSH);
        input_begin_ = input_end_ - stream_.avail_in;
        batch.size = batch.data.size() - stream_.avail_out;
        if (code == Z_STREAM_END) {
            in_member_ = false;
        } else if (code != Z_OK) {
            batch.error = EIO;
            return;
        }
    }
}

// The next chunk of a file that is not compressed. Only its place, if threads
// can read from anywhere in the file.
void ChunkSource::read_plain(Batch& batch) {
    batch.data.resize(chunk_size_);
    if (is_regular_) {
        batch.file_offset = file_offset_;
        batch.unread = static_cast<std::size_t>(std::min<std::uint64_t>(chunk_size_, file_size_ - file_offset_));
        file_offset_ += batch.unread;
        batch.last = file_offset_ == file_size_;
        return;
    }
    if (!fill_input(1)) {
        batch.error = input_error_;
    }
    batch.size = std::min(chunk_size_, input_end_ - input_begin_);
    std::copy_n(input_.data() + input_begin_, batch.size, batch.data.data());
    input_begin_ += batch.size;
    batch.last = batch.size == 0;
}

void ChunkSource::read_unread(Batch& batch) const {
    while (batch.unread != 0) {
        const ssize_t count = ::pread(fd_, batch.data.data() + batch.size, batch.unread,
                                      static_cast<off_t>(batch.file_offset + batch.size));
        if (count < 0 && errno == EINTR) {
            continue;
        }
        if (count <= 0) {
            batch.error = count < 0 ? errno : EIO;  // the file has become shorter
            batch.last = true;
            batch.unread = 0;
            return;
        }
        batch.size += static_cast<std::size_t>(count);
        batch.unread -= static_cast<std::size_t>(count);
    }
}

// The part of the work that has to follow the file: called by one thread at a
// time. Reading or decompressing what it finds is left to read_unread and
// inflate_blocks.
void ChunkSource::read_batch(Batch& batch) {
    batch.size = 0;
    batch.unread = 0;
    batch.compressed.clear();
    batch.blocks.clear();
    batch.error = 0;
    batch.last = false;
    if (!is_gzip_) {
        read_plain(batch);
        return;
    }

    while (batch.size == 0 && batch.error == 0) {
        if (!in_member_) {
            if (take_blocks(batch) || input_error_ != 0) {
                break;
            }
            // Like gzip, ignore anything but another member after a member.
            if (!fill_input(2) || input_end_ - input_begin_ < 2 || !is_gzip_magic(input_.data() + input_begin_)) {
                batch.last = true;
                break;
            }
            inflateReset(&stream_);
            in_member_ = true;
        }
        inflate_member(batch);
        if (input_error_ != 0) {
            break;
        }
    }
    if (input_error_ != 0) {
        batch.error = input_error_;
    }
    batch.last = batch.last || batch.error != 0;
}

void ChunkSource::inflate_blocks(Batch& batch, BlockInflater& inflater) {
    for (const Block& block : batch.blocks) {
        if (!inflater.inflate_block(batch.compressed.data() + block.begin, block.size, batch.data.data() + batch.size,
                                    block.inflated_size)) {
            batch.error = EIO;
            batch.last = true;
            return;
        }
        batch.size += block.inflated_size;
    }
}

// Reads and decompresses one batch. Workers wait for their turn; the caller's
// thread, which only helps out while its next batch is not ready, does not.
bool ChunkSource::make_batch(BlockInflater& inflater, bool wait) {
    std::unique_lock<std::mutex> input_lock(input_mutex_, std::defer_lock);
    if (wait) {
        input_lock.lock();
    } else if (!input_lock.try_lock()) {
        return false;
    }
    if (all_read_) {
        return false;
    }
    {
        const auto has_room = [&] { return read_count_ < released_count_ + ring_.size(); };
        std::unique_lock<std::mutex> lock(ring_mutex_);
        if (wait) {
            batch_released_.wait(lock, [&] { return stopping_ || has_room(); });
        }
        if (stopping_ || !has_room()) {
            return false;
        }
    }
    const auto slot = static_cast<std::size_t>(read_count_ % ring_.size());
    Batch& batch = ring_[slot];
    ++read_count_;
    read_batch(batch);
    all_read_ = batch.last;
    input_lock.unlock();

    read_unread(batch);
    inflate_blocks(batch, inflater);
    if (prepare_ && batch.size != 0) {
        prepare_(std::string_view(batch.data.data(), batch.size), slot);
    }
    {
        const std::lock_guard<std::mutex> lock(ring_mutex_);
        batch.ready = true;
    }
    batch_ready_.notify_one();
    return true;
}

// Gives back the batch from the last call and returns the next one.
const ChunkSource::Batch& ChunkSource::next_batch() {
    std::unique_lock<std::mutex> lock(ring_mutex_);
    if (in_use_) {
        ring_[released_count_ % ring_.size()].ready = false;
        ++released_count_;
        batch_released_.notify_one();
    }
    in_use_ = true;
    Batch& batch = ring_[released_count_ % ring_.size()];
    while (!batch.ready) {
        lock.unlock();
        const bool made = make_batch(*inflater_, false);
        lock.lock();
        if (!made) {
            batch_ready_.wait(lock, [&] { return batch.ready; });
        }
    }
    return batch;
}

bool ChunkSource::next(std::string_view& chunk) {
    chunk = {};
    if (!is_open() || finished_) {
        return false;
    }

    while (true) {
        const Batch& batch = next_batch();
        if (batch.last) {
            finished_ = true;
            error_ = batch.error;
        }
        if (batch.size != 0) {
            chunk = std::string_view(batch.data.data(), batch.size);
            return true;
        }
        if (finished_) {
            return false;
        }
    }
}

}  // namespace bubblegun::fs
