#include "ps2_iopx.h"
#include "ps2_audio.h"
#include "ps2x/iop/iop_subsystem.h"

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cctype>
#include <cstdarg>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

extern "C" {
extern uint8_t *ps2_ram;
void ps2_log(const char *fmt, ...);
int64_t ps2_vfs_stat(const char *path);
int64_t ps2_vfs_read_path(const char *path, uint64_t pos, uint32_t len, void *dst);
}

using namespace ps2x::iop;

namespace
{
    constexpr uint32_t kEeRamMask = 0x01FFFFFFu;
    constexpr uint32_t kEeRamSize = 0x02000000u;
    constexpr uint32_t kSysmemUnit = 256u;
    constexpr uint64_t kEeCyclesPerIopCycle = 8u;
    const char *const kPhysicalModules[] = {"LIBSD", "SDRDRV", "SG2IOPM0"};

    bool eeRange(uint32_t address, size_t size, uint32_t &offset)
    {
        offset = address & kEeRamMask;
        return size <= kEeRamSize - offset;
    }

    std::string moduleName(const char *path)
    {
        std::string s(path ? path : "");
        const size_t slash = s.find_last_of("\\/:");
        if (slash != std::string::npos)
            s.erase(0, slash + 1u);
        const size_t dot = s.find_first_of(".;");
        if (dot != std::string::npos)
            s.resize(dot);
        std::transform(s.begin(), s.end(), s.begin(),
                       [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
        return s;
    }

    class RuntimeHost final : public IopHost
    {
    public:
        bool readGuest(uint32_t address, void *destination, size_t size) const override
        {
            uint32_t offset;
            if (!eeRange(address, size, offset))
                return false;
            std::memcpy(destination, ps2_ram + offset, size);
            return true;
        }
        bool writeGuest(uint32_t address, const void *source, size_t size) override
        {
            uint32_t offset;
            if (!eeRange(address, size, offset))
                return false;
            std::memcpy(ps2_ram + offset, source, size);
            return true;
        }
        bool zeroGuest(uint32_t address, size_t size) override
        {
            uint32_t offset;
            if (!eeRange(address, size, offset))
                return false;
            std::memset(ps2_ram + offset, 0, size);
            return true;
        }
        bool normalizeGuestAddress(uint32_t address, uint32_t &normalized) const override
        {
            normalized = address & kEeRamMask;
            return true;
        }
        uint32_t allocateIopHandle(IopHandleKind) override { return ++m_handles; }
        uint32_t allocateGuest(uint32_t, uint32_t) override { return 0u; }
        void freeGuest(uint32_t) override {}
        void audioCommand(uint32_t, uint32_t, GuestBuffer, GuestBuffer) override {}
        void audioOutput(const int16_t *samples, size_t frames) override
        {
            for (size_t i = 0; i < frames; i++)
                m_audibleFrames += samples[2u * i] != 0 || samples[2u * i + 1u] != 0;
            m_audioFrames += frames;
            ps2_audio_iop_push(samples, static_cast<uint32_t>(frames));
        }
        std::string hostPath(HostPathKind) const override { return {}; }
        std::string translateGuestPath(std::string_view path) const override { return std::string(path); }
        uint64_t openHostFile(std::string_view path) override
        {
            const std::string p(path);
            const int64_t size = ps2_vfs_stat(p.c_str());
            if (size < 0)
                return 0u;
            m_files[++m_nextFile] = {p, static_cast<uint64_t>(size)};
            return m_nextFile;
        }
        bool hostFileSize(uint64_t handle, uint64_t &size) const override
        {
            const auto f = m_files.find(handle);
            if (f == m_files.end())
                return false;
            size = f->second.size;
            return true;
        }
        bool readHostFile(uint64_t handle, uint64_t offset, void *destination, size_t size,
                          size_t &bytesRead) override
        {
            const auto f = m_files.find(handle);
            if (f == m_files.end() || size > UINT32_MAX)
                return false;
            const int64_t got = ps2_vfs_read_path(f->second.path.c_str(), offset,
                                                  static_cast<uint32_t>(size), destination);
            if (got < 0)
                return false;
            bytesRead = static_cast<size_t>(got);
            return true;
        }
        void closeHostFile(uint64_t handle) override { m_files.erase(handle); }
        int32_t memoryCard(const MemoryCardRequest &) override { return -1; }
        bool hasGuestFunction(uint32_t) const override { return false; }
        bool invokeGuestFunction(uint64_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t,
                                 uint32_t *) override
        {
            return false;
        }
        bool sendSifCommand(uint32_t commandId, const void *, size_t packetSize) override
        {
            if (m_sifCommands++ < 8u)
                ps2_log("iopx: IOP->EE SIF command %08X (%zu bytes) not delivered", commandId, packetSize);
            return true;
        }
        void log(LogLevel level, std::string_view message) override
        {
            static const char *const names[] = {"debug", "info", "warn", "error"};
            if (level == LogLevel::Debug)
                return;
            ps2_log("iopx[%s]: %.*s", names[static_cast<int>(level)], static_cast<int>(message.size()),
                    message.data());
        }

        uint64_t audioFrames() const { return m_audioFrames; }
        uint64_t audibleFrames() const { return m_audibleFrames; }

    private:
        struct OpenFile
        {
            std::string path;
            uint64_t size = 0;
        };
        uint32_t m_handles = 0;
        std::map<uint64_t, OpenFile> m_files;
        uint64_t m_nextFile = 0;
        uint64_t m_sifCommands = 0;
        uint64_t m_audioFrames = 0;
        uint64_t m_audibleFrames = 0;
    };

    struct Iopx
    {
        RuntimeHost host;
        IopSubsystem iop{host};
        uint64_t calls = 0;
        uint64_t token = 0;
        uint64_t eeClock = 0;
        std::vector<std::string> loaded;
    };

    std::unique_ptr<Iopx> g_iopx;
    std::recursive_mutex g_lock;

    struct IopClock
    {
        std::mutex mutex;
        std::condition_variable wake;
        std::thread thread;
        uint64_t owed = 0;
        bool running = false;
    };

    IopClock &g_clock = *new IopClock;

    Iopx &iopx()
    {
        if (!g_iopx)
            g_iopx = std::make_unique<Iopx>();
        return *g_iopx;
    }

    uint32_t sysmemSize(uint32_t size)
    {
        return size > UINT32_MAX - (kSysmemUnit - 1u) ? 0u : (size + kSysmemUnit - 1u) & ~(kSysmemUnit - 1u);
    }
}

extern "C" {

uint8_t *ps2_iopx_init(void)
{
    const std::lock_guard<std::recursive_mutex> hold(g_lock);
    return iopx().iop.ramData();
}

void ps2_iopx_reset(void)
{
    const std::lock_guard<std::recursive_mutex> hold(g_lock);
    Iopx &x = iopx();
    x.iop.reset();
    x.calls = 0;
    x.eeClock = 0;
    x.loaded.clear();
}

uint8_t *ps2_iopx_ram(void) { return iopx().iop.ramData(); }

uint32_t ps2_iopx_alloc(uint32_t mode, uint32_t size, uint32_t address)
{
    const std::lock_guard<std::recursive_mutex> hold(g_lock);
    const uint32_t rounded = sysmemSize(size);
    if (!size || !rounded || mode > PS2_IOPX_ALLOC_ADDR)
        return 0u;
    if (mode == PS2_IOPX_ALLOC_ADDR)
        return iopx().iop.allocateMemoryAt(address, rounded);
    return iopx().iop.allocateMemory(rounded, kSysmemUnit);
}

int ps2_iopx_free(uint32_t address)
{
    const std::lock_guard<std::recursive_mutex> hold(g_lock);
    return iopx().iop.freeMemory(address) ? 0 : -1;
}

uint32_t ps2_iopx_max_free(void)
{
    const std::lock_guard<std::recursive_mutex> hold(g_lock);
    return iopx().iop.maxFreeMemory();
}

uint32_t ps2_iopx_total_free(void)
{
    const std::lock_guard<std::recursive_mutex> hold(g_lock);
    return iopx().iop.totalFreeMemory();
}

int ps2_iopx_read(uint32_t iop_addr, void *dst, uint32_t size)
{
    const std::lock_guard<std::recursive_mutex> hold(g_lock);
    return iopx().iop.readMemory(iop_addr, dst, size) ? 0 : -1;
}

int ps2_iopx_write(uint32_t iop_addr, const void *src, uint32_t size)
{
    const std::lock_guard<std::recursive_mutex> hold(g_lock);
    return iopx().iop.writeMemory(iop_addr, src, size) ? 0 : -1;
}

int ps2_iopx_wants(const char *module_path)
{
    const std::string name = moduleName(module_path);
    for (const char *m : kPhysicalModules)
        if (name == m)
            return 1;
    return 0;
}

int ps2_iopx_load(const char *module_path)
{
    const std::lock_guard<std::recursive_mutex> hold(g_lock);
    Iopx &x = iopx();
    const ModuleLoadResult r = x.iop.loadModule(module_path ? module_path : "");
    ps2_log("iopx: load '%s' -> id %d, start %d", module_path ? module_path : "", r.moduleId, r.startResult);
    if (r.moduleId > 0)
        x.loaded.push_back(moduleName(module_path));
    return r.moduleId;
}

int ps2_iopx_serves(uint32_t sid)
{
    const std::lock_guard<std::recursive_mutex> hold(g_lock);
    return iopx().iop.canBindRpc(sid) ? 1 : 0;
}

int ps2_iopx_call(uint32_t sid, uint32_t fno, uint32_t mode, uint32_t send, uint32_t ssize, uint32_t recv,
                  uint32_t rsize)
{
    const std::lock_guard<std::recursive_mutex> hold(g_lock);
    Iopx &x = iopx();
    RpcRequest rq;
    rq.callToken = ++x.token;
    rq.sid = sid;
    rq.function = fno;
    rq.mode = mode;
    rq.send = {send, ssize};
    rq.receive = {recv, rsize};
    const RpcResult r = x.iop.handleRpc(rq);
    if (!r.handled)
        return -1;
    x.calls++;
    return 0;
}

void ps2_iopx_advance(uint64_t ee_cycles)
{
    const std::lock_guard<std::recursive_mutex> hold(g_lock);
    Iopx &x = iopx();
    x.eeClock += ee_cycles;
    const uint64_t target = x.eeClock / kEeCyclesPerIopCycle;
    const uint64_t now = x.iop.cycles();
    if (target > now)
        x.iop.runEeCycles((target - now) * kEeCyclesPerIopCycle);
}

void ps2_iopx_run(uint64_t ee_cycles)
{
    const std::lock_guard<std::recursive_mutex> hold(g_lock);
    iopx().iop.runEeCycles(ee_cycles);
}

void ps2_iopx_clock_start(void)
{
    const std::lock_guard<std::mutex> hold(g_clock.mutex);
    if (g_clock.running)
        return;
    g_clock.running = true;
    g_clock.owed = 0;
    g_clock.thread = std::thread([] {
        std::unique_lock<std::mutex> wait(g_clock.mutex);
        for (;;)
        {
            g_clock.wake.wait(wait, [] { return g_clock.owed || !g_clock.running; });
            if (!g_clock.running)
                return;
            const uint64_t owed = g_clock.owed;
            g_clock.owed = 0;
            wait.unlock();
            ps2_iopx_advance(owed);
            wait.lock();
        }
    });
}

void ps2_iopx_clock_tick(uint64_t ee_cycles)
{
    {
        const std::lock_guard<std::mutex> hold(g_clock.mutex);
        if (!g_clock.running)
            return;
        g_clock.owed += ee_cycles;
    }
    g_clock.wake.notify_one();
}

void ps2_iopx_clock_stop(void)
{
    {
        const std::lock_guard<std::mutex> hold(g_clock.mutex);
        if (!g_clock.running)
            return;
        g_clock.running = false;
    }
    g_clock.wake.notify_one();
    g_clock.thread.join();
    const std::lock_guard<std::mutex> hold(g_clock.mutex);
    if (g_clock.owed)
    {
        const uint64_t owed = g_clock.owed;
        g_clock.owed = 0;
        ps2_iopx_advance(owed);
    }
}

uint64_t ps2_iopx_cycles(void)
{
    const std::lock_guard<std::recursive_mutex> hold(g_lock);
    return iopx().iop.cycles();
}

ps2_iopx_audio_stats ps2_iopx_audio(void)
{
    const std::lock_guard<std::recursive_mutex> hold(g_lock);
    const Iopx &x = iopx();
    return {x.host.audioFrames(), x.host.audibleFrames()};
}

void ps2_iopx_report(void)
{
    const std::lock_guard<std::recursive_mutex> hold(g_lock);
    Iopx &x = iopx();
    const DebugSnapshot s = x.iop.debugSnapshot();
    std::string mods;
    for (const auto &m : x.loaded)
        mods += (mods.empty() ? "" : " ") + m;
    ps2_log("iopx: ps2xIOP ran %llu IOP cycles (%llu instructions); %u modules [%s], %u threads, %u RPC "
            "servers; %llu calls served; SPU2 %llu frames, %llu audible",
            static_cast<unsigned long long>(s.emulatorCycles),
            static_cast<unsigned long long>(s.emulatorInstructions), s.emulatorLoadedModules, mods.c_str(),
            s.emulatorThreads, s.emulatorRpcServers, static_cast<unsigned long long>(x.calls),
            static_cast<unsigned long long>(x.host.audioFrames()),
            static_cast<unsigned long long>(x.host.audibleFrames()));
    for (const auto &d : s.diagnostics)
        ps2_log("   iopx: %s", d.c_str());
}

}
