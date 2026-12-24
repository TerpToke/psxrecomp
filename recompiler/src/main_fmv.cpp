/* psxrecomp-fmv -- movie packs for the runtime's FMV replacement (gpu_fmv_hd).
 *
 *   psxrecomp-fmv list --disc <cue|bin|chd>
 *       Every streamed movie on the disc: size, frames, rate, sectors.
 *   psxrecomp-fmv export --disc <cue|bin|chd> --out <dir>
 *                        (--movie NAME ... | --all) [--every N]
 *       Clean frames as <dir>/NAME/NNNNNN.png, numbered as a pack numbers them:
 *       the source for upscaling. They are decoded in 24 bits, which keeps
 *       color steps a 15-bit game rounds away.
 *   psxrecomp-fmv pack --disc <cue|bin|chd> --frames <dir> --out <dir>
 *                      (--movie NAME ... | --all) [--display WxH]
 *       A pack from upscaled frames: <frames>/NAME/NNNNNN.jpg (or .png), one for
 *       every frame `export` wrote. Refuses a movie with any frame missing.
 *   psxrecomp-fmv test-pack --disc <cue|bin|chd> --out <dir>
 *                           (--movie NAME ... | --all) [--display WxH]
 *       A pack whose "HD" frames are the disc's own, enlarged twice and stamped
 *       with movie:frame. Playing it shows whether each replacement lands on
 *       its own picture, before anything is upscaled.
 *
 * The pack is made from the player's own disc and stays on their computer.
 * Frames go through the runtime's MDEC, so their signatures equal those of the
 * pixels the game puts in VRAM. Signatures are of 15-bit pictures. */
#include "fmv_hd_signature.h"
#include "gpu_fmv_hd.h"
#include "iso_reader.h"
#include "../../runtime/src/png_write.h"
#include "psx_str_video.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <vector>

namespace fs = std::filesystem;

/* What mdec.c reads of the running game: here no guest time passes, and its
 * event trace has no debug server to go to. */
extern "C" {
uint64_t psx_cycle_count = 0;
uint64_t s_frame_count = 0;
int debug_server_fmv_quiet(void) { return 1; }
}

