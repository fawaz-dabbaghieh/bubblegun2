#include "fs/Reader.h"

#include <cstring>
#include <iostream>

namespace bubblegun::fs {

namespace {

std::string_view maybe_strip_cr(std::string_view line, bool strip_cr) {
    if (strip_cr && !line.empty() && line.back() == '\r') {
        line.remove_suffix(1);
    }
    return line;
}

const char* find_newline(const char* begin, const char* end) {
    return static_cast<const char*>(std::memchr(begin, '\n', static_cast<std::size_t>(end - begin)));
}

}  // namespace

Reader::Reader(const Options& options)
    : options_(options) {
    if (options_.read_size == 0) {
        options_.read_size = Options{}.read_size;
    }
}

bool Reader::open(const std::string& path) {
    close();
    line_number_ = 0;
    const bool opened = source_.open(path, options_.read_size, options_.threads);
    last_errno_ = source_.error();
    return opened;
}

void Reader::close() {
    source_.close();
    cursor_ = nullptr;
    end_ = nullptr;
    long_line_.clear();
}

bool Reader::next_chunk() {
    std::string_view chunk;
    if (!source_.next(chunk)) {
        last_errno_ = source_.error();
        cursor_ = nullptr;
        end_ = nullptr;
        return false;
    }
    cursor_ = chunk.data();
    end_ = chunk.data() + chunk.size();
    return true;
}

void Reader::count_line() {
    ++line_number_;
    if (options_.progress_every != 0 && (line_number_ % options_.progress_every) == 0) {
        std::cerr << "Read " << line_number_ << " lines" << std::endl;
    }
}

// Moves past the end of the current line. False at the end of the file.
bool Reader::skip_line() {
    const char* newline = find_newline(cursor_, end_);
    while (newline == nullptr) {
        if (!next_chunk()) {
            return false;
        }
        newline = find_newline(cursor_, end_);
    }
    cursor_ = newline + 1;
    return true;
}

bool Reader::read_line(std::string_view& out) {
    out = {};
    if (!is_open()) {
        last_errno_ = EBADF;
        return false;
    }

    while (true) {
        if (cursor_ == end_ && !next_chunk()) {
            return false;
        }
        if (options_.line_types.empty() || options_.line_types.find(*cursor_) != std::string::npos) {
            break;
        }
        const bool more = skip_line();
        count_line();
        if (!more) {
            return false;
        }
    }

    const char* newline = find_newline(cursor_, end_);
    if (newline != nullptr) {
        out = std::string_view(cursor_, static_cast<std::size_t>(newline - cursor_));
        cursor_ = newline + 1;
    } else {
        long_line_.clear();
        do {
            long_line_.append(cursor_, end_);
        } while (next_chunk() && (newline = find_newline(cursor_, end_)) == nullptr);
        if (newline != nullptr) {
            long_line_.append(cursor_, newline);
            cursor_ = newline + 1;
        } else if (last_errno_ != 0) {
            return false;
        }
        out = long_line_;
    }

    out = maybe_strip_cr(out, options_.strip_cr);
    count_line();
    return true;
}

}  // namespace bubblegun::fs
