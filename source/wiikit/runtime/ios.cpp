// wiikit runtime — IOS, the Starlet's operating system, in high-level emulation.
//
// The SDK talks to IOS through the IPC registers at 0xCD000000 exactly as on
// hardware, so its IOS client (IOS_Open, IOS_Ioctlv... and the DVD, ISFS,
// ES, STM libraries above it) runs recompiled. Here is the other side, as in
// Dolphin: a request is the physical address of a 0x20-byte block
//   +0 command (1 open, 2 close, 3 read, 4 write, 5 seek, 6 ioctl, 7 ioctlv)
//   +4 result  +8 fd  +0xC.. arguments
// sent with PPCMSG and X1; IOS acknowledges it (Y2), carries it out, and
// replies (Y1, ARMMSG = the block) after writing 8 at +0, the result at +4
// and the original command at +8. Each of Y1/Y2 raises the Hollywood IPC
// interrupt when its enable (IY1/IY2) is set. A request may stay pending
// (STM's event hook) and be answered later.
//
// A request is carried out at once, but its reply is delivered no sooner than
// kReplyLatency later (by the clock thread, or at the next interrupt check):
// on a console IOS takes at least that long, and the SDK relies on it. An
// IOS_*Async call returns before its callback runs; a game that marks the
// operation pending after the call returns (its result, then its state)
// would overwrite a completion delivered inside the call, and wait forever.
// Once the processor idles every guest thread is waiting, the caller of an
// async call past it: replies are then due at once, so a synchronous call
// (the disc's reads) costs no latency.
//
// Devices so far: /dev/di (the disc, from the extracted tree), /dev/fs and
// file paths (NAND, on a host folder), /dev/es (title identity, ticket and
// TMD views), /dev/stm/immediate and /dev/stm/eventhook, /dev/usb/hid (no
// keyboard ever attached). Anything else fails
// to open, and every call a device does not know is logged.
#include "disc.h"
#include "rt.h"
#include <algorithm>
#include <chrono>
#include <cerrno>
#include <cstring>
#include <deque>
#include <filesystem>
#include <map>
#include <memory>
#include <vector>
#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace fs = std::filesystem;