namespace {

constexpr int kSigW = 32, kSigH = 24;       /* 10-pixel cells on a 320x240 movie */

struct Movie {
    std::string path, name;
    uint32_t lba = 0, sectors = 0, w = 0, h = 0;
};

struct Frame {
    uint32_t number = 0, lba = 0;
    std::vector<uint8_t> bits;
};

bool read_data(PS1::ISOReader& disc, uint32_t lba, uint8_t* data) {
    uint8_t raw[2352];
    if (!disc.ReadRawSector(lba, raw)) return disc.ReadSector(lba, data);
    if (raw[15] != 2 || (raw[18] & 0x20)) return false;     /* Form 2: XA sound */
    std::memcpy(data, raw + 24, 2048);
    return true;
}

void find_movies(PS1::ISOReader& disc, const std::string& dir, int depth, std::vector<Movie>& out) {
    for (const auto& e : disc.ListFiles(dir)) {
        if (e.name.empty() || e.name == "." || e.name == "..") continue;
        const std::string path = dir.empty() ? e.name : dir + "/" + e.name;
        if (e.is_directory) {
            if (depth < 8) find_movies(disc, path, depth + 1, out);
            continue;
        }
        Movie m;
        m.path = path;
        m.name = fs::path(e.name).stem().string();
        m.lba = e.lba;
        m.sectors = (e.size + 2047) / 2048;
        for (uint32_t i = 0; i < std::min<uint32_t>(m.sectors, 32) && !m.w; ++i) {
            uint8_t data[2048];
            PsxStrSector s;
            if (read_data(disc, m.lba + i, data) && psx_str_parse(data, &s)) { m.w = s.w; m.h = s.h; }
        }
        if (m.w) out.push_back(m);
    }
}

/* Calls take(frame) for every complete frame in stream order; returns how many
 * frames were incomplete. */
template <class F>
uint32_t each_frame(PS1::ISOReader& disc, const Movie& m, F&& take) {
    Frame cur;
    uint32_t have = 0, chunks = 0, bytes = 0, broken = 0;
    const auto drop = [&] { if (chunks) ++broken; chunks = 0; };
    for (uint32_t i = 0; i < m.sectors; ++i) {
        uint8_t data[2048];
        PsxStrSector s;
        if (!read_data(disc, m.lba + i, data) || !psx_str_parse(data, &s)) continue;
        if (s.chunk == 0) {
            drop();
            cur.number = s.frame; cur.lba = m.lba + i;
            cur.bits.clear();
            have = 0; chunks = s.chunks; bytes = s.bytes;
        }
        if (!chunks) continue;
        if (s.frame != cur.number || s.chunk != have || s.w != m.w || s.h != m.h) { drop(); continue; }
        cur.bits.insert(cur.bits.end(), data + PSX_STR_HEADER_BYTES, data + 2048);
        if (++have == chunks) {
            if (bytes && bytes < cur.bits.size()) cur.bits.resize(bytes);
            chunks = 0;
            take(cur);
        }
    }
    drop();
    return broken;
}

uint32_t up16(uint32_t v) { return (v + 15) & ~15u; }

std::vector<uint16_t> g_words(0x20000);

bool decode_rgb(const Frame& f, const Movie& m, std::vector<uint8_t>& out) {
    const uint32_t w = up16(m.w), h = up16(m.h);
    std::vector<uint8_t> px(static_cast<size_t>(w) * h * 3);
    const size_t n = psx_bs_to_runlevel(f.bits.data(), f.bits.size(), w, h, g_words.data(), g_words.size(), nullptr);
    if (!n || !psx_str_decode24(g_words.data(), n, w, h, px.data())) return false;
    out.resize(static_cast<size_t>(m.w) * m.h * 3);
    for (uint32_t y = 0; y < m.h; ++y)
        std::memcpy(&out[static_cast<size_t>(y) * m.w * 3], &px[static_cast<size_t>(y) * w * 3], m.w * 3u);
    return true;
}

/* One frame as the 0xFFRRGGBB pixels its 15-bit display holds. */
bool decode(const Frame& f, const Movie& m, std::vector<uint32_t>& out, const char** why) {
    const uint32_t w = up16(m.w), h = up16(m.h);
    std::vector<uint16_t> px(static_cast<size_t>(w) * h);
    const size_t n = psx_bs_to_runlevel(f.bits.data(), f.bits.size(), w, h, g_words.data(), g_words.size(), why);
    if (!n) return false;
    if (!psx_str_decode15(g_words.data(), n, w, h, px.data())) { *why = "MDEC output is short"; return false; }
    out.resize(static_cast<size_t>(m.w) * m.h);
    for (uint32_t y = 0; y < m.h; ++y)
        for (uint32_t x = 0; x < m.w; ++x)
            out[static_cast<size_t>(y) * m.w + x] = fmv_hd_expand15(px[static_cast<size_t>(y) * w + x], 255);
    return true;
}

/* 5x3 digits and a colon, one row per octal digit. */
const char* const kGlyphs[11] = { "75557", "26227", "71747", "71717", "55711", "74717",
                                  "74757", "71111", "75757", "75717", "02020" };

void stamp(std::vector<uint8_t>& rgb, int w, int h, const std::string& text) {
    const int s = std::max(1, w / 80), x0 = s * 2, y0 = s * 2;
    const int bw = (static_cast<int>(text.size()) * 4 + 1) * s, bh = 7 * s;
    for (int y = 0; y < bh && y0 + y < h; ++y)
        for (int x = 0; x < bw && x0 + x < w; ++x) {
            const int cx = x / s - 1, cy = y / s - 1;
            bool on = false;
            if (cx >= 0 && cy >= 0 && cy < 5 && cx % 4 < 3 && cx / 4 < static_cast<int>(text.size())) {
                const char c = text[static_cast<size_t>(cx / 4)];
                const char* g = kGlyphs[c == ':' ? 10 : c - '0'];
                on = ((g[cy] - '0') >> (2 - cx % 4)) & 1;
            }
            uint8_t* p = &rgb[(static_cast<size_t>(y0 + y) * w + x0 + x) * 3];
            p[0] = on ? 255 : 0; p[1] = on ? 230 : 0; p[2] = 0;
        }
}

bool write_index(const fs::path& path, const Movie& m, const std::vector<uint8_t>& sigs,
                 const std::vector<int32_t>& lbas, uint32_t disp_w, uint32_t disp_h) {
    FmvHdIndexHeader h{};
    std::memcpy(h.magic, "FMVHD003", 8);
    h.frames = static_cast<uint32_t>(lbas.size());
    h.sig_w = kSigW; h.sig_h = kSigH;
    h.sub = 1;
    /* The disc delivers 150 sectors a second at the speed movies stream at. */
    h.fps_num = 150 * h.frames;
    h.fps_den = m.sectors;
    h.src_w = m.w; h.src_h = m.h;
    h.disp_w = disp_w ? disp_w : m.w;
    h.disp_h = disp_h ? disp_h : std::max<uint32_t>(m.h, 240);
    h.off_x = h.off_y = -1;
    h.stream_lba_lo = static_cast<int32_t>(m.lba);
    h.stream_lba_hi = static_cast<int32_t>(m.lba + m.sectors - 1);
    std::ofstream out(path, std::ios::binary);
    out.write(reinterpret_cast<const char*>(&h), sizeof h);
    out.write(reinterpret_cast<const char*>(sigs.data()), static_cast<std::streamsize>(sigs.size()));
    out.write(reinterpret_cast<const char*>(lbas.data()), static_cast<std::streamsize>(lbas.size() * sizeof lbas[0]));
    out.close();
    return static_cast<bool>(out);
}

std::string upper(std::string s) {
    for (char& c : s) if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 32);
    return s;
}

