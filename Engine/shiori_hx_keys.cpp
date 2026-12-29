/* This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * https://mozilla.org/MPL/2.0/. */

// Derived from xp3-brute (https://github.com/xmoezzz/xp3-brute), src/krkr_exe.rs at commit
// 0bc162ef1e5acc8dc2841d9aabe05a4b6467366a, by the xp3-brute contributors, MIT licence (as its
// Cargo.toml declares), ported from Rust. Only the parts that read one ordinary executable are
// here; KiriKit's changes: allocations are limited, and the result is the parameters
// shiori_hx.cpp decrypts with. See README.md (Licences).
//
// The game's files are untrusted: they are only read through Bytes, which checks every access.
#include "shiori_hx_keys.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <memory>
#include <optional>
#include <set>
#include <stdexcept>
#include <string_view>
#include <tuple>
#include <vector>

#include <monocypher.h>
#include <zlib.h>

namespace shiorikrkr {

namespace {

using Data = std::vector<uint8_t>;
using Key = std::array<uint8_t, 32>;
using Nonce = std::array<uint8_t, 24>;
using Seed = std::array<uint8_t, 8>;

/// The largest executable, directory or index read.
constexpr uint64_t kLimit = 32u << 20;
constexpr uint32_t kSaltSize = 0x2000;

[[noreturn]] void fail(const std::string &why) { throw std::runtime_error(why); }

/// A view of a file's bytes. Every read is checked: outside the view, it throws.
class Bytes {
public:
    Bytes(const uint8_t *data, size_t size) : data_(data), size_(size) {}
    Bytes(const Data &data) : Bytes(data.data(), data.size()) {}

    size_t size() const { return size_; }
    const uint8_t *begin() const { return data_; }
    const uint8_t *end() const { return data_ + size_; }
    Data copy() const { return Data(begin(), end()); }

    bool has(uint64_t offset, uint64_t count) const { return offset <= size_ && count <= size_ - offset; }
    Bytes part(uint64_t offset, uint64_t count) const {
        if (!has(offset, count)) fail("the data ends early");
        return Bytes(data_ + offset, size_t(count));
    }
    Bytes from(uint64_t offset) const { return part(offset, offset <= size_ ? size_ - offset : 0); }

    uint8_t u8(uint64_t offset) const { return *part(offset, 1).data_; }
    uint16_t u16(uint64_t offset) const {
        const uint8_t *p = part(offset, 2).data_;
        return uint16_t(p[0] | p[1] << 8);
    }
    uint32_t u32(uint64_t offset) const { return uint32_t(u16(offset)) | uint32_t(u16(offset + 2)) << 16; }
    uint64_t u64(uint64_t offset) const { return uint64_t(u32(offset)) | uint64_t(u32(offset + 4)) << 32; }