namespace {

constexpr uint32_t IRQ_IPC = 0x40000000;             // Hollywood PPC IRQ: IPC from Starlet
constexpr int32_t PENDING = INT32_MIN;
constexpr int32_t IPC_EINVAL = -4, IPC_ENOENT = -6, FS_EINVAL = -101, FS_EEXIST = -105, FS_ENOENT = -106,
                  ES_EINVAL = -1017;

// ---- the registers ----------------------------------------------------------------------------
struct Ctrl {
    bool x1 = false, x2 = false, y1 = false, y2 = false, iy1 = false, iy2 = false;
    uint32_t ppc() const { return iy2 << 5 | iy1 << 4 | x2 << 3 | y1 << 2 | y2 << 1 | (uint32_t)x1; }
} ctrl;
uint32_t ppc_msg = 0, arm_msg = 0, irq_flags = 0, irq_mask = IRQ_IPC;
using Clock = std::chrono::steady_clock;
constexpr auto kReplyLatency = std::chrono::microseconds(50);
struct Reply { uint32_t addr; Clock::time_point due; Clock::time_point queued; };
std::deque<uint32_t> requests;
std::deque<Reply> replies;
// TLS-STABILITY-V06: opt-in lightweight IPC and DVD lifecycle summaries.
const bool tls_stability_diag = std::getenv("TLS_STABILITY_DIAG") != nullptr;
uint64_t tls_ipc_submitted = 0, tls_ipc_executed = 0, tls_ipc_replied = 0, tls_ipc_delivered = 0;
uint64_t tls_dvd_reads = 0, tls_dvd_bytes = 0;
uint64_t tls_ipc_errors = 0;
Clock::time_point tls_ipc_last_report = Clock::now();
// TLS-SYNC-V061: host monotonic timing only. No changes to guest reply scheduling.
std::map<uint32_t, Clock::time_point> tls_submit_time;
uint64_t tls_sync_completed = 0, tls_sync_over20ms = 0, tls_sync_over100ms = 0;
uint64_t tls_sync_max_e2e_us = 0, tls_sync_max_reply_late_us = 0, tls_sync_max_exec_us = 0;
uint64_t tls_sync_sum_e2e_us = 0;
uint64_t tls_sync_last_completed = 0, tls_sync_last_over20ms = 0, tls_sync_last_over100ms = 0;
uint64_t tls_sync_last_sum_e2e_us = 0;
uint64_t tls_sync_max_queue_depth = 0;
uint64_t tls_sync_orphan_deliveries = 0;
uint64_t tls_sync_slow_exec = 0;
uint64_t tls_sync_max_exec_ms_sample = 0;
uint64_t tls_sync_us(Clock::duration d) {
    return (uint64_t)std::max<int64_t>(0, std::chrono::duration_cast<std::chrono::microseconds>(d).count());
}

void tls_ipc_report() {
    if (!tls_stability_diag) return;
    auto now = Clock::now();
    if (now - tls_ipc_last_report < std::chrono::seconds(10)) return;
    tls_ipc_last_report = now;
    rt_log("tlsv06: ios submitted=%llu executed=%llu replies_queued=%llu delivered=%llu errors=%llu pending_requests=%zu pending_replies=%zu y1=%d y2=%d irq=%08X dvd_reads=%llu dvd_bytes=%llu",
        (unsigned long long)tls_ipc_submitted, (unsigned long long)tls_ipc_executed,
        (unsigned long long)tls_ipc_replied, (unsigned long long)tls_ipc_delivered,
        (unsigned long long)tls_ipc_errors, requests.size(), replies.size(),
        (int)ctrl.y1, (int)ctrl.y2, irq_flags, (unsigned long long)tls_dvd_reads,
        (unsigned long long)tls_dvd_bytes);
    const uint64_t n = tls_sync_completed - tls_sync_last_completed;
    const uint64_t sum = tls_sync_sum_e2e_us - tls_sync_last_sum_e2e_us;
    rt_log("tlsv061: ipc_timing interval_delivered=%llu avg_e2e_us=%llu max_e2e_us=%llu max_reply_late_us=%llu max_execute_us=%llu over20ms=%llu over100ms=%llu max_queue_depth=%llu unmatched=%llu pending_tracked=%zu",
        (unsigned long long)n, (unsigned long long)(n ? sum/n : 0),
        (unsigned long long)tls_sync_max_e2e_us, (unsigned long long)tls_sync_max_reply_late_us,
        (unsigned long long)tls_sync_max_exec_us,
        (unsigned long long)(tls_sync_over20ms - tls_sync_last_over20ms),
        (unsigned long long)(tls_sync_over100ms - tls_sync_last_over100ms),
        (unsigned long long)tls_sync_max_queue_depth, (unsigned long long)tls_sync_orphan_deliveries,
        tls_submit_time.size());
    tls_sync_last_completed = tls_sync_completed;
    tls_sync_last_over20ms = tls_sync_over20ms;
    tls_sync_last_over100ms = tls_sync_over100ms;
    tls_sync_last_sum_e2e_us = tls_sync_sum_e2e_us;
    tls_sync_max_e2e_us = tls_sync_max_reply_late_us = tls_sync_max_exec_us = tls_sync_max_queue_depth = 0;
}


void update_irq() {
    if ((ctrl.y1 && ctrl.iy1) || (ctrl.y2 && ctrl.iy2)) irq_flags |= IRQ_IPC;
    os_raise();
}

// ---- guest memory helpers ---------------------------------------------------------------------
struct Vec { uint32_t addr, size; };
uint32_t rd32(uint32_t a) { return ld32(a); }
void wr32(uint32_t a, uint32_t v) { st32(a, v); }
void wr64(uint32_t a, uint64_t v) { st64(a, v); }
void fill(uint32_t a, const void* src, size_t n) { std::memcpy(host(a), src, n); }
void zero(uint32_t a, size_t n) { std::memset(host(a), 0, n); }

// ---- devices ----------------------------------------------------------------------------------
struct Device {
    std::string name;
    virtual ~Device() = default;
    virtual int32_t open(uint32_t /*mode*/) { return 0; }
    virtual void close() {}
    virtual int32_t read(uint32_t, uint32_t) { return IPC_EINVAL; }
    virtual int32_t write(uint32_t, uint32_t) { return IPC_EINVAL; }
    virtual int32_t seek(int32_t, uint32_t) { return IPC_EINVAL; }
    virtual int32_t ioctl(uint32_t req, uint32_t in, uint32_t in_len, uint32_t out, uint32_t out_len, uint32_t addr) {
        rt_log("ios: %s ioctl %X (in %X/%u, out %X/%u) unknown", name.c_str(), req, in, in_len, out, out_len);
        (void)addr;
        return IPC_EINVAL;
    }
    virtual int32_t ioctlv(uint32_t req, std::vector<Vec>& in, std::vector<Vec>& io, uint32_t addr) {
        rt_log("ios: %s ioctlv %X (%zu in, %zu out) unknown", name.c_str(), req, in.size(), io.size());
        (void)addr;
        return IPC_EINVAL;
    }
};

std::string g_nand;                                   // host folder holding the NAND
std::vector<uint8_t> g_ticket, g_tmd;
uint64_t g_title = 0;

void reply(uint32_t addr, int32_t result);

// /dev/di: the disc drive. Results: 1 = success, 2 = drive error, whose code
// RequestError then returns. The SDK's __DVDCheckDevice relies on the errors:
// a raw read past the end of the disc must fail with 0x052100 (LBA out of
// range) and ReportKey, a DVD-video command, with 0x053100; a drive that
// obeys either is an "unauthorized device".
struct DI : Device {
    uint32_t error = 0;
    int32_t fail(uint32_t code) { error = code; return 2; }
    int32_t ioctl(uint32_t req, uint32_t in, uint32_t, uint32_t out, uint32_t out_len, uint32_t) override {
        uint32_t cmd = rd32(in) >> 24;
        switch (cmd) {
        case 0x8D: {                                  // UnencryptedRead: the disc header area only
            uint32_t len = rd32(in + 4);
            uint64_t off = (uint64_t)rd32(in + 8) << 2;
            if (off + len > 0x50000) return fail(0x00052100);
            zero(out, out_len);
            if (off < 0x100) fill(out, disc_boot().data() + off, std::min<size_t>(0x100 - off, len));
            return 1;
        }
        case 0xA4: return fail(0x00053100);           // ReportKey
        case 0xE0:                                    // RequestError
            wr32(out, error);
            error = 0;
            return 1;
        case 0x12:                                    // Inquiry
            zero(out, out_len);
            wr32(out, 0x00000002); wr32(out + 4, 0x20060526);
            return 1;
        case 0x70:                                    // ReadDiskID
            fill(out, disc_boot().data(), 0x20);
            return 1;
        case 0x71: {                                  // Read: length, offset >> 2
            uint32_t len = rd32(in + 4);
            uint64_t off = (uint64_t)rd32(in + 8) << 2;
            if (len > out_len) len = out_len;
            // TLS diagnostics: sample disc reads, gated behind WIIKIT_TLS_DIAG.
            static const bool tls_diag = std::getenv("WIIKIT_TLS_DIAG") != nullptr;
            const auto tls_begin = Clock::now();
            disc_read(off, host(out), len);
            if (tls_stability_diag) { ++tls_dvd_reads; tls_dvd_bytes += len; }
            if (tls_diag) {
                const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - tls_begin).count();
                static uint64_t reads = 0;
                ++reads;
                if (elapsed >= 20 || reads % 128 == 1)
                    rt_log("tlsdiag: dvd read #%llu offset=%llX bytes=%u elapsed_ms=%lld",
                           (unsigned long long)reads, (unsigned long long)off,
                           len, (long long)elapsed);
            }
            return 1;
        }
        case 0x7A: case 0x95: case 0x96:              // cover, status, control registers
            wr32(out, 0);
            return 1;
        case 0x88:                                    // GetCoverStatus: disc in, cover closed
            wr32(out, 2);
            return 1;
        case 0x86: case 0x8E: case 0xAB: case 0xE3: case 0xE4: case 0xDB:
            return 1;                                 // cover irq, DVD video, seek, stop, audio, status
        }
        rt_log("ios: /dev/di command %02X unknown", cmd);
        return 2;
    }
    int32_t ioctlv(uint32_t req, std::vector<Vec>& in, std::vector<Vec>& io, uint32_t addr) override {
        if (req == 0x8B && !io.empty()) {             // OpenPartition: the partition is already open
            fill(io[0].addr, g_tmd.data(), std::min<size_t>(g_tmd.size(), io[0].size));
            if (io.size() > 1) wr32(io[1].addr, 0);
            return 1;
        }
        return Device::ioctlv(req, in, io, addr);
    }
};

