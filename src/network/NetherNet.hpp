#pragma once
#include "network/ClientIdentity.hpp"
#include "network/Transport.hpp"
#include "util/ServerAddress.hpp"
#include <algorithm>
#include <atomic>
#include <concurrentqueue.h>
#include <cstdint>
#include <expected>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace perlin {

    namespace friendworld {
        struct Lease;
        struct IceServerInfo;
    }

    namespace nethernet {
        class SignalInbox;
        class CandidateLog;
    }

    class NetherNet : public Transport {
    public:
        static constexpr size_t kFragmentSize = 262143;

        using PacketQueue = moodycamel::ConcurrentQueue<std::vector<uint8_t>>;

        NetherNet();
        ~NetherNet() override;

        NetherNet(const NetherNet&) = delete;
        NetherNet& operator=(const NetherNet&) = delete;

        static void SetIceServers(const std::string& servers);

        static bool Probe(const std::string& host, SignalingRoute& route, NetherNetServerInfo& info,
                          std::string& error, int timeoutSecs) {
            if (ProbeAt(host, route, info, error, route.fallbackPort ? std::min(timeoutSecs, 3) : timeoutSecs))
                return true;
            if (!route.fallbackPort)
                return false;
            route.port = route.fallbackPort;
            route.fallbackPort = 0;
            return ProbeAt(host, route, info, error, timeoutSecs);
        }
        static bool ProbeLocal(const std::string& host, uint16_t port, NetherNetServerInfo& info,
                               std::string& error, int timeoutSecs) {
            return ProbeAt(host, {port, 0, false}, info, error, timeoutSecs);
        }

        bool Connect(const std::string& host, SignalingRoute route, const ClientIdentity& identity, int probeTimeout);
        bool ConnectFriend(friendworld::Lease& lease, const ClientIdentity& identity);
        void Disconnect() override;

        bool SendReliable(const std::vector<uint8_t>& data) override;
        bool SendUnreliable(const std::vector<uint8_t>& data) override;
        bool SendPacket(const std::vector<uint8_t>& data) { return SendReliable(data); }

        bool TryReceive(std::vector<uint8_t>& out) override;

#ifdef __EMSCRIPTEN__
        void OnWebMessage(bool reliable, const uint8_t* data, size_t size);
        void OnWebClosed();
#endif

        bool IsConnected() const override { return connected; }
        std::string LastError() const override { return lastError; }
        const NetherNetServerInfo& Info() const override { return serverInfo; }

    private:
        static bool ProbeAt(const std::string& host, SignalingRoute route, NetherNetServerInfo& info,
                            std::string& error, int timeoutSecs);
        void OnReliableMessage(const uint8_t* data, size_t size);
        void OnUnreliableMessage(const uint8_t* data, size_t size);

        bool Fail(std::string why);
        std::expected<void, std::string> BuildPeer(const std::vector<friendworld::IceServerInfo>& relays);
        std::shared_ptr<nethernet::CandidateLog> WirePeerCallbacks();
        std::expected<void, std::string> OpenChannels();
        std::expected<std::string, std::string> BuildSignedOffer(const friendworld::Lease& lease,
                                                                 const ClientIdentity& identity);
        std::expected<void, std::string> SendOffer(friendworld::Lease& lease, const std::string& connectionId,
                                                   const std::string& signedOffer,
                                                   const nethernet::CandidateLog& candidates);
        void AddRemoteCandidate(const std::string& text);
        std::expected<void, std::string> AwaitChannelOpen(const friendworld::Lease& lease,
                                                          nethernet::SignalInbox& inbox);
        std::expected<void, std::string> NegotiateWithHost(friendworld::Lease& lease,
                                                           const ClientIdentity& identity,
                                                           const nethernet::CandidateLog& candidates);

        std::shared_ptr<int> life = std::make_shared<int>(0);
        std::atomic<bool> connected{false};
        std::string lastError;
        NetherNetServerInfo serverInfo;

        struct Signals;
        struct Impl;
        std::unique_ptr<Impl> impl;

        PacketQueue inbound;
        std::vector<uint8_t> reassembly;
        std::mutex reassemblyMutex;
    };

}
