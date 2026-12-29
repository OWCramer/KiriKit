/* This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * https://mozilla.org/MPL/2.0/. */

// Tests shiori_hx_keys.cpp on made-up games: an executable and archives built here from random
// numbers, in every layout the reader knows, whole and damaged. No game's data or keys are used.
// Scripts/krkr2/test-hx-keys.sh builds it with the address and undefined behaviour checkers.
#include "../shiori_hx_keys.cpp"

#include <cstdlib>
#include <random>
#include <unistd.h>

using namespace shiorikrkr;

namespace {

int failures = 0;
void check(bool ok, const std::string &what) {
    if (ok) return;
    std::fprintf(stderr, "FAILED: %s\n", what.c_str());
    ++failures;
}

using Random = std::mt19937;

Data noise(Random &random, size_t size) {
    Data out(size);
    for (uint8_t &byte : out) byte = uint8_t(random());
    return out;
}

void add(Data &out, const Data &more) { out.insert(out.end(), more.begin(), more.end()); }
void add(Data &out, std::string_view more) { out.insert(out.end(), more.begin(), more.end()); }
void addNumber(Data &out, uint64_t value, int bytes) {
    for (int i = 0; i < bytes; ++i) out.push_back(uint8_t(value >> (8 * i)));
}
void pad(Data &out, size_t to) {
    while (out.size() % to != 0) out.push_back(0);
}

// MARK: Building a game

/// What differs between titles, or is wrong with one.
struct Layout {
    enum Seeds { Default, KnownAddress, Option, Moves };
    enum Damage { None, Startup, Bootstrap, Executable, Archive };
    int slot = 0;             // the startup archive's nonce slot
    bool loadsRegister = false; // the code before the salt's address
    Seeds seeds = Default;
    bool packedDirectory = true, longHeader = false;
    bool prefixInScript = true; // or else UNIQUE is the prefix
    uint8_t generator = 0;      // PARAMS[17]
    Damage damage = None;
};

struct Game {
    Data exe, archive, other; // other: an archive in the first nonce slot
};

/// Changes, drops or cuts a few bytes.
void damage(Data &data, Random &random) {
    for (int n = 1 + int(random() % 4); n > 0 && !data.empty(); --n) {
        const size_t at = random() % data.size();
        switch (random() % 8) {
        case 0: data.resize(at); break;
        case 1: data.erase(data.begin() + long(at)); break;
        case 2: data[at] = 0xff; break;
        case 3: data[at] = 0; break;
        default: data[at] = uint8_t(random());
        }
    }
}

struct Part {
    std::string name;
    uint32_t address;
    Data contents;
};

Data windowsImage(const std::vector<Part> &parts, uint32_t resources = 0, uint32_t resourcesSize = 0) {
    Data out(0x200);
    auto set = [&](size_t at, uint32_t v, int bytes = 4) {
        for (int i = 0; i < bytes; ++i) out[at + size_t(i)] = uint8_t(v >> (8 * i));
    };
    set(0, 0x5a4d, 2);
    set(0x3c, 0x40);
    set(0x40, 0x4550);
    set(0x46, uint32_t(parts.size()), 2);
    set(0x54, 224, 2); // the optional header's size
    const size_t optional = 0x58;
    set(optional, 0x10b, 2);
    set(optional + 28, 0x400000);
    set(optional + 56, 0x200000);
    set(optional + 60, 0x200);
    set(optional + 92, 16);
    set(optional + 112, resources);
    set(optional + 116, resourcesSize);
    for (size_t i = 0; i < parts.size(); ++i) {
        const size_t at = optional + 224 + 40 * i;
        std::copy(parts[i].name.begin(), parts[i].name.end(), out.begin() + long(at));
        Data contents = parts[i].contents;
        const size_t size = contents.size();
        pad(contents, 0x200);
        set(at + 8, uint32_t(size));
        set(at + 12, parts[i].address);
        set(at + 16, uint32_t(contents.size()));
        set(at + 20, uint32_t(out.size()));
        add(out, contents);
    }
    return out;
}

/// RCDATA/BOOTSTRAP, RCDATA/STARTUP.TJS and TEXT/127, each in one language.
Data resourceSection(uint32_t address, const Data &bootstrap, const Data &startup, const Data &text) {
    Data out, names, contents;
    const uint32_t folder = 0x80000000;
    // The root (two entries), RCDATA (two), TEXT (one), three languages, the data entries, the names.
    const uint32_t rcdata = 32, texts = 64, languages = 88, entries = languages + 3 * 24,
                   nameStart = entries + 3 * 16;
    auto name = [&](const std::u16string &value) {
        const uint32_t at = nameStart + uint32_t(names.size());
        addNumber(names, value.size(), 2);
        add(names, bytes16(value));
        return at | folder;
    };
    auto header = [&](int named, int numbered) {
        out.insert(out.end(), 12, 0);
        addNumber(out, uint64_t(named), 2);
        addNumber(out, uint64_t(numbered), 2);
    };
    auto entry = [&](uint32_t id, uint32_t target) {
        addNumber(out, id, 4);
        addNumber(out, target, 4);
    };
    header(1, 1);
    entry(name(u"TEXT"), texts | folder);
    entry(10, rcdata | folder);
    header(2, 0);
    entry(name(u"BOOTSTRAP"), languages | folder);
    entry(name(u"STARTUP.TJS"), (languages + 24) | folder);
    header(0, 1);
    entry(127, (languages + 48) | folder);
    for (uint32_t i = 0; i < 3; ++i) {
        header(0, 1);
        entry(1041, entries + 16 * i);
    }
    pad(names, 8);
    uint32_t at = address + nameStart + uint32_t(names.size());
    for (const Data *data : {&bootstrap, &startup, &text}) {
        addNumber(out, at + contents.size(), 4);
        addNumber(out, data->size(), 4);
        addNumber(out, 0, 8);
        add(contents, *data);
        pad(contents, 8);
    }
    add(out, names);
    add(out, contents);
    return out;
}

Data script(const std::vector<std::u16string> &strings, Random &random) {
    Data pool;
    for (int width : {1, 2, 4, 8, 8}) {
        const uint32_t count = random() % 6;
        addNumber(pool, count, 4);
        add(pool, noise(random, count * size_t(width)));
        pad(pool, 4);
    }
    addNumber(pool, strings.size(), 4);
    for (const auto &string : strings) {
        addNumber(pool, string.size(), 4);
        add(pool, bytes16(string));
        pad(pool, 4);
    }
    addNumber(pool, 2, 4);
    for (uint32_t size : {5, 8}) {
        addNumber(pool, size, 4);
        add(pool, noise(random, size));
        pad(pool, 4);
    }
    Data out;
    add(out, {"TJS2100\0", 8});
    addNumber(out, pool.size() + 20, 4);
    add(out, "DATA");
    addNumber(out, pool.size() + 8, 4);
    add(out, pool);
    return out;
}

Data zlib(const Data &data) {
    uLongf size = compressBound(uLong(data.size()));
    Data out(size);
    compress(out.data(), &size, data.data(), uLong(data.size()));
    out.resize(size);
    return out;
}

Data archive(const Data &blob, uint16_t flags, const Layout &layout, Random &random) {
    Data out;
    add(out, "XP3\r\n \n\x1a\x8bg\x01");
    const uint64_t start = layout.longHeader ? 0x28 : 19;
    addNumber(out, (layout.longHeader ? 0x17 : start) + (layout.longHeader ? 0 : blob.size()), 8);
    if (layout.longHeader) {
        out.resize(0x20);
        addNumber(out, start + blob.size(), 8);
    }
    add(out, blob);
    Data directory;
    add(directory, "File");
    addNumber(directory, 30, 8);
    add(directory, noise(random, 30));
    add(directory, "Hxv4");
    addNumber(directory, 14, 8);
    addNumber(directory, start, 8);
    addNumber(directory, blob.size(), 4);
    addNumber(directory, flags, 2);
    out.push_back(layout.packedDirectory);
    const Data stored = layout.packedDirectory ? zlib(directory) : directory;
    addNumber(out, stored.size(), 8);
    if (layout.packedDirectory) addNumber(out, directory.size(), 8);
    add(out, stored);
    return out;
}

Game makeGame(const Layout &layout, uint32_t number) {
    Random random(number);
    Analysis exe;
    // The parameters.
    for (int n : {8, 6, 3}) {
        Data order;
        for (int i = 0; i < n; ++i) order.push_back(uint8_t(i));
        for (size_t i = order.size() - 1; i > 0; --i) std::swap(order[i], order[random() % (i + 1)]);
        add(exe.params, order);
    }
    exe.params.push_back(layout.generator);
    add(exe.params, noise(random, 4 + random() % 8));
    std::string warning = "Warning! Made up for a test, by its author " + std::to_string(number);
    exe.warning = bytes16(std::u16string(warning.begin(), warning.end()));
    const std::u16string unique = u"{0F1E2D3C-TEST-\u30c6\u30b9\u30c8}";
    exe.unique = bytes16(unique);
    exe.unique.resize(exe.unique.size() + 2 * (random() % 3)); // NULs count
    const std::u16string prefix = layout.prefixInScript ? u"\u00a9 Made Up Soft. All Rights Reserved." : unique;

    // The bootstrap DLL.
    Seed seed = {0xce, 0xea, 0xaf, 0x2c, 0xef, 0xbe, 0xad, 0xde};
    if (layout.seeds != Layout::Default) seed = head<8>(noise(random, 8));
    const Data seedBytes(seed.begin(), seed.end());
    Data code = noise(random, 0x758);
    add(code, layout.seeds == Layout::KnownAddress ? seedBytes : Data(8));
    if (layout.seeds == Layout::Option) {
        add(code, bytes16(u"--xopt--no"));
        code.insert(code.end(), 4, 0);
        add(code, seedBytes);
    }
    if (layout.seeds == Layout::Moves) {
        add(code, "\xc7\x45\xf0");
        code.insert(code.end(), seedBytes.begin(), seedBytes.begin() + 4);
        add(code, "\xc7\x45\xf4");
        code.insert(code.end(), seedBytes.begin() + 4, seedBytes.end());
        add(code, "\x0f\x45\xf0\x90\xff\x36\x6a\x08\x56\xe8");
        code.insert(code.end(), 0x50, 0x90);
    }
    auto item = [&](const char *name, const Data &value) {
        add(code, std::string_view(name, std::strlen(name) + 1));
        addNumber(code, value.size(), 2);
        add(code, value);
    };
    item("PARAMS", noise(random, 30)); // not valid: passed over
    item("PARAMS", exe.params);
    item("WARNING", Data(warning.begin(), warning.end()));
    item("UNIQUE", exe.unique);
    Data dll = windowsImage({{".text", 0x81000, code}});
    if (layout.damage == Layout::Bootstrap) damage(dll, random);
    const Data packed = zlib(dll);
    Data bootstrap;
    addNumber(bootstrap, packed.size(), 4);
    addNumber(bootstrap, dll.size(), 4);
    add(bootstrap, packed);

    // The executable.
    Data startup = script({u"abc", u"bres://./second/bootstrap", u"some text", u"\u3000\u3042\u3044\u3046 \U0001f600",
                           u"Copyright of someone else", u" \u00a9 Made Up Soft. All Rights Reserved.\u3000",
                           u"with\ta tab", u"(c) all"},
                          random);
    if (!layout.prefixInScript) startup = script({u"bres://./second/bootstrap", u"nothing of use"}, random);
    if (layout.damage == Layout::Startup) damage(startup, random);
    const Data salt = noise(random, kSaltSize);
    Data text = noise(random, 0x300);
    add(text, {"\x83\x3d\x00\x00\x00\x00\x00\x0f\x86\x00\x00\x00\x00", 13});
    if (layout.loadsRegister) add(text, {"\x8b\x35\x00\x00\x00\x00", 6});
    add(text, "\xc7\x05");
    add(text, noise(random, 4));
    addNumber(text, 0x402010, 4);
    add(text, "\xc7\x05");
    add(text, noise(random, 4));
    addNumber(text, kSaltSize, 4);
    add(text, noise(random, 0x100));
    Data constants = noise(random, 0x10);
    add(constants, salt);
    const Data resources = resourceSection(0x10000, decryptResource(bootstrap, u"second", salt),
                                           decryptResource(startup, u"first", salt),
                                           bytes16(std::u16string(u"bres://./first/\0", 16)));
    Game game;
    game.exe = windowsImage({{".text", 0x1000, text}, {".rdata", 0x2000, constants}, {".rsrc", 0x10000, resources}},
                            0x10000, uint32_t(resources.size()));
    if (layout.damage == Layout::Executable) damage(game.exe, random);

    // The archives.
    const Shared shared(exe, prefix);
    const Nonce nonce0 = firstNonce(exe.unique, seed);
    auto sealed = [&](const Nonce &nonce) {
        const Data plain = noise(random, 200 + random() % 200);
        Data blob(plain.size() + 16);
        crypto_aead_lock(blob.data() + 16, blob.data(), shared.key.data(), nonce.data(), nullptr, 0, plain.data(),
                         plain.size());
        return blob;
    };
    game.archive = archive(sealed(layout.slot ? shared.nonce1 : nonce0), uint16_t(layout.slot | 6), layout, random);
    if (layout.damage == Layout::Archive) damage(game.archive, random);
    game.other = archive(sealed(nonce0), 0, layout, random);
    return game;
}

/// The layouts one bit each of `number` picks.
Layout layoutFor(uint32_t number) {
    Layout layout;
    layout.slot = number & 1;
    layout.loadsRegister = number & 2;
    layout.seeds = Layout::Seeds(number >> 2 & 3);
    layout.packedDirectory = number & 16;
    layout.longHeader = number & 32;
    layout.prefixInScript = number & 64;
    layout.generator = uint8_t((number & 128 ? 1 : 0) | (number & 256 ? 0x80 : 0) | 0x14);
    return layout;
}
constexpr uint32_t kLayouts = 512;

struct Folder {
    std::string path;
    Folder() {
        std::string name = std::filesystem::temp_directory_path().string() + "/hx-keys.XXXXXX";
        if (!mkdtemp(name.data())) std::abort();
        path = name;
    }
    ~Folder() {
        for (const char *file : {"game.exe", "data.xp3", "other.XP3"}) std::remove((path + "/" + file).c_str());
        rmdir(path.c_str());
    }
    void write(const Game &game) const {
        write("game.exe", game.exe);
        write("data.xp3", game.archive);
        write("other.XP3", game.other);
    }
    void write(const std::string &name, const Data &data) const {
        FILE *file = std::fopen((path + "/" + name).c_str(), "wb");
        if (!file || std::fwrite(data.data(), 1, data.size(), file) != data.size()) std::abort();
        std::fclose(file);
    }
};

/// Everything read, in one run of bytes.
Data flat(const CxScheme &cx, const HxScheme &hx) {
    Data out;
    addNumber(out, cx.mask, 4);
    addNumber(out, cx.offset, 4);
    out.insert(out.end(), cx.prologOrder.begin(), cx.prologOrder.end());
    out.insert(out.end(), cx.oddBranchOrder.begin(), cx.oddBranchOrder.end());
    out.insert(out.end(), cx.evenBranchOrder.begin(), cx.evenBranchOrder.end());
    out.push_back(uint8_t(hx.randomType));
    pad(out, 8);
    addNumber(out, hx.filterKey, 8);
    for (uint32_t word : cx.controlBlock) addNumber(out, word, 4);
    for (const auto &[name, key] : hx.archiveKeys) {
        out.insert(out.end(), key.key1.begin(), key.key1.end());
        out.insert(out.end(), key.key2.begin(), key.key2.end());
    }
    return out;
}

std::string hexOf(const uint8_t *data, size_t size) {
    std::string out;
    char digits[3];
    for (size_t i = 0; i < size; ++i) {
        std::snprintf(digits, sizeof digits, "%02x", data[i]);
        out += digits;
    }
    return out;
}

} // namespace

