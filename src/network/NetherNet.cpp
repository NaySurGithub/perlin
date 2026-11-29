#include "util/TaskGroup.hpp"
#include "network/NetherNet.hpp"
#include "network/NetherNetChannel.hpp"
#include "network/NetherNetSignal.hpp"

#include "network/FriendWorld.hpp"
#include "network/Http.hpp"

#include <rtc/rtc.hpp>

#include <chrono>
#include <expected>
#include "util/Json.hpp"
#include <random>
#include <thread>
#include "util/Log.hpp"
#include "util/Strings.hpp"

namespace perlin {

    namespace {
        std::atomic<bool> g_secureSignaling{false};
        std::mutex g_iceMutex;
        std::string g_iceServers = "stun:stun.l.google.com:19302,stun:stun.cloudflare.com:3478";

        template <class Pred> bool WaitUntil(std::chrono::steady_clock::duration limit, Pred done) {
            const auto start = std::chrono::steady_clock::now();
            while (!done() && std::chrono::steady_clock::now() - start < limit)
                std::this_thread::sleep_for(std::chrono::milliseconds(25));
            return done();
        }

        std::pair<int, std::string> HttpRequest(const std::string& host, uint16_t port,
                                                const std::string& verb, const std::string& path,
                                                const std::string& body, const std::string& contentType,
                                                int timeoutSecs = 15) {
            http::Response r = http::Request(host, port, g_secureSignaling.load(), verb, path, body,
                                             contentType, {}, timeoutSecs);
            return {r.status, std::move(r.body)};
        }
    }

    struct NetherNet::Signals : nethernet::ChannelInbox {
        std::atomic<bool> gatheringDone{false};
        std::atomic<unsigned> channelsOpen{0};
    };

    struct NetherNet::Impl {
        std::shared_ptr<Signals> signals = std::make_shared<Signals>();
        std::shared_ptr<rtc::PeerConnection> pc;
        std::shared_ptr<rtc::DataChannel> reliable;
        std::shared_ptr<rtc::DataChannel> unreliable;
        std::shared_ptr<friendworld::Signaling> friendSignaling;
    };

    void NetherNet::SetSecureSignaling(bool secure) {
        g_secureSignaling = secure;
    }

    bool NetherNet::SecureSignaling() {
        return g_secureSignaling;
    }

    void NetherNet::SetIceServers(const std::string& servers) {
        std::lock_guard lock(g_iceMutex);
        g_iceServers = servers;
    }

    NetherNet::NetherNet() = default;
    NetherNet::~NetherNet() {
        Disconnect();
    }

    bool NetherNet::Probe(const std::string& host, uint16_t port, NetherNetServerInfo& info,
                          std::string& error, int timeoutSecs) {
        auto [status, body] = HttpRequest(host, port, "GET", "/v1/join", "", "", timeoutSecs);
        if (status == 0) {
            error = "HTTP connect failed (is the server running with transport=nethernet?)";
            return false;
        }
        if (status < 200 || status >= 300) {
            error = "GET /v1/join -> HTTP " + std::to_string(status) + " " + body;
            return false;
        }
        if (body.find_first_not_of(" \t\r\n") == std::string::npos) {
            info = {};
            info.protocol = kBedrockProtocol;
            info.version = kBedrockVersion;
            return true;
        }
        auto parsed = json::Read<NetherNetServerInfo>(body);
        if (!parsed) {
            error = "GET /v1/join returned non-JSON: " + body;
            return false;
        }
        info = std::move(*parsed);
        return true;
    }

