// wiikit runtime — the game's DATA partition, served from an extracted tree.
//
// `python -m wiikit.disc GAME.wbfs --extract DIR` writes sys/ (boot.bin,
// bi2.bin, apploader.img, main.dol, fst.bin) and files/. The partition is
// rebuilt from them as a map of regions: the system files at their fixed
// offsets and the DOL and FST where boot.bin puts them, then every file where
// the FST puts it. Reads anywhere else return zeros. A GameCube disc is laid
// out the same way, as a whole, but its offsets are in bytes where a Wii
// partition's are shifted right by 2.
#include "disc.h"
#include "rt.h"
#include <algorithm>
#include <cctype>
#include <set>
#include <cerrno>
#include <list>
#include <cstring>
#include <map>
#include <vector>
#ifndef _WIN32
#define _fseeki64 fseeko
#define _ftelli64 ftello
#endif

namespace {

struct Region { uint64_t off, size; std::string path; };
std::vector<Region> g_regions;
// Keep only a bounded number of extracted-disc host files open.
// An unbounded FILE* cache exhausts the Windows CRT handle limit after
// exploring enough game areas, preventing unrelated NAND save opens.
constexpr size_t kMaxOpenDiscFiles = 32;
struct CachedFile { FILE* stream = nullptr; std::list<std::string>::iterator lru; };
std::map<std::string, CachedFile> g_files;
std::list<std::string> g_lru; // front = most recently used
uint64_t g_disc_evictions = 0;

void close_cached_disc_files() {
    for (auto& entry : g_files) if (entry.second.stream) std::fclose(entry.second.stream);
    g_files.clear();
    g_lru.clear();
}

void evict_oldest_disc_file() {
    if (g_lru.empty()) return;
    const std::string path = g_lru.back();
    auto it = g_files.find(path);
    if (it != g_files.end()) {
        if (it->second.stream) std::fclose(it->second.stream);
        g_files.erase(it);
    }
    g_lru.pop_back();
    ++g_disc_evictions;
    if (g_disc_evictions == 1 || g_disc_evictions % 128 == 0)
        rt_log("disc: bounded file cache evictions=%llu open=%zu max=%zu",
               (unsigned long long)g_disc_evictions, g_files.size(), kMaxOpenDiscFiles);
}

FILE* get_disc_file(const std::string& path) {
    auto found = g_files.find(path);
    if (found != g_files.end()) {
        g_lru.splice(g_lru.begin(), g_lru, found->second.lru);
        return found->second.stream;
    }
    while (g_files.size() >= kMaxOpenDiscFiles) evict_oldest_disc_file();
    errno = 0;
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f && (errno == EMFILE || errno == ENFILE)) {
        // Older cached streams might still be open if the process had already
        // reached the host limit. Release our own handles and retry once.
        const int first_errno = errno;
        rt_log("disc: host file limit hit for %s errno=%d; dropping cache and retrying", path.c_str(), first_errno);
        close_cached_disc_files();
        errno = 0;
        f = std::fopen(path.c_str(), "rb");
    }
    if (!f) {
        rt_log("disc: OPEN FAILED path=%s errno=%d (%s)", path.c_str(), errno, std::strerror(errno));
        return nullptr;
    }
    g_lru.push_front(path);
    g_files.emplace(path, CachedFile{f, g_lru.begin()});
    return f;
}
std::vector<uint8_t> g_boot, g_fst;
int g_shift = 2;                                     // offsets in boot.bin and the FST: >> 2 on the Wii

uint32_t be32(const uint8_t* p) { return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }

// TLS-JP-FST-RELOCATION-V1: verified virtual-disc experiment for a larger
// Japanese BRSTM. Never changes the on-disk extracted files or save data.
void put_be32(uint8_t* p, uint32_t value) {
    p[0] = uint8_t(value >> 24); p[1] = uint8_t(value >> 16);
    p[2] = uint8_t(value >> 8); p[3] = uint8_t(value);
}

