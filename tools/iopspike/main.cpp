#include "ps2x/iop/iop_subsystem.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

using namespace ps2x::iop;

namespace
{
    constexpr uint32_t kEeRamSize = 32u * 1024u * 1024u;

    class SpikeHost final : public IopHost
    {
    public:
        SpikeHost(std::string irxDir, std::string iso)
            : m_irxDir(std::move(irxDir)), m_iso(std::move(iso)), m_ee(kEeRamSize, 0u)
        {
        }

        bool readGuest(uint32_t address, void *destination, size_t size) const override
        {
            const uint32_t a = address & 0x1FFFFFFu;
            if (a + size > m_ee.size())
                return false;
            std::memcpy(destination, m_ee.data() + a, size);
            return true;
        }
        bool writeGuest(uint32_t address, const void *source, size_t size) override
        {
            const uint32_t a = address & 0x1FFFFFFu;
            if (a + size > m_ee.size())
                return false;
            std::memcpy(m_ee.data() + a, source, size);
            return true;
        }
        bool zeroGuest(uint32_t address, size_t size) override
        {
            const uint32_t a = address & 0x1FFFFFFu;
            if (a + size > m_ee.size())
                return false;
            std::memset(m_ee.data() + a, 0, size);
            return true;
        }
        bool normalizeGuestAddress(uint32_t address, uint32_t &normalized) const override
        {
            normalized = address & 0x1FFFFFFu;
            return true;
        }
        uint32_t allocateIopHandle(IopHandleKind) override { return ++m_handles; }
        uint32_t allocateGuest(uint32_t size, uint32_t alignment) override
        {
            uint32_t a = (m_eeBump + alignment - 1u) & ~(alignment - 1u);
            m_eeBump = a + size;
            return a;
        }
        void freeGuest(uint32_t) override {}

        void audioCommand(uint32_t sid, uint32_t function, GuestBuffer send, GuestBuffer receive) override
        {
            std::printf("host: audioCommand sid=%08X fn=%X send=%08X+%u recv=%08X+%u\n",
                        sid, function, send.address, send.size, receive.address, receive.size);
        }
        void audioOutput(const int16_t *samples, size_t frames) override
        {
            for (size_t i = 0; i < frames * 2u; i++)
                if (samples[i])
                    ++m_nonSilent;
            m_frames += frames;
        }

        std::string hostPath(HostPathKind kind) const override
        {
            if (kind == HostPathKind::CdImage)
                return m_iso;
            return {};
        }
        std::string translateGuestPath(std::string_view path) const override
        {
            std::string s(path);
            const size_t slash = s.find_last_of("\\/");
            std::string leaf = slash == std::string::npos ? s : s.substr(slash + 1u);
            const size_t semi = leaf.find(';');
            if (semi != std::string::npos)
                leaf.resize(semi);
            return m_irxDir + "/" + leaf;
        }
        uint64_t openHostFile(std::string_view path) override
        {
            FILE *fp = std::fopen(std::string(path).c_str(), "rb");
            if (!fp)
            {
                std::printf("host: open '%.*s' FAILED\n", (int)path.size(), path.data());
                return 0;
            }
            m_files[++m_nextFile] = fp;
            return m_nextFile;
        }
        bool hostFileSize(uint64_t handle, uint64_t &size) const override
        {
            const auto f = m_files.find(handle);
            if (f == m_files.end())
                return false;
            const long at = std::ftell(f->second);
            std::fseek(f->second, 0, SEEK_END);
            size = (uint64_t)std::ftell(f->second);
            std::fseek(f->second, at, SEEK_SET);
            return true;
        }
        bool readHostFile(uint64_t handle, uint64_t offset, void *destination, size_t size, size_t &bytesRead) override
        {
            const auto f = m_files.find(handle);
            if (f == m_files.end())
                return false;
            std::fseek(f->second, (long)offset, SEEK_SET);
            bytesRead = std::fread(destination, 1, size, f->second);
            return true;
        }
        void closeHostFile(uint64_t handle) override
        {
            const auto f = m_files.find(handle);
            if (f == m_files.end())
                return;
            std::fclose(f->second);
            m_files.erase(f);
        }
        int32_t memoryCard(const MemoryCardRequest &) override { return -1; }
        bool hasGuestFunction(uint32_t) const override { return false; }
        bool invokeGuestFunction(uint64_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t *) override
        {
            return false;
        }
        bool sendSifCommand(uint32_t commandId, const void *, size_t packetSize) override
        {
            std::printf("host: IOP->EE SIF command %08X (%zu bytes)\n", commandId, packetSize);
            return true;
        }
        void log(LogLevel level, std::string_view message) override
        {
            static const char *names[] = {"debug", "info", "warn", "error"};
            std::printf("iop[%s]: %.*s\n", names[(int)level], (int)message.size(), message.data());
        }

