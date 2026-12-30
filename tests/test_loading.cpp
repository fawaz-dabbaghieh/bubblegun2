// Checks the GFA loader against a simple one that follows the format line by
// line, on random files in every form a graph can come in.

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <map>
#include <random>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <zlib.h>

#include "bubblegun.h"

using bubblegun::graph::PackedGraph;
using Options = PackedGraph::LoadOptions;

namespace {

int failures = 0;

void check(bool ok, const std::string& what) {
    if (!ok) {
        ++failures;
        std::cerr << "FAILED: " << what << '\n';
    }
}

// Files

void write_file(const std::string& path, const std::string& contents) {
    std::ofstream out(path, std::ios::binary);
    out << contents;
}

std::string compress(const std::string& text, int window_bits) {
    z_stream stream{};
    deflateInit2(&stream, 6, Z_DEFLATED, window_bits, 8, Z_DEFAULT_STRATEGY);
    std::string out(deflateBound(&stream, static_cast<uLong>(text.size())) + 64, '\0');
    stream.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(text.data()));
    stream.avail_in = static_cast<uInt>(text.size());
    stream.next_out = reinterpret_cast<Bytef*>(out.data());
    stream.avail_out = static_cast<uInt>(out.size());
    deflate(&stream, Z_FINISH);
    out.resize(stream.total_out);
    deflateEnd(&stream);
    return out;
}

std::string gzip(const std::string& text) {
    return compress(text, 15 + 16);
}

std::string bgzf_block(const std::string& text) {
    const auto bytes = [](std::uint64_t value, int count) {
        std::string out;
        for (int i = 0; i < count; ++i) {
            out.push_back(static_cast<char>(value >> (8 * i) & 0xffU));
        }
        return out;
    };
    const std::string body = compress(text, -15);
    const uLong crc = crc32(0, reinterpret_cast<const Bytef*>(text.data()), static_cast<uInt>(text.size()));
    return std::string("\x1f\x8b\x08\x04\0\0\0\0\0\xff\x06\0BC\x02\0", 16) + bytes(body.size() + 25, 2) + body +
           bytes(crc, 4) + bytes(text.size(), 4);
}

// The text in pieces of random size, each turned into a member.
template <typename Random, typename Member>
std::string in_members(const std::string& text, Random&& pick, std::uint32_t largest, Member&& member) {
    std::string out;
    for (std::size_t begin = 0; begin < text.size();) {
        const std::size_t size = 1 + pick(largest);
        out += member(text.substr(begin, size));
        begin += size;
    }
    return out;
}

// The simple loader

struct Link {
    std::uint32_t side = 0;
    std::uint32_t overlap = 0;
    bool operator==(const Link& other) const { return side == other.side && overlap == other.overlap; }
};

struct Expected {
    std::vector<std::string> names;
    std::vector<std::string> sequences;
    std::vector<std::string> tags;
    std::vector<std::vector<Link>> links;  // by side
};

std::vector<std::string> split(const std::string& line) {
    std::vector<std::string> fields;
    std::stringstream in(line);
    for (std::string field; std::getline(in, field, '\t');) {
        fields.push_back(field);
    }
    return fields;
}

Expected simple_load(const std::string& text) {
    Expected graph;
    std::map<std::string, std::uint32_t> index;
    for (const char type : {'S', 'L'}) {
        std::stringstream in(text);
        for (std::string line; std::getline(in, line);) {
            if (line.empty() || line.front() != type) {
                continue;
            }
            const auto fields = split(line);
            if (type == 'S') {
                index[fields[1]] = static_cast<std::uint32_t>(graph.names.size());
                graph.names.push_back(fields[1]);
                graph.sequences.push_back(fields[2]);
                std::string tags;
                for (std::size_t i = 3; i < fields.size(); ++i) {
                    tags += (i == 3 ? "" : "\t") + fields[i];
                }
                graph.tags.push_back(tags);
                graph.links.resize(graph.names.size() * 2);
            } else {
                const std::uint32_t from = index.at(fields[1]) * 2 + (fields[2] == "+" ? 1 : 0);
                const std::uint32_t to = index.at(fields[3]) * 2 + (fields[4] == "-" ? 1 : 0);
                const auto overlap = static_cast<std::uint32_t>(std::atoi(fields[5].c_str()));
                graph.links[from].push_back({to, overlap});
                graph.links[to].push_back({from, overlap});
            }
        }
    }
    return graph;
}

