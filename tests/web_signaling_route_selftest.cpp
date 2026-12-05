#include "network/WebSignalingRoute.hpp"
#include <cstdlib>
#include <iostream>

using perlin::http::web::SignalingRelayUrl;

int main() {
    const std::string base = "http://localhost:8080/__relay-nethernet";
    const auto expect = [&](auto actual, auto expected) {
        if (actual != expected) {
            std::cerr << "unexpected signaling route\n";
            std::exit(1);
        }
    };
    expect(SignalingRelayUrl(base, "mco.cubecraft.net", 19132, true, "GET", "/v1/join"),
           base + "/https/mco.cubecraft.net/19132/v1/join");
    perlin::NetherNetServerInfo info;
    info.protocol = 2225;
    info.version = "1.26.60";
    const auto registration = perlin::nethernet::JoinRegistrationPath(info, 15699385870366490501ULL);
    expect(registration, std::string("/v1/join?version=1.26.60&protocol=2225&platform=1&id=15699385870366490501"));
    expect(SignalingRelayUrl(base, "swimgg.club", 19132, true, "GET", registration),
           base + "/https/swimgg.club/19132" + registration);
    info.protocol = 944;
    info.version = "1.26.14.1";
    expect(perlin::nethernet::JoinRegistrationPath(info, 42), std::string("/v1/join?version=1.26.14.1&protocol=944&platform=1&id=42"));
    expect(SignalingRelayUrl(base, "host", 443, true, "GET", registration + "&extra=1"), std::nullopt);
    expect(SignalingRelayUrl(base, "host", 443, true, "GET", "/v1/join?version=1.26&protocol=2225&platform=2&id=1"), std::nullopt);
    expect(SignalingRelayUrl(base, "nethernet.playhive.com", 443, true, "POST", "/v1/join/18446744073709551615"),
           base + "/https/nethernet.playhive.com/443/v1/join/18446744073709551615");
    expect(SignalingRelayUrl(base, "::1", 19132, false, "GET", "/v1/join"),
           base + "/http/::1/19132/v1/join");
    expect(SignalingRelayUrl(base, "host/evil", 443, true, "GET", "/v1/join"), std::nullopt);
    expect(SignalingRelayUrl(base, "host%2f", 443, true, "GET", "/v1/join"), std::nullopt);
    expect(SignalingRelayUrl(base, "host?x", 443, true, "GET", "/v1/join"), std::nullopt);
    expect(SignalingRelayUrl(base, "host", 0, true, "GET", "/v1/join"), std::nullopt);
    expect(SignalingRelayUrl(base, "host", 443, true, "POST", "/v1/join"), std::nullopt);
    expect(SignalingRelayUrl(base, "host", 443, true, "GET", "/v1/join/1"), std::nullopt);
    expect(SignalingRelayUrl(base, "host", 443, true, "POST", "/v1/join/1?x"), std::nullopt);
    expect(SignalingRelayUrl(base, "host", 443, true, "POST", "/v1/join/123456789012345678901"), std::nullopt);
    expect(SignalingRelayUrl(base, "host", 443, true, "PUT", "/v1/join"), std::nullopt);
    expect(SignalingRelayUrl("", "host", 443, true, "GET", "/v1/join"), std::nullopt);
}
