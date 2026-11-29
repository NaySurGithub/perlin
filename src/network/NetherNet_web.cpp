#include "network/NetherNet.hpp"
#include "network/NetherNetChannel.hpp"
#include "network/NetherNetSignal.hpp"

#include "network/Http.hpp"
#include "util/Json.hpp"

#include <emscripten.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <mutex>
#include <random>
#include <thread>
#include "util/Log.hpp"

extern "C" {
void perlin_nn_js_begin(uint32_t id, const char* iceServers);
int perlin_nn_js_state(uint32_t id);
int perlin_nn_js_offer(uint32_t id, char* out, int capacity);
int perlin_nn_js_error(uint32_t id, char* out, int capacity);
void perlin_nn_js_set_answer(uint32_t id, const char* sdp);
int perlin_nn_js_message_limit(uint32_t id);
int perlin_nn_js_send(uint32_t id, const uint8_t* data, int size, int frameLimit, int reliable);
void perlin_nn_js_close(uint32_t id);
}

namespace perlin {
    namespace {
        std::atomic<bool> g_secureSignaling{false};
        std::mutex g_activeMutex;
        uint32_t g_activeId = 0;
        std::weak_ptr<nethernet::ChannelInbox> g_active;
        std::mutex g_iceMutex;
        std::string g_iceServers = "stun:stun.l.google.com:19302";

        enum JsState { kIdle = 0, kOfferReady = 2, kOpen = 3, kFailed = 4 };

        std::shared_ptr<nethernet::ChannelInbox> FindInbox(uint32_t id) {
            std::lock_guard lock(g_activeMutex);
            return id == g_activeId ? g_active.lock() : nullptr;
        }

        using nethernet::StripIdentityLines;

        std::string JsError(uint32_t id) {
            std::string text(512, '\0');
            const int n = perlin_nn_js_error(id, text.data(), static_cast<int>(text.size()));
            text.resize(static_cast<size_t>(std::max(0, n)));
            return text;
        }

        bool WaitForState(uint32_t id, JsState wanted, int timeoutMs) {
            const auto start = std::chrono::steady_clock::now();
            for (;;) {
                const int state = perlin_nn_js_state(id);
                if (state == kFailed || state == kIdle)
                    return false;
                if (state == wanted)
                    return true;
                if (std::chrono::steady_clock::now() - start > std::chrono::milliseconds(timeoutMs))
                    return false;
                std::this_thread::sleep_for(std::chrono::milliseconds(30));
            }
        }
    }

    struct NetherNet::Impl {
        std::shared_ptr<nethernet::ChannelInbox> inbox = std::make_shared<nethernet::ChannelInbox>();
        uint32_t id = 0;
        int messageLimit = 0;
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
        http::Response r =
            http::Request(host, port, g_secureSignaling.load(), "GET", "/v1/join", "", "", {}, timeoutSecs);
        if (r.status == 0) {
            error =
                "could not reach the signaling endpoint from the browser (server down, blocked by CORS, "
                "or http:// from an https:// page - the server must answer /v1/join with "
                "Access-Control-Allow-Origin and be served over https unless it is localhost; a server on "
                "this "
                "machine or LAN also works when Perlin is served by the bundled serve.py, which relays it)";
            return false;
        }
        if (r.status < 200 || r.status >= 300) {
            error = "GET /v1/join -> HTTP " + std::to_string(r.status) + " " + r.body;
            return false;
        }
        if (r.body.find_first_not_of(" \t\r\n") == std::string::npos) {
            info = {};
            info.protocol = kBedrockProtocol;
            info.version = kBedrockVersion;
            return true;
        }
        auto parsed = json::Read<NetherNetServerInfo>(r.body);
        if (!parsed) {
            error = "GET /v1/join returned non-JSON: " + r.body;
            return false;
        }
        info = std::move(*parsed);
        return true;
    }

    bool NetherNet::ConnectFriend(friendworld::Lease&, const ClientIdentity&) {
        lastError = "joining a friend's world isn't available in the browser";
        return false;
    }

