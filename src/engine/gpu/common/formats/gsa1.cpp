// GSA1: ordered independent device batches and a bounded UTF-8 file index.
// File offsets are derived using 64-bit sums. No CPU content codec is used.
#include "gsa1.hpp"
#include "gsc1.hpp"
#include "gpb1.hpp"
#include "gsc_source.hpp"
#include "gsc_common_source.hpp"
#include "bmp_layout.hpp"
#include "gsc_tiff_source.hpp"
#include "../../../archive/container/archive_hash.hpp"
#include "../../../common/file_io.hpp"
#ifdef _WIN32
#include "../../../platform/windows/gsa_paths.hpp"
#else
#include "../../../platform/macos/gsa_paths.hpp"
#endif
#include "../../../archive/container/validation.hpp"
#include "../runtime/batch_workers.hpp"
#include "../runtime/mixed_prepared.hpp"
#include "../../../common/image_limits.hpp"
#include "../../../archive/container/progress.hpp"
#include <fstream>
#include <future>
#include <limits>
#include <map>
#include <memory>
#include <mutex>

namespace mica::gsc::gsa1 {
namespace {
namespace fs = std::filesystem;
using std::string;
using std::vector;
using shp::Hash;
using shp::progress;
using shfile::Output;
using shfile::Stage;
static_assert(sizeof(std::streamoff) >= 8, "GSA1 requires 64-bit file offsets");
constexpr Wide maxFile = std::numeric_limits<std::streamoff>::max();
constexpr U maxFiles = 250000, maxIndex = 96u << 20, maxBatch = 32u << 20;
constexpr U maxRows = 96u << 20, maxPng = 512, recordBytes = 44;
constexpr U maxBmpBatch = 96u << 20; // independent whole-file BMP original-byte bound
constexpr char magic[] = "GSA1\r\n\x1a\n", trailer[] = "GSAEND1\n";
constexpr U footer = 8 + 32 + 8;
static_assert(sizeof(magic) == 9 && sizeof(trailer) == 9);
constexpr U ordinary = 0, pictures = 1, bitmap = 2, jpegRecipe = 3, tiffRecipe = 4;

void put(Bytes& b, U value) {
    for (int j = 0; j < 4; ++j) b.push_back(Byte(value >> (8 * j)));
}
void put64(Bytes& b, Wide value) {
    put(b, U(value));
    put(b, U(value >> 32));
}
template<class T> void append(Bytes& b, const T& data) {
    b.insert(b.end(), data.begin(), data.end());
}
struct Reader {
    const Bytes& data;
    size_t pos = 0;
    const Byte* take(size_t n) {
        check(n <= data.size() - pos, "Truncated GSA1 index");
        auto p = data.data() + pos;
        pos += n;
        return p;
    }
    U word() {
        const Byte* p = take(4);
        return U(p[0]) | (U(p[1]) << 8) | (U(p[2]) << 16) | (U(p[3]) << 24);
    }
    Wide wide() {
        Wide lo = word();
        return lo | (Wide(word()) << 32);
    }
    Hash digest() {
        Hash h;
        std::memcpy(h.data(), take(h.size()), h.size());
        return h;
    }
};
Bytes readAt(std::ifstream& file, Wide position, U count) {
    Bytes bytes(count);
    file.seekg(std::streamoff(position));
    check(bool(file.read(reinterpret_cast<char*>(bytes.data()), count)), "Truncated GSA1 data");
    return bytes;
}

struct Entry {
    string name;
    fs::path source;
    Hash hash{};
    Wide at = 0, size = 0, stored = 0;
    U mode = 0, pngRows = 0;
    bool directory = false, png = false, originalPng = false, bmp = false, originalBmp = false, jpeg = false, tiff = false;
};
struct Batch {
    U kind = ordinary, raw = 0, stored = 0;
    Hash hash{};
    Wide at = 0, wire = 0;
};
struct Piece {
    size_t id;
    Wide offset; // relative to the original file
    U pos, size; // relative to the uncompressed batch
};

struct Catalog {
    vector<Entry> entries;
    vector<Batch> batches;
    Wide original = 0, packed = 0;
    size_t indexSize = 8;

    void layout() {
        std::map<shfile::native::PathKey, size_t, shfile::native::LessPath> names;
        const auto empty = shp::sha(nullptr, 0);
        original = 0;
        indexSize = 8;
        for (size_t i = 0; i < entries.size(); ++i) {
            auto& e = entries[i];
            shp::checkPath(e.name);
            const auto path = fs::u8path(e.name);
            for (const auto& part : path) shfile::native::checkComponent(part);
            const auto slash = e.name.rfind('/');
            if (slash != string::npos) {
                const auto parent = e.name.substr(0, slash);
                auto it = names.find(shfile::native::pathKey(fs::u8path(parent)));
                check(it != names.end() && entries[it->second].directory &&
                      entries[it->second].name == parent, "Missing GSA1 parent directory");
            }
            if (!names.emplace(shfile::native::pathKey(path), i).second)
                throw Error("Duplicate GSA1 path: " + e.name);
            check(e.mode <= 0777 && e.size <= maxFile - original, "Invalid GSA1 mode or size");
            if (e.directory) check(!e.size && e.hash == Hash{}, "Invalid GSA1 directory");
            else if (!e.size) check(e.hash == empty, "Invalid GSA1 empty-file digest");
            e.at = original;
            original += e.size;
            indexSize += 52 + e.name.size();
            check(indexSize <= maxIndex, "GSA1 index exceeds 96 MiB");
        }
    }

    vector<Piece> pieces(const Batch& b) const {
        vector<Piece> result;
        const Wide end = b.at + b.raw;
        auto it = std::upper_bound(entries.begin(), entries.end(), b.at,
            [](Wide first, const Entry& e) { return first < e.at + e.size; });
        for (; it != entries.end() && it->at < end; ++it) {
            if (!it->size) continue;
            const Wide start = std::max(it->at, b.at);
            const Wide limit = std::min(end, it->at + it->size);
            result.push_back({size_t(it - entries.begin()), start - it->at,
                              U(start - b.at), U(limit - start)});
        }
        return result;
    }