bool write_png(const fs::path& path, const std::vector<uint8_t>& rgb, uint32_t w, uint32_t h) {
    std::FILE* out = std::fopen(path.string().c_str(), "wb");
    if (!out) return false;
    const bool ok = png_write_rgb(out, rgb.data(), w, h) != 0;
    return std::fclose(out) == 0 && ok;
}

int usage() {
    std::printf("psxrecomp-fmv list --disc <cue|bin|chd>\n"
                "psxrecomp-fmv export --disc <cue|bin|chd> --out <dir> (--movie NAME ... | --all)\n"
                "                     [--every N]\n"
                "psxrecomp-fmv pack --disc <cue|bin|chd> --frames <dir> --out <dir> (--movie NAME ... | --all)\n"
                "                   [--display WxH]\n"
                "psxrecomp-fmv test-pack --disc <cue|bin|chd> --out <dir> (--movie NAME ... | --all)\n"
                "                        [--display WxH]\n");
    return 2;
}

int fail(const std::string& what) { std::printf("error: %s\n", what.c_str()); return 1; }

int list(PS1::ISOReader& disc, const std::vector<Movie>& movies) {
    uint64_t total = 0;
    int bad = 0;
    for (const Movie& m : movies) {
        uint32_t frames = 0, version = 0;
        std::string trouble;
        std::vector<uint32_t> px;
        const uint32_t broken = each_frame(disc, m, [&](const Frame& f) {
            ++frames;
            if (f.bits.size() >= 8) version = f.bits[6];
            const char* why = nullptr;
            if (trouble.empty() && !decode(f, m, px, &why))
                trouble = "frame " + std::to_string(f.number) + ": " + (why ? why : "?");
        });
        if (broken) trouble += (trouble.empty() ? "" : "; ") + std::to_string(broken) + " incomplete frames";
        if (!trouble.empty()) ++bad;
        total += frames;
        std::printf("%-24s %4ux%-3u %6u frames %6.2f fps  BS v%u  sectors %u-%u%s%s\n", m.path.c_str(),
                    m.w, m.h, frames, 150.0 * frames / m.sectors, version, m.lba, m.lba + m.sectors - 1,
                    trouble.empty() ? "" : "  ", trouble.c_str());
    }
    std::printf("%zu movies, %llu frames, %d with trouble\n", movies.size(),
                static_cast<unsigned long long>(total), bad);
    return bad ? 1 : 0;
}