    bool NetherNet::Connect(const std::string& host, uint16_t port, const ClientIdentity& identity) {
        Disconnect();
        lastError.clear();

        if (!Probe(host, port, serverInfo, lastError))
            return false;
        Log("nethernet", "probe ok: '{}' protocol {} version {}", serverInfo.name, serverInfo.protocol,
            serverInfo.version);
        serverInfo.advertisedProtocol = serverInfo.protocol;
        serverInfo.advertisedVersion = serverInfo.version;
        const bool older = serverInfo.protocol >= kOldestBedrockProtocol && serverInfo.protocol < kBedrockProtocol;
        const std::string joinVersion = older && !serverInfo.version.empty() ? serverInfo.version : kBedrockVersion;
        const int joinProtocol = older ? serverInfo.protocol : kBedrockProtocol;

        std::random_device rd;
        std::mt19937_64 rng((static_cast<uint64_t>(rd()) << 32) | rd());
        uint64_t netId = rng();
        if (netId == 0)
            netId = 1;

        friendworld::IceServerInfo directIce;
        {
            std::lock_guard lock(g_iceMutex);
            std::string_view servers = g_iceServers;
            while (!servers.empty()) {
                const auto comma = servers.find(',');
                directIce.urls.emplace_back(str::Trim(servers.substr(0, comma)));
                if (comma == std::string_view::npos)
                    break;
                servers.remove_prefix(comma + 1);
            }
        }
        if (auto built = BuildPeer({directIce}); !built)
            return Fail(std::move(built.error()));
        WirePeerCallbacks();
        if (auto opened = OpenChannels(); !opened)
            return Fail(std::move(opened.error()));

        auto localOffer = GatherOffer();
        if (!localOffer)
            return Fail(std::move(localOffer.error()));
        auto offer = std::move(*localOffer);
        if (!identity.Valid() || identity.MultiplayerToken().empty()) {
            lastError = "no client identity for offer";
            Disconnect();
            return false;
        }
        std::string identified = identity.AssertOffer(offer);
        if (identified.empty()) {
            lastError = "failed to build offer identity assertion";
            Disconnect();
            return false;
        }
        offer.swap(identified);
        Log("nethernet", "offer identity added ({} bytes)", offer.size());

        std::string netIdStr = std::to_string(netId);
        HttpRequest(host, port, "GET",
                    "/v1/join?version=" + joinVersion + "&protocol=" + std::to_string(joinProtocol) +
                        "&platform=1&id=" + netIdStr,
                    "", "", 5);
        std::string wpath = "/v1/join/" + netIdStr;
        Log("nethernet", "offer ready ({} bytes), POSTing to /v1/join/{}...", offer.size(), netIdStr);
        auto [status, answer] = HttpRequest(host, port, "POST", wpath, offer, "application/sdp");
        Log("nethernet", "POST status {}, answer {} bytes", status, answer.size());
        if (status == 0) {
            lastError = "POST offer: HTTP connect failed";
            Disconnect();
            return false;
        }
        if (status < 200 || status >= 300) {
            lastError = "POST /v1/join/" + netIdStr + " -> HTTP " + std::to_string(status) + " " +
                        answer.substr(0, 300);
            Disconnect();
            return false;
        }
        if (answer.size() < 16 || !answer.starts_with("v=")) {
            lastError = "signaling refused the offer (session error " + answer.substr(0, 32) + ")";
            Disconnect();
            return false;
        }

        try {
            impl->pc->setRemoteDescription(
                rtc::Description(nethernet::StripIdentityLines(answer), rtc::Description::Type::Answer));
        } catch (const std::exception& e) {
            lastError = std::string("setRemoteDescription failed: ") + e.what();
            Disconnect();
            return false;
        }

        Log("nethernet", "remote description set, waiting for datachannel...");
        if (!WaitUntil(std::chrono::seconds(8), [&] {
                return impl->signals->open || impl->signals->failed;
            }) || !impl->signals->IsOpen())
            return Fail("NetherNet data channels did not open (check server UDP reachability)");

        Log("nethernet", "data channels open");
        return true;
    }

    namespace {
        bool MakeIceServer(const friendworld::IceServerInfo& info, const std::string& url,
                           rtc::IceServer& out) {
            const size_t colon = url.find(':');
            if (colon == std::string::npos)
                return false;
            const std::string scheme = str::Lower(url.substr(0, colon));
            std::string rest = url.substr(colon + 1);
            std::string transport = "udp";
            if (const size_t q = rest.find('?'); q != std::string::npos) {
                const std::string query = str::Lower(rest.substr(q + 1));
                if (query.contains("transport=tcp"))
                    transport = "tcp";
                rest.resize(q);
            }
            std::string host = rest;
            uint16_t port = scheme == "turns" || scheme == "stuns" ? 5349 : 3478;
            if (const size_t p = rest.rfind(':'); p != std::string::npos && !rest.contains(']')) {
                host = rest.substr(0, p);
                port = static_cast<uint16_t>(std::atoi(rest.c_str() + p + 1));
            }
            if (host.empty())
                return false;
            if (scheme == "stun" || scheme == "stuns") {
                out = rtc::IceServer(host, port);
            } else if (scheme == "turn" || scheme == "turns") {
                const auto relay = scheme == "turns"    ? rtc::IceServer::RelayType::TurnTls
                                   : transport == "tcp" ? rtc::IceServer::RelayType::TurnTcp
                                                        : rtc::IceServer::RelayType::TurnUdp;
                out = rtc::IceServer(host, port, info.username, info.password, relay);
            } else {
                return false;
            }
            return true;
        }
    }