    Bytes serialize() const {
        Bytes index;
        index.reserve(indexSize + recordBytes * batches.size());
        put(index, U(batches.size()));
        for (const Batch& b : batches) {
            put(index, b.kind); put(index, b.raw); put(index, b.stored); append(index, b.hash);
        }
        put(index, U(entries.size()));
        for (const Entry& e : entries) {
            put(index, U(e.name.size())); append(index, e.name);
            put(index, e.directory ? 0 : 1); put(index, e.mode);
            put64(index, e.size); append(index, e.hash);
        }
        check(index.size() <= maxIndex, "GSA1 index exceeds 96 MiB");
        return index;
    }

    void parse(const Bytes& index, Wide indexStart) {
        Reader r{index};
        const U count = r.word();
        check(count <= (index.size() - 8) / recordBytes, "Invalid GSA1 batch count");
        Wide wire = 8, logical = 0;
        for (U i = 0; i < count; ++i) {
            Batch b;
            b.kind = r.word(); b.raw = r.word(); b.stored = r.word(); b.hash = r.digest();
            b.at = logical; b.wire = wire;
            check(b.raw && b.kind <= tiffRecipe && b.raw <= (b.kind==bitmap?maxBmpBatch:maxBatch) &&
                  b.stored && b.stored <= indexStart - wire, "Invalid GSA1 batch");
            const U blocks = (b.raw + 16383) / 16384;
            if (b.kind == ordinary)
                check(b.stored >= 52 + 6 * blocks && b.stored <= 52 + b.raw + 5 * blocks,
                      "Invalid GSA1 byte batch size");
            else if(b.kind==pictures||b.kind==jpegRecipe||b.kind==tiffRecipe){
                check(b.stored < b.raw,"Invalid GSA1 image batch size");
                if(b.kind==jpegRecipe)check(b.stored>=source::headerBytes+25,"Invalid GSA1 JPEG source size");
                if(b.kind==tiffRecipe)check(b.stored>=source::headerBytes+12+8+52,"Invalid GSA1 TIFF source size");
            }
            else check(b.stored>=source::headerBytes+8&&
                       (b.stored<b.raw||(b.raw>maxBatch&&b.stored==b.raw+source::headerBytes)),
                       "Invalid GSA1 BMP batch size");
            wire += b.stored;
            logical += b.raw;
            batches.push_back(b);
        }
        check(wire == indexStart, "GSA1 data does not exactly cover the payload");
        const U files = r.word();
        check(files <= maxFiles && files <= (index.size() - r.pos) / 53, "Invalid GSA1 file count");
        for (U i = 0; i < files; ++i) {
            Entry e;
            const U n = r.word();
            check(n && n <= 4095, "Invalid GSA1 path length");
            e.name.assign(reinterpret_cast<const char*>(r.take(n)), n);
            const U type = r.word();
            check(type <= 1, "Unknown GSA1 entry");
            e.directory = type == 0;
            e.mode = r.word(); e.size = r.wide(); e.hash = r.digest();
            entries.push_back(std::move(e));
        }
        check(r.pos == index.size(), "Trailing GSA1 index data");
        layout();
        check(logical == original, "GSA1 data does not match file sizes");
        for (const Batch& b : batches) {
            const auto ranges = pieces(b);
            if (b.kind == pictures)
                check(!ranges.empty() && ranges.size() <= maxPng, "Invalid GSA1 PNG batch count");
            if(b.kind==bitmap||b.kind==jpegRecipe||b.kind==tiffRecipe)check(ranges.size()==1,"Invalid GSA1 source batch count");
            for (const auto& p : ranges) {
                Entry& e = entries[p.id];
                if (b.kind == pictures) {
                    check(!p.offset && p.size == e.size, "Split file in GSA1 PNG batch");
                    e.png = true;
                } else if(b.kind==bitmap){
                    check(!p.offset && p.size==e.size,"Split file in GSA1 BMP batch");e.bmp=true;
                } else if(b.kind==jpegRecipe){
                    check(!p.offset&&p.size==e.size,"Split file in GSA1 JPEG batch");e.jpeg=true;
                } else if(b.kind==tiffRecipe){
                    check(!p.offset&&p.size==e.size,"Split file in GSA1 TIFF batch");e.tiff=true;
                }
                // A shared compressed batch has no per-file boundary. Assign
                // proportional shares without losing bytes to rounding.
                e.stored += Wide(p.pos + p.size) * b.stored / b.raw - Wide(p.pos) * b.stored / b.raw;
            }
        }
    }
};

string lowerAscii(string v) {
    for (char& c : v) if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    return v;
}

// An IHDR is only an admission estimate. The PNG codec must check the
// complete stream and its own decoded-row limits before using the recipe.
U rowBudget(const Entry& e) {
    if (e.size < 33 || e.size > maxBatch || lowerAscii(e.source.extension().u8string()) != ".png")
        return 0;
    Byte h[29];
    std::ifstream file(e.source, std::ios::binary);
    if (!file.read(reinterpret_cast<char*>(h), sizeof(h)) ||
        std::memcmp(h, "\x89PNG\r\n\x1a\n\0\0\0\rIHDR", 16) || h[26] || h[27] || h[28])
        return 0;
    auto big = [](const Byte* p) {
        return (U(p[0]) << 24) | (U(p[1]) << 16) | (U(p[2]) << 8) | p[3];
    };
    const U w = big(h + 16), height = big(h + 20), bits = h[24], color = h[25];
    if (!w || !height || w > 32768 || height > 32768 ||
        (bits != 1 && bits != 2 && bits != 4 && bits != 8 && bits != 16)) return 0;
    const U channels = color == 0 || color == 3 ? 1 : color == 2 ? 3 :
                       color == 4 ? 2 : color == 6 ? 4 : 0;
    if (!channels) return 0;
    const Wide bytes = ((Wide(w) * channels * bits + 7) / 8 + 1) * height;
    return bytes <= maxRows ? U(bytes) : 0;
}

// Admission based on the fixed BMP header; the encoder reparses the
// complete bytes after reading, so a changed or unsupported source is ordinary.
U bmpBudget(const Entry& e) {
    if(e.size<54||e.size>maxBmpBatch||lowerAscii(e.source.extension().u8string())!=".bmp")return 0;
    Byte h[54];
    std::ifstream file(e.source,std::ios::binary);
    if(!file.read(reinterpret_cast<char*>(h),sizeof(h)))return 0;
    try{return bmp::Layout::readHeader(h,sizeof(h),size_t(e.size)).raster;}
    catch(const Error&){return 0;}
}

bool tiffCandidate(const Entry& e){
    if(e.size<128||!image_source::matchesExtension(image_source::tiff,lowerAscii(e.source.extension().u8string())))return false;
    Byte h[4];std::ifstream input(e.source,std::ios::binary);
    return bool(input.read(reinterpret_cast<char*>(h),sizeof(h)))&&tiff::signature(h,sizeof(h));
}

bool jpegCandidate(const Entry& e){
    if(e.size<128||!image_source::matchesExtension(image_source::jpeg,lowerAscii(e.source.extension().u8string())))return false;
    Byte h[3];std::ifstream input(e.source,std::ios::binary);
    return bool(input.read(reinterpret_cast<char*>(h),sizeof(h)))&&image_source::detect(h,sizeof(h))==image_source::jpeg;
}

// Only new archives use these working-set limits. Older archives retain the
// full wire limits. Reserve room for the PNG block index, token decisions,
// predictor workspace and raster frame processing alongside the upload.
struct BatchLimits {
    U bytes, rows, bmpBytes;
    explicit BatchLimits(size_t budget) {
        constexpr size_t mib = 1u << 20;
        const size_t units = budget / mib;
        bytes = U(std::min<size_t>(maxBatch, std::max<size_t>(1, units / 64) * mib));
        rows = U(std::min<size_t>(maxRows, (units > 128 ? (units - 128) / 24 : 0) * mib));
        bmpBytes=U(std::min<size_t>(maxBmpBatch,std::max<size_t>(1,units/12)*mib));
    }
};

void scan(Catalog& c, const vector<string>& sources, unsigned jobs, BatchLimits limits, bool fast,bool cpuJpeg) {
    struct Node { fs::path path; string name; };
    vector<Node> pending;
    for (const auto& arg : sources) {
        const auto absolute = shfile::absolutePath(fs::u8path(arg));
        check(absolute != absolute.root_path(), "Choose a file or folder below the volume root");
        auto path = shfile::inputPath(absolute);
        const bool omit = sources.size() == 1 && fs::is_directory(fs::symlink_status(path));
        pending.push_back({path, omit ? "" : path.filename().u8string()});
    }
    const auto empty = shp::sha(nullptr, 0);
    size_t index = 8;
    while (!pending.empty()) {
        Node node = std::move(pending.back());
        pending.pop_back();
        const auto status = fs::symlink_status(node.path);
        check(!fs::is_symlink(status), "GSA1 does not follow symbolic links");
        const bool directory = fs::is_directory(status);
        if (!directory && lowerAscii(node.path.filename().u8string()) == ".ds_store") continue;
        const U mode = shfile::sourceMode(node.path, status);
        check(directory || fs::is_regular_file(status), "Expected a regular file or directory");
        if (!node.name.empty()) {
            shp::checkPath(node.name);
            index += 52 + node.name.size();
            check(c.entries.size() < maxFiles && index <= maxIndex, "GSA1 file or index limit exceeded");
            Entry e;
            e.name = node.name; e.source = node.path; e.mode = mode; e.directory = directory;
            if (!directory) {
                e.size = fs::file_size(node.path);
                if (!e.size) e.hash = empty;
            }
            c.entries.push_back(std::move(e));
        }
        if (directory) {
            const string base = node.name.empty() ? "" : node.name + "/";
            for (const auto& item : fs::directory_iterator(node.path)) {
                check(pending.size() < maxFiles, "GSA1 file count limit exceeded");
                pending.push_back({item.path(), base + item.path().filename().u8string()});
            }
        }
    }
    parallel(c.entries.size(), jobs, [&](size_t i) {
        auto& e = c.entries[i];
        const U rows = e.size <= limits.bytes ? rowBudget(e) : 0;
        // Larger individual images may span ordinary GPU byte frames.
        e.pngRows = rows <= limits.rows ? rows : 0;
        if (fast && PngBatches::fastByteBatch(e.size, rows)) e.pngRows = 0;
        // Small BMP fallback must also fit the ordinary writer budget.
        const bool fitsBmp=e.size<=limits.bytes||(e.size>maxBatch&&e.size<=limits.bmpBytes);
        const U bmpRows=fitsBmp?bmpBudget(e):0;
        e.bmp=bmpRows!=0;
        e.jpeg=cpuJpeg&&!fast&&e.size<=limits.bytes&&jpegCandidate(e);
        e.tiff=e.size<=limits.bytes&&tiffCandidate(e);
    });
    std::sort(c.entries.begin(), c.entries.end(), [](const Entry& a, const Entry& b) {
        if (a.directory != b.directory) return a.directory;
        if(a.bmp!=b.bmp)return !a.bmp;
        if(a.tiff!=b.tiff)return !a.tiff;
        if(a.jpeg!=b.jpeg)return !a.jpeg;
        if (bool(a.pngRows) != bool(b.pngRows)) return !a.pngRows;
        return a.name < b.name;
    });
    // Ordinary files retain the same shared batches. Interleave independent
    // CPU JPEGs between natural GPU image batches instead of clustering all
    // CPU work at one end of the archive. Paths and wire layout are derived
    // from the resulting order, so the reader needs no new format.
    if(std::any_of(c.entries.begin(),c.entries.end(),[](const Entry& e){return e.jpeg;})&&
       std::any_of(c.entries.begin(),c.entries.end(),[](const Entry& e){return e.pngRows||e.bmp||e.tiff;})){
        vector<Entry> regular,images,jpegs;
        for(auto& e:c.entries){
            if(e.jpeg)jpegs.push_back(std::move(e));
            else if(e.bmp||e.tiff||e.pngRows)images.push_back(std::move(e));
            else regular.push_back(std::move(e));
        }
        size_t cpu=0,gpu=0;
        while(cpu<jpegs.size()||gpu<images.size()){
            if(cpu<jpegs.size())regular.push_back(std::move(jpegs[cpu++]));
            if(gpu==images.size())continue;
            if(images[gpu].bmp||images[gpu].tiff){regular.push_back(std::move(images[gpu++]));continue;}
            U rows=0,bytes=0,count=0;
            while(gpu<images.size()&&!images[gpu].bmp&&!images[gpu].tiff&&count<maxPng&&
                  images[gpu].pngRows<=limits.rows-rows&&images[gpu].size<=limits.bytes-bytes){
                rows+=images[gpu].pngRows;bytes+=U(images[gpu].size);++count;
                regular.push_back(std::move(images[gpu++]));
            }
            check(count!=0,"Invalid mixed GSA1 PNG admission");
        }
        c.entries=std::move(regular);
    }
    c.layout();
    U pngCount = 0, pngRows = 0;
    Wide cursor = 0;
    auto newBatch = [&](U kind) {
        check(c.batches.size() < (maxIndex - c.indexSize) / recordBytes, "Too many GSA1 batches");
        c.batches.emplace_back();
        c.batches.back().at = cursor;
        c.batches.back().kind = kind;
        pngCount = pngRows = 0;
    };
    for (const Entry& e : c.entries) {
        if (!e.size) continue;
        if(e.bmp||e.jpeg||e.tiff){
            newBatch(e.bmp?bitmap:e.tiff?tiffRecipe:jpegRecipe);c.batches.back().raw=U(e.size);cursor+=e.size;continue;
        }
        if (e.pngRows) {
            if (c.batches.empty() || c.batches.back().kind != pictures || pngCount == maxPng ||
                e.pngRows > limits.rows - pngRows || e.size > limits.bytes - c.batches.back().raw)
                newBatch(pictures);
            ++pngCount;
            pngRows += e.pngRows;
            c.batches.back().raw += U(e.size);
            cursor += e.size;
            continue;
        }
        for (Wide left = e.size; left;) {
            if (c.batches.empty() || c.batches.back().raw == limits.bytes ||
                c.batches.back().kind != ordinary) newBatch(ordinary);
            Batch& b = c.batches.back();
            const U take = U(std::min<Wide>(limits.bytes - b.raw, left));
            b.raw += take;
            cursor += take;
            left -= take;
        }
    }
    check(cursor == c.original, "GSA1 batch coverage mismatch");
}

void beginProgress(const Catalog& c, const string& selected = {}) {
    progress.reserve(c.entries.size(), 98);
    for (size_t i = 0; i < c.entries.size(); ++i) {
        const Entry& e = c.entries[i];
        if (!e.directory && (selected.empty() || e.name == selected ||
            e.name.rfind(selected + "/", 0) == 0)) progress.add(i, double(e.size));
    }
}

struct Input {
    std::ifstream file;
    Wide consumed = 0;
    shp::SHA digest;
    explicit Input(const Entry& e) : file(shfile::inputPath(e.source), std::ios::binary) {
        if (!file) throw Error("Cannot open input: " + e.name);
    }
};

void writeArchive(Catalog& c, Codec& codec, Output& output, unsigned jobs, bool fast) {
    PngBatches png(codec, fast);
    vector<std::unique_ptr<Input>> inputs(c.entries.size());
    auto read = [&](Piece p, Byte* dst) {
        auto& entry = c.entries[p.id];
        auto& state = inputs[p.id];
        if (!state) state = std::make_unique<Input>(entry);
        check(state->consumed == p.offset, "GSA1 input offset mismatch");
        if (p.size && !state->file.read(reinterpret_cast<char*>(dst), p.size))
            throw Error("Input changed or read failed: " + entry.name);
        state->digest.add(dst, p.size);
        state->consumed += p.size;
        if (state->consumed == entry.size) {
            if (state->file.peek() != std::char_traits<char>::eof() || state->file.bad())
                throw Error("Input changed during packing: " + entry.name);
            entry.hash = state->digest.end();
            state.reset();
        }
    };
    output.write(reinterpret_cast<const Byte*>(magic), 8);
    parallel(c.entries.size(), jobs, [&](size_t i) {
        const auto& e = c.entries[i];
        if (!e.directory && !e.size) {
            read({i, 0, 0, 0}, nullptr);
            progress.step(i, e.name, "空文件", 1);
        }
    });
    struct Ready {
        vector<Piece> parts;
        Bytes raw;
        vector<Bytes> images;
        std::optional<source::TiffPrepared> tiff;
    };
    auto prepare = [&](size_t index, unsigned workers) {
        const auto& b = c.batches[index];
        Ready packet;
        packet.parts = c.pieces(b);
        const auto& parts = packet.parts;
        if (b.kind == pictures) {
            packet.images.resize(parts.size());
            parallel(parts.size(), workers, [&](size_t i) {
                packet.images[i].resize(parts[i].size);
                read(parts[i], packet.images[i].data());
            });
        } else
        {
            packet.raw.resize(b.raw);
            parallel(parts.size(), workers, [&](size_t i) {
                read(parts[i], packet.raw.data() + parts[i].pos);
            });
        }
        if(b.kind==tiffRecipe){
            check(parts.size()==1&&packet.raw.size()==b.raw,"Incorrect GSA1 TIFF input");
            packet.tiff=source::prepareTiff(packet.raw,&c.entries[parts.front().id].hash);
        }
        return packet;
    };
    auto encodeDevice=[&](size_t index,Ready& packet,Bytes& encoded){
        auto& b=c.batches[index];
        auto& raw=packet.raw;
        check(b.kind!=jpegRecipe,"CPU JPEG dispatched on GPU owner");
        if(b.kind==bitmap){
            check(packet.parts.size()==1&&raw.size()==b.raw,"Incorrect GSA1 BMP input");
            encoded=source::tryBmpRecipe(codec,png,raw,fast);
            if(encoded.empty()){
                if(b.raw<=maxBatch)b.kind=ordinary;
                else encoded=source::storeBmpSource(raw);
            }
        }
        if(b.kind==tiffRecipe){
            encoded.clear();
            if(packet.tiff)encoded=source::tryTiffRaster(codec,png,raw,*packet.tiff,fast);
            if(encoded.empty()){b.kind=ordinary;packet.tiff.reset();}
        }
        if (b.kind == pictures && !png.encode(packet.images, encoded)) {
            b.kind = ordinary;
            raw.reserve(b.raw);
            for (const auto& image : packet.images) append(raw, image);
        }
        if (b.kind == ordinary) {
            check(raw.size() == b.raw, "Incorrect GSA1 batch size");
            png.makeRoom(4ull * b.raw + (2u << 20));
            encoded = codec.encodeBytes(raw.data(), raw.size());
        }
    };
    auto mark=[&](const Batch& b,const Ready& packet){
        for(const auto& p:packet.parts){
            const auto& e=c.entries[p.id];
            progress.step(p.id,e.name,b.kind==jpegRecipe?"CPU JPEG 编码":"GPU 编码",
                          double(p.offset+p.size)/double(e.size));
        }
    };
    const bool mixedCpu=std::any_of(c.batches.begin(),c.batches.end(),[](const Batch& b){return b.kind==jpegRecipe||b.kind==tiffRecipe;});
    if(mixedCpu){
        struct Encoded {Ready packet;Bytes bytes;bool fallback=false;};
        const size_t cap=mixed::budget(shlimit::budgetBytes());
        auto charge=[&](size_t index){
            const auto raw=c.batches[index].raw;
            const size_t weight=4ull*raw+(1u<<20);
            return raw>maxBatch?std::max(weight,cap+1):weight;
        };
        auto cpu=[&](size_t index){
            Encoded result{prepare(index,1),{},false};
            const auto& b=c.batches[index];
            check(result.packet.parts.size()==1&&result.packet.raw.size()==b.raw,"Incorrect GSA1 JPEG input");
            result.bytes=source::tryJpegRecipe(result.packet.raw);
            result.fallback=result.bytes.empty();
            if(!result.fallback)Bytes{}.swap(result.packet.raw);
            return result;
        };
        auto prepareGpu=[&](size_t index){return Encoded{prepare(index,1),{},false};};
        auto gpu=[&](size_t index,std::optional<Encoded> prior){
            check(bool(prior),"GSA1 GPU packet not prepared");
            Encoded result=std::move(*prior);
            if(result.fallback){c.batches[index].kind=ordinary;result.fallback=false;}
            encodeDevice(index,result.packet,result.bytes);
            Bytes{}.swap(result.packet.raw);vector<Bytes>{}.swap(result.packet.images);
            return result;
        };
        auto write=[&](size_t index,Encoded result){
            auto& b=c.batches[index];
            if(b.kind==tiffRecipe){
                check(bool(result.packet.tiff),"GSA1 TIFF result lost its prepared shell");
                result.bytes=source::finishTiffRecipe(*result.packet.tiff,result.bytes);
            }
            b.stored=U(result.bytes.size());b.hash=shp::sha(result.bytes);
            output.write(result.bytes);mark(b,result.packet);
        };
        const auto stats=mixed::runPrepared(c.batches.size(),jobs,cap,
            [&](size_t index){return c.batches[index].kind==jpegRecipe;},charge,cpu,prepareGpu,gpu,
            [](const Encoded& r){return r.fallback;},write);
        mixed::report("gsa-pack",stats);
    }else{
    // At most one additional batch may be read and hashed while the current
    // one is on the GPU. A split file is always read in order by one owner.
    std::future<Ready> pending;
    // Keep at most one write in flight. Its owner computes the batch
    // digest and writes sequentially while the next batch uses the GPU.
    const bool overlap = PngBatches::pipeline(fast) && jobs >= 3 && c.batches.size() > 1;
    std::future<Bytes> finished;
    Bytes encoded;
    for (size_t index = 0; index < c.batches.size(); ++index) {
        auto& b = c.batches[index];
        const bool large=b.raw>maxBatch;
        if(large){if(finished.valid())(void)finished.get();Bytes{}.swap(encoded);}
        auto packet = pending.valid() ? pending.get() : prepare(index, jobs);
        if (!large&&jobs > 1 && index + 1 < c.batches.size()&&c.batches[index+1].raw<=maxBatch)
            pending = std::async(std::launch::async, prepare, index + 1, jobs - 1 - unsigned(overlap));
        encodeDevice(index,packet,encoded);
        if(b.kind==tiffRecipe)encoded=source::finishTiffRecipe(*packet.tiff,encoded);
        b.stored = U(encoded.size());
        if (overlap&&!large) {
            Bytes reusable;
            if (finished.valid()) reusable = finished.get();
            finished = std::async(std::launch::async, [&output, &b](Bytes bytes) {
                b.hash = shp::sha(bytes);
                output.write(bytes);
                return bytes;
            }, std::move(encoded));
            encoded = std::move(reusable);
        } else {
            b.hash = shp::sha(encoded);
            output.write(encoded);
            if(large)Bytes{}.swap(encoded);
        }
        mark(b,packet);
    }
    if (finished.valid()) (void)finished.get();
    }
    const auto index = c.serialize();
    Bytes footerData;
    put64(footerData, index.size());
    append(footerData, shp::sha(index));
    output.write(index);
    output.write(footerData);
    output.write(reinterpret_cast<const Byte*>(trailer), 8);
    output.finish();
}

struct Sink {
    std::unique_ptr<Output> file;
    fs::path path;
    Wide written = 0;
    shp::SHA digest;
    Sink(Stage* stage, const Entry& e) {
        if (stage) {
            path = stage->child(e.name);
            file = std::make_unique<Output>(path);
        }
    }
};

struct Archive : Catalog {
    std::ifstream file;

