#ifndef BUBBLEGUN_CPP_FS_READER_H
#define BUBBLEGUN_CPP_FS_READER_H

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

#include "fs/ChunkSource.h"

namespace bubblegun::fs {

// Reads a plain or gzip file line by line.
class Reader {
public:
    struct Options {
        std::size_t read_size = 256 * 1024;
        bool strip_cr = false;
        std::uint64_t progress_every = 0;
        // If not empty, only lines that start with one of these characters are
        // returned. The others are passed over without being put together,
        // which matters for W and P lines of many megabytes.
        std::string line_types = {};
        // More than one helps with gzip files, see ChunkSource.
        unsigned threads = 1;
    };

    Reader() = default;
    explicit Reader(const Options& options);

    bool open(const std::string& path);
    void close();

    // The line stays valid until the next call. False at the end of the file
    // and on errors, which last_error_number() tells apart.
    bool read_line(std::string_view& out);

    [[nodiscard]] bool is_open() const {
        return source_.is_open();
    }

    [[nodiscard]] int last_error_number() const {
        return last_errno_;
    }

    [[nodiscard]] std::uint64_t line_number() const {
        return line_number_;
    }

private:
    bool next_chunk();
    bool skip_line();
    void count_line();

    Options options_{};
    ChunkSource source_;
    int last_errno_ = 0;

    const char* cursor_ = nullptr;
    const char* end_ = nullptr;
    std::uint64_t line_number_ = 0;

    // A line that spans more than one chunk.
    std::string long_line_;
};

}  // namespace bubblegun::fs

#endif  // BUBBLEGUN_CPP_FS_READER_H