std::string g_virtual_fst_path;

// Return the file size only when an actual standalone big-endian RSTM file
// declares the same size in its header. A failed check leaves English intact.
uint64_t verified_rstm_size(const std::string& path) {
    FILE* file = std::fopen(path.c_str(), "rb");
    if (!file) return 0;
    uint8_t header[12] = {};
    const size_t read = std::fread(header, 1, sizeof(header), file);
    const bool seek_ok = _fseeki64(file, 0, SEEK_END) == 0;
    const auto end = seek_ok ? _ftelli64(file) : -1;
    std::fclose(file);
    if (read != sizeof(header) || std::memcmp(header, "RSTM", 4) != 0 ||
        header[4] != 0xFE || header[5] != 0xFF || end <= 0 ||
        uint64_t(end) != uint64_t(be32(header + 8))) return 0;
    return uint64_t(end);
}

void try_relocate_larger_voice(const std::string& root) {
    // Disc remains unchanged unless the explicit experimental switch is set.
    const char* lang = std::getenv("TLS_VOICE_LANG");
    const char* jp_root = std::getenv("TLS_JP_AUDIO_ROOT");
    const char* enable = std::getenv("TLS_VOICE_FST_TEST");
    if (!lang || std::strcmp(lang, "ja") != 0 || !jp_root || !*jp_root ||
        !enable || std::strcmp(enable, "1") != 0) return;
    if (g_fst.size() < 12) return;

    constexpr const char* kTarget = "sound/stream/vo_ev0401_030.brstm";
    const std::string candidate = std::string(jp_root) + "/VO_EV0401_030.brstm";
    const uint64_t jp_size = verified_rstm_size(candidate);
    if (!jp_size) {
        rt_log("tlsvoice: JP FST SKIP missing/invalid BRSTM %s (English fallback)", candidate.c_str());
        return;
    }

    const uint32_t total = be32(g_fst.data() + 8);
    if (total < 2 || uint64_t(total) * 12 > g_fst.size()) return;
    const size_t string_off = size_t(total) * 12;
    std::vector<std::pair<uint32_t, std::string>> stack{{total, ""}};
    uint8_t* selected = nullptr;
    uint64_t old_size = 0;
    for (uint32_t i = 1; i < total; ++i) {
        uint8_t* entry = g_fst.data() + size_t(i) * 12;
        while (!stack.empty() && i >= stack.back().first) stack.pop_back();
        if (stack.empty()) return; // Invalid FST: do not patch anything.
        const uint32_t name_off = be32(entry) & 0xFFFFFF;
        if (string_off + name_off >= g_fst.size()) return;
        const char* name_start = reinterpret_cast<const char*>(g_fst.data() + string_off + name_off);
        const char* name_end = reinterpret_cast<const char*>(g_fst.data() + g_fst.size());
        const char* nul = std::find(name_start, name_end, '\0');
        if (nul == name_end) return;
        std::string name(name_start, nul);
        if (entry[0]) {
            stack.push_back({be32(entry + 8), stack.back().second + name + "/"});
        } else {
            std::string relative = stack.back().second + name;
            std::transform(relative.begin(), relative.end(), relative.begin(),
                           [](unsigned char c) { return char(std::tolower(c)); });
            if (relative == kTarget) {
                selected = entry;
                old_size = be32(entry + 8);
                break;
            }
        }
    }
    if (!selected) {
        rt_log("tlsvoice: JP FST SKIP target absent in USA FST");
        return;
    }
    if (jp_size <= old_size || jp_size > UINT32_MAX) {
        rt_log("tlsvoice: JP FST SKIP jp_size=%llu usa_size=%llu (needs larger asset)",
               (unsigned long long)jp_size, (unsigned long long)old_size);
        return;
    }

    uint64_t max_end = 0;
    for (const auto& region : g_regions) {
        if (region.off > UINT64_MAX - region.size) return;
        max_end = std::max(max_end, region.off + region.size);
    }
    constexpr uint64_t align = 0x8000;
    if (max_end > UINT64_MAX - (align - 1)) return;
    const uint64_t virtual_off = (max_end + align - 1) & ~(align - 1);
    if ((virtual_off >> g_shift) > UINT32_MAX ||
        jp_size > UINT64_MAX - virtual_off) {
        rt_log("tlsvoice: JP FST SKIP virtual address overflow");
        return;
    }

    // The original USA region is retained, and the Japanese asset is placed
    // into unused virtual space. Only this FST entry points to that space.
    put_be32(selected + 4, uint32_t(virtual_off >> g_shift));
    put_be32(selected + 8, uint32_t(jp_size));
    g_regions.push_back({virtual_off, jp_size, candidate});
    g_virtual_fst_path = root + "/sys/fst.bin";
    rt_log("tlsvoice: JP FST RELOCATED asset=VO_EV0401_030.brstm jp_size=%llu usa_size=%llu virtual_off=%llX (opt-in)",
           (unsigned long long)jp_size, (unsigned long long)old_size,
           (unsigned long long)virtual_off);
}