    explicit Archive(const fs::path& path)
        : file(shfile::inputPath(path), std::ios::binary | std::ios::ate) {
        const auto size = file.tellg();
        check(size >= std::streamoff(8 + 8 + footer), "Missing or truncated GSA1 archive");
        packed = Wide(size);
        auto signature = readAt(file, 0, 8);
        check(!std::memcmp(signature.data(), magic, 8), "Unknown GSA1 signature");
        const auto tail = readAt(file, packed - footer, footer);
        Reader r{tail};
        const Wide length = r.wide();
        const auto digest = r.digest();
        check(!std::memcmp(r.take(8), trailer, 8) && length >= 8 && length <= maxIndex &&
              length <= packed - footer - 8, "Invalid GSA1 footer");
        const Wide start = packed - footer - length;
        const auto index = readAt(file, start, U(length));
        check(shp::sha(index) == digest, "GSA1 index checksum mismatch");
        parse(index, start);
    }

    void readPngDirectory() {
        // The PNG batch starts with a compact directory. Inspect it without
        // decoding pixels to distinguish originals from GSC1 raster records.
        for (const Batch& b : batches) if (b.kind == pictures) {
            const auto ranges = pieces(b);
            vector<U> expected;
            for (const auto& range : ranges) expected.push_back(range.size);
            const U head = 8 + U(expected.size()) * 4;
            check(b.stored >= head, "Truncated GPB1 directory");
            const auto bytes = readAt(file, b.wire, head);
            const auto lengths = pngBatchLengths(bytes.data(), bytes.size(), b.stored, expected);
            for (size_t i = 0; i < ranges.size(); ++i) {
                auto& e = entries[ranges[i].id];
                e.originalPng = !lengths[i];
                e.stored = (lengths[i] ? lengths[i] : expected[i]) + 4 + (i ? 0 : 8);
            }
        }
        // Keep listing GPU-independent. A BMP batch has a self-contained
        // header, whose original size and digest must agree with the index.
        for(const Batch& b:batches)if(b.kind==bitmap){
            const auto ranges=pieces(b);
            const auto hbytes=readAt(file,b.wire,U(source::headerBytes));
            const auto h=source::Header::read(hbytes.data(),hbytes.size(),b.stored);
            auto& e=entries[ranges.front().id];
            check(h.sourceMarker==source::bmpMarker&&h.original==b.raw&&h.digest==e.hash&&
                  ((h.method==source::bmpRaster&&b.stored<b.raw)||
                   (h.method==source::raw&&b.raw>maxBatch&&b.stored==b.raw+source::headerBytes)),
                  "Invalid GSA1 BMP source header");
            e.originalBmp=h.method==source::raw;
        }
        for(const Batch& b:batches)if(b.kind==tiffRecipe){
            const auto ranges=pieces(b);
            const auto hbytes=readAt(file,b.wire,U(source::headerBytes));
            const auto h=source::Header::read(hbytes.data(),hbytes.size(),b.stored);
            check(h.sourceMarker==source::tiffMarker&&h.method==source::tiffRaster&&
                  h.original==b.raw&&h.digest==entries[ranges.front().id].hash,
                  "Invalid GSA1 TIFF source header");
        }
        for(const Batch& b:batches)if(b.kind==jpegRecipe){
            const auto ranges=pieces(b);
            const auto hbytes=readAt(file,b.wire,U(source::headerBytes));
            const auto h=source::Header::read(hbytes.data(),hbytes.size(),b.stored);
            check(h.sourceMarker==source::imageMarker&&h.method==source::jpegCpu&&h.format==image_source::jpeg&&
                  h.original==b.raw&&h.digest==entries[ranges.front().id].hash,
                  "Invalid GSA1 JPEG source header");
        }
    }