    bool is(uint64_t offset, std::string_view expected) const {
        return has(offset, expected.size()) &&
               (expected.empty() || std::memcmp(data_ + offset, expected.data(), expected.size()) == 0);
    }
    /// Where `wanted` first is at or after `start`.
    std::optional<size_t> find(std::string_view wanted, size_t start = 0) const {
        if (start > size_) return std::nullopt;
        const auto at = std::search(data_ + start, end(), wanted.begin(), wanted.end(),
                                    [](uint8_t a, char b) { return a == uint8_t(b); });
        if (at == end()) return std::nullopt;
        return size_t(at - data_);
    }

private:
    const uint8_t *data_;
    size_t size_;
};

template <size_t N> std::array<uint8_t, N> head(Bytes bytes) {
    std::array<uint8_t, N> out;
    std::copy_n(bytes.part(0, N).begin(), N, out.begin());
    return out;
}

void put32(uint8_t *p, uint32_t v) {
    for (int i = 0; i < 4; ++i) p[i] = uint8_t(v >> (8 * i));
}

/// Inflates a zlib stream that has to hold exactly `size` bytes.
std::optional<Data> inflateTo(Bytes packed, uint64_t size) {
    if (size > kLimit || packed.size() > kLimit) return std::nullopt;
    Data out(size_t(size) + 1); // the extra byte shows a stream that holds more
    uLongf length = uLongf(out.size());
    if (uncompress(out.data(), &length, packed.begin(), uLong(packed.size())) != Z_OK || length != size)
        return std::nullopt;
    out.resize(size_t(size));
    return out;
}

// MARK: Text

/// UTF-16LE text without the NULs at its end.
std::u16string text16(Bytes bytes) {
    if (bytes.size() % 2 != 0) fail("odd-length UTF-16LE data");
    std::u16string text;
    text.reserve(bytes.size() / 2);
    for (size_t at = 0; at < bytes.size(); at += 2) text.push_back(char16_t(bytes.u16(at)));
    while (!text.empty() && text.back() == 0) text.pop_back();
    return text;
}

/// Nothing when `text` has half a surrogate pair.
std::optional<std::string> utf8(const std::u16string &text) {
    std::string out;
    for (size_t i = 0; i < text.size(); ++i) {
        uint32_t c = text[i];
        if (c >= 0xd800 && c < 0xe000) {
            if (c >= 0xdc00 || i + 1 == text.size() || text[i + 1] < 0xdc00 || text[i + 1] > 0xdfff)
                return std::nullopt;
            c = 0x10000 + ((c - 0xd800) << 10) + (text[++i] - 0xdc00u);
        }
        if (c < 0x80) {
            out += char(c);
        } else if (c < 0x800) {
            out += {char(0xc0 | c >> 6), char(0x80 | (c & 63))};
        } else if (c < 0x10000) {
            out += {char(0xe0 | c >> 12), char(0x80 | (c >> 6 & 63)), char(0x80 | (c & 63))};
        } else {
            out += {char(0xf0 | c >> 18), char(0x80 | (c >> 12 & 63)), char(0x80 | (c >> 6 & 63)),
                    char(0x80 | (c & 63))};
        }
    }
    return out;
}

Data bytes16(const std::u16string &text) {
    Data out;
    out.reserve(text.size() * 2);
    for (char16_t c : text) {
        out.push_back(uint8_t(c));
        out.push_back(uint8_t(c >> 8));
    }
    return out;
}

bool isSpace(char16_t c) {
    return (c >= 9 && c <= 13) || c == ' ' || c == 0x85 || c == 0xa0 || c == 0x1680 || (c >= 0x2000 && c <= 0x200a) ||
           c == 0x2028 || c == 0x2029 || c == 0x202f || c == 0x205f || c == 0x3000;
}

std::string lower(std::string s) {
    for (char &c : s)
        if (c >= 'A' && c <= 'Z') c = char(c + 32);
    return s;
}

/// The folder in "bres://./<folder><suffix>".
std::optional<std::u16string> bresFolder(const std::u16string &path, const std::u16string &suffix) {
    static const std::u16string prefix = u"bres://./";
    if (path.size() <= prefix.size() + suffix.size() || path.compare(0, prefix.size(), prefix) != 0 ||
        path.compare(path.size() - suffix.size(), suffix.size(), suffix) != 0)
        return std::nullopt;
    const std::u16string folder = path.substr(prefix.size(), path.size() - prefix.size() - suffix.size());
    if (folder.find_first_of(u"/\\") != std::u16string::npos) return std::nullopt;
    return folder;
}

// MARK: Hashes

void keccakF1600(uint64_t a[25]) {
    static const uint64_t constants[24] = {
        0x0000000000000001, 0x0000000000008082, 0x800000000000808a, 0x8000000080008000, 0x000000000000808b,
        0x0000000080000001, 0x8000000080008081, 0x8000000000008009, 0x000000000000008a, 0x0000000000000088,
        0x0000000080008009, 0x000000008000000a, 0x000000008000808b, 0x800000000000008b, 0x8000000000008089,
        0x8000000000008003, 0x8000000000008002, 0x8000000000000080, 0x000000000000800a, 0x800000008000000a,
        0x8000000080008081, 0x8000000000008080, 0x0000000080000001, 0x8000000080008008};
    static const int rotations[25] = {0,  1,  62, 28, 27, 36, 44, 6,  55, 20, 3,  10, 43,
                                      25, 39, 41, 45, 15, 21, 8,  18, 2,  61, 56, 14};
    auto rotl = [](uint64_t v, int n) { return n == 0 ? v : (v << n) | (v >> (64 - n)); };
    for (uint64_t constant : constants) {
        uint64_t c[5], b[25];
        for (int x = 0; x < 5; ++x) c[x] = a[x] ^ a[x + 5] ^ a[x + 10] ^ a[x + 15] ^ a[x + 20];
        for (int i = 0; i < 25; ++i) a[i] ^= c[(i + 4) % 5] ^ rotl(c[(i + 1) % 5], 1);
        for (int y = 0; y < 5; ++y)
            for (int x = 0; x < 5; ++x) b[y + 5 * ((2 * x + 3 * y) % 5)] = rotl(a[x + 5 * y], rotations[x + 5 * y]);
        for (int y = 0; y < 25; y += 5)
            for (int x = 0; x < 5; ++x) a[x + y] = b[x + y] ^ (~b[(x + 1) % 5 + y] & b[(x + 2) % 5 + y]);
        a[0] ^= constant;
    }
}

/// The Keccak sponge (FIPS 202) over `input`: SHA3-384 is rate 104 and domain 6.
Data keccak(size_t rate, uint8_t domain, const Data &input, size_t size) {
    uint64_t state[25] = {};
    auto mix = [&](size_t at, uint8_t byte) { state[at / 8] ^= uint64_t(byte) << (8 * (at % 8)); };
    size_t at = 0;
    for (uint8_t byte : input) {
        mix(at, byte);
        if (++at == rate) {
            keccakF1600(state);
            at = 0;
        }
    }
    mix(at, domain);
    mix(rate - 1, 0x80);
    Data out(size);
    for (size_t i = 0; i < size; ++i) {
        if (i % rate == 0) keccakF1600(state);
        out[i] = uint8_t(state[i % rate / 8] >> (8 * (i % rate % 8)));
    }
    return out;
}

/// Hx's key block: BLAKE2s-256 of `input` and a mixed checksum of it.
Key keyBlock(const Data &input, uint32_t seed) {
    uint32_t words[8] = {};
    uint32_t state = 0x01000193u * (seed ^ 0x811c9dc5u);
    for (size_t i = 0; i < input.size(); ++i) {
        uint32_t v = input[i] ^ state;
        v = (v ^ v >> 17) * 0xed5ad4bbu;
        v = (v ^ v >> 11) * 0xac4c1b51u;
        v = (v ^ v >> 15) * 0x31848babu;
        state = v ^ v >> 14;
        words[i % 8] ^= state;
    }
    Data message = input;
    message.resize(input.size() + 32);
    for (int i = 0; i < 8; ++i) put32(message.data() + input.size() + 4 * i, words[i]);
    return blake2s256(message.data(), message.size());
}

Key xored(Key a, const uint8_t *b) {
    for (size_t i = 0; i < a.size(); ++i) a[i] ^= b[i];
    return a;
}

/// Decrypts one of the executable's own ("bres") resources: ChaCha with 8 rounds, keyed by its
/// folder's name and the executable's salt.
Data decryptResource(Bytes input, const std::u16string &folder, Bytes salt) {
    Data message = bytes16(folder);
    message.insert(message.end(), salt.begin(), salt.end());
    const Data hash = keccak(104, 6, message, 48);
    const Bytes material(hash);
    uint32_t state[16] = {0x61707865, 0x3320646e, 0x79622d32, 0x6b206574}; // "expand 32-byte k"
    for (int i = 0; i < 8; ++i) state[4 + i] = material.u32(4 * i);
    state[13] = material.u32(44);
    state[14] = material.u32(32);
    state[15] = material.u32(36);
    Data out = input.copy();
    uint8_t stream[64];
    for (size_t at = 0; at < out.size(); at += 64) {
        state[12] = material.u32(40) ^ uint32_t(at / 64);
        chachaBlock(state, stream, 8);
        for (size_t i = 0; i < std::min<size_t>(64, out.size() - at); ++i) out[at + i] ^= stream[i];
    }
    return out;
}

// MARK: The executable

/// A 32-bit Windows image as it is on disk.
class Image {
public:
    explicit Image(Bytes file) : file_(file) {
        const uint32_t header = file.is(0, "MZ") ? file.u32(0x3c) : 0;
        const uint64_t optional = uint64_t(header) + 24;
        if (header == 0 || !file.is(header, {"PE\0\0", 4}) || file.u16(optional) != 0x10b)
            fail("not a 32-bit executable");
        base_ = file.u32(optional + 28);
        headers_ = file.u32(optional + 60);
        if (file.u32(optional + 92) > 2) {
            resources_ = file.u32(optional + 112);
            resourcesSize_ = file.u32(optional + 116);
        }
        const uint64_t table = optional + file.u16(uint64_t(header) + 20);
        for (int i = 0; i < file.u16(uint64_t(header) + 6); ++i) {
            const Bytes entry = file.part(table + 40 * i, 40);
            const char *name = reinterpret_cast<const char *>(entry.begin());
            sections_.push_back({std::string(name, strnlen(name, 8)), entry.u32(8), entry.u32(12), entry.u32(16),
                                 entry.u32(20)});
        }
    }