// TLS-HYBRID-DISC-PROBE-V1: experimental all-file virtual FST layout.
// Only two named voice streams are substituted, but *every* file gets a
// coherent virtual FST offset. The original extraction remains unchanged.
void try_build_hybrid_disc(const std::string& root) {
    const char* enabled = std::getenv("TLS_HYBRID_DISC_TEST");
    const char* lang = std::getenv("TLS_VOICE_LANG");
    const char* jp_root = std::getenv("TLS_JP_AUDIO_ROOT");
    if (!enabled || std::strcmp(enabled, "1") != 0 ||
        !lang || std::strcmp(lang, "ja") != 0 || !jp_root || !*jp_root) return;

    const uint32_t total = g_fst.size() >= 12 ? be32(g_fst.data() + 8) : 0;
    if (total < 2 || uint64_t(total) * 12 > g_fst.size()) {
        rt_log("tlshybrid: ABORT invalid FST header"); return;
    }
    const size_t names_off = size_t(total) * 12;
    std::vector<uint8_t> fst = g_fst; // Commit only after complete validation.
    std::vector<Region> regions;
    uint64_t cursor = 0;
    // Protect the system region: boot, bi2, apploader, DOL, FST.
    for (const auto& region : g_regions) {
        if (region.path.find("/files/") == std::string::npos) {
            if (region.off > UINT64_MAX - region.size) return;
            cursor = std::max(cursor, region.off + region.size);
            regions.push_back(region);
        }
    }
    // Align the complete data tree after system files. Keep every file within
    // the Wii's 32-bit >> 2 DI address representation (not a signed offset).
    constexpr uint64_t kAlignment = 0x20;
    if (cursor > UINT64_MAX - (kAlignment - 1)) return;
    cursor = (cursor + kAlignment - 1) & ~(kAlignment - 1);
    std::vector<std::pair<uint32_t, std::string>> stack{{total, ""}};
    size_t voices = 0, missing = 0, entries = 0;
    for (uint32_t i = 1; i < total; ++i) {
        const uint8_t* original = g_fst.data() + size_t(i) * 12;
        uint8_t* update = fst.data() + size_t(i) * 12;
        while (!stack.empty() && i >= stack.back().first) stack.pop_back();
        if (stack.empty()) { rt_log("tlshybrid: ABORT bad FST stack"); return; }
        const uint32_t name_pos = be32(original) & 0xFFFFFF;
        if (names_off + name_pos >= fst.size()) { rt_log("tlshybrid: ABORT bad FST string"); return; }
        const char* start = (const char*)g_fst.data() + names_off + name_pos;
        const char* end = (const char*)g_fst.data() + g_fst.size();
        const char* nul = std::find(start, end, '\0');
        if (nul == end) { rt_log("tlshybrid: ABORT unterminated FST string"); return; }
        std::string name(start, nul);
        if (original[0]) {
            const uint32_t end_index = be32(original + 8);
            if (end_index <= i || end_index > total) { rt_log("tlshybrid: ABORT invalid directory"); return; }
            stack.push_back({end_index, stack.back().second + name + "/"});
            continue;
        }
        std::string relative = stack.back().second + name;
        std::string lower = relative;
        std::transform(lower.begin(), lower.end(), lower.begin(),
                       [](unsigned char c) { return char(std::tolower(c)); });
        const uint64_t english_size = be32(original + 8);
        std::string path = root + "/files/" + relative;
        uint64_t size = english_size;
        if (lower == "sound/stream/vo_ev0401_020.brstm" ||
            lower == "sound/stream/vo_ev0401_030.brstm") {
            const std::string candidate = std::string(jp_root) + "/" + name;
            const uint64_t candidate_size = verified_rstm_size(candidate);
            if (candidate_size && candidate_size <= UINT32_MAX) {
                size = candidate_size;
                path = candidate;
                ++voices;
                rt_log("tlshybrid: JP asset=%s jp_size=%llu usa_size=%llu",
                       name.c_str(), (unsigned long long)size, (unsigned long long)english_size);
            } else {
                ++missing;
                rt_log("tlshybrid: ENGLISH FALLBACK asset=%s", name.c_str());
            }
        }
        if (size > UINT32_MAX || cursor > UINT64_MAX - size || (cursor >> g_shift) > UINT32_MAX ||
            ((cursor + size + 3) >> g_shift) > (uint64_t(UINT32_MAX) + 1)) {
            rt_log("tlshybrid: ABORT virtual address overflow entry=%s", name.c_str()); return;
        }
        put_be32(update + 4, uint32_t(cursor >> g_shift));
        put_be32(update + 8, uint32_t(size));
        if (size) regions.push_back({cursor, size, path});
        ++entries;
        cursor += size;
        if (cursor > UINT64_MAX - (kAlignment - 1)) return;
        cursor = (cursor + kAlignment - 1) & ~(kAlignment - 1);
    }
    if (voices != 2 || missing != 0) {
        rt_log("tlshybrid: ABORT need both JP sample voices; found=%zu missing=%zu", voices, missing); return;
    }
    g_fst.swap(fst);
    g_regions.swap(regions);
    g_virtual_fst_path = root + "/sys/fst.bin";
    rt_log("tlshybrid: ACTIVE entries=%zu jp_voices=%zu virtual_end=%llX (opt-in)",
           entries, voices, (unsigned long long)cursor);
}