        uint64_t frames() const { return m_frames; }
        uint64_t nonSilent() const { return m_nonSilent; }

    private:
        std::string m_irxDir;
        std::string m_iso;
        std::vector<uint8_t> m_ee;
        uint32_t m_handles = 0;
        uint32_t m_eeBump = 0x01000000u;
        std::map<uint64_t, FILE *> m_files;
        uint64_t m_nextFile = 0;
        uint64_t m_frames = 0;
        uint64_t m_nonSilent = 0;
    };

    void snapshot(const IopSubsystem &iop, const char *when)
    {
        const DebugSnapshot s = iop.debugSnapshot();
        std::printf("== %s: cycles=%llu instr=%llu modules=%u threads=%u rpcServers=%u\n", when,
                    (unsigned long long)s.emulatorCycles, (unsigned long long)s.emulatorInstructions,
                    s.emulatorLoadedModules, s.emulatorThreads, s.emulatorRpcServers);
        for (const auto &d : s.diagnostics)
            std::printf("   diag: %s\n", d.c_str());
    }
}

int main(int argc, char **argv)
{
    if (argc < 3)
    {
        std::fprintf(stderr, "usage: [SPIKE_STATE=siren --dump-state file] iopspike IRX_DIR ISO [module ...]\n");
        return 2;
    }
    SpikeHost host(argv[1], argv[2]);
    IopSubsystem iop(host);
    std::vector<std::string> modules;
    for (int i = 3; i < argc; i++)
        modules.emplace_back(argv[i]);
    if (modules.empty())
        modules = {"SIO2MAN", "PADMAN", "LIBSD", "SDRDRV", "CDVDSTM", "SG2IOPM0", "MCMAN", "MCSERV"};

    const uint32_t candidates[] = {0x11223344u, 0x80000701u, 0x80000702u, 0x80000100u, 0x80000101u,
                                   0x80000400u, 0x80000592u, 0x80000595u, 0x80000597u};
    for (const auto &m : modules)
    {
        const std::string path = "cdrom0:\\IOP\\" + m + ".IRX;1";
        const ModuleLoadResult r = iop.loadModule(path);
        iop.runEeCycles(294912000ull / 50ull);
        std::printf("load %-10s handled=%d id=%d start=%d\n", m.c_str(), r.handled, r.moduleId, r.startResult);
        snapshot(iop, m.c_str());
        for (const uint32_t sid : candidates)
            if (iop.canBindRpc(sid))
                std::printf("   bindable SID %08X\n", sid);
    }
    for (int f = 0; f < 50; f++)
        iop.runEeCycles(294912000ull / 50ull);
    snapshot(iop, "after 1 s");

    const char *state = std::getenv("SPIKE_STATE");
    if (state)
    {
        constexpr uint32_t kSend = 0x01F0EDC0u;
        constexpr uint32_t kRecv = 0x01F10000u;
        std::vector<uint8_t> packet(384u);
        FILE *fp = std::fopen(state, "rb");
        if (!fp || std::fseek(fp, 32L + (long)kSend, SEEK_SET) != 0 ||
            std::fread(packet.data(), 1, packet.size(), fp) != packet.size())
        {
            std::fprintf(stderr, "cannot read the packet from %s\n", state);
            return 1;
        }
        std::fclose(fp);
        (void)host.writeGuest(kSend, packet.data(), packet.size());
        for (int call = 0; call < 6; call++)
        {
            RpcRequest rq;
            rq.callToken = (uint64_t)call + 1u;
            rq.sid = 0x11223344u;
            rq.function = 0u;
            rq.mode = 1u;
            rq.send = {kSend, call == 0 ? 384u : 0u};
            rq.receive = {kRecv, 448u};
            std::vector<uint8_t> zero(448u, 0u);
            (void)host.writeGuest(kRecv, zero.data(), zero.size());
            const RpcResult r = iop.handleRpc(rq);
            uint32_t words[112];
            (void)host.readGuest(kRecv, words, sizeof words);
            std::printf("rpc 11223344 call %d (ssize %u): handled=%d result=%08X | recv nonzero:", call, rq.send.size,
                        r.handled, r.resultAddress);
            for (int i = 0; i < 112; i++)
                if (words[i])
                    std::printf(" [%03X]=%08X", i * 4, words[i]);
            std::printf("\n");
            iop.runEeCycles(294912000ull / 50ull);
        }
        snapshot(iop, "after replay");
    }
    std::printf("spu2 output: %llu frames, %llu non-silent samples\n",
                (unsigned long long)host.frames(), (unsigned long long)host.nonSilent());
    return 0;
}