    uint32_t base() const { return base_; }

    /// Just the sections a compiler makes: not packed, wrapped or a launcher's, which this doesn't
    /// attempt to undo.
    bool ordinary() const {
        static const std::set<std::string> known = {".text",  ".rdata", ".data",  ".rsrc",
                                                    ".reloc", ".adata", ".pdata", ".tls"};
        return !sections_.empty() && sections_.size() <= 12 &&
               std::all_of(sections_.begin(), sections_.end(), [](const Section &s) { return known.count(s.name); });
    }

    /// The bytes on disk from a virtual address to the end of its section.
    std::optional<Bytes> from(uint32_t address) const {
        if (address == 0) return std::nullopt;
        if (address < headers_) {
            if (!file_.has(0, headers_)) return std::nullopt;
            return file_.part(address, headers_ - address);
        }
        for (const Section &s : sections_) {
            if (address < s.address || address - s.address >= std::max(s.size, s.stored)) continue;
            const uint32_t offset = address - s.address;
            if (offset >= s.stored || !file_.has(s.position, s.stored)) return std::nullopt;
            return file_.part(uint64_t(s.position) + offset, s.stored - offset);
        }
        return std::nullopt;
    }

    /// A resource, in its first language.
    struct Name {
        uint32_t id;
        std::u16string text; // used instead of the id unless empty
    };
    Bytes resource(const Name &type, const Name &name) const {
        const auto section = from(resources_);
        if (!section) fail("no resources");
        const Bytes tree = section->part(0, std::min<uint64_t>(resourcesSize_, section->size()));
        uint32_t entry = 0x80000000;
        for (const Name *wanted : {&type, &name, static_cast<const Name *>(nullptr)}) {
            if (!(entry & 0x80000000)) fail("unexpected resource data");
            entry = child(tree, entry & 0x7fffffff, wanted);
        }
        if (entry & 0x80000000) fail("unexpected resource folder");
        const uint32_t address = tree.u32(entry);
        if (address < resources_) fail("a resource is outside its section");
        return tree.part(address - resources_, tree.u32(uint64_t(entry) + 4));
    }

private:
    struct Section {
        std::string name;
        uint32_t size, address, stored, position;
    };

