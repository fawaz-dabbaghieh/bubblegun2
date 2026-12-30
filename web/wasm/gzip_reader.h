#ifndef BUBBLEGUN_WEB_GZIP_READER_H
#define BUBBLEGUN_WEB_GZIP_READER_H

#include <zlib.h>

#include <algorithm>
#include <cstddef>
#include <new>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace bubblegun::web {

// Unpacks gzip data given in pieces, including files made of many gzip members
// (bgzip, gfaidx), which the browser's DecompressionStream refuses.
class GzipReader {
public:
    GzipReader() : text_(1 << 20) {
        if (inflateInit2(&stream_, 15 + 16) != Z_OK) {
            throw std::bad_alloc();
        }
    }
    ~GzipReader() {
        inflateEnd(&stream_);
    }
    GzipReader(const GzipReader&) = delete;
    GzipReader& operator=(const GzipReader&) = delete;

    // Calls on_text(std::string_view) with the unpacked text.
    template <typename OnText>
    void read(std::string_view data, OnText&& on_text) {
        stream_.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(data.data()));
        stream_.avail_in = static_cast<uInt>(data.size());
        while (true) {
            if (between_members_) {
                // Zeros may pad the file after its last member.
                while (stream_.avail_in != 0 && *stream_.next_in == 0) {
                    ++stream_.next_in;
                    --stream_.avail_in;
                }
                if (stream_.avail_in == 0) {
                    return;
                }
                inflateReset(&stream_);
                between_members_ = false;
            }
            stream_.next_out = reinterpret_cast<Bytef*>(text_.data());
            stream_.avail_out = static_cast<uInt>(text_.size());
            const int status = inflate(&stream_, Z_NO_FLUSH);
            if (status != Z_OK && status != Z_STREAM_END && status != Z_BUF_ERROR) {
                throw std::runtime_error("The gzip file is damaged.");
            }
            on_text(std::string_view(text_.data(), text_.size() - stream_.avail_out));
            between_members_ = status == Z_STREAM_END;
            if (!between_members_ && stream_.avail_in == 0 && stream_.avail_out != 0) {
                return;
            }
        }
    }

    void finish() const {
        if (!between_members_) {
            throw std::runtime_error("The gzip file ends too early. Was the download complete?");
        }
    }

private:
    z_stream stream_{};
    std::vector<char> text_;
    bool between_members_ = false;
};

}  // namespace bubblegun::web

#endif  // BUBBLEGUN_WEB_GZIP_READER_H