// TLS-SELECTIVE-OVERLAY-V1 (experimental): keep the entire USA FST offset
// layout; only change the *size* of the named voice and overlay DVD reads
// anchored at that file's original USA offset. Do not move other files.
struct SelectiveVoice {
    bool enabled = false;
    uint64_t off = 0, usa_size = 0, jp_size = 0;
    std::string path;
};
SelectiveVoice g_selective_voice;

bool selective_enabled() {
    const char* flag = std::getenv("TLS_SELECTIVE_VOICE_TEST");
    const char* lang = std::getenv("TLS_VOICE_LANG");
    return flag && std::strcmp(flag, "1") == 0 &&
           lang && std::strcmp(lang, "ja") == 0;
}

void setup_selective_voice(const std::string& root) {
    if (!selective_enabled()) return;
    const char* jp_root = std::getenv("TLS_JP_AUDIO_ROOT");
    if (!jp_root || !*jp_root) { rt_log("tlsselect: SKIP missing JP root"); return; }
    std::string jp = jp_root;
    if (jp.back() != '/' && jp.back() != '\\') jp += '/';
    jp += "VO_EV0401_030.brstm";
    const uint64_t jp_size = verified_rstm_size(jp);
    if (!jp_size || jp_size > UINT32_MAX) {
        rt_log("tlsselect: SKIP missing/invalid JP asset %s", jp.c_str()); return;
    }
    const uint32_t total = g_fst.size() >= 12 ? be32(g_fst.data() + 8) : 0;
    if (total < 2 || uint64_t(total) * 12 > g_fst.size()) return;
    const size_t strings = size_t(total) * 12;
    std::vector<std::pair<uint32_t,std::string>> stack{{total,""}};
    uint8_t* selected = nullptr;
    for (uint32_t i = 1; i < total; ++i) {
        uint8_t* e = g_fst.data() + size_t(i)*12;
        while (!stack.empty() && i >= stack.back().first) stack.pop_back();
        if (stack.empty()) return;
        const uint32_t nameoff = be32(e) & 0xFFFFFF;
        if (strings + nameoff >= g_fst.size()) return;
        const char* start = (const char*)g_fst.data() + strings + nameoff;
        const char* end = (const char*)g_fst.data() + g_fst.size();
        const char* zero = std::find(start, end, '\0');
        if (zero == end) return;
        const std::string name(start, zero);
        if (e[0]) {
            const uint32_t next = be32(e+8);
            if (next <= i || next > total) return;
            stack.push_back({next,stack.back().second+name+"/"});
        } else {
            std::string relative=stack.back().second+name;
            std::transform(relative.begin(), relative.end(), relative.begin(),
                [](unsigned char c){return (char)std::tolower(c);});
            if (relative == "sound/stream/vo_ev0401_030.brstm") {
                selected=e; break;
            }
        }
    }
    if (!selected) {rt_log("tlsselect: SKIP voice missing in USA FST");return;}
    const uint64_t usa_size=be32(selected+8);
    const uint64_t original_off=uint64_t(be32(selected+4)) << g_shift;
    if (jp_size <= usa_size || !usa_size) {
        rt_log("tlsselect: SKIP expected larger voice jp=%llu usa=%llu",
            (unsigned long long)jp_size,(unsigned long long)usa_size);return;
    }
    // We deliberately do NOT extend g_regions or reassign any USA address.
    // Original non-voice reads continue to their unchanged positions.
    uint64_t next = UINT64_MAX;
    for (const auto& r : g_regions)
        if (r.off > original_off && r.off < next) next=r.off;
    if (jp_size > UINT64_MAX-original_off) return;
    const uint64_t voice_end=original_off+jp_size;
    rt_log("tlsselect: SETUP asset=VO_EV0401_030.brstm usa_off=%llX usa_size=%llu jp_size=%llu next_usa_off=%llX overlaps_next=%d",
        (unsigned long long)original_off,(unsigned long long)usa_size,
        (unsigned long long)jp_size,(unsigned long long)next,int(voice_end > next));
    // Change just the guest-visible FST file size, not its offset.
    put_be32(selected+8,uint32_t(jp_size));
    g_virtual_fst_path=root+"/sys/fst.bin";
    g_selective_voice={true,original_off,usa_size,jp_size,jp};
}