    namespace {
        uint64_t NewConnectionId() {
            std::random_device rd;
            std::mt19937_64 rng((static_cast<uint64_t>(rd()) << 32) | rd());
            const uint64_t id = rng();
            return id == 0 ? 1 : id;
        }

    }

    bool NetherNet::Fail(std::string why) {
        lastError = std::move(why);
        Disconnect();
        return false;
    }

    std::expected<void, std::string>
    NetherNet::BuildPeer(const std::vector<friendworld::IceServerInfo>& relays) {
        auto peer = std::make_unique<Impl>();
        try {
            rtc::Configuration config;
            for (const auto& relay : relays)
                for (const std::string& url : relay.urls) {
                    rtc::IceServer server("localhost", uint16_t(0));
                    if (MakeIceServer(relay, url, server))
                        config.iceServers.push_back(server);
                }
            Log("nethernet", "{} ICE servers", config.iceServers.size());
            config.disableAutoNegotiation = true;
            peer->pc = std::make_shared<rtc::PeerConnection>(config);
        } catch (const std::exception& e) {
            return std::unexpected(std::string("PeerConnection create failed: ") + e.what());
        }
        std::lock_guard lock(channelMutex);
        impl = std::move(peer);
        return {};
    }

    std::shared_ptr<nethernet::CandidateLog> NetherNet::WirePeerCallbacks() {
        impl->pc->onGatheringStateChange([sig = impl->signals](rtc::PeerConnection::GatheringState state) {
            if (state == rtc::PeerConnection::GatheringState::Complete)
                sig->gatheringDone = true;
        });
        auto candidates = std::make_shared<nethernet::CandidateLog>();
        impl->pc->onLocalCandidate([candidates](rtc::Candidate c) {
            std::string text = std::string(c);
            if (text.starts_with("a="))
                text.erase(0, 2);
            candidates->Add(std::move(text));
        });
        impl->pc->onIceStateChange([](rtc::PeerConnection::IceState state) {
            Log("nethernet",
                "ICE state {} (0 new, 1 checking, 2 connected, 3 completed, 4 failed, 5 disconnected, 6 "
                "closed)",
                static_cast<int>(state));
        });
        impl->pc->onStateChange([sig = impl->signals](rtc::PeerConnection::State state) {
            Log("nethernet",
                "peer state {} (0 new, 1 connecting, 2 connected, 3 disconnected, 4 failed, 5 closed)",
                static_cast<int>(state));
            if (state == rtc::PeerConnection::State::Failed || state == rtc::PeerConnection::State::Closed)
                sig->failed = true;
        });
        return candidates;
    }

    std::expected<void, std::string> NetherNet::OpenChannels() {
        try {
            impl->reliable = impl->pc->createDataChannel("ReliableDataChannel");
            rtc::DataChannelInit unrel;
            unrel.reliability.unordered = true;
            unrel.reliability.maxRetransmits = 0u;
            impl->unreliable = impl->pc->createDataChannel("UnreliableDataChannel", unrel);
        } catch (const std::exception& e) {
            return std::unexpected(std::string("DataChannel create failed: ") + e.what());
        }
        const auto wire = [sig = impl->signals](rtc::DataChannel& channel, bool reliable) {
            channel.onOpen([sig] {
                if (++sig->channelsOpen == 2)
                    sig->open = true;
            });
            channel.onClosed([sig] { sig->failed = true; });
            channel.onError([sig](const std::string& error) {
                Log("nethernet", "data channel error: {}", error);
                sig->failed = true;
            });
            channel.onMessage([sig, reliable](rtc::message_variant msg) {
                if (auto* bytes = std::get_if<rtc::binary>(&msg))
                    sig->Receive({reinterpret_cast<const uint8_t*>(bytes->data()), bytes->size()}, reliable);
            });
        };
        wire(*impl->reliable, true);
        wire(*impl->unreliable, false);
        return {};
    }