void compare(const PackedGraph& graph, const Expected& expected, const Options& options, const std::string& name) {
    if (graph.node_count() != expected.names.size()) {
        check(false, name + ": number of nodes");
        return;
    }
    bool names = true, lengths = true, texts = true, links = true, lookup = true;
    std::uint64_t link_ends = 0;
    for (std::uint32_t node = 0; node < graph.node_count(); ++node) {
        names = names && graph.node_id(node) == expected.names[node];
        lookup = lookup && (!options.index_node_ids || graph.find_node(expected.names[node]) == node);
        const std::string& sequence = expected.sequences[node];
        lengths = lengths && graph.node_length(node) == (sequence == "*" ? 77 : sequence.size());
        texts = texts && graph.node_sequence(node) == (options.store_sequences ? sequence : "") &&
                graph.node_optional_fields(node) == (options.store_optional_fields ? expected.tags[node] : "");
        for (const bool is_end : {false, true}) {
            std::vector<Link> found;
            graph.for_each_edge_on_side(node, is_end, [&](std::uint32_t side, std::uint32_t overlap) {
                found.push_back({side, overlap});
            });
            std::vector<Link> wanted = expected.links[node * 2 + (is_end ? 1 : 0)];
            if (!options.store_overlaps) {
                std::for_each(wanted.begin(), wanted.end(), [](Link& link) { link.overlap = 0; });
            }
            links = links && found == wanted;
            link_ends += found.size();
        }
    }
    check(names, name + ": node names");
    check(lookup, name + ": looking up nodes");
    check(lengths, name + ": lengths");
    check(texts, name + ": sequences or tags");
    check(links, name + ": links");
    check(graph.edge_count() * 2 == link_ends, name + ": number of links");
}

// Random graphs

struct RandomFile {
    explicit RandomFile(std::uint32_t seed) : random(seed) {}

    std::mt19937 random;
    std::uint32_t pick(std::uint32_t n) { return static_cast<std::uint32_t>(random() % n); }

    std::vector<std::string> names(std::uint32_t count) {
        const std::uint32_t style = pick(7);
        std::vector<std::string> out;
        std::uint64_t number = pick(2) == 0 ? pick(3) : 53000000 + pick(1000);
        for (std::uint32_t i = 0; i < count; ++i) {
            switch (style) {
                case 0:  // consecutive
                    ++number;
                    break;
                case 1:  // ascending with gaps
                case 2:  // in any order
                    number += pick(3) == 0 ? 1 + pick(5) : 1;
                    break;
                case 3:  // far apart, some past 32 or 64 bits
                    number += random();
                    break;
                case 4:  // around the largest number kept as one
                    number = (std::uint64_t{1} << 31U) - 5 + i;
                    break;
                default:
                    ++number;
            }
            std::string name = std::to_string(number);
            if (style == 3 && pick(4) == 0) {
                name += "00000000000000000000";
            } else if (style == 5) {
                name = "s" + name;
            } else if (style == 6 && pick(5) == 0) {  // "7", "07" and "007" are different nodes
                name = std::string(1 + pick(3), '0') + std::to_string(i);
            }
            out.push_back(name);
        }
        std::sort(out.begin(), out.end());
        out.erase(std::unique(out.begin(), out.end()), out.end());
        std::stable_sort(out.begin(), out.end(), [](const std::string& a, const std::string& b) { return a.size() < b.size(); });
        if (style == 2 || (style != 0 && pick(2) == 0)) {
            std::shuffle(out.begin(), out.end(), random);
        }
        return out;
    }