std::vector<uint8_t> slurp(const std::string& path) {
    std::vector<uint8_t> d;
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return d;
    std::fseek(f, 0, SEEK_END);
    d.resize((size_t)std::ftell(f));
    std::fseek(f, 0, SEEK_SET);
    if (!d.empty() && std::fread(d.data(), 1, d.size(), f) != d.size()) d.clear();
    std::fclose(f);
    return d;
}

uint64_t file_size(const std::string& path) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return 0;
    _fseeki64(f, 0, SEEK_END);
    uint64_t n = (uint64_t)_ftelli64(f);
    std::fclose(f);
    return n;
}

void add(uint64_t off, const std::string& path, uint64_t n) {
    if (n) g_regions.push_back({off, n, path});
}
void add(uint64_t off, const std::string& path) { add(off, path, file_size(path)); }

// walk the FST: directories hold [first child, one past the last entry]
void walk(const std::string& root) {
    const uint8_t* f = g_fst.data();
    uint32_t total = be32(f + 8);
    const char* names = (const char*)f + total * 12;
    std::vector<std::pair<uint32_t, std::string>> stack{{total, ""}};
    for (uint32_t i = 1; i < total; ++i) {
        const uint8_t* e = f + i * 12;
        while (i >= stack.back().first) stack.pop_back();
        std::string name = names + (be32(e) & 0xFFFFFF);
        if (e[0]) stack.push_back({be32(e + 8), stack.back().second + name + "/"});
        else add((uint64_t)be32(e + 4) << g_shift, root + "/files/" + stack.back().second + name, be32(e + 8));   // opened when read
    }
}

}  // namespace