    /// The entry with `wanted`'s name in the resource folder at `folder`, or its first one.
    static uint32_t child(Bytes tree, uint64_t folder, const Name *wanted) {
        const uint64_t count = uint64_t(tree.u16(folder + 12)) + tree.u16(folder + 14);
        const Bytes entries = tree.part(folder + 16, 8 * count);
        for (uint64_t i = 0; i < count; ++i) {
            const Bytes entry = entries.part(8 * i, 8);
            if (!wanted || matches(tree, entry.u32(0), *wanted)) return entry.u32(4);
        }
        fail(wanted && !wanted->text.empty() ? "no resource " + utf8(wanted->text).value_or("") : "no such resource");
    }

    static bool matches(Bytes tree, uint32_t name, const Name &wanted) {
        if (!(name & 0x80000000)) return wanted.text.empty() && name == wanted.id;
        const uint64_t at = name & 0x7fffffff;
        if (wanted.text.empty() || !tree.has(at, 2) || tree.u16(at) != wanted.text.size()) return false;
        const Data text = bytes16(wanted.text);
        return tree.is(at + 2, {reinterpret_cast<const char *>(text.data()), text.size()});
    }

    Bytes file_;
    uint32_t base_ = 0, headers_ = 0, resources_ = 0, resourcesSize_ = 0;
    std::vector<Section> sections_;
};

/// The salt of the executable's own resources, found by the code that stores its address and size.
Bytes findSalt(Bytes file, const Image &image) {
    std::set<uint32_t> found;
    for (size_t at = 0; (at = file.find("\x83\x3d", at).value_or(file.size())) < file.size(); ++at) {
        if (!file.is(at + 6, {"\x00\x0f\x86", 3})) continue;
        // Some load ESI from an absolute address before the two stores.
        const size_t stores = at + (file.is(at + 13, "\x8b\x35") ? 19 : 13);
        if (!file.is(stores, "\xc7\x05") || !file.is(stores + 10, "\xc7\x05") ||
            !file.is(stores + 16, {"\x00\x20\x00\x00", 4}))
            continue;
        const uint32_t address = file.u32(stores + 6);
        if (address < image.base()) continue;
        const auto salt = image.from(address - image.base());
        if (salt && salt->size() >= kSaltSize) found.insert(address - image.base());
    }
    if (found.empty()) fail("no resource salt");
    if (found.size() > 1) fail("the resource salt is ambiguous (" + std::to_string(found.size()) + " candidates)");
    return image.from(*found.begin())->part(0, kSaltSize);
}

/// The strings in a compiled TJS2 script's constant pool.
std::vector<std::u16string> scriptStrings(Bytes script) {
    if (!script.is(0, {"TJS2100\0", 8})) fail("STARTUP.TJS doesn't decrypt");
    if (script.u32(8) != script.size() || !script.is(12, "DATA")) fail("STARTUP.TJS has an unfamiliar header");
    const uint32_t size = script.u32(16);
    if (size < 8) fail("STARTUP.TJS has no constants");
    const Bytes pool = script.part(20, size - 8);
    uint64_t at = 0;
    auto count = [&] {
        const uint32_t n = pool.u32(at);
        at += 4;
        return n;
    };
    auto take = [&](uint64_t n) { // items are padded to four bytes
        const Bytes item = pool.part(at, n);
        at += (n + 3) & ~uint64_t(3);
        if (at > pool.size()) fail("STARTUP.TJS ends early");
        return item;
    };
    for (uint64_t width : {1, 2, 4, 8, 8}) take(count() * width); // the numbers
    std::vector<std::u16string> strings;
    for (uint32_t left = count(); left > 0; --left) {
        const Bytes item = take(uint64_t(count()) * 2);
        std::u16string text;
        for (size_t i = 0; i < item.size(); i += 2) text.push_back(char16_t(item.u16(i)));
        if (!utf8(text)) fail("STARTUP.TJS has a malformed string");
        strings.push_back(std::move(text));
    }
    for (uint32_t left = count(); left > 0; --left) take(count()); // the octets
    if (at != pool.size()) fail("STARTUP.TJS has unfamiliar constants");
    return strings;
}

/// The script's strings that may be the start of the key's text, the likeliest first.
std::vector<std::u16string> prefixCandidates(const std::vector<std::u16string> &strings) {
    std::set<std::tuple<bool, bool, bool, size_t, std::string, std::u16string>> ranked;
    for (const std::u16string &string : strings) {
        const auto first = std::find_if_not(string.begin(), string.end(), isSpace);
        const auto last = std::find_if_not(string.rbegin(), std::make_reverse_iterator(first), isSpace).base();
        const std::u16string text(first, last);
        const std::string plain = utf8(text).value_or("");
        if (plain.size() < 4 || plain.size() > 1024 || plain.compare(0, 7, "bres://") == 0 ||
            std::any_of(text.begin(), text.end(), [](char16_t c) { return c < 32 || (c >= 0x7f && c < 0xa0); }))
            continue;
        const std::string l = lower(plain);
        auto lacks = [&](const char *word) { return l.find(word) == std::string::npos; };
        ranked.emplace(lacks("rights reserved"), lacks("copyright") && lacks("(c)"), lacks("all"), plain.size(), plain,
                       text);
    }
    std::vector<std::u16string> out;
    for (const auto &item : ranked) out.push_back(std::get<5>(item));
    return out;
}

/// The first item called `name` in the bootstrap DLL that `valid` accepts: the name, a NUL, the
/// size in two bytes and the contents.
template <class Valid> Data bootstrapItem(Bytes dll, const std::string &name, Valid valid) {
    const std::string tag(name.c_str(), name.size() + 1);
    for (size_t at = 0; (at = dll.find(tag, at).value_or(dll.size())) < dll.size(); ++at) {
        const uint64_t start = at + tag.size();
        if (!dll.has(start, 2) || !dll.has(start + 2, dll.u16(start))) continue;
        const Bytes item = dll.part(start + 2, dll.u16(start));
        if (valid(item)) return item.copy();
    }
    fail("BOOTSTRAP has no " + name);
}

/// Whether `size` bytes are the numbers below `size` in some order.
bool permutation(Bytes bytes) {
    std::set<uint8_t> seen(bytes.begin(), bytes.end());
    return seen.size() == bytes.size() && *seen.rbegin() == bytes.size() - 1;
}

/// The values the bootstrap DLL may mix into the first nonce.
std::set<Seed> seedCandidates(Bytes dll) {
    std::set<Seed> seeds;
    auto add = [&](const Seed &seed) {
        if (seed != Seed{}) seeds.insert(seed);
    };
    try {
        const auto known = Image(dll).from(0x81758);
        if (known && known->size() >= 8) add(head<8>(*known));
    } catch (const std::runtime_error &) { // not an image: the other ways don't need one
    }
    static const std::string_view option("-\0-\0x\0o\0p\0t\0-\0-\0n\0o\0\0\0\0\0", 24);
    if (const auto at = dll.find(option); at && dll.has(*at + option.size(), 8)) add(head<8>(dll.from(*at + 24)));
    // How its compiler stores the value: two moves of four bytes, then the call that hashes them.
    for (size_t at = 0; (at = dll.find("\xc7\x45", at).value_or(dll.size())) < dll.size(); ++at) {
        if (!dll.has(at, 0x50)) break;
        if (!dll.is(at + 7, "\xc7\x45") || !dll.is(at + 14, "\x0f\x45\xf0") ||
            dll.u8(at + 9) != uint8_t(dll.u8(at + 2) + 4))
            continue;
        const Bytes window = dll.part(at + 17, 0x50 - 17);
        const auto push = window.find("\xff\x36");
        if (!push) continue;
        const Bytes call = window.from(*push + 2);
        if (!call.find("\x6a\x08") || !call.find("\x56") || !call.find("\xe8")) continue;
        Seed seed;
        std::copy_n(dll.part(at + 3, 4).begin(), 4, seed.begin());
        std::copy_n(dll.part(at + 10, 4).begin(), 4, seed.begin() + 4);
        add(seed);
    }
    // What it uses when none is set. The archive shows which one applies.
    seeds.insert({0xce, 0xea, 0xaf, 0x2c, 0xef, 0xbe, 0xad, 0xde});
    return seeds;
}

/// What the executable's resources say about its archives.
struct Analysis {
    std::vector<std::u16string> prefixes;
    Data params, warning, unique; // warning: as UTF-16LE
    std::set<Seed> seeds;
};

Analysis analyze(Bytes file, const Image &image) {
    constexpr uint32_t rcdata = 10;
    const Bytes salt = findSalt(file, image);
    const Bytes startup = image.resource({rcdata, {}}, {0, u"STARTUP.TJS"});
    std::u16string storage = text16(image.resource({0, u"TEXT"}, {127, {}}));
    storage.erase(0, std::min(storage.find_first_not_of(u'\0'), storage.size()));
    const auto folder = bresFolder(storage, u"/");
    if (!folder) fail("the startup folder is unfamiliar");
    const std::vector<std::u16string> strings = scriptStrings(decryptResource(startup, *folder, salt));

    std::set<std::u16string> folders;
    for (const auto &string : strings)
        if (const auto found = bresFolder(string, u"/bootstrap")) folders.insert(*found);
    if (folders.size() != 1) fail(folders.empty() ? "no bootstrap folder" : "the bootstrap folder is ambiguous");
    const Data packed =
        decryptResource(image.resource({rcdata, {}}, {0, u"BOOTSTRAP"}), *folders.begin(), salt);
    const Bytes bootstrap(packed);
    if (bootstrap.size() < 8 || bootstrap.u32(0) != bootstrap.size() - 8) fail("BOOTSTRAP doesn't decrypt");
    const auto inflated = inflateTo(bootstrap.from(8), bootstrap.u32(4));
    if (!inflated || !Bytes(*inflated).is(0, "MZ")) fail("BOOTSTRAP doesn't unpack");
    const Bytes dll(*inflated);

    Analysis out;
    out.params = bootstrapItem(dll, "PARAMS", [](Bytes item) {
        return item.size() >= 22 && permutation(item.part(14, 3)) && permutation(item.part(8, 6)) &&
               permutation(item.part(0, 8));
    });
    const Data warning = bootstrapItem(dll, "WARNING", [](Bytes item) {
        return item.is(0, "Warning!") && item.find("author") &&
               std::all_of(item.begin(), item.end(), [](uint8_t c) { return c < 128; });
    });
    out.warning = bytes16(std::u16string(warning.begin(), warning.end()));
    out.unique = bootstrapItem(dll, "UNIQUE", [](Bytes item) {
        if (item.size() % 2 != 0) return false;
        const std::u16string text = text16(item);
        return !text.empty() && text.front() == u'{' && text.back() == u'}' && utf8(text);
    });
    out.seeds = seedCandidates(dll);
    out.prefixes = prefixCandidates(strings);
    const std::u16string unique = text16(out.unique);
    if (std::find(out.prefixes.begin(), out.prefixes.end(), unique) == out.prefixes.end())
        out.prefixes.push_back(unique);
    return out;
}

// MARK: The archives

/// An archive's index: its descriptor's flags and the encrypted bytes.
struct Index {
    uint16_t flags;
    Data blob;

