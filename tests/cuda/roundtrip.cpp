#include "../../src/engine/gpu/common/formats/gsc1.hpp"
#include "png_replay.hpp"
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif
#include <iostream>
#include <random>
#include <zlib.h>

using namespace mica::gsc;

namespace {
U checksum(const Bytes& data) {
    return U(crc32(0, data.data(), U(data.size())));
}

void reject(Codec& codec, const Bytes& stream) {
    try {
        codec.verify(stream.data(), stream.size());
    } catch (const Error&) {
        return;
    }
    throw Error("Accepted a damaged frame");
}

void views(Codec& codec) {
    constexpr U w = 257, h = 67;
    Bytes data(w * h * 4);
    for (U i = 0; i < w * h; ++i) {
        data[4*i] = Byte(i);
        data[4*i+1] = Byte(i/w);
    }
    const Bytes unrelated(1u << 18, 42);
    const auto other = codec.encodeBytes(unrelated.data(), unrelated.size());
    const auto encoded = codec.encodeImage(data.data(), w, h, 4);
    const auto snapshot = encoded.copy();
    const auto pixels = codec.decodeImage(encoded.data, encoded.size);
    codec.verify(other.data(), other.size());
    check(encoded.copy() == snapshot && pixels.copy() == data, "Verify invalidated a live view");
    check(codec.decode(other.data(), other.size()) == unrelated, "Unrelated decode failed");
    check(encoded.copy() == snapshot, "Decode invalidated the original packet");
    check(codec.decode(encoded.data, encoded.size) == data, "Cannot reuse a previous packet");
    codec.releaseScratch();
}

void roundtrip(Codec& codec, const Bytes& data, U w = 0, U h = 0, U c = 0, U stride = 0) {
    auto stream = w ? codec.encodeImage(data.data(), w, h, c, stride).copy()
                    : codec.encodeBytes(data.data(), data.size());
    auto frame = Frame::read(stream.data(), stream.size());
    check(frame.width == w && frame.height == h && frame.channels == c, "Dimensions changed");
    check(frame.checksum == checksum(data), "Incorrect raw CRC-32");
    U trailer;
    std::memcpy(&trailer, stream.data() + stream.size() - 4, 4);
    check(trailer == crc32(0, stream.data(), U(stream.size() - 4)), "Incorrect packet CRC-32");
    auto decoded = codec.decode(stream.data(), stream.size());
    check(decoded == data, "GPU bytes changed");
    codec.verify(stream.data(), stream.size());
    stream.back() ^= 2;
    reject(codec, stream);
    stream.back() ^= 2;
    stream[stream.size() / 2] ^= 8;
    reject(codec, stream);
    stream.pop_back();
    reject(codec, stream);
}

// Binary pipe for the independent Python reference. Test executables only.
int vectors(Codec& codec) {
#ifdef _WIN32
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
#endif
    U request[2], reply[2];
    while (std::cin.read(reinterpret_cast<char*>(request), sizeof(request))) {
        check(request[0] >= 1 && request[0] <= 3 && request[1] <= (64u << 20), "Bad test request");
        Bytes src(request[1]);
        if (!std::cin.read(reinterpret_cast<char*>(src.data()), src.size())) return 2;
        Bytes out;
        reply[0] = 0;
        try {
            if (request[0] == 3) out = codec.decodePng(codec.encodePng(src));
            else out = request[0] == 1 ? codec.encodeBytes(src.data(), src.size())
                                       : codec.decode(src.data(), src.size());
        } catch (const Error& e) {
            if (request[0] == 3) std::cerr << e.what() << '\n';
            reply[0] = 1;
        }
        reply[1] = U(out.size());
        std::cout.write(reinterpret_cast<char*>(reply), sizeof(reply));
        if (!out.empty()) std::cout.write(reinterpret_cast<const char*>(out.data()), out.size());
        std::cout.flush();
    }
    return std::cin.eof() && !std::cin.gcount() ? 0 : 2;
}
}

int main(int argc, char** argv) {
    try {
        Codec codec;
        if (argc == 2 && std::string(argv[1]) == "--vectors") return vectors(codec);
        png::test::replay(codec.device());
        auto& ctx = codec.context();
        const auto persistent = ctx.allocated;
        views(codec);
        check(ctx.allocated == persistent, "Scratch buffers survived release");
#ifdef MICA_METAL
        std::cout << ctx.name << " Metal" << std::endl;
#else
        std::cout << ctx.cards.at(ctx.selected).name << (ctx.native ? " cubin" : " PTX") << std::endl;
#endif
        std::mt19937 rng(778);
        for (U n : {0, 1, 2, 3, 31, 32, 33, 255, 4095, 4096, 4097, 8192, 16383, 16384,
                    16385, 32769, 1048575, 4194305, 8388611}) {
            Bytes data(n, 47);
            roundtrip(codec, data);
            for (auto& b : data) b = Byte(rng());
            roundtrip(codec, data);
            for (auto& b : data) b &= 7;
            roundtrip(codec, data);
        }
        for (U c : {3, 4}) for (U w : {1, 2, 13, 64, 65, 127, 128, 193, 511, 768, 1920}) {
            U h = (w == 1920 ? 1080 : 137);
            Bytes data(w * h * c, 0);
            roundtrip(codec, data, w, h, c);
            for (U i = 0; i < data.size(); i += c) {
                data[i] = Byte(rng() % 9);
                data[i + 1] = Byte(rng() & 3);
                if (c == 4 && (rng() & 1)) data[i + 3] = 255;
            }
            roundtrip(codec, data, w, h, c);
            for (auto& b : data) b = Byte(rng());
            roundtrip(codec, data, w, h, c);
            U stride = w * c + 3;
            data.resize(stride * h);
            roundtrip(codec, data, w, h, c, stride);
        }
        std::cout << "Native GSC1 round trips and corruption checks passed. Peak device buffers "
                  << ctx.peak << " B\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