bool disc_open(const char* dir) {
    close_cached_disc_files();
    g_virtual_fst_path.clear();
    g_selective_voice = {};
    std::string root = dir;
    g_regions.clear();
    g_boot = slurp(root + "/sys/boot.bin");
    g_fst = slurp(root + "/sys/fst.bin");
    if (g_boot.size() < 0x440 || g_fst.size() < 12) return false;
    g_shift = disc_is_gamecube() ? 0 : 2;
    add(0, root + "/sys/boot.bin");
    add(0x440, root + "/sys/bi2.bin");
    add(0x2440, root + "/sys/apploader.img");
    add((uint64_t)be32(&g_boot[0x420]) << g_shift, root + "/sys/main.dol");
    add((uint64_t)be32(&g_boot[0x424]) << g_shift, root + "/sys/fst.bin");
    walk(root);
    // Selective test takes precedence even if old experimental flags remain set.
    if (selective_enabled()) setup_selective_voice(root);
    else {
        const char* hybrid = std::getenv("TLS_HYBRID_DISC_TEST");
        if (hybrid && std::strcmp(hybrid, "1") == 0) try_build_hybrid_disc(root);
        else try_relocate_larger_voice(root);
    }
    std::sort(g_regions.begin(), g_regions.end(), [](const Region& a, const Region& b) { return a.off < b.off; });
    return true;
}