    int slot() const { return flags & 1; }
    /// Whether XChaCha20-Poly1305 authenticates it. `scratch` takes the plain bytes.
    bool opensWith(const Key &key, const Nonce &nonce, Data &scratch) const {
        if (blob.size() < 16) return false;
        scratch.resize(blob.size());
        return crypto_aead_unlock(scratch.data(), blob.data(), key.data(), nonce.data(), nullptr, 0, blob.data() + 16,
                                  blob.size() - 16) == 0;
    }
};

class File {
public:
    explicit File(const std::string &path) : file_(std::fopen(path.c_str(), "rb"), std::fclose) {
        if (file_ && fseeko(file_.get(), 0, SEEK_END) == 0) size_ = uint64_t(std::max<off_t>(0, ftello(file_.get())));
    }
    explicit operator bool() const { return file_ != nullptr; }
    uint64_t size() const { return size_; }
    /// `count` bytes at `offset`, or as many as there are.
    Data read(uint64_t offset, uint64_t count) {
        if (count > kLimit || offset > size_ || fseeko(file_.get(), off_t(offset), SEEK_SET) != 0)
            fail("the file can't be read");
        Data out(static_cast<size_t>(std::min(count, size_ - offset)));
        out.resize(std::fread(out.data(), 1, out.size(), file_.get()));
        return out;
    }

private:
    std::unique_ptr<FILE, int (*)(FILE *)> file_;
    uint64_t size_ = 0;
};

/// Reads just the XP3 directory and the Hx index it points at.
std::optional<Index> readIndex(File &file) {
    const Data start = file.read(0, 40);
    const Bytes header(start);
    if (!header.is(0, "XP3\r\n \n\x1a\x8bg\x01")) return std::nullopt;
    uint64_t at = header.u64(11);
    if (at == 0x17) at = header.u64(0x20);
    const Data sizes = file.read(at, 17);
    const uint8_t packed = Bytes(sizes).u8(0);
    const uint64_t size = Bytes(sizes).u64(1);
    if (packed > 1 || size > kLimit) return std::nullopt;
    Data contents = file.read(at + (packed ? 17 : 9), size);
    if (packed) {
        auto inflated = inflateTo(contents, Bytes(sizes).u64(9));
        if (!inflated) return std::nullopt;
        contents = std::move(*inflated);
    } else if (contents.size() != size) {
        return std::nullopt;
    }
    const Bytes directory(contents);
    for (uint64_t chunk = 0; directory.has(chunk, 12);) {
        const Bytes body = directory.part(chunk + 12, directory.u64(chunk + 4));
        if (!directory.is(chunk, "Hxv4")) {
            chunk += 12 + body.size();
            continue;
        }
        const uint32_t count = body.u32(8);
        Index index{body.u16(12), {}};
        if (count == 0 || count > kLimit) return std::nullopt;
        index.blob = file.read(body.u64(0), count);
        if (index.blob.size() != count) return std::nullopt;
        return index;
    }
    return std::nullopt;
}

std::optional<Index> archiveIndex(const std::string &path) {
    File file(path);
    if (!file) return std::nullopt;
    try {
        return readIndex(file);
    } catch (const std::exception &) {
        return std::nullopt;
    }
}

// MARK: The parameters

/// What every archive of the title shares, from one candidate for the start of the key's text.
struct Shared {
    Key key;
    Nonce nonce1;
    std::array<uint8_t, 64> material;