    std::string text() {
        const auto node_names = names(1 + pick(pick(4) == 0 ? 1500 : 30));
        std::vector<std::string> segments;
        for (const std::string& name : node_names) {
            std::string line = "S\t" + name + "\t";
            if (pick(6) == 0) {
                line += "*\tLN:i:77";
            } else {
                line += std::string(1 + pick(pick(20) == 0 ? 3000 : 12), "ACGT"[pick(4)]);
            }
            segments.push_back(line + (pick(4) == 0 ? "\tSN:Z:chr1\tSO:i:12" : ""));
        }
        std::vector<std::string> links;
        const bool overlaps = pick(3) == 0;
        for (std::uint32_t i = pick(3 * static_cast<std::uint32_t>(node_names.size())); i > 0; --i) {
            const auto node = [&] { return node_names[pick(static_cast<std::uint32_t>(node_names.size()))]; };
            const std::string overlap = overlaps && pick(2) == 0 ? std::to_string(pick(200)) + (pick(5) == 0 ? "" : "M")
                                                                 : (pick(5) == 0 ? "*" : "0M");
            links.push_back("L\t" + node() + (pick(2) == 0 ? "\t+\t" : "\t-\t") + node() +
                            (pick(2) == 0 ? "\t+\t" : "\t-\t") + overlap + (pick(5) == 0 ? "\tSR:i:0" : ""));
        }

        std::vector<std::string> lines = {"H\tVN:Z:1.1"};
        const std::uint32_t order = pick(3);  // segments first, links first, or mixed
        const auto add = [&](const std::vector<std::string>& more) { lines.insert(lines.end(), more.begin(), more.end()); };
        add(order == 1 ? links : segments);
        add(order == 1 ? segments : links);
        for (std::uint32_t i = pick(6); i > 0; --i) {
            std::string walk = pick(2) == 0 ? "W\tHG002\t1\tchr1\t0\t9\t" : "P\tpath\t";
            for (std::uint32_t steps = pick(300); steps > 0; --steps) {
                walk += ">" + node_names.front();
            }
            const std::vector<std::string> other = {walk, "", "#S\tcomment", "E\t*\tS"};
            lines.insert(lines.begin() + pick(static_cast<std::uint32_t>(lines.size()) + 1), other[pick(4)]);
        }
        if (order == 2) {
            std::shuffle(lines.begin(), lines.end(), random);
        }
        std::string text;
        for (const std::string& line : lines) {
            text += line + "\n";
        }
        if (pick(3) == 0) {
            text.pop_back();
        }
        return text;
    }
};

void random_files(std::uint32_t first_seed, std::uint32_t count, const std::string& path) {
    for (std::uint32_t seed = first_seed; seed < first_seed + count; ++seed) {
        RandomFile file(seed);
        const auto pick = [&](std::uint32_t n) { return file.pick(n); };
        const std::string text = file.text();
        const Expected expected = simple_load(text);

        const std::string empty_block = bgzf_block("");
        const std::vector<std::pair<std::string, std::string>> forms = {
            {"plain", text},
            {"gzip", gzip(text)},
            {"many members", in_members(text, pick, 5000, gzip)},
            {"bgzip", in_members(text, pick, 3000, bgzf_block) + empty_block},
            {"large bgzip", in_members(text, pick, 65280, bgzf_block) + empty_block},
            {"bgzip and gzip", in_members(text, pick, 3000, [&](const std::string& part) {
                 return pick(2) == 0 ? bgzf_block(part) : gzip(part);
             })},
            {"zeros after gzip", gzip(text) + std::string(100, '\0')},
        };
        for (const auto& [form, contents] : forms) {
            write_file(path, contents);
            Options options;
            const std::size_t smallest = text.size() < 5000 ? 1 : 500;
            const std::vector<std::size_t> buffers = {smallest, 13 * smallest, 1000, options.reader_buffer_size};
            options.reader_buffer_size = buffers[pick(4)];
            options.threads = 1 + pick(4);
            options.store_sequences = pick(2) == 0;
            options.store_optional_fields = pick(2) == 0;
            options.store_overlaps = pick(3) != 0;
            options.index_node_ids = pick(3) != 0;
            const std::string name = "seed " + std::to_string(seed) + ", " + form;
            try {
                compare(PackedGraph::load_from_gfa(path, options), expected, options, name);
            } catch (const std::exception& error) {
                check(false, name + ": " + error.what());
            }
        }
    }
}