    std::expected<std::string, std::string> NetherNet::GatherOffer() {
        try {
            impl->pc->setLocalDescription();
            if (!WaitUntil(std::chrono::seconds(15), [&] {
                    return impl->signals->gatheringDone || impl->signals->failed;
                }) || impl->signals->failed)
                return std::unexpected("ICE gathering did not complete (no usable candidates?)");
            if (auto desc = impl->pc->localDescription())
                return nethernet::CollapseDoubledCarriageReturns(std::string(*desc));
            return std::unexpected("no local description after gathering");
        } catch (const std::exception& e) {
            return std::unexpected(std::string("building local offer failed: ") + e.what());
        }
    }

    std::expected<std::string, std::string> NetherNet::BuildSignedOffer(const friendworld::Lease& lease,
                                                                        const ClientIdentity& identity) {
        auto offer = GatherOffer();
        if (!offer)
            return offer;
        std::string identified = identity.AssertOffer(*offer, lease.issuer);
        if (identified.empty())
            return std::unexpected("failed to build offer identity assertion");
        return identified;
    }

    std::expected<void, std::string> NetherNet::SendOffer(friendworld::Lease& lease,
                                                          const std::string& connectionId,
                                                          const std::string& signedOffer,
                                                          const nethernet::CandidateLog& candidates) {
        Log("nethernet", "sending the offer to {} (connection {})", lease.hostNetworkId, connectionId);
        std::string sendError;
        if (!lease.signaling->Send(lease.hostNetworkId, "CONNECTREQUEST " + connectionId + " " + signedOffer,
                                   true, sendError))
            return std::unexpected("could not reach the host: " + sendError);
        const std::vector<std::string> mine = candidates.Snapshot();
        Log("nethernet", "sending {} local candidates", mine.size());
        for (const std::string& c : mine) {
            std::string ignored;
            lease.signaling->Send(lease.hostNetworkId, "CANDIDATEADD " + connectionId + " " + c, false,
                                  ignored);
        }
        return {};
    }

    static void AddRemoteCandidate(rtc::PeerConnection& peer, const std::string& text) {
        try {
            std::string mid = "0";
            if (auto remote = peer.remoteDescription(); remote && remote->application())
                mid = remote->application()->mid();
            Log("nethernet", "remote candidate: {}", text);
            peer.addRemoteCandidate(rtc::Candidate(text, mid));
        } catch (const std::exception& e) {
            Log("nethernet", "bad remote candidate: {}", e.what());
        }
    }

    std::expected<void, std::string> NetherNet::AwaitChannelOpen(const friendworld::Lease& lease,
                                                                 nethernet::SignalInbox& inbox) {
        bool haveAnswer = false;
        std::vector<std::string> pendingCandidates;
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
        while (!impl->signals->open) {
            if (impl->signals->failed.load() || std::chrono::steady_clock::now() > deadline)
                break;
            if (!lease.signaling->Alive() && !haveAnswer)
                break;
            const auto signal = inbox.Next(std::chrono::milliseconds(50));
            if (!signal)
                continue;
            if (signal->command == "CONNECTRESPONSE" && !haveAnswer) {
                try {
                    impl->pc->setRemoteDescription(rtc::Description(
                        nethernet::StripIdentityLines(signal->payload), rtc::Description::Type::Answer));
                    haveAnswer = true;
                    Log("nethernet", "answer received");
                    for (const std::string& c : pendingCandidates)
                        AddRemoteCandidate(*impl->pc, c);
                    pendingCandidates.clear();
                } catch (const std::exception& e) {
                    return std::unexpected(std::string("setRemoteDescription failed: ") + e.what());
                }
            } else if (signal->command == "CANDIDATEADD") {
                if (haveAnswer)
                    AddRemoteCandidate(*impl->pc, signal->payload);
                else
                    pendingCandidates.push_back(signal->payload);
            } else if (signal->command == "CONNECTERROR") {
                return std::unexpected("the host refused the connection (error " + signal->payload + ")");
            }
        }
        if (!impl->signals->IsOpen())
            return std::unexpected(haveAnswer ? "the connection to the host never opened (ICE/DTLS failed; "
                                                "the host's network may block peer-to-peer)"
                                              : "the host did not answer");
        return {};
    }