    Shared(const Analysis &exe, const std::u16string &prefix) {
        Data password = bytes16(prefix);
        password.insert(password.end(), exe.warning.begin(), exe.warning.end());
        const Data salt = keccak(0x90, 6, exe.params, 16);
        std::array<uint64_t, 1024> memory; // 8 KiB
        crypto_argon2(material.data(), uint32_t(material.size()), memory.data(), {CRYPTO_ARGON2_I, 8, 3, 1},
                      {password.data(), salt.data(), uint32_t(password.size()), uint32_t(salt.size())},
                      crypto_argon2_no_extras);
        key = xored(keyBlock(password, 0), material.data());
        const Key nonce = xored(keyBlock(exe.params, 1), material.data());
        std::copy_n(nonce.begin(), nonce1.size(), nonce1.begin());
    }
};

Nonce firstNonce(const Data &unique, const Seed &seed) {
    const Data bytes(seed.begin(), seed.end());
    const Key mixed = xored(keyBlock(unique, 2), keyBlock(bytes, Bytes(bytes).u32(0)).data());
    Nonce nonce;
    std::copy_n(mixed.begin(), nonce.size(), nonce.begin());
    return nonce;
}

/// PARAMS gives the number that picks each operation; GARbro's orders give the operation each
/// number picks, in its own numbering (the switches in cx_decrypt.cpp), listed here in PARAMS'
/// order.
template <size_t N>
std::array<uint8_t, N> order(const uint8_t *picks, const std::array<uint8_t, N> &operations) {
    std::array<uint8_t, N> out{};
    for (size_t i = 0; i < N; ++i) out[picks[i]] = operations[i];
    return out;
}

/// The parameters as shiori_hx.cpp and cx_decrypt.cpp take them (GARbro's conventions).
void fill(const Data &params, const Shared &shared, const Nonce &nonce0, CxScheme &cx, HxScheme &hx) {
    const Bytes p(params);
    cx.mask = p.u16(18);
    cx.offset = p.u16(20);
    cx.prologOrder = order<3>(p.begin() + 14, {0, 1, 2});
    cx.oddBranchOrder = order<6>(p.begin() + 8, {2, 5, 3, 4, 1, 0});
    cx.evenBranchOrder = order<8>(p.begin(), {0, 2, 3, 1, 5, 6, 7, 4});
    const Data table = keccak(136, 0x1f, Data(shared.material.begin(), shared.material.end()), 0x2000);
    for (size_t i = 0; i < cx.controlBlock.size(); ++i) {
        uint32_t word = Bytes(table).u32(4 * i);
        if (p.u8(17) & 1) word ^= Bytes(table).u32(0x1000 + 4 * i);
        cx.controlBlock[i] = ~word; // GARbro's control block is the table's complement
    }
    hx.randomType = p.u8(17) >> 7;
    hx.filterKey = Bytes(nonce0.data(), nonce0.size()).u64(0);
    // Each archive uses one of the two; hxReadIndex tries both.
    for (const Nonce &nonce : {nonce0, shared.nonce1}) {
        HxIndexKey key;
        crypto_chacha20_h(key.key1.data(), shared.key.data(), nonce.data());
        std::copy_n(nonce.begin() + 16, 8, key.key2.begin());
        hx.archiveKeys.emplace_back("", key);
    }
}

/// The first nonce slot's index in the title's other archives, for the one that opens it.
const Nonce *settle(const std::string &root, const Key &key, const std::vector<Nonce> &nonces, Data &scratch) {
    std::error_code error;
    for (std::filesystem::directory_iterator entry(root, error), end; !error && entry != end; entry.increment(error)) {
        if (lower(entry->path().extension().string()) != ".xp3") continue;
        const auto index = archiveIndex(entry->path().string());
        if (!index || index->slot() != 0) continue;
        for (const Nonce &nonce : nonces)
            if (index->opensWith(key, nonce, scratch)) return &nonce;
    }
    return nullptr;
}

/// Tries the executable's candidates until one authenticates `primary`.
void recover(const std::string &root, const std::string &exe, const Index &primary, CxScheme &cx, HxScheme &hx) {
    if (exe.find_first_of("/\\:") != std::string::npos || exe.size() < 4 ||
        lower(exe.substr(exe.size() - 4)) != ".exe")
        fail("\"" + exe + "\" is not an executable's name");
    File file(root + "/" + exe);
    if (!file) fail(exe + " can't be read");
    const Data contents = file.read(0, file.size() <= kLimit ? file.size() : 0);
    std::optional<Image> image;
    try {
        image.emplace(contents);
    } catch (const std::runtime_error &) {
    }
    if (!image || !image->ordinary()) fail(exe + " is not an executable this reads");
    const Analysis found = analyze(contents, *image);

    std::vector<Nonce> nonces;
    for (const Seed &seed : found.seeds) nonces.push_back(firstNonce(found.unique, seed));
    Data scratch;
    size_t tries = 0;
    for (const std::u16string &prefix : found.prefixes) {
        if (++tries > 4096) break;
        const Shared shared(found, prefix);
        const Nonce *nonce0 = nullptr;
        if (primary.slot() == 0) {
            for (const Nonce &nonce : nonces)
                if (!nonce0 && primary.opensWith(shared.key, nonce, scratch)) nonce0 = &nonce;
        } else if (primary.opensWith(shared.key, shared.nonce1, scratch)) {
            // This slot doesn't depend on the seed, which the filter key needs: with more than one
            // to choose from, another archive settles it.
            if (nonces.size() > 1) nonce0 = settle(root, shared.key, nonces, scratch);
            if (!nonce0) nonce0 = &nonces.front();
        }
        if (nonce0) return fill(found.params, shared, *nonce0, cx, hx);
    }
    fail("no key in the executable opens the archive");
}

} // namespace

HxGame hxReadGame(const std::string &root, const std::string &archive, const std::string &exe, CxScheme &cx,
                  HxScheme &hx, std::string &error) {
    const auto primary = archiveIndex(root + "/" + archive);
    if (!primary) return HxGame::NotHx;
    try {
        recover(root, exe, *primary, cx, hx);
        return HxGame::Found;
    } catch (const std::exception &e) {
        error = e.what();
        return HxGame::Unreadable;
    }
}

} // namespace shiorikrkr