// Single cases

std::string load_error(const std::string& contents, const std::string& path, unsigned threads = 1) {
    write_file(path, contents);
    Options options;
    options.threads = threads;
    try {
        PackedGraph::load_from_gfa(path, options);
    } catch (const std::exception& error) {
        return error.what();
    }
    return "";
}

void errors(const std::string& path) {
    const auto expect = [&](const std::string& contents, const std::string& message, const std::string& name) {
        for (const std::string& form : {contents, gzip(contents), bgzf_block(contents)}) {
            const std::string error = load_error(form, path);
            check(error == message, name + ": got \"" + error + "\"");
        }
    };
    const std::string segments = "S\t1\tA\nS\t2\tC\n";
    const std::string bad_segment = "Malformed segment line in " + path;
    const std::string bad_link = "Malformed link line in " + path;

    expect(segments + "L\t1\t+\t2\t+\t0M\n", "", "a correct file");
    expect("", "", "an empty file");
    expect("S\t1\n", bad_segment, "segment without a sequence");
    expect("S\n", bad_segment, "segment without a name");
    expect(segments + "L\t1\t+\t2\t+\n", bad_link, "link without an overlap");
    expect(segments + "L\t1\t+\t2\t+\t3I\n", bad_link, "link with another CIGAR");
    expect(segments + "L\t1\t+\t2\t+\t\n", bad_link, "link with an empty overlap");
    expect(segments + "L\n", bad_link, "link without fields");
    expect(segments + "S\t2\tG\n", "Duplicate node id in graph: 2", "duplicate number");
    expect(segments + "S\t1\tG\n", "Duplicate node id in graph: 1", "duplicate number, not in a row");
    expect("S\ta\tA\nS\tb\tC\nS\ta\tC\n", "Duplicate node id in graph: a", "duplicate text");
    expect("S\t5\tA\nS\t2\tC\nS\t5\tC\nS\ta\tC\n", "Duplicate node id in graph: 5", "duplicate number before text");
    expect("L\ta\t+\tb\t+\t0M\nS\ta\tA\nS\tb\tC\nS\ta\tC\n", "Duplicate node id in graph: a", "duplicate after its link");
    expect(segments + "S\t01\tA\nS\t+1\tA\nS\t1 \tA\n", "", "names that only look the same");
    for (const char* missing : {"3", "0", "01", "x", "4294967297", "2147483647"}) {
        const std::string message = std::string("Link references missing node id: ") + missing;
        expect(segments + "L\t1\t+\t" + missing + "\t+\t0M\n", message, "link to a missing node");
        expect(std::string("L\t") + missing + "\t+\t1\t+\t0M\n" + segments, message, "link from a missing node");
        expect("S\t2\tA\nS\t1\tC\nL\t1\t+\t" + std::string(missing) + "\t+\t0M\n", message, "missing node, any order");
        expect("S\tz\tA\nL\tz\t+\t" + std::string(missing) + "\t+\t0M\n", message, "missing node, text");
    }

    // Segments are checked before links, and the first of each counts.
    expect("L\t1\nS\t1\tA\nS\t1\tA\nS\n", "Duplicate node id in graph: 1", "two bad segments after a bad link");
    expect("L\t1\nS\t1\tA\nS\nS\t1\tA\n", bad_segment, "two bad segments in the other order");
    expect(segments + "L\t1\t+\t9\t+\t0M\nL\t1\n", "Link references missing node id: 9", "two bad links");
    expect(segments + "L\t1\nL\t1\t+\t9\t+\t0M\n", bad_link, "two bad links in the other order");

    std::remove(path.c_str());
    try {
        PackedGraph::load_from_gfa(path, {});
        check(false, "a missing file");
    } catch (const std::exception& error) {
        check(error.what() == "Could not open graph file: " + path, "a missing file");
    }
}