// /dev/fs and the files it opens
std::string host_path(const std::string& guest) { return g_nand + guest; }

struct NandFile : Device {
    FILE* f = nullptr;
    uint32_t mode = 0;
    int32_t open(uint32_t m) override {
        mode = m;
        std::string p = host_path(name);
        std::error_code path_ec;
        const bool exists = fs::is_regular_file(p, path_ec);
        if (!exists) {
            rt_log("tlssave: OPEN path unavailable guest=%s mode=%u host=%s ec=%d",
                   name.c_str(), m, p.c_str(), path_ec.value());
            return path_ec ? FS_EINVAL : FS_ENOENT;
        }
        errno = 0;
        f = std::fopen(p.c_str(), (m & 2) ? "r+b" : "rb");
        if (!f) {
            const int open_errno = errno;
            rt_log("tlssave: OPEN FAILED guest=%s mode=%u errno=%d (%s)",
                   name.c_str(), m, open_errno, std::strerror(open_errno));
            // A host resource/sharing failure is not a missing save file.
            return open_errno == ENOENT ? FS_ENOENT : FS_EINVAL;
        }
        if (name.find("/title/") == 0) rt_log("tlssave: OPEN OK guest=%s mode=%u", name.c_str(), m);
        return 0;
    }
    void close() override { if (f) std::fclose(f); f = nullptr; }
    int32_t read(uint32_t buf, uint32_t len) override {
        errno = 0;
        int32_t n = (int32_t)std::fread(host(buf), 1, len, f);
        if (name.find("/title/") == 0 && (n != (int32_t)len || std::ferror(f)))
            rt_log("tlssave: READ guest=%s requested=%u got=%d eof=%d err=%d errno=%d",
                   name.c_str(), len, n, std::feof(f), std::ferror(f), errno);
        return n;
    }
    int32_t write(uint32_t buf, uint32_t len) override {
        errno = 0;
        int32_t n = (int32_t)std::fwrite(host(buf), 1, len, f);
        int flush = std::fflush(f);
        if (name.find("/title/") == 0)
            rt_log("tlssave: WRITE guest=%s requested=%u wrote=%d flush=%d errno=%d",
                   name.c_str(), len, n, flush, errno);
        if (n != (int32_t)len || flush != 0) return FS_EINVAL;
        return n;
    }
    int32_t seek(int32_t off, uint32_t whence) override {
        if (std::fseek(f, off, whence == 0 ? SEEK_SET : whence == 1 ? SEEK_CUR : SEEK_END)) return FS_EINVAL;
        return (int32_t)std::ftell(f);
    }
    int32_t ioctl(uint32_t req, uint32_t in, uint32_t in_len, uint32_t out, uint32_t out_len, uint32_t a) override {
        if (req == 0x0B) {                            // GetFileStats: size, position
            long pos = std::ftell(f);
            std::fseek(f, 0, SEEK_END);
            long size = std::ftell(f);
            std::fseek(f, pos, SEEK_SET);
            wr32(out, (uint32_t)size);
            wr32(out + 4, (uint32_t)pos);
            return 0;
        }
        return Device::ioctl(req, in, in_len, out, out_len, a);
    }
};