/* The movies asked for, each with its number on the disc (from 1) and a folder
 * name no other movie has. */
struct Pick { const Movie* movie; size_t number; std::string name; };

int pick(const std::vector<Movie>& movies, const std::vector<std::string>& wanted, bool all,
         const fs::path& root, std::vector<Pick>& out) {
    for (const auto& name : wanted)
        if (std::none_of(movies.begin(), movies.end(), [&](const Movie& m) { return upper(m.name) == name; }))
            return fail("no movie named " + name + " on this disc");
    std::error_code ec;
    if (fs::exists(root, ec) && !fs::is_empty(root, ec)) return fail(root.string() + " is not empty");
    std::map<std::string, int> used;
    for (size_t i = 0; i < movies.size(); ++i) {
        const Movie& m = movies[i];
        if (!all && std::find(wanted.begin(), wanted.end(), upper(m.name)) == wanted.end()) continue;
        const int copy = used[upper(m.name)]++;
        out.push_back({&m, i + 1, copy ? m.name + "-" + std::to_string(copy + 1) : m.name});
    }
    return 0;
}

int export_frames(PS1::ISOReader& disc, const std::vector<Pick>& picks, const fs::path& root, uint32_t every) {
    for (const Pick& p : picks) {
        std::error_code ec;
        const fs::path dir = root / p.name;
        if (!fs::create_directories(dir, ec)) return fail("cannot create " + dir.string());
        std::vector<uint8_t> rgb;
        std::string error;
        uint32_t index = 0, written = 0;
        each_frame(disc, *p.movie, [&](const Frame& f) {
            if (!error.empty() || !decode_rgb(f, *p.movie, rgb)) return;
            const uint32_t at = index++;
            if (at % every) return;
            char file[32];
            std::snprintf(file, sizeof file, "%06u.png", at);
            if (!write_png(dir / file, rgb, p.movie->w, p.movie->h)) error = "cannot write " + (dir / file).string();
            ++written;
        });
        if (!error.empty()) return fail(error);
        std::printf("%-12s %u of %u frames\n", p.name.c_str(), written, index);
        std::fflush(stdout);
    }
    return 0;
}

/* With `frames`, the pack shows those upscaled files; without, the disc's own
 * frames, enlarged and stamped. */