    bool NetherNet::Connect(const std::string& host, uint16_t port, const ClientIdentity& identity) {
        Disconnect();
        lastError.clear();

        if (!Probe(host, port, serverInfo, lastError))
            return false;
        Log("nethernet", "probe ok: '{}' protocol {} version {}", serverInfo.name, serverInfo.protocol,
            serverInfo.version);

        std::random_device rd;
        std::mt19937_64 rng((static_cast<uint64_t>(rd()) << 32) | rd());
        uint64_t netId = rng();
        if (netId == 0)
            netId = 1;

        auto peer = std::make_unique<Impl>();
        {
            std::lock_guard lock(g_activeMutex);
            if (auto previous = g_active.lock())
                previous->failed = true;
            if (++g_activeId == 0)
                ++g_activeId;
            peer->id = g_activeId;
            g_active = peer->inbox;
        }
        const uint32_t id = peer->id;
        {
            std::lock_guard lock(channelMutex);
            impl = std::move(peer);
        }

        std::string ice;
        {
            std::lock_guard lock(g_iceMutex);
            ice = g_iceServers;
        }
        perlin_nn_js_begin(id, ice.c_str());
        Log("nethernet", "offer requested, gathering ICE...");
        if (!WaitForState(id, kOfferReady, 15000)) {
            lastError = "WebRTC offer failed: " + JsError(id);
            Disconnect();
            return false;
        }

        const int offerSize = perlin_nn_js_offer(id, nullptr, 0);
        if (offerSize <= 0) {
            lastError = "no local description after gathering";
            Disconnect();
            return false;
        }
        std::string offer(static_cast<size_t>(offerSize) + 1, '\0');
        const int written = perlin_nn_js_offer(id, offer.data(), static_cast<int>(offer.size()));
        offer.resize(static_cast<size_t>(std::max(0, written)));
        offer = nethernet::CollapseDoubledCarriageReturns(std::move(offer));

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

        const std::string netIdStr = std::to_string(netId);
        Log("nethernet", "offer ready ({} bytes), POSTing to /v1/join/{}...", offer.size(), netIdStr);
        http::Response answer = http::Request(host, port, g_secureSignaling.load(), "POST",
                                              "/v1/join/" + netIdStr, offer, "application/sdp", {}, 15);
        Log("nethernet", "POST status {}, answer {} bytes", answer.status, answer.body.size());
        if (answer.status == 0) {
            lastError = "POST offer: request failed (CORS or connection)";
            Disconnect();
            return false;
        }
        if (answer.status < 200 || answer.status >= 300) {
            lastError = "POST /v1/join/" + netIdStr + " -> HTTP " + std::to_string(answer.status) + " " +
                        answer.body.substr(0, 300);
            Disconnect();
            return false;
        }
        if (answer.body.size() < 16 || !answer.body.starts_with("v=")) {
            lastError = "signaling refused the offer (session error " + answer.body.substr(0, 32) + ")";
            Disconnect();
            return false;
        }

        perlin_nn_js_set_answer(id, StripIdentityLines(answer.body).c_str());
        Log("nethernet", "remote description set, waiting for datachannel...");
        if (!WaitForState(id, kOpen, 25000)) {
            const std::string detail = JsError(id);
            lastError = "NetherNet data channels did not open (ICE/DTLS failed" +
                        (detail.empty() ? std::string() : ": " + detail) + "; check server UDP reachability)";
            Disconnect();
            return false;
        }

        const int messageLimit = perlin_nn_js_message_limit(id);
        if (messageLimit <= 1 || impl->inbox->failed) {
            lastError = "WebRTC data channels became unavailable during negotiation";
            Disconnect();
            return false;
        }
        {
            std::lock_guard lock(channelMutex);
            impl->messageLimit = messageLimit;
            impl->inbox->open = true;
        }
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
            previous->inbox->failed = true;
            {
                std::lock_guard lock(g_activeMutex);
                if (g_activeId == previous->id)
                    g_active.reset();
            }
            perlin_nn_js_close(previous->id);
        }
    }

    bool NetherNet::IsConnected() const {
        std::lock_guard lock(channelMutex);
        return impl && impl->inbox->IsOpen();
    }

    bool NetherNet::Send(const std::vector<uint8_t>& data, bool reliable) {
        uint32_t id;
        int messageLimit;
        {
            std::lock_guard lock(channelMutex);
            if (!impl || !impl->inbox->IsOpen())
                return false;
            id = impl->id;
            messageLimit = impl->messageLimit;
        }

        // Submit one batch to the browser thread so reliable fragments cannot interleave.
        const auto frameLimit = nethernet::FrameMessageLimit(static_cast<size_t>(messageLimit));
        std::vector<uint8_t> frames;
        if (!nethernet::SendFramed(data, frameLimit, reliable, [&](std::span<const uint8_t> frame) {
                frames.insert(frames.end(), frame.begin(), frame.end());
                return true;
            }))
            return false;
        return perlin_nn_js_send(id, frames.data(), static_cast<int>(frames.size()),
                                 static_cast<int>(frameLimit), reliable) != 0;
    }

    bool NetherNet::SendReliable(const std::vector<uint8_t>& data) {
        return Send(data, true);
    }

    bool NetherNet::SendUnreliable(const std::vector<uint8_t>& data) {
        return Send(data, false);
    }

    bool NetherNet::TryReceive(std::vector<uint8_t>& out) {
        std::lock_guard lock(channelMutex);
        return impl && impl->inbox->packets.try_dequeue(out);
    }
}

extern "C" {
EMSCRIPTEN_KEEPALIVE void perlin_nn_on_message(uint32_t id, const uint8_t* data, int size, int reliable) {
    if (auto inbox = perlin::FindInbox(id))
        inbox->Receive({data, static_cast<size_t>(size)}, reliable != 0);
}

EMSCRIPTEN_KEEPALIVE void perlin_nn_on_closed(uint32_t id) {
    if (auto inbox = perlin::FindInbox(id))
        inbox->failed = true;
}
}