struct FS : Device {
    // the attribute block of CreateDir/CreateFile/SetAttr: owner, group, path at +6
    static std::string path_at(uint32_t a) { return guest_cstr(a, 64); }
    int32_t ioctl(uint32_t req, uint32_t in, uint32_t in_len, uint32_t out, uint32_t out_len, uint32_t a) override {
        switch (req) {
        case 0x01: return 0;                          // Format
        case 0x02:                                    // GetStats
            zero(out, out_len);
            wr32(out, 0x4000); wr32(out + 4, 0x5DEC); wr32(out + 8, 0x1DD4); wr32(out + 0x14, 0x146B);
            return 0;
        case 0x03: case 0x09: {                       // CreateDir, CreateFile
            std::string p = host_path(guest_cstr(in + 6, 64));
            if (fs::exists(p)) return FS_EEXIST;
            if (!fs::exists(fs::path(p).parent_path())) return FS_ENOENT;
            std::error_code ec;
            if (req == 0x03) {
                fs::create_directory(p, ec);
                if (ec) {
                    rt_log("tlssave: MKDIR FAILED host=%s code=%d", p.c_str(), ec.value());
                    return FS_EINVAL;
                }
            } else {
                errno = 0;
                FILE* created = std::fopen(p.c_str(), "wb");
                if (!created) {
                    rt_log("tlssave: CREATE FAILED host=%s errno=%d (%s)",
                           p.c_str(), errno, std::strerror(errno));
                    return FS_EINVAL;
                }
                std::fclose(created);
            }
            if (p.find("/title/") != std::string::npos || p.find("\\title\\") != std::string::npos)
                rt_log("tlssave: CREATE OK host=%s", p.c_str());
            return 0;
        }
        case 0x05: return 0;                          // SetAttr
        case 0x06: {                                  // GetAttr: in = path; out = the block
            std::string g = path_at(in), p = host_path(g);
            if (!fs::exists(p)) return FS_ENOENT;
            zero(out, out_len);
            wr32(out, 0x1000); st16(out + 4, 1);
            fill(out + 6, g.c_str(), std::min<size_t>(g.size(), 63));
            st8(out + 0x46, 3); st8(out + 0x47, 3); st8(out + 0x48, 1);
            return 0;
        }
        case 0x07: {                                  // Delete
            std::string p = host_path(path_at(in));
            if (!fs::exists(p)) return FS_ENOENT;
            std::error_code ec;
            fs::remove_all(p, ec);
            if (ec) {
                rt_log("tlssave: DELETE FAILED host=%s code=%d", p.c_str(), ec.value());
                return FS_EINVAL;
            }
            rt_log("tlssave: DELETE OK host=%s", p.c_str());
            return 0;
        }
        case 0x08: {                                  // Rename: two 64-byte paths
            const std::string from = host_path(path_at(in));
            const std::string to = host_path(path_at(in + 64));
            // Never delete the existing destination before replacement.
            // The game saves to /tmp/sys/savedata.dat, then renames it over
            // /title/.../data/savedata.dat. Deleting first creates a data-loss
            // window if the subsequent rename fails (sharing violation, etc.).
            if (from == to) {
                rt_log("tlssave: RENAME rejected identical paths=%s", from.c_str());
                return FS_EINVAL;
            }
            std::error_code ec;
            if (!fs::exists(from, ec)) {
                rt_log("tlssave: RENAME source missing/inaccessible from=%s ec=%d",
                       from.c_str(), ec.value());
                return ec ? FS_EINVAL : FS_ENOENT;
            }
#if defined(_WIN32)
            // Use a single same-volume Windows replacement operation instead
            // of delete-then-rename. Do NOT set MOVEFILE_COPY_ALLOWED: a
            // cross-volume copy/delete is not an atomic replacement.
            const std::wstring from_w = fs::u8path(from).wstring();
            const std::wstring to_w = fs::u8path(to).wstring();
            if (!MoveFileExW(from_w.c_str(), to_w.c_str(),
                             MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
                const unsigned long winerr = GetLastError();
                rt_log("tlssave: RENAME FAILED from=%s to=%s winerr=%lu source_kept=%d target_kept=%d",
                       from.c_str(), to.c_str(), winerr,
                       fs::exists(from) ? 1 : 0, fs::exists(to) ? 1 : 0);
                return FS_EINVAL;
            }
#else
            // std::filesystem::rename replaces an existing non-directory
            // destination on POSIX without first removing it.
            fs::rename(from, to, ec);
            if (ec) {
                rt_log("tlssave: RENAME FAILED from=%s to=%s ec=%d",
                       from.c_str(), to.c_str(), ec.value());
                return FS_EINVAL;
            }
#endif
            rt_log("tlssave: RENAME OK from=%s to=%s", from.c_str(), to.c_str());
            return 0;
        }
        case 0x0D: return 0;                          // Shutdown
        }
        return Device::ioctl(req, in, in_len, out, out_len, a);
    }
    int32_t ioctlv(uint32_t req, std::vector<Vec>& in, std::vector<Vec>& io, uint32_t a) override {
        if (req == 0x04 && !in.empty()) {             // ReadDir: count, or names
            std::string p = host_path(guest_cstr(in[0].addr, 64));
            // on a file, "invalid": the SDK's NANDGetType reads a directory
            // so, to tell a file from a directory from nothing
            if (fs::is_regular_file(p)) return FS_EINVAL;
            if (!fs::is_directory(p)) return FS_ENOENT;
            std::vector<std::string> names;
            for (auto& e : fs::directory_iterator(p)) names.push_back(e.path().filename().string());
            if (in.size() == 1) {                     // count only
                wr32(io[0].addr, (uint32_t)names.size());
                return 0;
            }
            uint32_t max = rd32(in[1].addr), n = 0, o = io[0].addr;
            for (auto& nm : names) {
                if (n == max) break;
                fill(o, nm.c_str(), nm.size() + 1);
                o += (uint32_t)nm.size() + 1;
                ++n;
            }
            wr32(io[1].addr, n);
            return 0;
        }
        if (req == 0x0C && !in.empty()) {             // GetUsage: blocks, inodes
            wr32(io[0].addr, 0);
            wr32(io[1].addr, 1);
            return 0;
        }
        return Device::ioctlv(req, in, io, a);
    }
};

// /dev/es: the title's identity, its ticket and TMD
struct ES : Device {
    int32_t ioctlv(uint32_t req, std::vector<Vec>& in, std::vector<Vec>& io, uint32_t a) override {
        switch (req) {
        case 0x07:                                    // GetDeviceID
            wr32(io[0].addr, 0x0403AC68);
            return 0;
        case 0x0E: case 0x0C:                         // Get(Owned)TitleCount
            wr32(io[0].addr, 1);
            return 0;
        case 0x0F: case 0x0D:                         // Get(Owned)Titles
            wr64(io[0].addr, g_title);
            return 0;
        case 0x12:                                    // GetTicketViewCount
            wr32(io[0].addr, 1);
            return 0;
        case 0x13: case 0x1B:                         // GetTicketViews, DIGetTicketView
            zero(io[0].addr, 0xD8);
            fill(io[0].addr + 4, g_ticket.data() + 0x1D0, 0xD4);
            return 0;
        case 0x1D: {                                  // GetTitleDir
            char buf[32];
            std::snprintf(buf, sizeof buf, "/title/%08x/%08x/data", (uint32_t)(ld64(in[0].addr) >> 32),
                          (uint32_t)ld64(in[0].addr));
            fill(io[0].addr, buf, std::strlen(buf) + 1);
            return 0;
        }
        case 0x20:                                    // GetTitleID
            wr64(io[0].addr, g_title);
            return 0;
        case 0x16:                                    // GetConsumption: no limits
            if (io.size() > 1) wr32(io[1].addr, 0);
            return 0;
        case 0x2E:                                    // GetBoot2Version
            wr32(io[0].addr, 4);
            return 0;
        case 0x34: case 0x39:                         // Get(Stored/DI)TMDSize
            wr32(io[0].addr, (uint32_t)g_tmd.size());
            return 0;
        case 0x35: case 0x3A:                         // Get(Stored/DI)TMD
            fill(io[0].addr, g_tmd.data(), std::min<size_t>(g_tmd.size(), io[0].size));
            return 0;
        case 0x08: case 0x25:                         // LaunchTitle
            rt_log("ios: the game launches another title: leaving");
            std::fflush(stdout);
            std::_Exit(0);
        }
        Device::ioctlv(req, in, io, a);
        return ES_EINVAL;
    }
};

// /dev/stm: power and reset events
uint32_t g_eventhook = 0;                             // the pending event-hook request
struct STMImmediate : Device {
    int32_t ioctl(uint32_t req, uint32_t, uint32_t, uint32_t out, uint32_t out_len, uint32_t) override {
        if (req == 0x3002 && g_eventhook) {           // release the event hook
            wr32(g_eventhook + 4, 0);
            reply(g_eventhook, 0);
            g_eventhook = 0;
        }
        if (out && out_len) zero(out, out_len);
        return 0;                                     // VI dimming, LEDs, idle mode...: accepted
    }
};
struct STMEventHook : Device {
    int32_t ioctl(uint32_t req, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t addr) override {
        if (req != 0x1000) return IPC_EINVAL;
        g_eventhook = addr;                           // answered on reset/power, or on release
        return PENDING;
    }
};

// /dev/usb/hid: USB devices of the HID class (keyboards), version 4. There
// is always the device, never a keyboard on it: the first GetDeviceChange
// answers at once with an empty list, the next waits for a change that never
// comes, until Shutdown releases it.
struct USBHID : Device {
    bool listed = false;
    uint32_t waiting = 0;                             // the pending GetDeviceChange
    int32_t ioctl(uint32_t req, uint32_t in, uint32_t in_len, uint32_t out, uint32_t out_len, uint32_t addr) override {
        switch (req) {
        case 0:                                       // GetDeviceChange: the attached devices, -1 ended
            if (!listed) {
                listed = true;
                if (out && out_len >= 4) wr32(out, 0xFFFFFFFFu);
                return 0;
            }
            waiting = addr;
            return PENDING;
        case 6: return 0x40001;                       // GetVersion: 4.1
        case 7: return 0;                             // CancelInterrupt: none can be pending
        case 8:                                       // Shutdown
            if (waiting) { reply(waiting, -1); waiting = 0; }
            return 0;
        }
        return Device::ioctl(req, in, in_len, out, out_len, addr);
    }
};

std::unique_ptr<Device> make_device(const std::string& path) {
    std::unique_ptr<Device> d;
    if (path == "/dev/di") d = std::make_unique<DI>();
    else if (path == "/dev/fs") d = std::make_unique<FS>();
    else if (path == "/dev/es") d = std::make_unique<ES>();
    else if (path == "/dev/stm/immediate") d = std::make_unique<STMImmediate>();
    else if (path == "/dev/stm/eventhook") d = std::make_unique<STMEventHook>();
    else if (path == "/dev/usb/hid") d = std::make_unique<USBHID>();
    else if (!path.empty() && path[0] == '/' && path.rfind("/dev/", 0) != 0) d = std::make_unique<NandFile>();
    if (d) d->name = path;
    return d;
}

// Increased headroom for long-running games; log the allocation count below.
// The original fixed 32-entry table returned -5 on exhaustion with no error log.
std::unique_ptr<Device> g_fds[128];

// TLS save lifecycle instrumentation (diagnostics only; no behavioral changes).
uint64_t g_tls_fd_opens = 0;
uint64_t g_tls_fd_closes = 0;
unsigned g_tls_fd_peak = 0;
unsigned tls_active_fds() {
    unsigned count = 0;
    for (const auto& entry : g_fds) if (entry) ++count;
    return count;
}

void tls_fd_log_open(const std::string& path, int fd) {
    ++g_tls_fd_opens;
    const unsigned active = tls_active_fds();
    const bool new_peak = active > g_tls_fd_peak;
    if (new_peak) g_tls_fd_peak = active;
    const bool save = path.find("/title/00010000/534c5345/data/") == 0;
    if (save || (new_peak && active >= 16) || g_tls_fd_opens % 128 == 0)
        rt_log("tlsfd: OPEN guest=%s fd=%d active=%u peak=%u opens=%llu closes=%llu",
               path.c_str(), fd, active, g_tls_fd_peak,
               (unsigned long long)g_tls_fd_opens, (unsigned long long)g_tls_fd_closes);
}

void tls_fd_log_close(const std::string& path, uint32_t fd) {
    ++g_tls_fd_closes;
    const bool save = path.find("/title/00010000/534c5345/data/") == 0;
    if (save || g_tls_fd_closes % 128 == 0)
        rt_log("tlsfd: CLOSE guest=%s fd=%u active=%u peak=%u opens=%llu closes=%llu",
               path.c_str(), fd, tls_active_fds(), g_tls_fd_peak,
               (unsigned long long)g_tls_fd_opens, (unsigned long long)g_tls_fd_closes);
}

// ---- requests ---------------------------------------------------------------------------------
void reply(uint32_t addr, int32_t result) {
    uint32_t cmd = rd32(addr);
    wr32(addr, 8);
    wr32(addr + 4, (uint32_t)result);
    wr32(addr + 8, cmd);
    const auto tls_reply_queued_at = Clock::now();
    replies.push_back({addr, tls_reply_queued_at + kReplyLatency, tls_reply_queued_at});
    if (tls_stability_diag) { ++tls_ipc_replied; if (result < 0) ++tls_ipc_errors; }
}

int32_t execute(uint32_t addr) {
    uint32_t cmd = rd32(addr), fd = rd32(addr + 8);
    uint32_t a0 = rd32(addr + 0x0C), a1 = rd32(addr + 0x10), a2 = rd32(addr + 0x14), a3 = rd32(addr + 0x18),
             a4 = rd32(addr + 0x1C);
    if (cmd == 1) {                                   // open(path, mode)
        std::string path = guest_cstr(virt(a0), 64);
        auto d = make_device(path);
        if (!d) {
            rt_log("ios: open %s: no such device", path.c_str());
            return IPC_ENOENT;
        }
        int32_t r = d->open(a1);
        if (r < 0) {
            rt_log("tlssave: IOS OPEN FAILED guest=%s mode=%u rc=%d", path.c_str(), a1, r);
            return r;
        }
        for (int i = 0; i < 128; ++i)
            if (!g_fds[i]) {
                g_fds[i] = std::move(d);
                tls_fd_log_open(path, i);
                if (g_mmio_log) rt_log("ios: open %s -> fd %d", path.c_str(), i);
                if (i >= 24) rt_log("tlssave: HIGH FD guest=%s allocated=%d", path.c_str(), i);
                return i;
            }
        rt_log("tlssave: FD TABLE EXHAUSTED guest=%s active=%u peak=%u opens=%llu closes=%llu",
               path.c_str(), tls_active_fds(), g_tls_fd_peak,
               (unsigned long long)g_tls_fd_opens, (unsigned long long)g_tls_fd_closes);
        d->close();
        return -5;                                    // too many open
    }
    if (fd >= 128 || !g_fds[fd]) {
        rt_log("tlssave: BAD FD cmd=%u fd=%u", cmd, fd);
        return IPC_EINVAL;
    }
    Device& d = *g_fds[fd];
    switch (cmd) {
    case 2: {
        const std::string closed_path = d.name;
        d.close();
        g_fds[fd].reset();
        tls_fd_log_close(closed_path, fd);
        return 0;
    }
    case 3: return d.read(virt(a0), a1);
    case 4: return d.write(virt(a0), a1);
    case 5: return d.seek((int32_t)a0, a1);
    case 6: {                                     // --mmio-log: each call, its input as text, its result
        int32_t r = d.ioctl(a0, a1 ? virt(a1) : 0, a2, a3 ? virt(a3) : 0, a4, addr);
        if (g_mmio_log) rt_log("ios: fd %u ioctl %X in %s -> %d", fd, a0, a1 ? guest_cstr(virt(a1), 64).c_str() : "", r);
        if (r < 0 && d.name == "/dev/fs") rt_log("tlssave: FS IOCTL FAILED req=%X rc=%d", a0, r);
        return r;
    }
    case 7: {
        std::vector<Vec> in, io;
        uint32_t vec = virt(a3);
        for (uint32_t i = 0; i < a1 + a2; ++i) {
            uint32_t p = rd32(vec + 8 * i), n = rd32(vec + 8 * i + 4);
            (i < a1 ? in : io).push_back({p ? virt(p) : 0, n});
        }
        int32_t r = d.ioctlv(a0, in, io, addr);
        if (g_mmio_log) rt_log("ios: fd %u ioctlv %X (%zu in) %s -> %d", fd, a0, in.size(),
                               !in.empty() && in[0].addr ? guest_cstr(in[0].addr, 64).c_str() : "", r);
        if (r < 0 && d.name == "/dev/fs") rt_log("tlssave: FS IOCTLV FAILED req=%X rc=%d", a0, r);
        return r;
    }
    }
    rt_log("ios: command %u unknown", cmd);
    return IPC_EINVAL;
}

bool ready() { return !ctrl.y1 && !ctrl.y2 && !(irq_flags & IRQ_IPC); }

void update() {
    tls_ipc_report();
    if (!requests.empty() && ready()) {
        uint32_t addr = virt(requests.front());
        requests.pop_front();
        const auto tls_execute_begin = Clock::now();
        if (tls_stability_diag) ++tls_ipc_executed;
        ctrl.y2 = true;                               // acknowledge
        ctrl.x1 = false;
        update_irq();
        int32_t r = execute(addr);
        if (tls_stability_diag) {
            const auto us = tls_sync_us(Clock::now() - tls_execute_begin);
            tls_sync_max_exec_us = std::max(tls_sync_max_exec_us, us);
            if (us >= 20000 && ++tls_sync_slow_exec <= 30)
                rt_log("tlsv061: slow_execute addr=%08X duration_us=%llu result=%d", addr,
                       (unsigned long long)us, r);
        }
        if (r != PENDING) reply(addr, r);
        return;
    }
    if (!replies.empty() && ready() && Clock::now() >= replies.front().due) {
        const Reply tls_reply = replies.front();
        const auto tls_delivery_at = Clock::now();
        arm_msg = tls_reply.addr & 0x7FFFFFFFu; // physical
        replies.pop_front();
        if (tls_stability_diag) {
            const auto overdue = tls_sync_us(tls_delivery_at - tls_reply.due);
            tls_sync_max_reply_late_us = std::max(tls_sync_max_reply_late_us, overdue);
            auto it = tls_submit_time.find(tls_reply.addr);
            if (it != tls_submit_time.end()) {
                const auto elapsed = tls_sync_us(tls_delivery_at - it->second);
                tls_sync_completed++;
                tls_sync_sum_e2e_us += elapsed;
                tls_sync_max_e2e_us = std::max(tls_sync_max_e2e_us, elapsed);
                if (elapsed >= 20000) tls_sync_over20ms++;
                if (elapsed >= 100000) tls_sync_over100ms++;
                if (elapsed >= 100000 && tls_sync_over100ms <= 25)
                    rt_log("tlsv061: slow_delivery addr=%08X e2e_us=%llu reply_late_us=%llu pending=%zu",
                           tls_reply.addr, (unsigned long long)elapsed,
                           (unsigned long long)overdue, tls_submit_time.size());
                tls_submit_time.erase(it);
            } else tls_sync_orphan_deliveries++;
        }
        if (tls_stability_diag) ++tls_ipc_delivered;
        ctrl.y1 = true;
        update_irq();
    }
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

}  // namespace

void ios_ipc_write(uint32_t reg, uint32_t v) {
    switch (reg) {
    case 0: ppc_msg = v; break;
    case 1:
        ctrl.x1 = v & 1;
        ctrl.x2 = v >> 3 & 1;
        if (v >> 2 & 1) ctrl.y1 = false;
        if (v >> 1 & 1) ctrl.y2 = false;
        ctrl.iy1 = v >> 4 & 1;
        ctrl.iy2 = v >> 5 & 1;
        // the interrupt fires when Y1/Y2 is written with its enable set, even to clear it
        if (((v >> 2 & 1) && ctrl.iy1) || ((v >> 1 & 1) && ctrl.iy2)) irq_flags |= IRQ_IPC;
        if (ctrl.x1) {
            requests.push_back(ppc_msg);
            if (tls_stability_diag) {
                ++tls_ipc_submitted;
                tls_submit_time[virt(ppc_msg)] = Clock::now();
                tls_sync_max_queue_depth = std::max<uint64_t>(tls_sync_max_queue_depth, requests.size());
            }
        }
        update();
        break;
    case 2: arm_msg = v; break;
    }
    os_raise();
}

uint32_t ios_ipc_read(uint32_t reg) {
    switch (reg) {
    case 0: return ppc_msg;
    case 1: return ctrl.ppc();
    case 2: return arm_msg;
    }
    return 0;
}

void ios_idle() {
    auto now = Clock::now();
    for (Reply& r : replies) r.due = std::min(r.due, now);
    update();
}

Clock::time_point ios_tick() {
    update();
    return replies.empty() ? Clock::time_point::max() : replies.front().due;
}

void ios_irq_flag_clear(uint32_t v) {
    irq_flags &= ~v;
    update();
}
void ios_irq_mask_write(uint32_t v) { irq_mask = v; }
uint32_t ios_irq_flags() { return irq_flags; }
uint32_t ios_irq_mask() { return irq_mask; }

void ios_init(const char* extract_dir, const char* nand_root) {
    std::string root = extract_dir;
    g_ticket = slurp(root + "/ticket.bin");
    g_tmd = slurp(root + "/tmd.bin");
    if (g_ticket.size() < 0x2A4 || g_tmd.size() < 0x1E4)
        rt_die("%s needs ticket.bin and tmd.bin (python -m wiikit.disc GAME --extract)", extract_dir);
    for (int i = 0; i < 8; ++i) g_title = g_title << 8 | g_ticket[0x1DC + i];
    g_nand = nand_root;
    char data[64];
    std::snprintf(data, sizeof data, "/title/%08x/%08x/data", (uint32_t)(g_title >> 32), (uint32_t)g_title);
    // /tmp is empty at every title's start: IOS clears it when it launches
    // one. Games keep copies of disc files there for one run, and a copy
    // left by the last run is not one they expect to find.
    std::error_code ec;
    if (!g_nand.empty()) fs::remove_all(g_nand + "/tmp", ec);
    for (const char* d : {"/shared2/sys", "/tmp", "/sys"}) fs::create_directories(g_nand + d);
    fs::create_directories(g_nand + data);
}