size_t disc_read(uint64_t off, void* dst, size_t n) {
    uint8_t* out = static_cast<uint8_t*>(dst);
    std::memset(out, 0, n);
    // Targeted read: only when a DVD request STARTS within the original USA
    // file's allocation. Never hijack requests starting in a neighboring file.
    // If the JP file overlaps the next original file, an independent tail read
    // cannot be disambiguated at this layer: log it and retain USA behavior.
    if (g_selective_voice.enabled && n &&
        off >= g_selective_voice.off &&
        off - g_selective_voice.off < g_selective_voice.usa_size) {
        const uint64_t file_pos=off-g_selective_voice.off;
        if (uint64_t(n) <= g_selective_voice.jp_size-file_pos) {
            FILE* jp=get_disc_file(g_selective_voice.path);
            if (jp && _fseeki64(jp,(int64_t)file_pos,SEEK_SET)==0) {
                const size_t got=std::fread(out,1,n,jp);
                rt_log("tlsselect: VOICE_READ off=%llX file_off=%llu bytes=%zu got=%zu%s",
                    (unsigned long long)off,(unsigned long long)file_pos,n,got,
                    file_pos+uint64_t(n)>g_selective_voice.usa_size?" crosses_usa_slot":"");
                if (got==n) return n;
                rt_log("tlsselect: VOICE_SHORT_READ falling back to USA");
                std::memset(out,0,n);
            } else rt_log("tlsselect: VOICE_OPEN_OR_SEEK_FAIL falling back to USA");
        } else {
            rt_log("tlsselect: VOICE_READ_EXCEEDS_JP off=%llX file_off=%llu bytes=%zu jp_size=%llu (USA fallback)",
                (unsigned long long)off,(unsigned long long)file_pos,n,
                (unsigned long long)g_selective_voice.jp_size);
        }
    }
    if (g_selective_voice.enabled && off >= g_selective_voice.off + g_selective_voice.usa_size &&
        off < g_selective_voice.off + g_selective_voice.jp_size) {
        static unsigned tail_logs = 0;
        if (tail_logs++ < 24)
            rt_log("tlsselect: AMBIGUOUS_TAIL_READ off=%llX bytes=%zu (USA read preserved)",
                   (unsigned long long)off, n);
    }
    auto it = std::upper_bound(g_regions.begin(), g_regions.end(), off,
                               [](uint64_t o, const Region& r) { return o < r.off; });
    if (it != g_regions.begin()) --it;
    for (; it != g_regions.end() && it->off < off + n; ++it) {
        uint64_t a = std::max(off, it->off), b = std::min(off + n, it->off + it->size);
        if (a >= b) continue;
        // TLS-AUDIO-TRACE-V1: read-only, opt-in disc asset request tracing.
        // 1 = first request per file; all = every matching read.
        static const char* tls_audio_trace_mode = std::getenv("TLS_AUDIO_TRACE");
        if (tls_audio_trace_mode && *tls_audio_trace_mode && std::strcmp(tls_audio_trace_mode, "0") != 0) {
            std::string lower_path = it->path;
            std::transform(lower_path.begin(), lower_path.end(), lower_path.begin(),
                           [](unsigned char c) { return (char)std::tolower(c); });
            const bool audio_asset = lower_path.find("/sound/") != std::string::npos ||
                                     lower_path.find("\\sound\\") != std::string::npos ||
                                     lower_path.find(".thp") != std::string::npos ||
                                     lower_path.find(".brsar") != std::string::npos ||
                                     lower_path.find(".brstm") != std::string::npos ||
                                     lower_path.find(".brwav") != std::string::npos ||
                                     lower_path.find(".brseq") != std::string::npos;
            if (audio_asset) {
                static std::set<std::string> tls_audio_seen;
                const bool first = tls_audio_seen.insert(it->path).second;
                if (first || std::strcmp(tls_audio_trace_mode, "all") == 0)
                    rt_log("tlsaudio: %s path=%s disc_off=%llX file_off=%llX bytes=%llu",
                           first ? "FIRST" : "READ", it->path.c_str(),
                           (unsigned long long)a, (unsigned long long)(a - it->off),
                           (unsigned long long)(b - a));
            }
        }

        // WIIKIT_DISCLOG=1: each file on cache miss; =all: every read.
        static const char* log = std::getenv("WIIKIT_DISCLOG");
        if (log && !std::strcmp(log, "all"))
            rt_log("disc: %s +%llX %llX", it->path.c_str(), (unsigned long long)(a - it->off), (unsigned long long)(b - a));
        if (log && std::strcmp(log, "all") && g_files.find(it->path) == g_files.end())
            rt_log("disc: %s", it->path.c_str());
        // TLS-JP-VOICE-PROBE-V1: strictly opt-in, single-voice prototype.
        // FST layout is from the USA disc. A replacement larger than its USA
        // allocation is unsafe here and MUST NOT be redirected.
        std::string read_path = it->path;
        uint64_t readable_size = it->size;
        static const char* voice_lang = std::getenv("TLS_VOICE_LANG");
        static const char* jp_voice_root = std::getenv("TLS_JP_AUDIO_ROOT");
        if (voice_lang && std::strcmp(voice_lang, "ja") == 0 &&
            jp_voice_root && *jp_voice_root) {
            std::string lower_asset = it->path;
            std::transform(lower_asset.begin(), lower_asset.end(), lower_asset.begin(),
                           [](unsigned char c) { return (char)std::tolower(c); });
            const std::string voice_suffix = "/files/sound/stream/vo_ev0401_020.brstm";
            if (lower_asset.size() >= voice_suffix.size() &&
                lower_asset.compare(lower_asset.size() - voice_suffix.size(),
                                    voice_suffix.size(), voice_suffix) == 0) {
                static std::map<std::string, uint64_t> verified_jp;
                static std::set<std::string> rejected_jp;
                std::string candidate = jp_voice_root;
                if (candidate.back() != '/' && candidate.back() != '\\') candidate += '/';
                candidate += "VO_EV0401_020.brstm";
                auto known = verified_jp.find(candidate);
                if (known == verified_jp.end() && rejected_jp.find(candidate) == rejected_jp.end()) {
                    FILE* probe = std::fopen(candidate.c_str(), "rb");
                    uint64_t candidate_size = 0;
                    bool good = false;
                    if (probe) {
                        unsigned char header[12] = {};
                        const size_t bytes = std::fread(header, 1, sizeof(header), probe);
                        if (_fseeki64(probe, 0, SEEK_END) == 0)
                            candidate_size = (uint64_t)_ftelli64(probe);
                        std::fclose(probe);
                        const uint32_t declared_size = bytes == sizeof(header) ? be32(header + 8) : 0;
                        good = bytes == sizeof(header) &&
                               std::memcmp(header, "RSTM", 4) == 0 &&
                               header[4] == 0xFE && header[5] == 0xFF &&
                               declared_size == candidate_size &&
                               candidate_size > 0 && candidate_size <= it->size;
                    }
                    if (good) {
                        verified_jp.emplace(candidate, candidate_size);
                        rt_log("tlsvoice: JP PROBE ACCEPT asset=VO_EV0401_020.brstm jp_size=%llu us_slot=%llu",
                               (unsigned long long)candidate_size, (unsigned long long)it->size);
                    } else {
                        rejected_jp.insert(candidate);
                        rt_log("tlsvoice: JP PROBE REJECT asset=VO_EV0401_020.brstm candidate=%s jp_size=%llu us_slot=%llu (English fallback)",
                               candidate.c_str(), (unsigned long long)candidate_size,
                               (unsigned long long)it->size);
                    }
                }
                known = verified_jp.find(candidate);
                if (known != verified_jp.end()) {
                    read_path = candidate;
                    readable_size = known->second;
                }
            }
        }
        // When FST relocation is enabled, guest DVD reads must see the
        // in-memory patched FST, not the untouched extracted sys/fst.bin.
        if (!g_virtual_fst_path.empty() && it->path == g_virtual_fst_path) {
            const uint64_t fst_off = a - it->off;
            if (fst_off < g_fst.size()) {
                const size_t copy = size_t(std::min<uint64_t>(b - a, g_fst.size() - fst_off));
                std::memcpy(out + (a - off), g_fst.data() + fst_off, copy);
            }
            continue;
        }
        FILE* f = get_disc_file(read_path);
        if (!f) continue;
        if (_fseeki64(f, (int64_t)(a - it->off), SEEK_SET) != 0) {
            rt_log("disc: SEEK FAILED path=%s offset=%llu", read_path.c_str(),
                   (unsigned long long)(a - it->off));
            continue;
        }
        const size_t expected = (size_t)(b - a);
        const uint64_t source_off = a - it->off;
        const size_t safe_read = source_off >= readable_size ? 0 :
            (size_t)std::min<uint64_t>((uint64_t)expected, readable_size - source_off);
        const size_t got = safe_read ? std::fread(out + (a - off), 1, safe_read, f) : 0;
        // When the verified JP asset is shorter than its USA FST allocation,
        // the already zero-filled tail stays zero. No adjacent FST data shifts.
        if (got != safe_read)
            rt_log("disc: SHORT READ path=%s requested=%zu got=%zu", read_path.c_str(), safe_read, got);
    }
    return n;
}

const std::vector<uint8_t>& disc_boot() { return g_boot; }
bool disc_is_gamecube() { return g_boot.size() >= 0x20 && be32(&g_boot[0x1C]) == 0xC2339F3Du; }
const std::vector<uint8_t>& disc_fst() { return g_fst; }
size_t disc_regions() { return g_regions.size(); }