void line_endings(const std::string& path) {
    // Windows line ends are not removed: they count as part of the last field.
    write_file(path, "S\t1\tACGT\r\nS\t2\tAC\tSN:Z:x\r\nL\t1\t+\t2\t+\t0M\tSR:i:0\r\n");
    const PackedGraph graph = PackedGraph::load_from_gfa(path, {});
    check(graph.node_length(0) == 5 && graph.node_length(1) == 2 && graph.edge_count() == 1, "CRLF");
    check(load_error("S\t1\tA\r\nS\t2\tA\r\nL\t1\t+\t2\t+\t0M\r\n", path) == "Malformed link line in " + path,
          "CRLF after an overlap");
}

void damaged_files(const std::string& path) {
    const std::string message = "Could not read all of " + path + ": the file is corrupt or cut off";
    std::string text;
    for (int i = 0; i < 40000; ++i) {
        text += "S\t" + std::to_string(i) + "\tACGT\n";
    }
    const auto pick = [](std::uint32_t largest) { return largest - 1; };
    const std::string blocks = in_members(text, pick, 60000, bgzf_block);
    const std::string stream = gzip(text);
    for (const unsigned threads : {1U, 3U}) {
        check(load_error(blocks, path, threads).empty() && load_error(stream, path, threads).empty(), "whole files");
        for (const std::string& file : {blocks, stream}) {
            for (const std::size_t left : {std::size_t{15}, file.size() / 2, file.size() - 1}) {
                check(load_error(file.substr(0, left), path, threads) == message,
                      "file cut off after " + std::to_string(left) + " bytes");
            }
            std::string changed = file;
            changed[changed.size() / 2] = static_cast<char>(changed[changed.size() / 2] ^ 0x55);
            // Lines that come out wrong can be noticed before the checksum.
            check(!load_error(changed, path, threads).empty(), "a changed byte");
        }
    }
}

void limits() {
    const auto throws = [](std::uint64_t nodes, std::uint64_t links) {
        try {
            bubblegun::graph::check_graph_size(nodes, links);
        } catch (const std::runtime_error&) {
            return true;
        }
        return false;
    };
    const std::uint64_t limit = std::uint64_t{1} << 31U;
    check(!throws(limit - 1, limit - 1), "the largest graph");
    check(throws(limit, 0) && throws(0, limit), "a graph past the limits");
}

void from_edges() {
    // Names are only labels here, so they may even repeat.
    const std::vector<std::vector<std::string>> cases = {
        {"1", "2", "3"}, {"1", "5", "9"}, {"3", "1", "2"}, {"7", "7", "7"}, {"1", "02", "b"}, {"5", "2", "x"}};
    for (const auto& names : cases) {
        const PackedGraph graph = PackedGraph::from_edges(names, {1, 2, 3}, {{0, false, 1, false, 4}, {1, false, 2, true, 0}});
        for (std::uint32_t node = 0; node < 3; ++node) {
            check(graph.node_id(node) == names[node], "from_edges keeps the names");
        }
        std::vector<std::uint32_t> overlaps;
        for (const bool is_end : {false, true}) {
            graph.for_each_edge_on_side(1, is_end, [&](std::uint32_t, std::uint32_t overlap) { overlaps.push_back(overlap); });
        }
        check(overlaps == std::vector<std::uint32_t>{4, 0}, "from_edges keeps the overlaps");
        check(graph.total_sequence_length() == 6 && graph.edge_count() == 2, "from_edges totals");
    }
}

}  // namespace

int main(int argc, char** argv) {
    const std::uint32_t first_seed = argc > 1 ? static_cast<std::uint32_t>(std::strtoul(argv[1], nullptr, 10)) : 0;
    const std::uint32_t count = argc > 2 ? static_cast<std::uint32_t>(std::strtoul(argv[2], nullptr, 10)) : 1000;
    const std::string path = "test_loading_" + std::to_string(first_seed) + ".gfa";
    errors(path);
    line_endings(path);
    damaged_files(path);
    limits();
    from_edges();
    random_files(first_seed, count, path);
    std::remove(path.c_str());
    std::cout << count << " random files, " << failures << " failures\n";
    return failures == 0 ? 0 : 1;
}