#ifndef HX_KEYS_TEST_NO_MAIN

namespace {

void hashes() {
    // FIPS 202's SHA3-384 of "abc" and SHAKE256 of nothing.
    check(hexOf(keccak(104, 6, {'a', 'b', 'c'}, 48).data(), 48) ==
              "ec01498288516fc926459f58e2c6ad8df9b473cb0fc08c2596da7cf0e49be4b298d88cea927ac7f539f1edf228376d25",
          "SHA3-384");
    check(hexOf(keccak(136, 0x1f, {}, 32).data(), 32) ==
              "46b9dd2b0ba88d13233b3feb743eeb243fcd52ea62b81b82b50c27646ed5762f",
          "SHAKE256");
}

void layouts(const Folder &folder) {
    Data all;
    for (uint32_t number = 0; number < kLayouts; ++number) {
        folder.write(makeGame(layoutFor(number), number));
        CxScheme cx;
        HxScheme hx;
        std::string error;
        const HxGame result = hxReadGame(folder.path, "data.xp3", "game.exe", cx, hx, error);
        check(result == HxGame::Found, "layout " + std::to_string(number) + ": " + error);
        const Key digest = blake2s256(flat(cx, hx).data(), flat(cx, hx).size());
        all.insert(all.end(), digest.begin(), digest.end());
    }
    // What the Rust reader this was ported from (KiriKit f2c06ec) gives for the same games.
    const Key digest = blake2s256(all.data(), all.size());
    check(hexOf(digest.data(), digest.size()) == 
              "2f31b9d2c91a734b0646d214426f19025c24c0ffe35c11e52372be5b8219e155", "keys changed: " + hexOf(digest.data(), digest.size()));
}

void refusals(const Folder &folder) {
    CxScheme cx;
    HxScheme hx;
    std::string error;
    Game game = makeGame({}, 1);
    folder.write(game);
    for (const char *name : {"../game.exe", "/game.exe", "a\\game.exe", "game.dll", "", "missing.exe"})
        check(hxReadGame(folder.path, "data.xp3", name, cx, hx, error) == HxGame::Unreadable,
              std::string("read an executable called ") + name);
    check(hxReadGame(folder.path, "missing.xp3", "game.exe", cx, hx, error) == HxGame::NotHx, "a missing archive");
    check(hxReadGame(folder.path, "game.exe", "game.exe", cx, hx, error) == HxGame::NotHx, "not an archive");
    // Another title's executable.
    folder.write("game.exe", makeGame({}, 2).exe);
    check(hxReadGame(folder.path, "data.xp3", "game.exe", cx, hx, error) == HxGame::Unreadable, "the wrong executable");
    check(error == "no key in the executable opens the archive", error);
    // A section no compiler makes.
    const std::string name = ".rdata";
    std::copy_n(".wrap", 6, std::search(game.exe.begin(), game.exe.end(), name.begin(), name.end()));
    folder.write("game.exe", game.exe);
    check(hxReadGame(folder.path, "data.xp3", "game.exe", cx, hx, error) == HxGame::Unreadable, "a wrapped executable");
    check(hx.archiveKeys.empty(), "a refusal left keys");
}

/// Damaged files: any answer will do, as long as the checkers find nothing.
void damaged(const Folder &folder, uint32_t count, uint32_t first) {
    uint32_t refused = 0;
    for (uint32_t number = first; number < first + count; ++number) {
        Layout layout = layoutFor(number * 7);
        layout.damage = Layout::Damage(1 + number % 4);
        folder.write(makeGame(layout, number));
        CxScheme cx;
        HxScheme hx;
        std::string error;
        if (hxReadGame(folder.path, "data.xp3", "game.exe", cx, hx, error) != HxGame::Found) ++refused;
    }
    check(refused > count / 10, "damage goes unnoticed");
    std::printf("damaged games: %u, refused: %u\n", count, refused);
}

} // namespace

int main(int argc, char **argv) {
    const Folder folder;
    hashes();
    layouts(folder);
    refusals(folder);
    damaged(folder, argc > 1 ? uint32_t(std::atoi(argv[1])) : 4000, argc > 2 ? uint32_t(std::atoi(argv[2])) : 0);
    std::puts(failures ? "FAILED" : "passed");
    return failures ? 1 : 0;
}
#endif