int make_pack(PS1::ISOReader& disc, const std::vector<Pick>& picks, const fs::path& root,
              const fs::path& frames, uint32_t disp_w, uint32_t disp_h) {
    std::string names;
    std::error_code ec;
    for (const auto& [movie, number, name] : picks) {
        const Movie& m = *movie;
        const size_t shown_number = number;             /* bindings cannot be captured in C++17 */
        const fs::path dir = root / name;
        if (!fs::create_directories(dir / "frames", ec)) return fail("cannot create " + dir.string());
        std::vector<uint8_t> sigs, rgb;
        std::vector<int32_t> lbas;
        std::vector<uint32_t> px;
        std::string error;
        uint32_t undecoded = 0;
        const uint32_t broken = each_frame(disc, m, [&](const Frame& f) {
            const char* why = nullptr;
            if (!error.empty()) return;
            if (!decode(f, m, px, &why)) { ++undecoded; return; }
            const size_t at = sigs.size();
            sigs.resize(at + kSigW * kSigH);
            fmv_hd_signature(px.data(), static_cast<int>(m.w), 0, 0, static_cast<int>(m.w),
                             static_cast<int>(m.h), kSigW, kSigH, 0, &sigs[at]);
            if (!frames.empty()) {
                char stem[16];
                std::snprintf(stem, sizeof stem, "%06zu", lbas.size());
                fs::path from = frames / name / (std::string(stem) + ".jpg");
                if (!fs::exists(from)) from.replace_extension(".png");
                std::error_code copy_error;
                if (!fs::copy_file(from, dir / "frames" / from.filename(), copy_error))
                    error = "cannot copy " + from.string() + ": " + copy_error.message();
                lbas.push_back(static_cast<int32_t>(f.lba));
                return;
            }
            const int w = static_cast<int>(m.w) * 2, h = static_cast<int>(m.h) * 2;
            rgb.resize(static_cast<size_t>(w) * h * 3);
            for (int y = 0; y < h; ++y)
                for (int x = 0; x < w; ++x) {
                    const uint32_t p = px[static_cast<size_t>(y / 2) * m.w + x / 2];
                    uint8_t* o = &rgb[(static_cast<size_t>(y) * w + x) * 3];
                    o[0] = static_cast<uint8_t>(p >> 16); o[1] = static_cast<uint8_t>(p >> 8);
                    o[2] = static_cast<uint8_t>(p);
                }
            char text[32], file[32];
            std::snprintf(text, sizeof text, "%02zu:%04u", shown_number, f.number);
            stamp(rgb, w, h, text);
            std::snprintf(file, sizeof file, "%06zu.png", lbas.size());
            if (!write_png(dir / "frames" / file, rgb, static_cast<uint32_t>(w), static_cast<uint32_t>(h)))
                error = "cannot write " + (dir / "frames" / file).string();
            lbas.push_back(static_cast<int32_t>(f.lba));
        });
        if (!error.empty()) return fail(error);
        if (lbas.empty()) return fail(m.path + " has no frame that decodes");
        if (!write_index(dir / "index.bin", m, sigs, lbas, disp_w, disp_h))
            return fail("cannot write the index of " + m.path);
        names += name + "\n";
        std::printf("%02zu %-12s %zu frames", number, name.c_str(), lbas.size());
        if (broken + undecoded) std::printf(" (%u left out: incomplete or undecodable)", broken + undecoded);
        std::printf("\n");
        std::fflush(stdout);
    }
    std::ofstream out(root / "liste.txt", std::ios::binary);
    out << names;
    out.close();
    return out ? 0 : fail("cannot write liste.txt");
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) return usage();
    const std::string command = argv[1];
    std::string disc_path, out, frames;
    std::vector<std::string> wanted;
    bool all = false;
    uint32_t disp_w = 0, disp_h = 0, every = 1;
    for (int i = 2; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--all") { all = true; continue; }
        if (i + 1 >= argc) return usage();
        const std::string v = argv[++i];
        if (a == "--disc") disc_path = v;
        else if (a == "--out") out = v;
        else if (a == "--frames") frames = v;
        else if (a == "--movie") wanted.push_back(upper(v));
        else if (a == "--every") {
            if (std::sscanf(v.c_str(), "%u", &every) != 1 || !every) return usage();
        } else if (a == "--display") {
            if (std::sscanf(v.c_str(), "%ux%u", &disp_w, &disp_h) != 2 || !disp_w || !disp_h) return usage();
        } else return usage();
    }
    if (disc_path.empty()) return usage();
    PS1::ISOReader disc;
    if (!disc.Open(disc_path)) return fail("cannot open " + disc_path);
    std::vector<Movie> movies;
    find_movies(disc, "", 0, movies);
    if (movies.empty()) return fail("no streamed movies on this disc");
    psx_str_mdec_setup();
    if (command == "list") return list(disc, movies);
    if ((command != "test-pack" && command != "export" && command != "pack") ||
        (command == "pack") == frames.empty() || out.empty() || all != wanted.empty()) return usage();
    std::vector<Pick> picks;
    if (const int failed = pick(movies, wanted, all, out, picks)) return failed;
    return command == "export" ? export_frames(disc, picks, out, every)
                               : make_pack(disc, picks, out, frames, disp_w, disp_h);
}