    void restore(Codec& codec, const fs::path& destination, string selection, unsigned jobs, bool pipeline = true) {
        PngBatches png(codec);
        const bool verify = destination.empty();
        if (!selection.empty()) {
            std::replace(selection.begin(), selection.end(), '\\', '/');
            const auto end = selection.find_last_not_of('/');
            check(end != string::npos, "Invalid GSA1 selector");
            selection.resize(end + 1);
            shp::checkPath(selection);
            check(std::any_of(entries.begin(), entries.end(), [&](const Entry& e) {
                return e.name == selection;
            }), "GSA1 entry not found");
        }
        const string prefix = selection + "/";
        auto selected = [&](const Entry& e) {
            return selection.empty() || e.name == selection || e.name.rfind(prefix, 0) == 0;
        };
        beginProgress(*this, selection);
        progress.phase(1, verify ? "开始校验" : "开始解压");
        std::unique_ptr<Stage> stage;
        if (!verify) {
            auto target = destination;
            if (target.filename().empty() && target != target.root_path()) target = target.parent_path();
            stage = std::make_unique<Stage>(target);
        }
        vector<size_t> made;
        if (stage) {
            for (size_t i = 0; i < entries.size(); ++i) {
                const auto& e = entries[i];
                if (e.directory && (selected(e) || selection.rfind(e.name + "/", 0) == 0)) {
                    stage->makeDirectory(e.name);
                    made.push_back(i);
                }
            }
        }
        vector<std::unique_ptr<Sink>> sinks(entries.size());
        std::mutex finish;
        auto write = [&](Piece p, const Byte* data) {
            const Entry& e = entries[p.id];
            auto& sink = sinks[p.id];
            if (!sink) sink = std::make_unique<Sink>(stage.get(), e);
            check(sink->written == p.offset, "GSA1 destination offset mismatch");
            sink->digest.add(data, p.size);
            if (sink->file) sink->file->write(data, p.size);
            sink->written += p.size;
            const bool complete = sink->written == e.size;
            if (complete) {
                if (sink->digest.end() != e.hash) throw Error("GSA1 SHA-256 mismatch: " + e.name);
                if (stage) {
                    std::lock_guard<std::mutex> lock(finish);
                    stage->finishFile(*sink->file, sink->path, e.mode);
                }
                sink.reset();
            }
            progress.step(p.id, e.name, verify ? "SHA-256 校验" : "还原并校验",
                          complete ? 1. : double(p.offset + p.size) / double(e.size));
        };
        parallel(entries.size(), jobs, [&](size_t i) {
            const Entry& e = entries[i];
            if (!e.directory && !e.size && selected(e)) write({i, 0, 0, 0}, nullptr);
        });
        struct Ready {
            size_t index;
            vector<Piece> ranges;
            Bytes data;
            std::optional<source::TiffReplay> tiff;
        };
        auto load = [&](size_t index) {
            for (; index < batches.size(); ++index) {
                const auto& b = batches[index];
                auto ranges = pieces(b);
                if (std::none_of(ranges.begin(), ranges.end(), [&](Piece p) {
                    return selected(entries[p.id]);
                })) continue;
                auto data = readAt(file, b.wire, b.stored);
                check(shp::sha(data) == b.hash, "GSA1 batch checksum mismatch");
                std::optional<source::TiffReplay> tiff;
                if(b.kind==tiffRecipe)tiff=source::inspectTiffRecipe(data,b.raw,&entries[ranges.front().id].hash);
                return Ready{index, std::move(ranges), std::move(data),std::move(tiff)};
            }
            return Ready{index, {}, {},{}};
        };
        // A single read-ahead task owns the archive stream. All GPU calls
        // remain on the submitting thread, including the post-pack reread.
        // One ordered output task owns all file sinks. It may run while
        // the next input is decoded, but must finish before a split file's
        // next piece, directory permissions or publication can proceed.
        // Selective load may skip ahead to a large batch; avoid overlapping it.
        const bool selectionLarge=!selection.empty()&&std::any_of(batches.begin(),batches.end(),
            [](const Batch& b){return b.raw>maxBatch;});
        const bool overlap = !selectionLarge&&pipeline && jobs >= 3 && batches.size() > 1;
        auto save = [&](vector<Piece> ranges, Bytes raw, vector<Bytes> images, unsigned workers,
                        std::optional<source::TiffReplay> tiff={}) {
            if(tiff)source::validateTiffOriginal(raw,*tiff,false); // ordered sink hashes once
            parallel(ranges.size(), workers, [&](size_t i) {
                auto p = ranges[i];
                if (!images.empty()) check(images[i].size() == p.size, "GSA1 PNG length mismatch");
                if (selected(entries[p.id]))
                    write(p, images.empty() ? raw.data() + p.pos : images[i].data());
            });
        };
        auto decodeDevice=[&](const Ready& packet,Bytes& raw,vector<Bytes>& images){
            const auto& b=batches[packet.index];
            const auto& data=packet.data;const auto& ranges=packet.ranges;
            const bool large=b.raw>maxBatch;
            check(b.kind!=jpegRecipe,"CPU JPEG dispatched on GPU owner");
            if (b.kind == ordinary) {
                const auto frame = Frame::read(data.data(), data.size());
                check(frame.mode == Frame::bytes && frame.size == b.raw, "Unexpected GSA1 inner frame");
                png.makeRoom(2ull * b.raw + (2u << 20));
                raw = codec.decode(data.data(), data.size());
                check(raw.size() == b.raw, "GSA1 decoded length mismatch");
            } else if(b.kind==bitmap){
                check(ranges.size()==1,"Invalid GSA1 BMP batch count");
                const auto h=source::Header::read(data.data(),data.size(),data.size());
                check((h.method==source::bmpRaster&&b.stored<b.raw)||
                      (h.method==source::raw&&large&&b.stored==b.raw+source::headerBytes),
                      "Invalid GSA1 BMP record method");
                raw=source::restoreBmpSource(codec,png,data,b.raw,entries[ranges.front().id].hash);
                check(raw.size()==b.raw,"GSA1 BMP decoded length mismatch");
            } else if(b.kind==tiffRecipe){
                check(ranges.size()==1&&bool(packet.tiff),"Invalid prepared GSA1 TIFF batch");
                raw=source::restoreTiffRecipe(codec,png,data,*packet.tiff);
                check(raw.size()==b.raw,"GSA1 TIFF decoded length mismatch");
            } else {
                vector<U> sizes;
                for (const auto& p : ranges) sizes.push_back(p.size);
                images = png.decode(data, sizes);
                check(images.size() == ranges.size(), "GSA1 PNG count mismatch");
            }
        };
        vector<size_t> work;
        bool mixedCpu=false;
        for(size_t i=0;i<batches.size();++i)if(batches[i].kind==jpegRecipe||batches[i].kind==tiffRecipe){
            const auto ranges=pieces(batches[i]);
            if(std::any_of(ranges.begin(),ranges.end(),[&](Piece p){return selected(entries[p.id]);})){
                mixedCpu=true;break;
            }
        }
        if(mixedCpu){
            for(size_t i=0;i<batches.size();++i){
                const auto ranges=pieces(batches[i]);
                if(std::any_of(ranges.begin(),ranges.end(),[&](Piece p){return selected(entries[p.id]);}))work.push_back(i);
            }
            std::mutex inputMutex;
            auto read=[&](size_t i){
                const auto index=work[i];const auto& b=batches[index];
                auto ranges=pieces(b);Bytes data;
                {std::lock_guard<std::mutex> lock(inputMutex);data=readAt(file,b.wire,b.stored);}
                check(shp::sha(data)==b.hash,"GSA1 batch checksum mismatch");
                std::optional<source::TiffReplay> tiff;
                if(b.kind==tiffRecipe)tiff=source::inspectTiffRecipe(data,b.raw,&entries[ranges.front().id].hash);
                return Ready{index,std::move(ranges),std::move(data),std::move(tiff)};
            };
            struct Decoded{vector<Piece> ranges;Bytes raw;vector<Bytes> images;Bytes encoded;
                           std::optional<source::TiffReplay> tiff;};
            auto cpu=[&](size_t i){
                auto packet=read(i);const auto& b=batches[packet.index];
                check(packet.ranges.size()==1,"Invalid GSA1 JPEG batch count");
                auto raw=source::restoreJpegRecipe(packet.data,b.raw,entries[packet.ranges.front().id].hash);
                check(raw.size()==b.raw,"Invalid GSA1 JPEG original length");
                return Decoded{std::move(packet.ranges),std::move(raw),{},{},{}};
            };
            auto prepareGpu=[&](size_t i){
                auto packet=read(i);return Decoded{std::move(packet.ranges),{},{},std::move(packet.data),std::move(packet.tiff)};
            };
            auto gpu=[&](size_t i,std::optional<Decoded> prior){
                check(bool(prior),"GSA1 GPU restore packet not prepared");
                Ready packet{work[i],std::move(prior->ranges),std::move(prior->encoded),std::move(prior->tiff)};
                Bytes raw;vector<Bytes> images;decodeDevice(packet,raw,images);
                return Decoded{std::move(packet.ranges),std::move(raw),std::move(images),{},std::move(packet.tiff)};
            };
            const size_t cap=mixed::budget(shlimit::budgetBytes());
            const auto stats=mixed::runPrepared(work.size(),jobs,cap,
                [&](size_t i){return batches[work[i]].kind==jpegRecipe;},
                [&](size_t i){
                    const auto& b=batches[work[i]];
                    const size_t weight=3ull*b.raw+b.stored+(1u<<20);
                    return b.raw>maxBatch?std::max(weight,cap+1):weight;
                },cpu,prepareGpu,gpu,[](const Decoded&){return false;},
                [&](size_t,Decoded result){save(std::move(result.ranges),std::move(result.raw),std::move(result.images),1,std::move(result.tiff));});
            mixed::report(verify?"gsa-verify":"gsa-unpack",stats);
        }else{
        std::future<Ready> pending;
        std::future<void> finished;
        for (size_t next = 0; next < batches.size();) {
            if(batches[next].raw>maxBatch&&finished.valid())finished.get();
            auto packet = pending.valid() ? pending.get() : load(next);
            if (packet.index == batches.size()) break;
            next = packet.index + 1;
            const auto& b = batches[packet.index];
            const bool large=b.raw>maxBatch;
            if (!large&&!selectionLarge&&jobs > 1 && next < batches.size()&&batches[next].raw<=maxBatch)
                pending = std::async(std::launch::async, load, next);
            const auto workers = jobs - unsigned(pending.valid());
            Bytes raw;vector<Bytes> images;
            decodeDevice(packet,raw,images);
            if (overlap&&!large) {
                if (finished.valid()) finished.get();
                finished = std::async(std::launch::async, save, std::move(packet.ranges),
                                      std::move(raw), std::move(images), workers - 1,std::move(packet.tiff));
            } else save(std::move(packet.ranges), std::move(raw), std::move(images), workers,std::move(packet.tiff));
        }
        if (finished.valid()) finished.get();
        }
        for (const auto& file : sinks) check(!file, "Truncated GSA1 member");
        progress.phase(99, verify ? "完成校验" : "保存文件");
        if (stage) {
            for (auto i = made.rbegin(); i != made.rend(); ++i)
                check(stage->directoryMode(entries[*i].name, entries[*i].mode),
                      "GSA1 directory permissions failed");
            stage->commit(stage->dir);
        }
    }
};

} // namespace

Summary visit(const fs::path& path, const std::function<void(const Summary&)>& begin,
              const std::function<void(size_t,const Member&)>& entry) {
    Archive a(path);
    a.readPngDirectory();
    Summary info{a.entries.size(), a.batches.size(), a.original, a.packed};
    begin(info);
    for (size_t i=0;i<a.entries.size();++i) {
        const auto& e = a.entries[i];
        entry(i, {e.name, e.hash, e.size, e.stored, e.mode, e.directory, e.png, e.originalPng, e.bmp, e.originalBmp, e.jpeg, e.tiff});
    }
    return info;
}

Summary pack(const fs::path& output, const vector<string>& sources, unsigned jobs, bool fast,bool cpuJpeg) {
    progress.phase(0, "扫描目录");
    Codec codec;
    Catalog c;
    scan(c, sources, jobs, BatchLimits(codec.context().limit), fast,cpuJpeg);
    Stage stage(output);
    auto path = stage.dir / "bundle";
    Output file(path, 0644);
    progress.interval(0, 65);
    beginProgress(c);
    progress.phase(1, cpuJpeg?"混合编码 (GPU / CPU JPEG)":"GPU 批量编码");
    writeArchive(c, codec, file, jobs, fast);
    progress.interval(65, 99);
    progress.phase(0, "复核归档");
    Archive saved(path);
    check(saved.original == c.original && saved.entries.size() == c.entries.size(),
          "GSA1 index readback mismatch");
    for (size_t i = 0; i < c.entries.size(); ++i) {
        const auto& a = c.entries[i];
        const auto& b = saved.entries[i];
        check(a.name == b.name && a.mode == b.mode && a.directory == b.directory &&
              a.size == b.size && a.hash == b.hash, "GSA1 member readback mismatch");
    }
    saved.restore(codec, {}, {}, jobs, PngBatches::pipeline(fast));
    saved.file.close();
    stage.commit(path);
    progress.interval(0, 100);
    progress.phase(100, "打包并校验完成");
    return {c.entries.size(), c.batches.size(), saved.original, saved.packed,
            codec.context().peak, codec.context().limit};
}

Summary restore(const fs::path& path, const fs::path& destination, const string& selection, unsigned jobs) {
    progress.phase(0, "读取归档目录");
    Archive archive(path);
    Codec codec;
    archive.restore(codec, destination, selection, jobs);
    progress.phase(100, destination.empty() ? "校验通过" : "解压完成");
    return {archive.entries.size(), archive.batches.size(), archive.original, archive.packed,
            codec.context().peak, codec.context().limit};
}
} // namespace mica::gsc::gsa1