    std::expected<void, std::string> NetherNet::NegotiateWithHost(friendworld::Lease& lease,
                                                                  const ClientIdentity& identity,
                                                                  const nethernet::CandidateLog& candidates) {
        const std::string connectionId = std::to_string(NewConnectionId());
        auto inbox = std::make_shared<nethernet::SignalInbox>(lease.hostNetworkId, connectionId);
        impl->friendSignaling = lease.signaling;
        impl->friendSignaling->SetHandler([inbox](const std::string& from, const std::string& text) {
            inbox->Receive(from, text);
        });
        const auto outcome = BuildSignedOffer(lease, identity)
                                 .and_then([&](const std::string& signedOffer) {
                                     return SendOffer(lease, connectionId, signedOffer, candidates);
                                 })
                                 .and_then([&] { return AwaitChannelOpen(lease, *inbox); });
        if (outcome) {
            inbox->DispatchTo([peer = std::weak_ptr(impl->pc), sig = impl->signals](const nethernet::Signal& signal) {
                if (sig->failed)
                    return;
                if (signal.command == "CANDIDATEADD") {
                    if (auto pc = peer.lock())
                        AddRemoteCandidate(*pc, signal.payload);
                } else if (signal.command == "CONNECTERROR") {
                    Log("nethernet", "host closed the connection (error {})", signal.payload);
                    sig->failed = true;
                }
            });
            if (impl->signals->failed)
                return std::unexpected("the host closed the connection during negotiation");
        }
        return outcome;
    }

    bool NetherNet::ConnectFriend(friendworld::Lease& lease, const ClientIdentity& identity) {
        Disconnect();
        lastError.clear();
        if (!lease.signaling || !lease.signaling->Alive())
            return Fail("the signalling connection to Minecraft is closed");
        if (!identity.Valid() || identity.MultiplayerToken().empty())
            return Fail("no client identity for offer");
        serverInfo = {};
        serverInfo.name = lease.worldName.empty() ? lease.hostName : lease.worldName;
        serverInfo.protocol = lease.protocol > 0 ? lease.protocol : kBedrockProtocol;
        serverInfo.version = lease.version.empty() ? kBedrockVersion : lease.version;

        std::vector<friendworld::IceServerInfo> relays;
        std::string relayError;
        if (!lease.signaling->Credentials(relays, relayError))
            Log("nethernet", "no relay servers: {}", relayError);

        if (auto built = BuildPeer(relays); !built)
            return Fail(std::move(built.error()));
        const std::shared_ptr<nethernet::CandidateLog> candidates = WirePeerCallbacks();
        if (auto opened = OpenChannels(); !opened)
            return Fail(std::move(opened.error()));
        if (auto negotiated = NegotiateWithHost(lease, identity, *candidates); !negotiated)
            return Fail(std::move(negotiated.error()));
        Log("nethernet", "data channels open");
        return true;
    }

    void NetherNet::Disconnect() {
        std::unique_ptr<Impl> previous;
        {
            std::lock_guard lock(channelMutex);
            previous = std::move(impl);
        }
        if (previous) {
            previous->signals->failed = true;
            if (previous->friendSignaling)
                previous->friendSignaling->SetHandler(nullptr);
            ProcessTasks().Run([owned = std::move(previous)]() mutable { owned.reset(); });
        }
    }

    bool NetherNet::IsConnected() const {
        std::lock_guard lock(channelMutex);
        return impl && impl->signals->IsOpen();
    }

    bool NetherNet::Send(const std::vector<uint8_t>& data, bool reliable) {
        std::lock_guard lock(channelMutex);
        if (!impl || !impl->signals->IsOpen())
            return false;
        const auto& channel = reliable ? impl->reliable : impl->unreliable;
        try {
            return nethernet::SendFramed(data, channel->maxMessageSize(), reliable,
                                        [&](std::span<const uint8_t> frame) {
                if (!channel->isOpen())
                    return false;
                // libdatachannel returns false when it queues a message for SCTP.
                channel->send(reinterpret_cast<const std::byte*>(frame.data()), frame.size());
                return true;
            });
        } catch (const std::exception& e) {
            Log("nethernet", "data channel send failed: {}", e.what());
            if (reliable)
                impl->signals->failed = true;
            return false;
        }
    }

    bool NetherNet::SendReliable(const std::vector<uint8_t>& data) {
        return Send(data, true);
    }

    bool NetherNet::SendUnreliable(const std::vector<uint8_t>& data) {
        return Send(data, false);
    }

    bool NetherNet::TryReceive(std::vector<uint8_t>& out) {
        std::lock_guard lock(channelMutex);
        return impl && impl->signals->packets.try_dequeue(out);
    }
}
