#include "ztas/audit/audit_logger.hpp"
#include "ztas/authorization/access_service.hpp"
#include "ztas/identity/auth_service.hpp"
#include "ztas/identity/mfa_service.hpp"
#include "ztas/device/device_management_service.hpp"
#include "ztas/device/device_discovery_service.hpp"
#include "ztas/device/device_security_settings_service.hpp"
#include "ztas/device/enrollment_code_service.hpp"
#include "ztas/device/device_registry.hpp"
#include "ztas/data/secure_data_store.hpp"
#include "ztas/policy/policy_client.hpp"
#include "ztas/system/server_inventory.hpp"

#if defined(_WIN32)
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#include <httplib.h>
#include <nlohmann/json.hpp>

#include <openssl/rand.h>

#include <cstdlib>
#include <algorithm>
#include <cerrno>
#include <cctype>
#include <cstring>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <array>

using json = nlohmann::json;
namespace fs = std::filesystem;

namespace {

const ProtectedResource kPublicDocument{
    "public_document", "public", 1,
    "Noi dung tai lieu cong khai", "shared", "public", true
};

const ProtectedResource kInternalDocument{
    "internal_document", "internal", 2,
    "Noi dung tai lieu noi bo", "unit-a", "internal-a", true
};

const ProtectedResource kConfidentialDocument{
    "confidential_document", "confidential", 3,
    "Noi dung tai lieu mat cap noi bo", "unit-a", "sensitive-a", true
};

const ProtectedResource kSecretDocument{
    "secret_document", "secret", 4,
    "Noi dung tai lieu mat", "unit-a", "secret-a", true
};

const ProtectedResource kRestrictedDocument{
    "restricted_document", "restricted", 5,
    "Noi dung tai lieu han che dac biet", "unit-a", "restricted-a", true
};

const std::array<std::string_view, 5> kDocumentZones{
    "public", "internal", "confidential", "secret", "restricted"
};

const ProtectedResource* resource_for_zone(const std::string& zone_id) {
    if (zone_id == "public") return &kPublicDocument;
    if (zone_id == "internal") return &kInternalDocument;
    if (zone_id == "confidential") return &kConfidentialDocument;
    if (zone_id == "secret") return &kSecretDocument;
    if (zone_id == "restricted") return &kRestrictedDocument;
    return nullptr;
}

bool document_allowed(const UploadedDocument& doc, const std::string& unit) {
    return std::find(doc.recipients.begin(), doc.recipients.end(), "shared") != doc.recipients.end() ||
           std::find(doc.recipients.begin(), doc.recipients.end(), unit) != doc.recipients.end();
}

bool safe_document_name(const std::string& value) {
    if (value.empty() || value.size() > 180) return false;
    for (const unsigned char ch : value) {
        if (ch < 0x20 || ch == 0x7f || ch == '"' || ch == '\\') return false;
    }
    const fs::path path(value);
    const std::string filename = path.filename().string();
    return path.filename() == path && value != "." && value != ".." &&
        !filename.empty() && filename.front() != '.';
}

std::string document_content_type(const fs::path& path) {
    const std::string extension = path.extension().string();
    if (extension == ".pdf") return "application/pdf";
    if (extension == ".txt" || extension == ".md" || extension == ".csv") {
        return "text/plain; charset=utf-8";
    }
    if (extension == ".json") return "application/json; charset=utf-8";
    if (extension == ".png") return "image/png";
    if (extension == ".jpg" || extension == ".jpeg") return "image/jpeg";
    return "application/octet-stream";
}

std::string env_or_default(
    const char* name,
    const std::string& fallback
) {
    const char* value = std::getenv(name);
    return value != nullptr ? value : fallback;
}

bool env_flag(const char* name, bool fallback) {
    const char* value = std::getenv(name);
    if (value == nullptr) {
        return fallback;
    }

    std::string normalized(value);
    std::transform(
        normalized.begin(), normalized.end(), normalized.begin(),
        [](unsigned char character) {
            return static_cast<char>(std::tolower(character));
        }
    );

    return normalized == "1" ||
        normalized == "true" ||
        normalized == "yes";
}

// Discovery is limited to the local broadcast domain. The client validates the
// discovered address through HTTPS and the private CA before updating hosts.
void run_locator_responder(unsigned short port) {
#if defined(_WIN32)
    WSADATA data{};
    if (WSAStartup(MAKEWORD(2, 2), &data) != 0) return;
    SOCKET socket_fd = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (socket_fd == INVALID_SOCKET) { WSACleanup(); return; }
#else
    int socket_fd = ::socket(AF_INET, SOCK_DGRAM, 0);
    if (socket_fd < 0) return;
#endif
    int reuse = 1;
    setsockopt(socket_fd, SOL_SOCKET, SO_REUSEADDR,
        reinterpret_cast<const char*>(&reuse), sizeof(reuse));
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_ANY);
    address.sin_port = htons(port);
    if (::bind(socket_fd, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) != 0) {
#if defined(_WIN32)
        closesocket(socket_fd); WSACleanup();
#else
        close(socket_fd);
#endif
        return;
    }

    constexpr std::string_view query = "ZTAS_LOCATOR_V1";
    constexpr std::string_view reply = "ZTAS_LOCATOR_V1_OK";
    for (;;) {
        std::array<char, 64> payload{};
        sockaddr_in peer{};
#if defined(_WIN32)
        int peer_size = sizeof(peer);
#else
        socklen_t peer_size = sizeof(peer);
#endif
        const auto received = recvfrom(socket_fd, payload.data(),
            static_cast<int>(payload.size()), 0,
            reinterpret_cast<sockaddr*>(&peer), &peer_size);
        if (received != static_cast<int>(query.size()) ||
            std::string_view(payload.data(), query.size()) != query) continue;
        sendto(socket_fd, reply.data(), static_cast<int>(reply.size()), 0,
            reinterpret_cast<const sockaddr*>(&peer), peer_size);
    }
}

void start_locator_responder() {
    if (!env_flag("ZTAS_LOCATOR_ENABLED", true)) return;
    try {
        const auto port = std::stoul(env_or_default("ZTAS_LOCATOR_PORT", "8021"));
        if (port == 0 || port > 65535) return;
        std::thread(run_locator_responder, static_cast<unsigned short>(port)).detach();
        std::cout << "ZTAS Locator LAN dang lang nghe UDP " << port << ".\n";
    } catch (const std::exception&) {
        std::cerr << "Bo qua ZTAS Locator: ZTAS_LOCATOR_PORT khong hop le.\n";
    }
}

bool valid_mac_address(const std::string& value) {
    if (value.size() != 17) return false;
    for (std::size_t index = 0; index < value.size(); ++index) {
        if (index % 3 == 2) {
            if (value[index] != ':' && value[index] != '-') return false;
        } else if (!std::isxdigit(static_cast<unsigned char>(value[index]))) {
            return false;
        }
    }
    return true;
}

bool valid_ip_address(const std::string& value) {
    in_addr ipv4{};
    in6_addr ipv6{};
    return inet_pton(AF_INET, value.c_str(), &ipv4) == 1 ||
        inet_pton(AF_INET6, value.c_str(), &ipv6) == 1;
}

std::string trim_copy(std::string value) {
    const auto first = value.find_first_not_of(" \t");
    if (first == std::string::npos) return "";
    const auto last = value.find_last_not_of(" \t");
    return value.substr(first, last - first + 1);
}

bool is_loopback_address(const std::string& address) {
    return address == "127.0.0.1" || address == "::1" ||
        address == "::ffff:127.0.0.1";
}

// Chi doc X-Forwarded-For khi Caddy chay tren cung may da ket noi qua
// loopback va che do nay duoc bat tuong minh. Ket noi truc tiep tu mang LAN
// khong the tu khai bao header nay de gia mao IP thiet bi.
std::string client_source_ip(const httplib::Request& request) {
    const std::string remote_ip = request.remote_addr.empty()
        ? "unknown"
        : request.remote_addr;
    // Caddy cua ZTAS luon reverse proxy tu loopback. Tin X-Forwarded-For trong
    // truong hop nay de nhan dung IP may khach, ke ca khi server duoc chay
    // truc tiep thay vi qua Makefile. Header tu bat ky may LAN nao van bi bo
    // qua, vi remote_addr khi do khong phai loopback.
    static const bool trust_loopback_proxy =
        env_flag("ZTAS_TRUST_LOOPBACK_PROXY", true);

    if (!trust_loopback_proxy || !is_loopback_address(remote_ip) ||
        !request.has_header("X-Forwarded-For")) {
        return remote_ip;
    }

    const std::string forwarded = request.get_header_value("X-Forwarded-For");
    const std::string candidate = trim_copy(
        forwarded.substr(0, forwarded.find(','))
    );
    return valid_ip_address(candidate) ? candidate : remote_ip;
}

// With direct HTTP (no trusted reverse proxy), a connection from the server
// to its own LAN address has the same TCP peer and local endpoint address.
// Never infer this from Host or forwarded headers supplied by a client.
bool is_server_request(const httplib::Request& request) {
    const std::string source = client_source_ip(request);
    if (is_loopback_address(source)) return true;
    return !env_flag("ZTAS_TRUST_LOOPBACK_PROXY", true) &&
        !request.remote_addr.empty() && valid_ip_address(request.remote_addr) &&
        request.remote_addr == request.local_addr && source == request.remote_addr;
}

std::string secure_cookie_attribute() {
    return env_flag("ZTAS_SECURE_COOKIES", false) ? "; Secure" : "";
}

std::optional<std::string> read_text_file(
    const std::string& path
) {
    std::ifstream file(path);
    if (!file) {
        return std::nullopt;
    }

    std::stringstream content;
    content << file.rdbuf();
    return content.str();
}

std::optional<std::string> read_binary_file(
    const std::string& path
) {
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        return std::nullopt;
    }

    std::stringstream content;
    content << file.rdbuf();
    return content.str();
}

std::optional<json> read_json_file(const std::string& path) {
    std::ifstream file(path);
    if (!file) {
        return std::nullopt;
    }

    try {
        return json::parse(file);
    } catch (const json::parse_error&) {
        return std::nullopt;
    }
}

json device_inventory(
    const json& policy_data,
    const json& audit_events,
    const json& users_data,
    bool include_all_devices = false
) {
    json devices = json::array();
    std::unordered_map<std::string, std::size_t> indexes;
    if (policy_data.contains("devices")) {
        for (auto iterator = policy_data.at("devices").begin();
             iterator != policy_data.at("devices").end();
             ++iterator) {
            const std::string id = iterator.key();
            const json& source = iterator.value();
            const bool registered = source.value("registered", false);

            indexes[id] = devices.size();
            devices.push_back({
                {"id", id},
                {"registered", registered},
                {"trust_level", source.value("trust_level", 0)},
                {"location_id", source.value("location_id", "unknown")},
                {"device_name", source.value("device_name", id)},
                {"device_type", source.value("device_type", "unknown")},
                {"enrollment_profile", source.value("enrollment_profile", "manual")},
                {"lifecycle_status", source.value(
                    "lifecycle_status", registered ? "ACTIVE" : "REVOKED"
                )},
                {"status", registered ? "IDENTIFIED" : "UNIDENTIFIED"},
                {"assigned_accounts", json::array()},
                {"approved", false},
                {"last_event", nullptr},
                {"last_seen", 0}
            });
        }
    }

    // Gan tai khoan vao thiet bi de Dashboard the hien ro danh tinh + thiet bi.
    // Admin voi "*" duoc hien tren moi thiet bi nhu quyen quan tri toan cuc.
    if (users_data.contains("users") && users_data.at("users").is_array()) {
        for (const auto& user : users_data.at("users")) {
            const std::string username = user.value("username", "");
            const std::string role = user.value("role", "");
            if (username.empty() || !user.contains("allowed_device_ids") ||
                !user.at("allowed_device_ids").is_array()) {
                continue;
            }

            for (const auto& allowed_id : user.at("allowed_device_ids")) {
                if (!allowed_id.is_string()) {
                    continue;
                }

                const std::string device_id = allowed_id.get<std::string>();
                const json account = {
                    {"username", username},
                    {"role", role},
                    {"scope", device_id == "*" ? "all" : "device"}
                };

                if (device_id == "*") {
                    for (const auto& [id, index] : indexes) {
                        devices.at(index)["assigned_accounts"].push_back(account);
                    }
                } else if (indexes.find(device_id) != indexes.end()) {
                    devices.at(indexes.at(device_id))["assigned_accounts"]
                        .push_back(account);
                    devices.at(indexes.at(device_id))["approved"] = true;
                }
            }
        }
    }

    // Bang trang thai chi hien thiet bi hoat dong da gan tai khoan; kho quan
    // tri thi giu ca thiet bi bi thu hoi, bi chan va chua duoc gan tai khoan.
    json visible_devices = json::array();
    indexes.clear();
    for (const auto& device : devices) {
        if (!include_all_devices &&
            (!device.value("registered", false) ||
             !device.value("approved", false))) {
            continue;
        }

        json visible_device = device;
        visible_device.erase("approved");
        indexes[visible_device.value("id", "")] = visible_devices.size();
        visible_devices.push_back(visible_device);
    }
    devices = std::move(visible_devices);

    for (const auto& event : audit_events) {
        const std::string id = event.value("device_id", "");
        if (id.empty()) {
            continue;
        }

        if (indexes.find(id) == indexes.end()) {
            // Thiet bi la/thu hoi/xoa chi duoc ghi trong audit, khong hien dashboard.
            continue;
        }

        json& device = devices.at(indexes.at(id));
        const std::string event_type = event.value("event_type", "");

        if (event_type == "DEVICE_PROVISION_SKIPPED" ||
            event_type == "DEVICE_REVOKED") {
            device["status"] = "UNIDENTIFIED";
        } else if (event_type == "DEVICE_ENROLLED" ||
                   event_type == "DEVICE_REENROLLED") {
            device["status"] = "IDENTIFIED";
        } else if (event_type == "AUTHZ_DECISION") {
            if (!event.value("device_key_verified", false)) {
                device["status"] = "UNIDENTIFIED";
            } else if (event.value("effect", "") == "STEP_UP") {
                device["status"] = "STEP_UP";
            } else {
                device["status"] = "IDENTIFIED";
            }
        }

        device["last_event"] = event;
        device["last_seen"] = event.value("timestamp_epoch", 0LL);
    }

    int identified = 0;
    int unidentified = 0;
    int step_up = 0;

    for (const auto& device : devices) {
        const std::string status = device.value("status", "UNIDENTIFIED");
        identified += status == "IDENTIFIED";
        unidentified += status == "UNIDENTIFIED";
        step_up += status == "STEP_UP";
    }

    return {
        {"devices", devices},
        {"summary", {
            {"total", devices.size()},
            {"identified", identified},
            {"unidentified", unidentified},
            {"step_up", step_up}
        }}
    };
}

void send_json(
    httplib::Response& response,
    int status,
    const json& body
) {
    response.status = status;
    response.set_content(
        body.dump(),
        "application/json; charset=utf-8"
    );
}

void send_text_file(
    httplib::Response& response,
    const std::string& path,
    const char* content_type
) {
    const auto content = read_text_file(path);
    if (!content.has_value()) {
        send_json(response, 404, {
            {"error", "STATIC_FILE_NOT_FOUND"}
        });
        return;
    }

    response.set_header("Cache-Control", "no-store");
    response.set_content(*content, content_type);
}

std::optional<std::string> read_bearer_token(
    const httplib::Request& request
) {
    if (request.has_header("Authorization")) {
        const std::string header =
            request.get_header_value("Authorization");

        constexpr std::string_view prefix = "Bearer ";

        if (header.rfind(prefix, 0) == 0 &&
            header.size() > prefix.size()) {
            return header.substr(prefix.size());
        }
    }

    if (!request.has_header("Cookie")) {
        return std::nullopt;
    }

    std::stringstream cookies(request.get_header_value("Cookie"));
    std::string cookie;

    while (std::getline(cookies, cookie, ';')) {
        const auto equal = cookie.find('=');
        if (equal == std::string::npos) {
            continue;
        }

        std::string name = cookie.substr(0, equal);
        std::string value = cookie.substr(equal + 1);
        name.erase(0, name.find_first_not_of(" \t"));
        value.erase(0, value.find_first_not_of(" \t"));

        if ((name == "ZTAS_SESSION_TOKEN" ||
             name == "ZTAS_ADMIN_TOKEN") && !value.empty()) {
            return value;
        }
    }

    return std::nullopt;
}

std::optional<std::string> read_cookie_value(
    const httplib::Request& request,
    const std::string& expected_name
) {
    if (!request.has_header("Cookie")) return std::nullopt;
    std::stringstream cookies(request.get_header_value("Cookie"));
    std::string cookie;
    while (std::getline(cookies, cookie, ';')) {
        const auto equal = cookie.find('=');
        if (equal == std::string::npos) continue;
        std::string name = cookie.substr(0, equal);
        std::string value = cookie.substr(equal + 1);
        name.erase(0, name.find_first_not_of(" \t"));
        value.erase(0, value.find_first_not_of(" \t"));
        if (name == expected_name && !value.empty()) return value;
    }
    return std::nullopt;
}

std::string create_browser_device_proof() {
    std::array<unsigned char, 32> bytes{};
    if (RAND_bytes(bytes.data(), static_cast<int>(bytes.size())) != 1) {
        return "";
    }
    static constexpr char digits[] = "0123456789abcdef";
    std::string proof = "bdp_";
    proof.reserve(4 + bytes.size() * 2);
    for (const unsigned char value : bytes) {
        proof.push_back(digits[(value >> 4) & 0x0f]);
        proof.push_back(digits[value & 0x0f]);
    }
    return proof;
}

bool account_allows_device(
    const AccessSubject& subject,
    const std::string& device_id
) {
    const auto has_id = [&subject](const std::string& id) {
        return std::find(
            subject.allowed_device_ids.begin(),
            subject.allowed_device_ids.end(),
            id
        ) != subject.allowed_device_ids.end();
    };
    return has_id(device_id) || has_id("*");
}

std::optional<AccessSubject> authenticate_request(
    const httplib::Request& request,
    const AuthService& auth_service,
    httplib::Response& response
) {
    const auto token = read_bearer_token(request);

    const auto subject = token.has_value()
        ? auth_service.verify_token(*token)
        : std::nullopt;

    if (!subject.has_value()) {
        send_json(response, 401, {
            {"error", "UNAUTHENTICATED"},
            {"message", "Can dang nhap bang access token hop le"}
        });
    }

    return subject;
}

bool has_admin_session(
    const httplib::Request& request,
    const AuthService& auth_service
) {
    if (!is_server_request(request)) return false;
    const auto token = read_bearer_token(request);
    const auto subject = token.has_value()
        ? auth_service.verify_token(*token)
        : std::nullopt;

    return subject.has_value() && subject->role == "admin";
}

bool has_authenticated_session(
    const httplib::Request& request,
    const AuthService& auth_service
) {
    const auto token = read_bearer_token(request);
    return token.has_value() && auth_service.verify_token(*token).has_value();
}

std::optional<AccessSubject> authenticate_admin_request(
    const httplib::Request& request,
    const AuthService& auth_service,
    httplib::Response& response
) {
    if (!is_server_request(request)) {
        send_json(response, 403, {{"error", "ADMIN_LOCAL_ONLY"}});
        return std::nullopt;
    }
    const auto subject = authenticate_request(request, auth_service, response);
    if (!subject.has_value()) {
        return std::nullopt;
    }

    if (subject->role != "admin") {
        send_json(response, 403, {
            {"error", "ADMIN_ROLE_REQUIRED"},
            {"message", "Chi role admin duoc phep quan ly thiet bi"}
        });
        return std::nullopt;
    }

    return subject;
}

json decision_json(const AccessDecision& decision) {
    return {
        {"effect", decision.effect},
        {"rule_id", decision.rule_id},
        {"reason_code", decision.reason_code},
        {"severity", decision.severity},
        {"policy_version", decision.policy_version},
        {"current_auth_level", decision.current_auth_level},
        {"required_auth_level", decision.required_auth_level},
        {"resource_id", decision.resource_id}
    };
}

void handle_document_request(
    const httplib::Request& request,
    httplib::Response& response,
    const AuthService& auth_service,
    const DeviceRegistry& device_registry,
    MfaService& mfa_service,
    const AuditLogger& audit_logger,
    const AccessService& access_service,
    const DeviceDiscoveryService& discovery_service,
    const SecureDataStore& data_store,
    const ProtectedResource& resource,
    const std::optional<std::pair<std::string, std::string>>& stored_file = std::nullopt
) {
    const auto subject =
        authenticate_request(request, auth_service, response);

    if (!subject.has_value()) {
        return;
    }

    if (!request.has_header("X-Device-ID") ||
        !request.has_header("X-Location-ID")) {
        send_json(response, 400, {
            {"error", "MISSING_ACCESS_CONTEXT"},
            {"message", "X-Device-ID va X-Location-ID la bat buoc"}
        });
        return;
    }

    const std::string device_id =
        request.get_header_value("X-Device-ID");

    if (mfa_service.is_device_locked(device_id)) {
        audit_logger.write({
            {"event_type", "MFA_DEVICE_ACCESS_DENY"},
            {"username", subject->username},
            {"device_id", device_id},
            {"reason_code", "MFA_DEVICE_LOCKED"},
            {"severity", "critical"}
        });
        send_json(response, 423, {
            {"error", "MFA_DEVICE_LOCKED"},
            {"message", "Thiet bi bi khoa sau 3 lan nhap sai ma MFA. Chi admin moi co the go khoa."}
        });
        return;
    }

    if (subject->auth_level > 1 &&
        (subject->mfa_challenge_id.empty() ||
         !mfa_service.is_challenge_active(
             subject->mfa_challenge_id, subject->username))) {
        audit_logger.write({
            {"event_type", "MFA_SESSION_REVOKED"},
            {"username", subject->username},
            {"reason_code", "MFA_CODE_REVOKED_OR_EXPIRED"},
            {"severity", "high"}
        });
        send_json(response, 401, {
            {"error", "MFA_SESSION_REVOKED"},
            {"message", "Quyen Step-Up da bi thu hoi hoac het han"}
        });
        return;
    }

    const std::string device_key =
        request.has_header("X-Device-Key")
            ? request.get_header_value("X-Device-Key")
            : "";

    const std::string source_ip = client_source_ip(request);

    const bool managed_reader_session =
        !subject->reader_device_id.empty() &&
        subject->reader_device_id == device_id &&
        subject->reader_location_id == request.get_header_value("X-Location-ID");
    const bool source_ip_matches_device =
        device_registry.verify_source_ip(device_id, source_ip);
    const bool source_ip_verified = source_ip_matches_device ||
        managed_reader_session;
    const bool device_key_verified = device_registry.verify(device_id, device_key) ||
        managed_reader_session;

    ProtectedResource effective_resource = resource;
    // Built-in sample content predates per-document ACLs; preserve its
    // original unit restriction. The file-list UI uses the zone policy.
    if (!stored_file.has_value()) effective_resource.zone_access = false;
    const AccessRequest access_request{
        *subject,
        device_id,
        request.get_header_value("X-Location-ID"),
        device_key_verified,
        source_ip,
        source_ip_verified,
        effective_resource,
        "read"
    };

    const AccessDecision decision =
        access_service.authorize(access_request);

    // OPA tren Docker Desktop Windows co the cap nhat file policy cham hon
    // dich vu chinh. Mot thiet bi da duoc cap phat khong duoc quay lai hang
    // cho chi vi OPA chua nap xong ban ghi moi.
    if (decision.reason_code == "DEVICE_NOT_REGISTERED" &&
        !device_registry.is_active_registered(device_id)) {
        const DiscoveryResult discovery = discovery_service.record_attempt(
            device_id,
            request.get_header_value("X-Location-ID"),
            source_ip,
            request.has_header("User-Agent")
                ? request.get_header_value("User-Agent")
                : "unknown"
        );

        if (discovery.success && discovery.first_seen) {
            audit_logger.write({
                {"event_type", "DEVICE_DISCOVERED"},
                {"device_id", device_id},
                {"location_id", request.get_header_value("X-Location-ID")},
                {"username", subject->username},
                {"reason_code", "PENDING_ADMIN_APPROVAL"},
                {"severity", "medium"}
            });
        }
    }

    if (!decision.policy_available) {
        send_json(response, 502, {
            {"error", decision.reason_code},
            {"rule_id", decision.rule_id},
            {"message", "Policy Engine khong phan hoi"}
        });
        return;
    }

    json body = decision_json(decision);

    if (decision.effect == "STEP_UP") {
        const MfaChallenge challenge = mfa_service.issue_challenge(
            *subject,
            decision.required_auth_level,
            device_id,
            decision.resource_id
        );

        if (challenge.challenge_id.empty()) {
            audit_logger.write({
                {"event_type", "MFA_CHALLENGE_ERROR"},
                {"username", subject->username},
                {"reason_code", "OTP_GENERATION_FAILED"}
            });
            send_json(response, 500, {
                {"error", "OTP_GENERATION_FAILED"}
            });
            return;
        }

        if (challenge.already_used) {
            body["mfa_status"] = "SESSION_CODE_ALREADY_USED";
            body["message"] = "Ma Step-Up da duoc dung trong phien nay. Dang xuat roi dang nhap lai de gui yeu cau ma moi.";
            send_json(response, 403, body);
            return;
        }

        if (!challenge.already_requested) {
            audit_logger.write({
                {"event_type", "MFA_CHALLENGE_ISSUED"},
                {"username", subject->username},
                {"challenge_id", challenge.challenge_id},
                {"required_auth_level", challenge.required_auth_level},
                {"expires_at", challenge.expires_at}
            });
        }

        body["challenge_id"] = challenge.challenge_id;
        body["expires_at"] = challenge.expires_at;
        body["challenge_type"] = "ADMIN_APPROVED_CODE";
        body["mfa_status"] = "PENDING_ADMIN_CODE";

        send_json(response, 403, body);
        return;
    }

    if (decision.is_permitted()) {
        if (stored_file.has_value()) {
            const auto doc = data_store.find_upload(stored_file->first, stored_file->second);
            if (!doc || !document_allowed(*doc, subject->organization_unit)) {
                audit_logger.write({{"event_type", "STORED_DOCUMENT_ACCESS_DENIED"},
                    {"username", subject->username}, {"device_id", device_id},
                    {"resource_id", resource.id}, {"stored_file", stored_file->second},
                    {"effect", "DENY"}, {"reason_code", "DOCUMENT_UNIT_NOT_ALLOWED"}, {"severity", "high"}});
                send_json(response, 404, {{"error", "STORED_DOCUMENT_NOT_FOUND_OR_NOT_ALLOWED"},
                    {"effect", "DENY"}, {"reason_code", "DOCUMENT_UNIT_NOT_ALLOWED"}});
                return;
            }
            audit_logger.write({{"event_type", "STORED_DOCUMENT_READ"},
                {"username", subject->username}, {"device_id", device_id},
                {"resource_id", resource.id}, {"stored_file", doc->filename}, {"severity", "info"}});
            response.set_header("Content-Disposition", "attachment; filename=\"" + doc->filename + "\"");
            response.set_content(doc->content, document_content_type(fs::path(doc->filename)));
            return;
        }

        const auto document = data_store.find_document(resource.id);
        if (!document.has_value()) {
            audit_logger.write({
                {"event_type", "DATA_STORE_ERROR"},
                {"username", subject->username},
                {"device_id", device_id},
                {"resource_id", resource.id},
                {"reason_code", "DOCUMENT_NOT_FOUND_IN_DATABASE"},
                {"severity", "critical"}
            });
            send_json(response, 500, {
                {"error", "DOCUMENT_NOT_FOUND_IN_DATABASE"}
            });
            return;
        }

        // Noi dung chi duoc doc tu CSDL sau khi OPA da tra PERMIT.
        body["content"] = document->content;
        body["title"] = document->title;
        body["data_zone"] = document->zone_id;
        send_json(response, 200, body);
        return;
    }

    // DENY va STEP_UP khong bao gio duoc nhan noi dung tai lieu.
    send_json(response, 403, body);
}

} // namespace

int main() {
    start_locator_responder();
    const std::string opa_host =
        env_or_default("OPA_HOST", "127.0.0.1");

    const std::string users_file =
        env_or_default("USERS_FILE", "data/users.json");

    const std::string audit_log_directory =
        env_or_default("AUDIT_LOG_DIRECTORY", "data/logs");

    const std::string device_credentials_file =
        env_or_default(
            "DEVICE_CREDENTIALS_FILE",
            "data/device_credentials.json"
        );

    const std::string dashboard_file =
        env_or_default("DASHBOARD_FILE", "web/dashboard.html");

    const std::string logs_file =
        env_or_default("LOGS_FILE", "web/logs.html");

    const std::string accounts_file =
        env_or_default("ACCOUNTS_FILE", "web/accounts.html");

    const std::string documents_file =
        env_or_default("DOCUMENTS_FILE", "web/documents.html");

    const std::string setup_file =
        env_or_default("SETUP_FILE", "web/setup.html");

    const std::string admin_login_file =
        env_or_default("ADMIN_LOGIN_FILE", "web/admin-login.html");

    const std::string connect_device_file =
        env_or_default("CONNECT_DEVICE_FILE", "web/connect-device.html");

    const std::string devices_policy_file =
        env_or_default("DEVICES_POLICY_FILE", "policies/devices.json");

    const std::string locations_policy_file =
        env_or_default("LOCATIONS_POLICY_FILE", "policies/locations.json");

    const std::string device_environment_directory =
        env_or_default("DEVICE_ENVIRONMENT_DIRECTORY", "runtime/devices");

    const std::string pending_devices_file =
        env_or_default("PENDING_DEVICES_FILE", "data/pending_devices.json");

    const std::string device_security_settings_file =
        env_or_default(
            "DEVICE_SECURITY_SETTINGS_FILE",
            "data/device_security_settings.json"
        );

    const std::string enrollment_codes_file =
        env_or_default("ENROLLMENT_CODES_FILE", "data/enrollment_codes.json");

    const std::string mfa_device_locks_file =
        env_or_default("MFA_DEVICE_LOCKS_FILE", "data/mfa_device_locks.json");

    const std::string data_store_file =
        env_or_default("DATA_STORE_FILE", "data/ztas.db");

    const std::string document_storage_directory =
        env_or_default("DOCUMENT_STORAGE_DIRECTORY", "data/documents");

    const std::string web_assets_directory =
        env_or_default("WEB_ASSETS_DIRECTORY", "web/assets");

    const std::string web_root_directory =
        env_or_default("WEB_ROOT_DIRECTORY", "web");

    const std::string token_secret =
        env_or_default("APP_TOKEN_SECRET", "");

    // Khi dat Caddy tren cung may, chi mo backend qua loopback. Caddy la diem
    // vao HTTPS duy nhat; khong de client bo qua TLS bang cong 8020.
    const std::string server_bind_address =
        env_or_default("ZTAS_BIND_ADDRESS", "0.0.0.0");

    int server_port = 8020;
    try {
        const std::string port_text = env_or_default("ZTAS_PORT", "8020");
        std::size_t consumed = 0;
        const auto parsed = std::stoul(port_text, &consumed);
        if (consumed != port_text.size() || parsed == 0 || parsed > 65535) throw std::invalid_argument("port");
        server_port = static_cast<int>(parsed);
    } catch (const std::exception&) {
        std::cerr << "ZTAS_PORT khong hop le\n";
        return 1;
    }

    if (token_secret.size() < 32) {
        std::cerr
            << "APP_TOKEN_SECRET phai co it nhat 32 ky tu\n";
        return 1;
    }

    std::error_code storage_error;
    for (const auto zone : kDocumentZones) {
        fs::create_directories(
            fs::path(document_storage_directory) / std::string(zone),
            storage_error
        );
        if (storage_error) {
            std::cerr << "Khong the tao thu muc luu tai lieu: "
                      << storage_error.message() << '\n';
            return 1;
        }
    }

    const AuthService auth_service(
        users_file,
        token_secret
    );

    int opa_port = 8181;
    try {
        const auto configured = env_or_default("OPA_PORT", "8181");
        std::size_t parsed = 0;
        opa_port = std::stoi(configured, &parsed);
        if (parsed != configured.size() || opa_port < 1 || opa_port > 65535) throw std::invalid_argument("invalid port");
    } catch (const std::exception&) {
        std::cerr << "OPA_PORT khong hop le" << std::endl;
        return 1;
    }
    const PolicyClient policy_client(opa_host, opa_port);
    const AuditLogger audit_logger(audit_log_directory);
    const SecureDataStore data_store(data_store_file);
    const DeviceRegistry device_registry(
        device_credentials_file,
        devices_policy_file
    );
    const DeviceDiscoveryService discovery_service(pending_devices_file);
    DeviceSecuritySettingsService device_security_settings(
        device_security_settings_file
    );
    const EnrollmentCodeService enrollment_code_service(enrollment_codes_file);
    const DeviceManagementService device_management_service(
        devices_policy_file,
        locations_policy_file,
        device_credentials_file,
        device_environment_directory,
        users_file
    );
    MfaService mfa_service(token_secret, mfa_device_locks_file);
    const AccessService access_service(
        policy_client,
        audit_logger,
        data_store
    );

    if (!data_store.is_ready()) {
        std::cerr << "Khong the khoi tao CSDL PoC: "
                  << data_store.error_message() << std::endl;
        return 1;
    }

    httplib::Server server;
    // Gioi han tai lieu 25 MiB va phan du cho multipart/form-data.
    server.set_payload_max_length(26 * 1024 * 1024);

    // Admin is restricted to the machine running ZTAS.
    server.set_pre_routing_handler([&auth_service](
        const httplib::Request& request, httplib::Response& response
    ) {
        const bool local = is_server_request(request);
        const std::string path = request.path;
        if (!local) {
            const auto token = read_bearer_token(request);
            if (token.has_value()) {
                const auto subject = auth_service.verify_token(*token);
                if (subject.has_value() && subject->role == "admin") {
                    send_json(response, 403, {{"error", "ADMIN_LOCAL_ONLY"}});
                    return httplib::Server::HandlerResponse::Handled;
                }
            }
            if (path == "/admin/login" || path == "/setup" || path.rfind("/api/setup/", 0) == 0) {
                send_json(response, 403, {{"error", "ADMIN_LOCAL_ONLY"}});
                return httplib::Server::HandlerResponse::Handled;
            }
        }
        return httplib::Server::HandlerResponse::Unhandled;
    });

    server.Get("/health", [&opa_host, &data_store](
        const httplib::Request&,
        httplib::Response& response
    ) {
        send_json(response, 200, {
            {"service", "ztas"},
            {"status", "UP"},
            {"opa_host", opa_host},
            {"admin_approved_mfa", true},
            {"data_store", data_store.is_ready() ? "UP" : "DOWN"}
        });
    });

    server.Get("/", [](const httplib::Request&, httplib::Response& response) {
        response.set_redirect("/dashboard");
    });

    const auto serve_login_page = [
        &auth_service,
        &admin_login_file
    ](
        const httplib::Request& request,
        httplib::Response& response
    ) {
        const auto token = read_bearer_token(request);
        const auto subject = token.has_value()
            ? auth_service.verify_token(*token)
            : std::nullopt;

        if (subject.has_value()) {
            const std::string next = request.has_param("next")
                ? request.get_param_value("next") : "";
            const bool allowed_next = next == "/documents" ||
                (subject->role == "admin" &&
                    (next == "/dashboard" || next == "/logs" ||
                     next == "/accounts"));
            response.set_redirect(allowed_next ? next :
                (subject->role == "admin" ? "/dashboard" : "/documents"));
            return;
        }

        send_text_file(
            response, admin_login_file, "text/html; charset=utf-8"
        );
    };

    server.Get("/login", serve_login_page);
    server.Get("/admin/login", serve_login_page);

    // Trang cong khai dung tren may moi. Trang nay khong tao phien dang nhap
    // va chi gui yeu cau cho admin sau khi xac minh Account Key.
    server.Get("/connect-device", [&connect_device_file](
        const httplib::Request&,
        httplib::Response& response
    ) {
        send_text_file(response, connect_device_file, "text/html; charset=utf-8");
    });

    server.Get("/dashboard", [
        &auth_service,
        &dashboard_file
    ](
        const httplib::Request& request,
        httplib::Response& response
    ) {
        if (!has_admin_session(request, auth_service)) {
            response.set_redirect("/login?next=/dashboard");
            return;
        }
        send_text_file(response, dashboard_file, "text/html; charset=utf-8");
    });

    server.Get("/logs", [
        &auth_service,
        &logs_file
    ](
        const httplib::Request& request,
        httplib::Response& response
    ) {
        if (!has_admin_session(request, auth_service)) {
            response.set_redirect("/login?next=/logs");
            return;
        }
        send_text_file(response, logs_file, "text/html; charset=utf-8");
    });

    server.Get("/accounts", [
        &auth_service,
        &accounts_file
    ](
        const httplib::Request& request,
        httplib::Response& response
    ) {
        if (!has_admin_session(request, auth_service)) {
            response.set_redirect("/login?next=/accounts");
            return;
        }
        send_text_file(response, accounts_file, "text/html; charset=utf-8");
    });

    // Menu Tai lieu dung chung phien dang nhap cua he thong, khong co form
    // dang nhap thu hai tren giao dien.
    server.Get("/documents", [&auth_service, &documents_file](
        const httplib::Request& request,
        httplib::Response& response
    ) {
        if (!has_authenticated_session(request, auth_service)) {
            response.set_redirect("/login?next=/documents");
            return;
        }
        send_text_file(response, documents_file, "text/html; charset=utf-8");
    });

    server.Get("/setup", [&setup_file](
        const httplib::Request&,
        httplib::Response& response
    ) {
        send_text_file(response, setup_file, "text/html; charset=utf-8");
    });

    server.Get("/manifest.webmanifest", [&web_root_directory](
        const httplib::Request&,
        httplib::Response& response
    ) {
        send_text_file(
            response,
            web_root_directory + "/manifest.webmanifest",
            "application/manifest+json; charset=utf-8"
        );
    });

    server.Get("/service-worker.js", [&web_root_directory](
        const httplib::Request&,
        httplib::Response& response
    ) {
        send_text_file(
            response,
            web_root_directory + "/service-worker.js",
            "application/javascript; charset=utf-8"
        );
    });

    server.Get("/assets/app-icon.svg", [&web_assets_directory](
        const httplib::Request&,
        httplib::Response& response
    ) {
        send_text_file(
            response,
            web_assets_directory + "/app-icon.svg",
            "image/svg+xml"
        );
    });

    server.Get("/assets/ptit-logo.png", [&web_assets_directory](
        const httplib::Request&,
        httplib::Response& response
    ) {
        const auto content = read_binary_file(
            web_assets_directory + "/ptit-logo.png"
        );
        if (!content.has_value()) {
            send_json(response, 404, {{"error", "STATIC_FILE_NOT_FOUND"}});
            return;
        }
        response.set_content(*content, "image/png");
    });

    server.Get("/assets/ptit-logo-white.png", [&web_assets_directory](
        const httplib::Request&,
        httplib::Response& response
    ) {
        const auto content = read_binary_file(
            web_assets_directory + "/ptit-logo-white.png"
        );
        if (!content.has_value()) {
            send_json(response, 404, {{"error", "STATIC_FILE_NOT_FOUND"}});
            return;
        }
        response.set_content(*content, "image/png");
    });

    server.Get("/assets/common.css", [&web_assets_directory](
        const httplib::Request&,
        httplib::Response& response
    ) {
        send_text_file(
            response,
            web_assets_directory + "/common.css",
            "text/css; charset=utf-8"
        );
    });

    server.Get("/assets/dashboard.css", [&web_assets_directory](
        const httplib::Request&,
        httplib::Response& response
    ) {
        send_text_file(
            response,
            web_assets_directory + "/dashboard.css",
            "text/css; charset=utf-8"
        );
    });

    server.Get("/assets/logs.css", [&web_assets_directory](
        const httplib::Request&,
        httplib::Response& response
    ) {
        send_text_file(
            response,
            web_assets_directory + "/logs.css",
            "text/css; charset=utf-8"
        );
    });

    server.Get("/assets/dashboard.js", [&web_assets_directory](
        const httplib::Request&,
        httplib::Response& response
    ) {
        send_text_file(
            response,
            web_assets_directory + "/dashboard.js",
            "application/javascript; charset=utf-8"
        );
    });

    server.Get("/assets/logs.js", [&web_assets_directory](
        const httplib::Request&,
        httplib::Response& response
    ) {
        send_text_file(
            response,
            web_assets_directory + "/logs.js",
            "application/javascript; charset=utf-8"
        );
    });

    server.Get("/assets/accounts.css", [&web_assets_directory](
        const httplib::Request&,
        httplib::Response& response
    ) {
        send_text_file(
            response,
            web_assets_directory + "/accounts.css",
            "text/css; charset=utf-8"
        );
    });

    server.Get("/assets/documents.css", [&web_assets_directory](
        const httplib::Request&,
        httplib::Response& response
    ) {
        send_text_file(
            response,
            web_assets_directory + "/documents.css",
            "text/css; charset=utf-8"
        );
    });

    server.Get("/assets/common.js", [&web_assets_directory](
        const httplib::Request&,
        httplib::Response& response
    ) {
        send_text_file(
            response,
            web_assets_directory + "/common.js",
            "application/javascript; charset=utf-8"
        );
    });

    server.Get("/assets/accounts.js", [&web_assets_directory](
        const httplib::Request&,
        httplib::Response& response
    ) {
        send_text_file(
            response,
            web_assets_directory + "/accounts.js",
            "application/javascript; charset=utf-8"
        );
    });

    server.Get("/assets/documents.js", [&web_assets_directory](
        const httplib::Request&,
        httplib::Response& response
    ) {
        send_text_file(
            response,
            web_assets_directory + "/documents.js",
            "application/javascript; charset=utf-8"
        );
    });

    server.Get("/assets/setup.css", [&web_assets_directory](
        const httplib::Request&,
        httplib::Response& response
    ) {
        send_text_file(
            response,
            web_assets_directory + "/setup.css",
            "text/css; charset=utf-8"
        );
    });

    server.Get("/assets/admin-login.css", [&web_assets_directory](
        const httplib::Request&,
        httplib::Response& response
    ) {
        send_text_file(
            response,
            web_assets_directory + "/admin-login.css",
            "text/css; charset=utf-8"
        );
    });

    server.Get("/assets/setup.js", [&web_assets_directory](
        const httplib::Request&,
        httplib::Response& response
    ) {
        send_text_file(
            response,
            web_assets_directory + "/setup.js",
            "application/javascript; charset=utf-8"
        );
    });

    server.Get("/assets/admin-login.js", [&web_assets_directory](
        const httplib::Request&,
        httplib::Response& response
    ) {
        send_text_file(
            response,
            web_assets_directory + "/admin-login.js",
            "application/javascript; charset=utf-8"
        );
    });

    server.Get("/assets/connect-device.js", [&web_assets_directory](
        const httplib::Request&,
        httplib::Response& response
    ) {
        send_text_file(
            response,
            web_assets_directory + "/connect-device.js",
            "application/javascript; charset=utf-8"
        );
    });

    server.Get("/api/audit", [&auth_service, &audit_logger](
        const httplib::Request& request,
        httplib::Response& response
    ) {
        const auto admin =
            authenticate_admin_request(request, auth_service, response);
        if (!admin.has_value()) {
            return;
        }
        std::size_t limit = 200;

        if (request.has_param("limit")) {
            try {
                limit = std::clamp<std::size_t>(
                    std::stoul(request.get_param_value("limit")),
                    1,
                    500
                );
            } catch (const std::exception&) {
                send_json(response, 400, {
                    {"error", "INVALID_AUDIT_LIMIT"}
                });
                return;
            }
        }

        std::string selected_date;
        if (request.has_param("date")) {
            selected_date = request.get_param_value("date");
            const bool date_is_valid = selected_date.size() == 10 &&
                selected_date[4] == '-' && selected_date[7] == '-' &&
                std::all_of(
                    selected_date.begin(), selected_date.end(),
                    [](unsigned char character) {
                        return character == '-' || std::isdigit(character);
                    }
                );

            if (!date_is_valid) {
                send_json(response, 400, {
                    {"error", "INVALID_AUDIT_DATE"}
                });
                return;
            }
        }

        const json events = selected_date.empty()
            ? audit_logger.read_recent(limit)
            : audit_logger.read_day(selected_date, limit);
        int permits = 0;
        int denies = 0;
        int step_ups = 0;
        int errors = 0;

        for (const auto& event : events) {
            const std::string effect = event.value("effect", "");
            const std::string event_type = event.value("event_type", "");

            permits += effect == "PERMIT" ||
                event_type == "LOGIN_PERMIT" ||
                event_type == "STEP_UP_PERMIT";
            denies += effect == "DENY" ||
                event_type == "LOGIN_DENY" ||
                event_type == "STEP_UP_DENY";
            step_ups += effect == "STEP_UP";
            errors += event_type.find("ERROR") != std::string::npos;
        }

        send_json(response, 200, {
            {"events", events},
            {"selected_date", selected_date},
            {"retention_days", 5},
            {"summary", {
                {"total", events.size()},
                {"permits", permits},
                {"denies", denies},
                {"step_ups", step_ups},
                {"errors", errors}
            }}
        });
    });

    server.Post("/api/audit/save", [
        &auth_service,
        &audit_logger
    ](
        const httplib::Request& request,
        httplib::Response& response
    ) {
        const auto admin =
            authenticate_admin_request(request, auth_service, response);
        if (!admin.has_value()) {
            return;
        }

        try {
            const json body = json::parse(request.body);
            const std::string date = body.value("date", "");
            const AuditSaveResult result = audit_logger.save_day(date);
            if (!result.success) {
                const int status = result.code == "AUDIT_LOG_NOT_FOUND" ? 404 : 400;
                send_json(response, status, {
                    {"error", result.code},
                    {"message", result.message}
                });
                return;
            }

            audit_logger.write({
                {"event_type", "AUDIT_LOG_SAVED"},
                {"actor", admin->username},
                {"audit_date", date},
                {"reason_code", "USER_SAVED_AUDIT_LOG"},
                {"severity", "info"}
            });
            send_json(response, 201, {{"message", result.message}});
        } catch (const json::exception&) {
            send_json(response, 400, {{"error", "INVALID_JSON"}});
        }
    });

    server.Get("/api/setup/status", [&auth_service](
        const httplib::Request&,
        httplib::Response& response
    ) {
        send_json(response, 200, {
            {"admin_password_setup_required",
             auth_service.admin_password_setup_required()}
        });
    });

    server.Post("/api/setup/admin-password", [
        &auth_service,
        &audit_logger
    ](
        const httplib::Request& request,
        httplib::Response& response
    ) {
        try {
            const json body = json::parse(request.body);
            const std::string password = body.value("password", "");
            const std::string confirmation = body.value("confirmation", "");

            if (password != confirmation) {
                send_json(response, 400, {
                    {"error", "PASSWORD_CONFIRMATION_MISMATCH"},
                    {"message", "Xac nhan mat khau khong khop"}
                });
                return;
            }

            const PasswordSetupResult result =
                auth_service.set_initial_admin_password(password);

            if (!result.success) {
                const int status =
                    result.code == "ADMIN_PASSWORD_ALREADY_CONFIGURED"
                        ? 409
                        : 400;
                send_json(response, status, {
                    {"error", result.code},
                    {"message", result.message}
                });
                return;
            }

            audit_logger.write({
                {"event_type", "ADMIN_PASSWORD_CONFIGURED"},
                {"username", "admin"},
                {"severity", "info"}
            });

            send_json(response, 201, {
                {"message", result.message}
            });
        } catch (const json::exception&) {
            send_json(response, 400, {
                {"error", "INVALID_JSON"}
            });
        }
    });

    server.Get("/api/devices", [
        &auth_service,
        &devices_policy_file,
        &users_file,
        &audit_logger
    ](
        const httplib::Request& request,
        httplib::Response& response
    ) {
        const auto admin =
            authenticate_admin_request(request, auth_service, response);
        if (!admin.has_value()) {
            return;
        }
        const auto policy_data = read_json_file(devices_policy_file);
        if (!policy_data.has_value()) {
            send_json(response, 500, {
                {"error", "DEVICES_POLICY_FILE_NOT_FOUND"}
            });
            return;
        }

        const json users_data =
            read_json_file(users_file).value_or(json::object());

        send_json(
            response,
            200,
            device_inventory(
                *policy_data,
                audit_logger.read_recent(500),
                users_data
            )
        );
    });

    // Kho quan tri hien ca thiet bi da thu hoi/bi chan/chua gan tai khoan.
    // Endpoint chi danh cho admin, khac voi Dashboard trang thai thu gon.
    server.Get("/api/server-inventory", [&auth_service](
        const httplib::Request& request, httplib::Response& response
    ) {
        response.set_header("Cache-Control", "no-store");
        if (!authenticate_admin_request(request, auth_service, response)) return;

        const auto inventory = server_inventory();
        if (inventory.is_null()) {
            send_json(response, 503, {{"error", "SERVER_INVENTORY_UNAVAILABLE"}});
            return;
        }
        send_json(response, 200, inventory);
    });

    server.Get("/api/device-inventory", [
        &auth_service,
        &devices_policy_file,
        &users_file,
        &audit_logger
    ](
        const httplib::Request& request,
        httplib::Response& response
    ) {
        const auto admin =
            authenticate_admin_request(request, auth_service, response);
        if (!admin.has_value()) return;

        const auto policy_data = read_json_file(devices_policy_file);
        if (!policy_data.has_value()) {
            send_json(response, 500, {
                {"error", "DEVICES_POLICY_FILE_NOT_FOUND"}
            });
            return;
        }
        const json users_data =
            read_json_file(users_file).value_or(json::object());
        send_json(response, 200, device_inventory(
            *policy_data,
            audit_logger.read_recent(1000),
            users_data,
            true
        ));
    });

    // An OPA denial remains a denial; the queue is a request for human review,
    // not a temporary bypass or proof that a device is trustworthy.
    server.Get("/api/trust-reviews", [&auth_service, &data_store, &devices_policy_file](
        const httplib::Request& request, httplib::Response& response) {
        if (!authenticate_admin_request(request, auth_service, response).has_value()) return;
        auto reviews = data_store.pending_trust_reviews();
        if (!reviews.is_array()) { send_json(response, 503, {{"error", "REVIEW_STORE_UNAVAILABLE"}}); return; }
        const auto devices = read_json_file(devices_policy_file);
        const auto resources = read_json_file(env_or_default("RESOURCES_POLICY_FILE", "policies/resources.json"));
        if (!devices || !resources) { send_json(response, 503, {{"error", "POLICY_DATA_UNAVAILABLE"}}); return; }
        for (auto& item : reviews) {
            const auto device_id = item.value("device_id", "");
            const auto resource_id = item.value("resource_id", "");
            item["current_trust"] = devices->value("devices", json::object()).value(device_id, json::object()).value("trust_level", 0);
            item["required_trust"] = resources->value("resources", json::object()).value(resource_id, json::object()).value("min_device_trust", 0);
        }
        send_json(response, 200, {{"requests", reviews}});
    });

    server.Post("/api/trust-reviews/resolve", [&auth_service, &data_store, &devices_policy_file, &policy_client, &audit_logger](
        const httplib::Request& request, httplib::Response& response) {
        const auto admin = authenticate_admin_request(request, auth_service, response);
        if (!admin) return;
        try {
            const auto body = json::parse(request.body);
            const auto id = body.value("id", 0LL);
            const auto status = body.value("status", "");
            if (id <= 0 || (status != "approved" && status != "rejected")) { send_json(response, 400, {{"error", "INVALID_REVIEW"}}); return; }
            auto reviews = data_store.pending_trust_reviews();
            if (!reviews.is_array()) { send_json(response, 503, {{"error", "REVIEW_STORE_UNAVAILABLE"}}); return; }
            auto it = std::find_if(reviews.begin(), reviews.end(), [id](const json& item) { return item.value("id", 0LL) == id; });
            if (it == reviews.end()) { send_json(response, 404, {{"error", "REVIEW_NOT_PENDING"}}); return; }
            const auto device_id = it->value("device_id", "");
            if (status == "approved") {
                const auto devices = read_json_file(devices_policy_file);
                const auto resources = read_json_file(env_or_default("RESOURCES_POLICY_FILE", "policies/resources.json"));
                if (!devices || !resources) { send_json(response, 503, {{"error", "POLICY_DATA_UNAVAILABLE"}}); return; }
                const auto device = devices->value("devices", json::object()).value(device_id, json::object());
                const auto resource = resources->value("resources", json::object()).value(it->value("resource_id", ""), json::object());
                const int required = resource.value("min_device_trust", 0);
                if (!device.value("registered", false) || device.value("lifecycle_status", "") != "ACTIVE" || required < 1 || device.value("trust_level", 0) < required) {
                    send_json(response, 409, {{"error", "TRUST_NOT_READY"}, {"message", "Can thiet bi hoat dong va muc Trust dat yeu cau truoc khi chap thuan"}}); return;
                }
                if (!policy_client.sync_devices_policy(devices_policy_file)) { send_json(response, 503, {{"error", "OPA_SYNC_FAILED"}, {"message", "Chua dong bo OPA; yeu cau van cho xu ly"}}); return; }
            } else {
                const auto devices = read_json_file(devices_policy_file);
                const auto resources = read_json_file(env_or_default("RESOURCES_POLICY_FILE", "policies/resources.json"));
                if (!devices || !resources) { send_json(response, 503, {{"error", "POLICY_DATA_UNAVAILABLE"}}); return; }
                const auto device = devices->value("devices", json::object()).value(device_id, json::object());
                const auto resource = resources->value("resources", json::object()).value(it->value("resource_id", ""), json::object());
                const int required = resource.value("min_device_trust", 0);
                if (device.value("registered", false) && device.value("lifecycle_status", "") == "ACTIVE" && required > 0 && device.value("trust_level", 0) >= required) {
                    send_json(response, 409, {{"error", "TRUST_ALREADY_RAISED"}, {"message", "Trust da dat nguong. Neu tu choi, hay ha Trust truoc; neu da dong y, chon Xac nhan da duyet."}}); return;
                }
            }
            if (!data_store.resolve_trust_review(id, status, admin->username)) { send_json(response, 409, {{"error", "REVIEW_ALREADY_RESOLVED"}}); return; }
            audit_logger.write({{"event_type", "DEVICE_TRUST_REVIEW_RESOLVED"}, {"actor", admin->username},
                {"device_id", device_id}, {"resource_id", it->value("resource_id", "")},
                {"review_id", id}, {"review_status", status}, {"severity", "high"}});
            send_json(response, 200, {{"status", status}, {"message", "Da xu ly yeu cau kiem tra thiet bi"}});
        } catch (const json::exception&) { send_json(response, 400, {{"error", "INVALID_JSON"}}); }
    });

    server.Get("/api/data-zones", [
        &auth_service,
        &data_store
    ](
        const httplib::Request& request,
        httplib::Response& response
    ) {
        const auto subject =
            authenticate_request(request, auth_service, response);
        if (!subject.has_value()) {
            return;
        }

        json zones = json::array();
        for (const auto& zone : data_store.list_zones()) {
            std::size_t visible_count = 0;
            for (const auto& doc : data_store.list_uploads(zone.zone_id)) {
                if (document_allowed(doc, subject->organization_unit)) ++visible_count;
            }
            zones.push_back({
                {"id", zone.zone_id},
                {"name", zone.display_name},
                {"sensitivity", zone.sensitivity},
                {"description", zone.description},
                {"sample_document_count", zone.document_count},
                {"document_count", visible_count},
                {"storage_path", "SQLite"}
            });
        }

        send_json(response, 200, {
            {"database", "SQLite + protected files"},
            {"zones", zones}
        });
    });

    server.Get("/api/document-organizations", [&auth_service](const httplib::Request& request, httplib::Response& response) {
        if (!authenticate_request(request, auth_service, response).has_value()) return;
        try { send_json(response, 200, {{"units", auth_service.list_organizations().at("units")}}); }
        catch (const std::exception&) { send_json(response, 500, {{"error", "ORGANIZATIONS_UNAVAILABLE"}}); }
    });

    server.Post("/api/data-zones/upload", [
        &data_store,
        &auth_service,
        &device_registry,
        &mfa_service,
        &access_service,
        &audit_logger
    ](
        const httplib::Request& request,
        httplib::Response& response
    ) {
        const auto subject =
            authenticate_request(request, auth_service, response);
        if (!subject.has_value()) return;

        if (!request.is_multipart_form_data() ||
            !request.form.has_field("zone_id") ||
            !request.form.has_field("recipients") ||
            !request.form.has_file("document") ||
            request.form.get_file_count("document") != 1) {
            send_json(response, 400, {{"error", "INVALID_UPLOAD_FORM"}});
            return;
        }

        const std::string zone_id = request.form.get_field("zone_id");
        const httplib::FormData file = request.form.get_file("document");
        const ProtectedResource* resource = resource_for_zone(zone_id);
        if (resource == nullptr ||
            !safe_document_name(file.filename)) {
            send_json(response, 400, {{"error", "INVALID_DOCUMENT_NAME_OR_ZONE"}});
            return;
        }
        if (file.content.empty() || file.content.size() > 25 * 1024 * 1024) {
            send_json(response, 413, {{"error", "INVALID_DOCUMENT_SIZE"}});
            return;
        }

        std::vector<std::string> recipients;
        try {
            const auto requested = json::parse(request.form.get_field("recipients"));
            if (!requested.is_array() || requested.empty() || requested.size() > 100) throw std::runtime_error("invalid recipients");
            const auto known = auth_service.list_organizations().at("units");
            for (const auto& item : requested) {
                const auto id = item.get<std::string>();
                bool exists = id == "shared";
                for (const auto& unit : known) if (unit.value("id", "") == id) exists = true;
                if (!exists || std::find(recipients.begin(), recipients.end(), id) != recipients.end()) throw std::runtime_error("invalid unit");
                recipients.push_back(id);
            }
            if (recipients.size() > 1 && std::find(recipients.begin(), recipients.end(), "shared") != recipients.end()) throw std::runtime_error("shared must stand alone");
        } catch (const std::exception&) {
            send_json(response, 400, {{"error", "INVALID_DOCUMENT_RECIPIENTS"}}); return;
        }

        // Quyen ghi duoc danh gia bang cung policy voi quyen doc.  Chi reader
        // token da gan voi mot thiet bi duoc cap phat moi duoc phep upload.
        if (!request.has_header("X-Device-ID") ||
            !request.has_header("X-Location-ID")) {
            send_json(response, 400, {{"error", "MISSING_ACCESS_CONTEXT"}});
            return;
        }
        const std::string device_id = request.get_header_value("X-Device-ID");
        const std::string location_id = request.get_header_value("X-Location-ID");
        if (mfa_service.is_device_locked(device_id)) {
            send_json(response, 423, {{"error", "MFA_DEVICE_LOCKED"}});
            return;
        }
        if (subject->auth_level > 1 &&
            (subject->mfa_challenge_id.empty() ||
             !mfa_service.is_challenge_active(
                 subject->mfa_challenge_id, subject->username))) {
            send_json(response, 401, {{"error", "MFA_SESSION_REVOKED"}});
            return;
        }

        const bool managed_reader_session =
            !subject->reader_device_id.empty() &&
            subject->reader_device_id == device_id &&
            subject->reader_location_id == location_id;
        if (!managed_reader_session) {
            send_json(response, 403, {
                {"error", "READER_CONTEXT_REQUIRED"},
                {"message", "Can dung phien doc da duoc gan voi thiet bi de tai tai lieu len"}
            });
            return;
        }

        const AccessRequest access_request{
            *subject,
            device_id,
            location_id,
            true,
            client_source_ip(request),
            true,
            *resource,
            "write"
        };
        const AccessDecision decision = access_service.authorize(access_request);
        if (!decision.policy_available) {
            send_json(response, 502, {{"error", decision.reason_code}});
            return;
        }
        if (decision.effect == "STEP_UP") {
            const MfaChallenge challenge = mfa_service.issue_challenge(
                *subject,
                decision.required_auth_level,
                device_id,
                decision.resource_id
            );
            json body = decision_json(decision);
            body["challenge_id"] = challenge.challenge_id;
            body["expires_at"] = challenge.expires_at;
            body["challenge_type"] = "ADMIN_APPROVED_CODE";
            body["mfa_status"] = "PENDING_ADMIN_CODE";
            send_json(response, 403, body);
            return;
        }
        if (!decision.is_permitted()) {
            audit_logger.write({
                {"event_type", "STORED_DOCUMENT_UPLOAD_DENY"},
                {"username", subject->username},
                {"device_id", device_id},
                {"data_zone", zone_id},
                {"reason_code", decision.reason_code},
                {"severity", decision.severity}
            });
            send_json(response, 403, decision_json(decision));
            return;
        }

        if (!data_store.save_upload(zone_id, {file.filename, file.content, recipients})) {
            send_json(response, 409, {{"error", "DOCUMENT_EXISTS_OR_STORAGE_ERROR"},
                {"message", "Khong the luu; ten tep co the da ton tai trong phan vung"}});
            return;
        }
        const bool replaces_existing = false;

        audit_logger.write({
            {"event_type", "STORED_DOCUMENT_UPLOADED"},
            {"actor", subject->username},
            {"device_id", device_id},
            {"data_zone", zone_id},
            {"stored_file", file.filename},
            {"file_size", file.content.size()},
            {"replaced_existing", replaces_existing},
            {"severity", "info"}
        });
        send_json(response, replaces_existing ? 200 : 201, {
            {"message", replaces_existing
                ? "Da thay the tai lieu trong phan vung"
                : "Da tai tai lieu vao phan vung"},
            {"zone_id", zone_id},
            {"filename", file.filename},
            {"size", file.content.size()}
        });
    });

    server.Get("/api/organizations", [&auth_service](const httplib::Request& request, httplib::Response& response) {
        if (!authenticate_admin_request(request, auth_service, response).has_value()) return;
        try { send_json(response, 200, auth_service.list_organizations()); }
        catch (const std::exception&) { send_json(response, 500, {{"error", "ORGANIZATION_STORE_ERROR"}}); }
    });
    server.Post("/api/organizations", [&auth_service, &audit_logger](const httplib::Request& request, httplib::Response& response) {
        const auto admin = authenticate_admin_request(request, auth_service, response);
        if (!admin.has_value()) return;
        try {
            const auto body = json::parse(request.body);
            const auto id = body.value("id", "");
            const auto result = auth_service.create_organization(id, body.value("name", ""));
            if (!result.contains("error")) audit_logger.write({{"event_type", "ORGANIZATION_CREATED"}, {"actor", admin->username}, {"organization_unit", id}, {"severity", "info"}});
            send_json(response, result.contains("error") ? 400 : 201, result);
        } catch (const json::exception&) { send_json(response, 400, {{"error", "INVALID_JSON"}}); }
        catch (const std::exception&) { send_json(response, 500, {{"error", "ORGANIZATION_STORE_ERROR"}}); }
    });
    server.Put("/api/organization-assignments", [&auth_service, &audit_logger, &devices_policy_file](const httplib::Request& request, httplib::Response& response) {
        const auto admin = authenticate_admin_request(request, auth_service, response);
        if (!admin.has_value()) return;
        try {
            const auto body = json::parse(request.body);
            const auto type = body.value("type", ""); const auto id = body.value("id", "");
            const auto unit = body.value("organization_unit", "");
            if (type == "device") {
                const auto policy = read_json_file(devices_policy_file);
                if (!policy || !policy->contains("devices") || !(*policy)["devices"].contains(id) || !(*policy)["devices"][id].value("registered", false)) {
                    send_json(response, 400, {{"error", "DEVICE_NOT_FOUND"}, {"message", "Thiết bị chưa được đăng ký"}}); return;
                }
            }
            const auto result = auth_service.assign_organization(type, id, unit);
            if (!result.contains("error")) audit_logger.write({{"event_type", "ORGANIZATION_ASSIGNMENT_UPDATED"}, {"actor", admin->username}, {"target_type", type}, {"target_id", id}, {"organization_unit", unit}, {"severity", "info"}});
            send_json(response, result.contains("error") ? 400 : 200, result);
        } catch (const json::exception&) { send_json(response, 400, {{"error", "INVALID_JSON"}}); }
        catch (const std::exception&) { send_json(response, 500, {{"error", "ORGANIZATION_STORE_ERROR"}}); }
    });

    server.Get("/api/users", [
        &auth_service,
        &users_file
    ](
        const httplib::Request& request,
        httplib::Response& response
    ) {
        const auto admin =
            authenticate_admin_request(request, auth_service, response);
        if (!admin.has_value()) {
            return;
        }

        const auto users_data = read_json_file(users_file);
        if (!users_data.has_value() || !users_data->contains("users")) {
            send_json(response, 500, {{"error", "USERS_FILE_NOT_FOUND"}});
            return;
        }

        json users = json::array();
        for (const auto& user : users_data->at("users")) {
            users.push_back({
                {"username", user.value("username", "")},
                {"role", user.value("role", "")},
                {"allowed_device_ids", user.value(
                    "allowed_device_ids", json::array()
                )},
                {"organization_unit", user.value("organization_unit", "unit-a")},
                {"assigned_tasks", user.value("assigned_tasks", json::array())},
                {"task_description", user.value("task_description", "")},
                {"temporary_session_minutes", user.value(
                    "temporary_session_minutes", 0
                )}
            });
        }
        send_json(response, 200, {{"users", users}});
    });

    // Chi tra thiet bi da duoc dang ky; thiet bi cho duyet khong duoc gan
    // tai khoan va khong the co quyen truy cap.
    server.Get("/api/registered-devices", [
        &auth_service,
        &devices_policy_file
    ](
        const httplib::Request& request,
        httplib::Response& response
    ) {
        const auto admin =
            authenticate_admin_request(request, auth_service, response);
        if (!admin.has_value()) {
            return;
        }

        const auto policy_data = read_json_file(devices_policy_file);
        if (!policy_data.has_value() ||
            !policy_data->contains("devices")) {
            send_json(response, 500, {{"error", "DEVICES_POLICY_FILE_NOT_FOUND"}});
            return;
        }

        json devices = json::array();
        for (auto iterator = policy_data->at("devices").begin();
             iterator != policy_data->at("devices").end();
             ++iterator) {
            const json& device = iterator.value();
            if (!device.value("registered", false)) {
                continue;
            }
            devices.push_back({
                {"id", iterator.key()},
                {"trust_level", device.value("trust_level", 0)},
                {"location_id", device.value("location_id", "unknown")}
            });
        }
        send_json(response, 200, {{"devices", devices}});
    });

    // Tai khoan chi duoc tao boi admin. Mat khau khoi tao do AuthService
    // sinh hash va luu noi bo; API khong bao gio tra password dang ro.
    server.Post("/api/users", [
        &auth_service,
        &audit_logger
    ](
        const httplib::Request& request,
        httplib::Response& response
    ) {
        const auto admin =
            authenticate_admin_request(request, auth_service, response);
        if (!admin.has_value()) {
            return;
        }

        try {
            const json body = json::parse(request.body);
            const UserProvisioningResult result = auth_service.create_user(
                body.value("username", ""),
                body.value("role", ""),
                body.value("organization_unit", "unit-a"),
                body.value("assigned_tasks", std::vector<std::string>{}),
                body.value("task_description", "")
            );
            if (!result.success) {
                const int status = result.code == "USERNAME_ALREADY_EXISTS"
                    ? 409
                    : 400;
                send_json(response, status, {
                    {"error", result.code},
                    {"message", result.message}
                });
                return;
            }

            audit_logger.write({
                {"event_type", "USER_CREATED"},
                {"actor", admin->username},
                {"username", result.username},
                {"role", result.role},
                {"organization_unit", body.value("organization_unit", "unit-a")},
                {"assigned_tasks", body.value(
                    "assigned_tasks", std::vector<std::string>{}
                )},
                {"task_description", body.value("task_description", "")},
                {"reason_code", "INITIAL_PASSWORD_ASSIGNED"},
                {"severity", "info"}
            });

            send_json(response, 201, {
                {"message", result.message},
                // Account Key chi duoc tra ve tai thoi diem tao tai khoan.
                // users.json chi chua PBKDF2 hash cua key nay.
                {"account_key", result.account_key},
                {"user", {
                    {"username", result.username},
                    {"role", result.role}
                }}
            });
        } catch (const json::exception&) {
            send_json(response, 400, {{"error", "INVALID_JSON"}});
        }
    });

    // Dieu chinh pham vi tai lieu cua tai khoan co san. AuthService tu kiem
    // tra scope khong vuot role/don vi; OPA tiep tuc quyet dinh luc doc.
    server.Put("/api/users/document-permissions", [
        &auth_service,
        &audit_logger
    ](
        const httplib::Request& request,
        httplib::Response& response
    ) {
        const auto admin =
            authenticate_admin_request(request, auth_service, response);
        if (!admin.has_value()) return;

        try {
            const json body = json::parse(request.body);
            const UserPermissionUpdateResult result =
                auth_service.update_document_permissions(
                    body.value("username", ""),
                    body.value("assigned_tasks", std::vector<std::string>{}),
                    body.value("task_description", "")
                );
            if (!result.success) {
                const int status = result.code == "USER_NOT_FOUND" ? 404 : 400;
                send_json(response, status, {
                    {"error", result.code}, {"message", result.message}
                });
                return;
            }
            audit_logger.write({
                {"event_type", "USER_DOCUMENT_PERMISSIONS_UPDATED"},
                {"actor", admin->username},
                {"username", result.username},
                {"assigned_tasks", result.assigned_tasks},
                {"task_description", result.task_description},
                {"reason_code", "DOCUMENT_SCOPE_CHANGED_BY_ADMIN"},
                {"severity", "high"}
            });
            send_json(response, 200, {
                {"message", result.message},
                {"username", result.username},
                {"assigned_tasks", result.assigned_tasks},
                {"task_description", result.task_description}
            });
        } catch (const json::exception&) {
            send_json(response, 400, {{"error", "INVALID_JSON"}});
        }
    });

    // Admin chi dat lai tai khoan khach ve mat khau mac dinh. API khong nhan
    // mat khau tuy chon, tranh viec admin tu dat mat khau ma nguoi dung khong biet.
    server.Put("/api/users/password", [
        &auth_service,
        &audit_logger
    ](
        const httplib::Request& request,
        httplib::Response& response
    ) {
        const auto admin =
            authenticate_admin_request(request, auth_service, response);
        if (!admin.has_value()) return;

        try {
            const json body = json::parse(request.body);
            const PasswordChangeResult result =
                auth_service.reset_user_password_to_default(body.value("username", ""));
            if (!result.success) {
                const int status = result.code == "USER_NOT_FOUND" ? 404 : 400;
                send_json(response, status, {
                    {"error", result.code}, {"message", result.message}
                });
                return;
            }
            audit_logger.write({
                {"event_type", "USER_PASSWORD_RESET"},
                {"actor", admin->username},
                {"username", result.username},
                {"reason_code", "ADMIN_PASSWORD_RESET_TO_DEFAULT"},
                {"severity", "high"}
            });
            send_json(response, 200, {
                {"message", result.message}, {"username", result.username}
            });
        } catch (const json::exception&) {
            send_json(response, 400, {{"error", "INVALID_JSON"}});
        }
    });

    // Nguoi dung tu doi mat khau: bat buoc chung minh dang biet mat khau cu.
    server.Post("/api/account/password", [
        &auth_service,
        &audit_logger
    ](
        const httplib::Request& request,
        httplib::Response& response
    ) {
        const auto subject = authenticate_request(request, auth_service, response);
        if (!subject.has_value()) return;
        try {
            const json body = json::parse(request.body);
            const PasswordChangeResult result = auth_service.change_own_password(
                subject->username,
                body.value("current_password", ""),
                body.value("new_password", "")
            );
            if (!result.success) {
                send_json(response, 400, {
                    {"error", result.code}, {"message", result.message}
                });
                return;
            }
            audit_logger.write({
                {"event_type", "USER_PASSWORD_CHANGED"},
                {"username", subject->username},
                {"reason_code", "SELF_SERVICE_PASSWORD_CHANGE"},
                {"severity", "high"}
            });
            send_json(response, 200, {{"message", result.message}});
        } catch (const json::exception&) {
            send_json(response, 400, {{"error", "INVALID_JSON"}});
        }
    });

    // Cap lai Account Key khi key cu da lo hoac tai khoan cu duoc dung de
    // dang ky mot thiet bi moi. Chi admin co the thuc hien thao tac nay.
    server.Post(R"(/api/users/([^/]+)/account-key)", [
        &auth_service,
        &audit_logger
    ](
        const httplib::Request& request,
        httplib::Response& response
    ) {
        const auto admin = authenticate_admin_request(request, auth_service, response);
        if (!admin.has_value()) return;

        const std::string username = request.matches[1];
        const AccountKeyIssueResult result = auth_service.issue_account_key(username);
        if (!result.success) {
            const int status = result.code == "USER_NOT_FOUND" ? 404 : 400;
            send_json(response, status, {{"error", result.code}, {"message", result.message}});
            return;
        }

        audit_logger.write({
            {"event_type", "ACCOUNT_KEY_ISSUED"},
            {"actor", admin->username},
            {"username", result.username},
            {"reason_code", "ACCOUNT_KEY_ROTATED"},
            {"severity", "high"}
        });
        send_json(response, 201, {
            {"message", result.message},
            {"username", result.username},
            {"account_key", result.account_key}
        });
    });

    server.Delete("/api/users", [
        &auth_service,
        &audit_logger
    ](
        const httplib::Request& request,
        httplib::Response& response
    ) {
        const auto admin =
            authenticate_admin_request(request, auth_service, response);
        if (!admin.has_value()) {
            return;
        }

        if (!request.has_param("username")) {
            send_json(response, 400, {{"error", "USERNAME_REQUIRED"}});
            return;
        }

        const UserDeletionResult result = auth_service.delete_user(
            request.get_param_value("username"),
            admin->username
        );

        if (!result.success) {
            const int status = result.code == "USER_NOT_FOUND" ? 404 :
                (result.code == "SELF_DELETION_FORBIDDEN" ||
                 result.code == "LAST_ADMIN_PROTECTED" ? 409 : 400);
            send_json(response, status, {
                {"error", result.code},
                {"message", result.message}
            });
            return;
        }

        audit_logger.write({
            {"event_type", "USER_DELETED"},
            {"actor", admin->username},
            {"username", result.username},
            {"reason_code", "USER_PERMANENTLY_DELETED"},
            {"severity", "high"}
        });

        send_json(response, 200, {
            {"message", result.message},
            {"username", result.username}
        });
    });

    server.Post("/api/user-device-assignments", [
        &auth_service,
        &devices_policy_file,
        &audit_logger
    ](
        const httplib::Request& request,
        httplib::Response& response
    ) {
        const auto admin =
            authenticate_admin_request(request, auth_service, response);
        if (!admin.has_value()) {
            return;
        }

        try {
            const json body = json::parse(request.body);
            const std::string username = body.value("username", "");
            const std::string device_id = body.value("device_id", "");
            const auto policy_data = read_json_file(devices_policy_file);
            const bool registered = policy_data.has_value() &&
                policy_data->contains("devices") &&
                policy_data->at("devices").contains(device_id) &&
                policy_data->at("devices").at(device_id).value("registered", false);

            if (!registered) {
                send_json(response, 400, {
                    {"error", "DEVICE_NOT_REGISTERED"},
                    {"message", "Chi co the gan thiet bi da duoc he thong dang ky"}
                });
                return;
            }

            const DeviceAssignmentResult result =
                auth_service.assign_device(username, device_id);
            if (!result.success) {
                const int status = result.code == "USER_NOT_FOUND" ? 404 :
                    (result.code == "DEVICE_ALREADY_ASSIGNED" ||
                     result.code == "GLOBAL_DEVICE_SCOPE_PROTECTED" ? 409 : 400);
                send_json(response, status, {
                    {"error", result.code},
                    {"message", result.message}
                });
                return;
            }

            audit_logger.write({
                {"event_type", "USER_DEVICE_ASSIGNED"},
                {"actor", admin->username},
                {"username", result.username},
                {"device_id", result.device_id},
                {"reason_code", "ACCOUNT_DEVICE_BOUND"},
                {"severity", "info"}
            });
            send_json(response, 201, {
                {"message", result.message},
                {"username", result.username},
                {"device_id", result.device_id}
            });
        } catch (const json::exception&) {
            send_json(response, 400, {{"error", "INVALID_JSON"}});
        }
    });

    server.Delete("/api/user-device-assignments", [
        &auth_service,
        &audit_logger
    ](
        const httplib::Request& request,
        httplib::Response& response
    ) {
        const auto admin =
            authenticate_admin_request(request, auth_service, response);
        if (!admin.has_value()) {
            return;
        }

        if (!request.has_param("username") || !request.has_param("device_id")) {
            send_json(response, 400, {{"error", "ASSIGNMENT_CONTEXT_REQUIRED"}});
            return;
        }

        const DeviceAssignmentResult result = auth_service.unassign_device(
            request.get_param_value("username"),
            request.get_param_value("device_id")
        );
        if (!result.success) {
            const int status = result.code == "USER_NOT_FOUND" ? 404 :
                (result.code == "DEVICE_NOT_ASSIGNED" ||
                 result.code == "GLOBAL_DEVICE_SCOPE_PROTECTED" ? 409 : 400);
            send_json(response, status, {
                {"error", result.code},
                {"message", result.message}
            });
            return;
        }

        audit_logger.write({
            {"event_type", "USER_DEVICE_UNASSIGNED"},
            {"actor", admin->username},
            {"username", result.username},
            {"device_id", result.device_id},
            {"reason_code", "ACCOUNT_DEVICE_UNBOUND"},
            {"severity", "medium"}
        });
        send_json(response, 200, {
            {"message", result.message},
            {"username", result.username},
            {"device_id", result.device_id}
        });
    });

    // Admin tao ma mot lan truoc khi cap cho VM/Docker client. Ma khong cap
    // quyen truy cap du lieu; no chi duoc dung de gui mot yeu cau cho duyet.
    server.Post("/api/enrollment-codes", [
        &auth_service,
        &enrollment_code_service,
        &users_file,
        &audit_logger
    ](
        const httplib::Request& request,
        httplib::Response& response
    ) {
        const auto admin =
            authenticate_admin_request(request, auth_service, response);
        if (!admin.has_value()) {
            return;
        }

        try {
            const json body = json::parse(request.body);
            const std::string username = body.value("assigned_username", "");
            const auto users_data = read_json_file(users_file);
            bool user_exists = false;
            if (users_data.has_value() && users_data->contains("users")) {
                for (const auto& user : users_data->at("users")) {
                    if (user.value("username", "") == username) {
                        user_exists = true;
                        break;
                    }
                }
            }
            if (!user_exists) {
                send_json(response, 400, {
                    {"error", "ASSIGNED_USER_NOT_FOUND"},
                    {"message", "Tai khoan duoc gan khong ton tai"}
                });
                return;
            }

            const EnrollmentCodeIssueResult result = enrollment_code_service.issue(
                body.value("profile", ""),
                username,
                body.value("lifetime_seconds", 600)
            );
            if (!result.success) {
                send_json(response, 400, {
                    {"error", result.code},
                    {"message", result.message}
                });
                return;
            }

            audit_logger.write({
                {"event_type", "ENROLLMENT_CODE_ISSUED"},
                {"actor", admin->username},
                {"username", result.assigned_username},
                {"enrollment_profile", result.profile.id},
                {"trust_level", result.profile.trust_level},
                {"location_id", result.profile.location_id},
                {"reason_code", "ONE_TIME_CODE_ISSUED"},
                {"severity", "info"}
            });

            send_json(response, 201, {
                {"message", result.message},
                {"enrollment_code", result.enrollment_code},
                {"expires_at", result.expires_at},
                {"profile", {
                    {"id", result.profile.id},
                    {"label", result.profile.label},
                    {"trust_level", result.profile.trust_level},
                    {"location_id", result.profile.location_id}
                }},
                {"assigned_username", result.assigned_username}
            });
        } catch (const json::exception&) {
            send_json(response, 400, {{"error", "INVALID_JSON"}});
        }
    });

    // Chi admin xem va bat/tat thu thap MAC. Khi tat (mac dinh), header MAC
    // bi bo qua hoan toan va khong duoc luu.
    server.Get("/api/device-security-settings", [
        &auth_service,
        &device_security_settings
    ](
        const httplib::Request& request,
        httplib::Response& response
    ) {
        const auto admin =
            authenticate_admin_request(request, auth_service, response);
        if (!admin.has_value()) return;
        const DeviceSecuritySettings settings = device_security_settings.get();
        send_json(response, 200, {
            {"mac_capture_enabled", settings.mac_capture_enabled}
        });
    });

    server.Put("/api/device-security-settings", [
        &auth_service,
        &device_security_settings,
        &audit_logger
    ](
        const httplib::Request& request,
        httplib::Response& response
    ) {
        const auto admin =
            authenticate_admin_request(request, auth_service, response);
        if (!admin.has_value()) return;
        try {
            const json body = json::parse(request.body);
            const bool enabled = body.value("mac_capture_enabled", false);
            if (!device_security_settings.set_mac_capture_enabled(enabled)) {
                send_json(response, 500, {{"error", "DEVICE_SECURITY_SETTINGS_WRITE_FAILED"}});
                return;
            }
            audit_logger.write({
                {"event_type", "MAC_CAPTURE_SETTING_CHANGED"},
                {"actor", admin->username},
                {"mac_capture_enabled", enabled},
                {"severity", "high"}
            });
            send_json(response, 200, {{"mac_capture_enabled", enabled}});
        } catch (const json::exception&) {
            send_json(response, 400, {{"error", "INVALID_JSON"}});
        }
    });

    // May moi phai chung minh dong thoi tai khoan, mat khau va Account Key
    // do admin cap. Yeu cau chi tao PENDING_APPROVAL, khong cap quyen data.
    server.Post("/api/connection-requests", [
        &auth_service,
        &discovery_service,
        &device_registry,
        &device_management_service,
        &device_security_settings,
        &audit_logger
    ](
        const httplib::Request& request,
        httplib::Response& response
    ) {
        try {
            const json body = json::parse(request.body);
            const std::string device_id = body.value("device_id", "");
            const std::string location_id = body.value("location_id", "unknown");
            if (device_id.empty()) {
                send_json(response, 400, {
                    {"error", "MISSING_DEVICE_ID"},
                    {"message", "Can gui device_id de yeu cau ket noi"}
                });
                return;
            }

            std::string requested_username;
            std::string enrollment_profile = "manual";
            bool enrollment_verified = false;
            int profile_trust = 0;
            std::string profile_location = location_id;
            const std::string account_username = body.value("username", "");
            const std::string account_password = body.value("password", "");
            const std::string account_key = body.value("account_key", "");
            const std::string connection_mode = body.value(
                "connection_mode", "new"
            );
            if (connection_mode != "new" && connection_mode != "existing") {
                send_json(response, 400, {
                    {"error", "INVALID_CONNECTION_MODE"},
                    {"message", "Che do ket noi khong hop le"}
                });
                return;
            }
            if (account_username.empty() || account_password.empty() ||
                (connection_mode == "new" && account_key.empty())) {
                send_json(response, 401, {
                    {"error", "ACCOUNT_ENROLLMENT_CREDENTIALS_REQUIRED"},
                    {"message", connection_mode == "new"
                        ? "May moi can tai khoan, mat khau va Account Key"
                        : "Can tai khoan va mat khau de khoi phuc thiet bi cu"}
                });
                return;
            }

            const auto subject = connection_mode == "new"
                ? auth_service.authenticate_device_enrollment(
                    account_username, account_password, account_key
                )
                : auth_service.authenticate(account_username, account_password);
            if (!subject.has_value()) {
                audit_logger.write({
                    {"event_type", "DEVICE_CONNECTION_DENY"},
                    {"device_id", device_id},
                    {"username", account_username},
                    {"source_ip", client_source_ip(request)},
                    {"reason_code", connection_mode == "new"
                        ? "INVALID_ACCOUNT_ENROLLMENT_CREDENTIALS"
                        : "INVALID_ACCOUNT_PASSWORD"},
                    {"severity", "high"}
                });
                send_json(response, 401, {
                    {"error", connection_mode == "new"
                        ? "INVALID_ACCOUNT_ENROLLMENT_CREDENTIALS"
                        : "INVALID_ACCOUNT_PASSWORD"},
                    {"message", connection_mode == "new"
                        ? "Tai khoan, mat khau hoac Account Key khong dung"
                        : "Tai khoan hoac mat khau khong dung"}
                });
                return;
            }
            if (subject->role == "admin" && !is_server_request(request)) {
                send_json(response, 403, {{"error", "ADMIN_LOCAL_ONLY"}});
                return;
            }
            requested_username = subject->username;
            enrollment_profile = connection_mode == "new"
                ? "account-key"
                : "account-password-recovery";
            enrollment_verified = true;

            std::string browser_device_proof = read_cookie_value(
                request, "ZTAS_DEVICE_PROOF"
            ).value_or("");

            // Yeu cau ket noi la thao tac mot lan. Kiem tra nay dat sau
            // xac minh tai khoan de khong lo trang thai cua mot device_id.
            if (device_registry.is_active_registered(device_id)) {
                // Day phai la tai khoan duoc gan thiet bi (hoac admin "*").
                // Dieu nay ngan Account Key hop le cua tai khoan A tu khoi
                // phuc proof cua thiet bi dang gan cho tai khoan B.
                if (!account_allows_device(*subject, device_id)) {
                    audit_logger.write({
                        {"event_type", "DEVICE_BROWSER_PROOF_RECOVERY_DENY"},
                        {"device_id", device_id},
                        {"username", subject->username},
                        {"source_ip", client_source_ip(request)},
                        {"reason_code", "DEVICE_ACCOUNT_BINDING_REQUIRED"},
                        {"severity", "high"}
                    });
                    send_json(response, 403, {
                        {"error", "DEVICE_ACCOUNT_BINDING_REQUIRED"},
                        {"message", "Tai khoan nay chua duoc gan cho thiet bi da dang ky"}
                    });
                    return;
                }

                // Cookie HttpOnly co the bi xoa khi nguoi dung don du lieu
                // trinh duyet. Voi tai khoan + mat khau + Account Key dung
                // va lien ket tai khoan-thiet bi hop le, chi cap lai proof
                // tren CHINH device_id cu. Khong sinh device/key hay dong
                // dashboard moi.
                if (!device_registry.verify_browser_proof(
                        device_id, browser_device_proof
                    )) {
                    browser_device_proof = create_browser_device_proof();
                    if (browser_device_proof.empty()) {
                        send_json(response, 500, {
                            {"error", "DEVICE_PROOF_GENERATION_FAILED"}
                        });
                        return;
                    }

                    // Tai khoan cu khong bat nguoi dung nho Account Key.
                    // Thay vao do, server luu mot yeu cau KHOI PHUC gan vao
                    // chinh device_id cu. Admin se duyet proof moi, khong
                    // cap phat mot thiet bi hay Device Key khac.
                    if (connection_mode == "existing") {
                        const DiscoveryResult recovery_request =
                            discovery_service.record_attempt(
                                device_id,
                                profile_location,
                                client_source_ip(request),
                                request.has_header("User-Agent")
                                    ? request.get_header_value("User-Agent")
                                    : "unknown",
                                "",
                                body.value("device_name", ""),
                                body.value("device_type", "unknown"),
                                "account-password-recovery",
                                requested_username,
                                true,
                                browser_device_proof
                            );
                        if (!recovery_request.success) {
                            send_json(response, 500, {
                                {"error", "DEVICE_RECOVERY_REQUEST_FAILED"},
                                {"message", "Khong the luu yeu cau khoi phuc thiet bi"}
                            });
                            return;
                        }
                        response.set_header(
                            "Set-Cookie",
                            "ZTAS_DEVICE_PROOF=" + browser_device_proof +
                                "; Path=/; Max-Age=2592000; HttpOnly; SameSite=Strict" +
                                secure_cookie_attribute()
                        );
                        const std::string recovery_session = auth_service.issue_token(*subject);
                        response.set_header(
                            "Set-Cookie",
                            "ZTAS_SESSION_TOKEN=" + recovery_session +
                                "; Path=/; Max-Age=900; HttpOnly; SameSite=Strict" +
                                secure_cookie_attribute()
                        );
                        audit_logger.write({
                            {"event_type", "DEVICE_BROWSER_PROOF_RECOVERY_REQUESTED"},
                            {"actor", subject->username},
                            {"device_id", device_id},
                            {"source_ip", client_source_ip(request)},
                            {"reason_code", "ACCOUNT_PASSWORD_VERIFIED"},
                            {"severity", "high"}
                        });
                        send_json(response, 202, {
                            {"status", "PENDING_BROWSER_PROOF_RECOVERY"},
                            {"device_id", device_id},
                            {"message", "Da gui yeu cau khoi phuc thiet bi cu. Cho quan tri vien xac nhan."}
                        });
                        return;
                    }

                    const DeviceOperationResult recovery =
                        device_management_service.recover_browser_proof(
                            device_id, browser_device_proof
                        );
                    if (!recovery.success) {
                        send_json(response, 409, {
                            {"error", recovery.code},
                            {"message", recovery.message}
                        });
                        return;
                    }
                    response.set_header(
                        "Set-Cookie",
                        "ZTAS_DEVICE_PROOF=" + browser_device_proof +
                            "; Path=/; Max-Age=2592000; HttpOnly; SameSite=Strict" +
                            secure_cookie_attribute()
                    );
                    audit_logger.write({
                        {"event_type", "DEVICE_BROWSER_PROOF_RECOVERED"},
                        {"actor", subject->username},
                        {"device_id", device_id},
                        {"source_ip", client_source_ip(request)},
                        {"reason_code", "ACCOUNT_PASSWORD_AND_KEY_VERIFIED"},
                        {"severity", "high"}
                    });
                }
                const std::string enrollment_session = auth_service.issue_token(*subject);
                response.set_header(
                    "Set-Cookie",
                    "ZTAS_SESSION_TOKEN=" + enrollment_session +
                        "; Path=/; Max-Age=900; HttpOnly; SameSite=Strict" +
                        secure_cookie_attribute()
                );
                discovery_service.resolve(device_id);
                send_json(response, 200, {
                    {"status", "ALREADY_APPROVED"},
                    {"device_id", device_id},
                    {"message", "Thiet bi da duoc cap phat; dang khoi tao phien dang nhap"}
                });
                return;
            }

            if (browser_device_proof.empty()) {
                browser_device_proof = create_browser_device_proof();
                if (browser_device_proof.empty()) {
                    send_json(response, 500, {{"error", "DEVICE_PROOF_GENERATION_FAILED"}});
                    return;
                }
                // Cookie khong doc duoc tu JavaScript. ZTAS_SECURE_COOKIES
                // chi duoc bat khi Caddy dang phuc vu HTTPS.
                response.set_header(
                    "Set-Cookie",
                    "ZTAS_DEVICE_PROOF=" + browser_device_proof +
                        "; Path=/; Max-Age=2592000; HttpOnly; SameSite=Strict" +
                        secure_cookie_attribute()
                );
            }

            // Phien ngan han giup may da gui yeu cau tu dang nhap ngay sau khi
            // admin phe duyet. No khong tu minh cap quyen doc tai lieu.
            const std::string enrollment_session = auth_service.issue_token(*subject);
            response.set_header(
                "Set-Cookie",
                "ZTAS_SESSION_TOKEN=" + enrollment_session +
                    "; Path=/; Max-Age=900; HttpOnly; SameSite=Strict" +
                    secure_cookie_attribute()
            );

            const DeviceSecuritySettings settings = device_security_settings.get();
            const std::string declared_mac = settings.mac_capture_enabled &&
                    request.has_header("X-Device-MAC")
                ? request.get_header_value("X-Device-MAC")
                : "";
            if (!declared_mac.empty() && !valid_mac_address(declared_mac)) {
                send_json(response, 400, {
                    {"error", "INVALID_DEVICE_MAC"},
                    {"message", "X-Device-MAC phai theo dinh dang 00:11:22:33:44:55"}
                });
                return;
            }

            const DiscoveryResult result = discovery_service.record_attempt(
                device_id,
                profile_location,
                client_source_ip(request),
                request.has_header("User-Agent")
                    ? request.get_header_value("User-Agent")
                    : "unknown",
                declared_mac,
                body.value("device_name", ""),
                body.value("device_type", "unknown"),
                enrollment_profile,
                requested_username,
                enrollment_verified,
                browser_device_proof
            );
            if (!result.success) {
                send_json(response, 500, {
                    {"error", "DEVICE_DISCOVERY_FAILED"},
                    {"message", "Khong the luu yeu cau ket noi"}
                });
                return;
            }

            if (result.first_seen) {
                audit_logger.write({
                    {"event_type", "DEVICE_CONNECTION_REQUESTED"},
                    {"device_id", device_id},
                    {"location_id", profile_location},
                {"source_ip", client_source_ip(request)},
                    {"username", requested_username},
                    {"enrollment_profile", enrollment_profile},
                    {"trust_level", profile_trust},
                    {"enrollment_verified", enrollment_verified},
                    {"reason_code", "PENDING_ADMIN_APPROVAL"},
                    {"severity", "medium"}
                });
            }

            send_json(response, 202, {
                {"status", "PENDING_ADMIN_APPROVAL"},
                {"device_id", device_id},
                {"enrollment_verified", enrollment_verified},
                {"source_ip", client_source_ip(request)},
                {"mac_capture_enabled", settings.mac_capture_enabled},
                {"message", "Yeu cau da duoc gui den quan tri vien"}
            });
        } catch (const json::exception&) {
            send_json(response, 400, {{"error", "INVALID_JSON"}});
        }
    });

    // Hang cho nay chi danh cho giao dien quan tri vien.
    server.Get("/api/device-requests", [
        &auth_service,
        &discovery_service
    ](
        const httplib::Request& request,
        httplib::Response& response
    ) {
        const auto admin =
            authenticate_admin_request(request, auth_service, response);
        if (!admin.has_value()) {
            return;
        }

        json requests = json::array();
        for (const auto& pending : discovery_service.list_pending()) {
            requests.push_back({
                {"device_id", pending.device_id},
                {"location_id", pending.location_id},
                {"source_ip", pending.source_ip},
                {"declared_mac_address", pending.declared_mac_address},
                {"user_agent", pending.user_agent},
                {"device_name", pending.device_name},
                {"device_type", pending.device_type},
                {"enrollment_profile", pending.enrollment_profile},
                {"requested_username", pending.requested_username},
                {"enrollment_verified", pending.enrollment_verified},
                {"first_seen", pending.first_seen},
                {"last_seen", pending.last_seen},
                {"attempt_count", pending.attempt_count}
            });
        }
        send_json(response, 200, {{"requests", requests}});
    });

    // Admin duyet khôi phuc Browser Proof cho thiet bi CU. Luong nay khong
    // goi enroll(), vi nhu vay se tao Device Key/bản ghi moi va gay trung
    // thiet bi tren Dashboard.
    server.Post("/api/devices/browser-proof-recovery", [
        &auth_service,
        &device_registry,
        &device_management_service,
        &discovery_service,
        &audit_logger
    ](
        const httplib::Request& request,
        httplib::Response& response
    ) {
        const auto admin =
            authenticate_admin_request(request, auth_service, response);
        if (!admin.has_value()) return;

        try {
            const json body = json::parse(request.body);
            const std::string device_id = body.value("device_id", "");
            std::optional<PendingDeviceRequest> pending_request;
            for (const auto& pending : discovery_service.list_pending()) {
                if (pending.device_id == device_id &&
                    pending.enrollment_profile == "account-password-recovery") {
                    pending_request = pending;
                    break;
                }
            }
            if (!pending_request.has_value()) {
                send_json(response, 404, {
                    {"error", "DEVICE_RECOVERY_REQUEST_NOT_FOUND"},
                    {"message", "Khong tim thay yeu cau khoi phuc dang cho cua thiet bi"}
                });
                return;
            }
            if (!device_registry.is_active_registered(device_id)) {
                send_json(response, 409, {
                    {"error", "DEVICE_NOT_ACTIVE"},
                    {"message", "Thiet bi cu khong con hoat dong de khoi phuc"}
                });
                return;
            }
            if (!auth_service.is_device_assigned_to_user(
                    pending_request->requested_username, device_id
                )) {
                send_json(response, 403, {
                    {"error", "DEVICE_ACCOUNT_BINDING_REQUIRED"},
                    {"message", "Tai khoan yeu cau khong con duoc gan voi thiet bi nay"}
                });
                return;
            }
            const auto proof_hash = discovery_service.browser_proof_hash(device_id);
            if (!proof_hash.has_value()) {
                send_json(response, 409, {
                    {"error", "DEVICE_RECOVERY_PROOF_NOT_FOUND"},
                    {"message", "Khong tim thay chung thuc moi cua trinh duyet"}
                });
                return;
            }

            const DeviceOperationResult recovery =
                device_management_service.recover_browser_proof_hash(
                    device_id, *proof_hash
                );
            if (!recovery.success) {
                send_json(response, 409, {
                    {"error", recovery.code},
                    {"message", recovery.message}
                });
                return;
            }

            // Key duoc doi sau khi admin xac nhan phuc hoi. Key nay chi can
            // khi cap phat MAY MOI; nguoi dung khong can nho de dung may cu.
            const AccountKeyIssueResult key_result =
                auth_service.issue_account_key(pending_request->requested_username);
            if (!key_result.success) {
                send_json(response, 500, {
                    {"error", key_result.code},
                    {"message", key_result.message}
                });
                return;
            }
            const bool resolved = discovery_service.resolve(device_id);
            audit_logger.write({
                {"event_type", "DEVICE_BROWSER_PROOF_RECOVERY_APPROVED"},
                {"actor", admin->username},
                {"username", pending_request->requested_username},
                {"device_id", device_id},
                {"source_ip", pending_request->source_ip},
                {"reason_code", "EXISTING_DEVICE_PROOF_REISSUED"},
                {"account_key_rotated", true},
                {"severity", "high"}
            });
            send_json(response, 200, {
                {"message", "Da khoi phuc thiet bi cu va cap Account Key moi"},
                {"device_id", device_id},
                {"username", key_result.username},
                {"account_key", key_result.account_key},
                {"pending_request_resolved", resolved}
            });
        } catch (const json::exception&) {
            send_json(response, 400, {{"error", "INVALID_JSON"}});
        }
    });

    server.Post("/api/devices", [
        &auth_service,
        &device_management_service,
        &discovery_service,
        &device_security_settings,
        &policy_client,
        &devices_policy_file,
        &audit_logger
    ](
        const httplib::Request& request,
        httplib::Response& response
    ) {
        const auto admin =
            authenticate_admin_request(request, auth_service, response);
        if (!admin.has_value()) {
            return;
        }

        try {
            const json body = json::parse(request.body);
            std::string source_ip = body.value("allowed_ip_address", "");
            std::string declared_mac;
            std::optional<std::string> browser_proof_hash;
            for (const auto& pending : discovery_service.list_pending()) {
                if (pending.device_id == body.value("device_id", "")) {
                    if (source_ip.empty()) source_ip = pending.source_ip;
                    declared_mac = pending.declared_mac_address;
                    browser_proof_hash = discovery_service.browser_proof_hash(
                        pending.device_id
                    );
                    break;
                }
            }
            if (!device_security_settings.get().mac_capture_enabled) {
                declared_mac.clear();
            }
            if (!valid_ip_address(source_ip)) {
                send_json(response, 400, {
                    {"error", "INVALID_ALLOWED_IP"},
                    {"message", "Can nhap IPv4 hoac IPv6 hop le cua thiet bi de cap quyen truy cap"}
                });
                return;
            }
            const DeviceOperationResult result =
                device_management_service.enroll(
                    body.value("device_id", ""),
                    body.value("trust_level", 0),
                    body.value("location_id", ""),
                    body.value("assigned_username", ""),
                    body.value("device_name", ""),
                    body.value("device_type", "unknown"),
                    body.value("enrollment_profile", "manual"),
                    source_ip,
                    declared_mac,
                    browser_proof_hash.value_or("")
                );

            if (!result.success) {
                const int status = result.code == "DEVICE_ALREADY_ACTIVE"
                    ? 409
                    : 400;
                send_json(response, status, {
                    {"error", result.code},
                    {"message", result.message}
                });
                return;
            }

            const bool policy_synced =
                policy_client.sync_devices_policy(devices_policy_file);

            audit_logger.write({
                {"event_type", result.code},
                {"actor", admin->username},
                {"device_id", result.device_id},
                {"trust_level", result.trust_level},
                {"location_id", result.location_id},
                {"allowed_ip_address", source_ip},
                {"mac_captured", !declared_mac.empty()},
                {"reason_code", result.code},
                {"policy_synced", policy_synced},
                {"severity", "info"}
            });
            if (!policy_synced) {
                audit_logger.write({
                    {"event_type", "OPA_DEVICE_POLICY_SYNC_FAILED"},
                    {"actor", admin->username},
                    {"device_id", result.device_id},
                    {"severity", "high"}
                });
            }

            // Chi xoa hang cho khi cap phat hoan tat. Neu co loi, admin van
            // thay yeu cau de sua phan loai va thu lai.
            const bool request_resolved =
                discovery_service.resolve(result.device_id);
            if (request_resolved) {
                audit_logger.write({
                    {"event_type", "DEVICE_CONNECTION_APPROVED"},
                    {"actor", admin->username},
                    {"device_id", result.device_id},
                    {"trust_level", result.trust_level},
                    {"location_id", result.location_id},
                    {"allowed_ip_address", source_ip},
                    {"reason_code", "DEVICE_ENROLLED_BY_ADMIN"},
                    {"severity", "info"}
                });
            }

            send_json(response, 201, {
                {"message", result.message},
                {"device", {
                    {"id", result.device_id},
                    {"trust_level", result.trust_level},
                    {"location_id", result.location_id},
                    {"device_name", result.device_name},
                    {"device_type", result.device_type},
                    {"enrollment_profile", result.enrollment_profile}
                }},
                {"pending_request_resolved", request_resolved},
                {"policy_synced", policy_synced},
                // Chi tra ve key tai thoi diem cap phat. Audit va policy khong luu key dang ro.
                {"device_key", result.device_key}
            });
        } catch (const json::exception&) {
            send_json(response, 400, {
                {"error", "INVALID_JSON"}
            });
        }
    });

    server.Delete("/api/devices", [
        &auth_service,
        &device_management_service,
        &policy_client,
        &devices_policy_file,
        &audit_logger
    ](
        const httplib::Request& request,
        httplib::Response& response
    ) {
        const auto admin =
            authenticate_admin_request(request, auth_service, response);
        if (!admin.has_value()) {
            return;
        }

        if (!request.has_param("id")) {
            send_json(response, 400, {
                {"error", "MISSING_DEVICE_ID"}
            });
            return;
        }

        const DeviceOperationResult result =
            device_management_service.revoke(
                request.get_param_value("id")
            );

        if (!result.success) {
            const int status = result.code == "DEVICE_NOT_FOUND" ? 404 : 400;
            send_json(response, status, {
                {"error", result.code},
                {"message", result.message}
            });
            return;
        }

        const bool policy_synced =
            policy_client.sync_devices_policy(devices_policy_file);

        audit_logger.write({
            {"event_type", "DEVICE_REVOKED"},
            {"actor", admin->username},
            {"device_id", result.device_id},
            {"trust_level", result.trust_level},
            {"location_id", result.location_id},
            {"reason_code", "DEVICE_REVOKED"},
            {"policy_synced", policy_synced},
            {"severity", "high"}
        });

        send_json(response, 200, {
            {"message", result.message},
            {"device_id", result.device_id}
        });
    });

    server.Put("/api/devices/network-identity", [
        &auth_service,
        &device_management_service,
        &policy_client,
        &devices_policy_file,
        &audit_logger
    ](
        const httplib::Request& request,
        httplib::Response& response
    ) {
        const auto admin =
            authenticate_admin_request(request, auth_service, response);
        if (!admin.has_value()) return;

        try {
            const json body = json::parse(request.body);
            const std::string device_id = body.value("device_id", "");
            const std::string source_ip = body.value("allowed_ip_address", "");
            if (!valid_ip_address(source_ip)) {
                send_json(response, 400, {
                    {"error", "INVALID_ALLOWED_IP"},
                    {"message", "IP duoc phep phai la IPv4 hoac IPv6 hop le"}
                });
                return;
            }

            const DeviceOperationResult result =
                device_management_service.update_allowed_ip(device_id, source_ip);
            if (!result.success) {
                send_json(response, result.code == "DEVICE_NOT_FOUND" ? 404 : 400, {
                    {"error", result.code}, {"message", result.message}
                });
                return;
            }
            const bool policy_synced =
                policy_client.sync_devices_policy(devices_policy_file);
            audit_logger.write({
                {"event_type", "DEVICE_IP_UPDATED"},
                {"actor", admin->username},
                {"device_id", result.device_id},
                {"allowed_ip_address", source_ip},
                {"policy_synced", policy_synced},
                {"severity", "high"}
            });
            send_json(response, 200, {
                {"message", result.message},
                {"device_id", result.device_id},
                {"allowed_ip_address", source_ip}
            });
        } catch (const json::exception&) {
            send_json(response, 400, {{"error", "INVALID_JSON"}});
        }
    });

    server.Put("/api/devices/security-context", [
        &auth_service,
        &device_management_service,
        &policy_client,
        &devices_policy_file,
        &audit_logger
    ](
        const httplib::Request& request,
        httplib::Response& response
    ) {
        const auto admin =
            authenticate_admin_request(request, auth_service, response);
        if (!admin.has_value()) return;

        try {
            const json body = json::parse(request.body);
            const DeviceOperationResult result =
                device_management_service.update_security_context(
                    body.value("device_id", ""),
                    body.value("trust_level", 0),
                    body.value("location_id", "")
                );
            if (!result.success) {
                const int status = result.code == "DEVICE_NOT_FOUND" ? 404 : 400;
                send_json(response, status, {
                    {"error", result.code}, {"message", result.message}
                });
                return;
            }

            const bool policy_synced =
                policy_client.sync_devices_policy(devices_policy_file);
            audit_logger.write({
                {"event_type", "DEVICE_SECURITY_CONTEXT_UPDATED"},
                {"actor", admin->username},
                {"device_id", result.device_id},
                {"trust_level", result.trust_level},
                {"location_id", result.location_id},
                {"reason_code", "DEVICE_TRUST_OR_LOCATION_CHANGED"},
                {"policy_synced", policy_synced},
                {"severity", "high"}
            });
            send_json(response, 200, {
                {"message", result.message},
                {"device_id", result.device_id},
                {"trust_level", result.trust_level},
                {"location_id", result.location_id},
                {"policy_synced", policy_synced}
            });
        } catch (const json::exception&) {
            send_json(response, 400, {{"error", "INVALID_JSON"}});
        }
    });

    server.Post("/api/devices/device-key", [
        &auth_service,
        &device_management_service,
        &audit_logger
    ](
        const httplib::Request& request,
        httplib::Response& response
    ) {
        const auto admin =
            authenticate_admin_request(request, auth_service, response);
        if (!admin.has_value()) return;

        try {
            const json body = json::parse(request.body);
            const DeviceOperationResult result =
                device_management_service.reissue_device_key(
                    body.value("device_id", "")
                );
            if (!result.success) {
                const int status = result.code == "DEVICE_NOT_FOUND" ? 404 : 400;
                send_json(response, status, {
                    {"error", result.code}, {"message", result.message}
                });
                return;
            }
            audit_logger.write({
                {"event_type", "DEVICE_KEY_REISSUED"},
                {"actor", admin->username},
                {"device_id", result.device_id},
                {"reason_code", "ADMIN_REISSUED_DEVICE_KEY"},
                {"severity", "high"}
            });
            send_json(response, 200, {
                {"message", result.message},
                {"device", {
                    {"id", result.device_id},
                    {"device_name", result.device_name},
                    {"device_type", result.device_type},
                    {"trust_level", result.trust_level},
                    {"location_id", result.location_id},
                    {"enrollment_profile", result.enrollment_profile}
                }},
                {"device_key", result.device_key}
            });
        } catch (const json::exception&) {
            send_json(response, 400, {{"error", "INVALID_JSON"}});
        }
    });

    server.Post("/api/devices/block", [
        &auth_service,
        &device_management_service,
        &policy_client,
        &devices_policy_file,
        &audit_logger
    ](
        const httplib::Request& request,
        httplib::Response& response
    ) {
        const auto admin =
            authenticate_admin_request(request, auth_service, response);
        if (!admin.has_value()) {
            return;
        }
        try {
            const json body = json::parse(request.body);
            const DeviceOperationResult result =
                device_management_service.block(body.value("device_id", ""));
            if (!result.success) {
                const int status = result.code == "DEVICE_NOT_FOUND" ? 404 : 400;
                send_json(response, status, {
                    {"error", result.code},
                    {"message", result.message}
                });
                return;
            }
            const bool policy_synced =
                policy_client.sync_devices_policy(devices_policy_file);
            audit_logger.write({
                {"event_type", "DEVICE_BLOCKED"},
                {"actor", admin->username},
                {"device_id", result.device_id},
                {"trust_level", result.trust_level},
                {"location_id", result.location_id},
                {"reason_code", "DEVICE_BLOCKED_BY_ADMIN"},
                {"policy_synced", policy_synced},
                {"severity", "critical"}
            });
            send_json(response, 200, {
                {"message", result.message},
                {"device_id", result.device_id}
            });
        } catch (const json::exception&) {
            send_json(response, 400, {{"error", "INVALID_JSON"}});
        }
    });

    server.Delete("/api/devices/permanent", [
        &auth_service,
        &device_management_service,
        &policy_client,
        &devices_policy_file,
        &audit_logger
    ](
        const httplib::Request& request,
        httplib::Response& response
    ) {
        const auto admin =
            authenticate_admin_request(request, auth_service, response);
        if (!admin.has_value()) {
            return;
        }

        if (!request.has_param("id")) {
            send_json(response, 400, {
                {"error", "MISSING_DEVICE_ID"}
            });
            return;
        }

        const DeviceOperationResult result =
            device_management_service.remove(
                request.get_param_value("id")
            );

        if (!result.success) {
            const int status = result.code == "DEVICE_NOT_FOUND" ? 404 : 400;
            send_json(response, status, {
                {"error", result.code},
                {"message", result.message}
            });
            return;
        }

        const bool policy_synced =
            policy_client.sync_devices_policy(devices_policy_file);

        // Chi xoa cau hinh thiet bi; audit log phai luon duoc giu lai.
        audit_logger.write({
            {"event_type", "DEVICE_DELETED"},
            {"actor", admin->username},
            {"device_id", result.device_id},
            {"trust_level", result.trust_level},
            {"location_id", result.location_id},
            {"reason_code", "DEVICE_DELETED"},
            {"policy_synced", policy_synced},
            {"severity", "high"}
        });

        send_json(response, 200, {
            {"message", result.message},
            {"device_id", result.device_id}
        });
    });

    server.Post("/api/login", [
        &auth_service,
        &device_registry,
        &audit_logger
    ](
        const httplib::Request& request,
        httplib::Response& response
    ) {
        try {
            const json body = json::parse(request.body);
            const std::string username =
                body.value("username", "");
            const std::string password =
                body.value("password", "");

            const auto subject =
                auth_service.authenticate(username, password);

            if (!subject.has_value()) {
                audit_logger.write({
                    {"event_type", "LOGIN_DENY"},
                    {"username", username},
                    {"reason_code", "INVALID_CREDENTIALS"}
                });

                send_json(response, 401, {
                    {"error", "INVALID_CREDENTIALS"}
                });
                return;
            }

            if (subject->role == "admin" && !is_server_request(request)) {
                send_json(response, 403, {{"error", "ADMIN_LOCAL_ONLY"}});
                return;
            }

            // Tai khoan thuong chi dang nhap duoc tren trinh duyet da so huu
            // chung thuc cua dung thiet bi duoc gan. Dieu nay chan viec chi
            // co username/password la co the dung tai khoan o may khac.
            if (subject->role != "admin") {
                const std::string source_ip = client_source_ip(request);
                const std::string browser_device_proof = read_cookie_value(
                    request, "ZTAS_DEVICE_PROOF"
                ).value_or("");
                const auto context = device_registry.resolve_reader_context(
                    subject->allowed_device_ids,
                    source_ip,
                    browser_device_proof
                );
                if (!context.has_value()) {
                    audit_logger.write({
                        {"event_type", "LOGIN_DENY"},
                        {"username", username},
                        {"source_ip", source_ip},
                        {"reason_code", "DEVICE_BROWSER_PROOF_NOT_VERIFIED"},
                        {"severity", "high"}
                    });
                    send_json(response, 403, {
                        {"error", "DEVICE_BROWSER_PROOF_NOT_VERIFIED"},
                        {"message", "Tai khoan nay chi duoc dang nhap tren thiet bi da duoc cap phat."}
                    });
                    return;
                }
            }

            audit_logger.write({
                {"event_type", "LOGIN_PERMIT"},
                {"username", subject->username},
                {"role", subject->role},
                {"auth_level", subject->auth_level}
            });

            const std::string access_token =
                auth_service.issue_token(*subject);

            // Mot cookie HttpOnly dung chung cho toan bo giao dien. Policy
            // van phan biet admin va tai khoan thuong o tung endpoint.
            response.set_header(
                "Set-Cookie",
                "ZTAS_SESSION_TOKEN=" + access_token +
                    "; Path=/; Max-Age=900; HttpOnly; SameSite=Strict" +
                    secure_cookie_attribute()
            );

            send_json(response, 200, {
                {"access_token", access_token},
                {"token_type", "Bearer"},
                {"expires_in", 900},
                {"subject", {
                    {"username", subject->username},
                    {"role", subject->role},
                    {"auth_level", subject->auth_level}
                }}
            });
        } catch (const json::parse_error&) {
            send_json(response, 400, {
                {"error", "INVALID_JSON"}
            });
        }
    });

    server.Post("/api/logout", [&auth_service, &mfa_service](
        const httplib::Request& request,
        httplib::Response& response
    ) {
        if (const auto token = read_bearer_token(request); token.has_value()) {
            if (const auto subject = auth_service.verify_token(*token); subject.has_value()) {
                mfa_service.clear_user_session(subject->username);
            }
        }
        response.set_header(
            "Set-Cookie",
            "ZTAS_SESSION_TOKEN=; Path=/; Max-Age=0; HttpOnly; SameSite=Strict" +
                secure_cookie_attribute()
        );
        send_json(response, 200, {{"message", "Da dang xuat"}});
    });

    // Giao dien doc tai lieu chi can username/password. Server rang buoc
    // token ngan han voi thiet bi da duoc cap phat duy nhat khop IP ket noi.
    server.Post("/api/reader-login", [
        &auth_service,
        &device_registry,
        &audit_logger
    ](
        const httplib::Request& request,
        httplib::Response& response
    ) {
        try {
            const json body = json::parse(request.body);
            const auto subject = auth_service.authenticate(
                body.value("username", ""),
                body.value("password", "")
            );
            if (!subject.has_value()) {
                send_json(response, 401, {{"error", "INVALID_CREDENTIALS"}});
                return;
            }

            const std::string source_ip = client_source_ip(request);
            if (subject->role == "admin" && !is_server_request(request)) {
                send_json(response, 403, {{"error", "ADMIN_LOCAL_ONLY"}});
                return;
            }
            const std::string browser_device_proof = read_cookie_value(
                request, "ZTAS_DEVICE_PROOF"
            ).value_or("");
            auto context = device_registry.resolve_reader_context(
                subject->allowed_device_ids, source_ip, browser_device_proof
            );
            if (!context.has_value() && subject->role == "admin") {
                context = ReaderDeviceContext{"admin-console", "secure-zone"};
            }
            if (!context.has_value()) {
                audit_logger.write({
                    {"event_type", "READER_LOGIN_DENY"},
                    {"username", subject->username},
                    {"source_ip", source_ip},
                    {"reason_code", "READER_DEVICE_PROOF_NOT_VERIFIED"},
                    {"severity", "high"}
                });
                send_json(response, 403, {
                    {"error", "READER_DEVICE_CONTEXT_NOT_FOUND"},
                    {"message", "Khong nhan dang duoc mot thiet bi da cap phat cho tai khoan nay tren ket noi hien tai"}
                });
                return;
            }

            audit_logger.write({
                {"event_type", "READER_LOGIN_PERMIT"},
                {"username", subject->username},
                {"device_id", context->device_id},
                {"location_id", context->location_id},
                {"source_ip", source_ip},
                {"severity", "info"}
            });
            send_json(response, 200, {
                {"access_token", auth_service.issue_reader_token(
                    *subject, context->device_id, context->location_id
                )},
                {"token_type", "Bearer"},
                {"expires_in", 900},
                {"subject", {
                    {"username", subject->username},
                    {"role", subject->role},
                    {"organization_unit", subject->organization_unit},
                    {"assigned_tasks", subject->assigned_tasks}
                }},
                {"reader_context", {
                    {"device_id", context->device_id},
                    {"location_id", context->location_id}
                }}
            });
        } catch (const json::exception&) {
            send_json(response, 400, {{"error", "INVALID_JSON"}});
        }
    });

    // Dung lai cookie dang nhap quan tri (hoac Bearer token hop le) khi nguoi
    // dung mo menu Tai lieu. Vi vay admin da dang nhap Dashboard khong phai
    // dang nhap lan thu hai de doc tai lieu.
    server.Get("/api/reader-context", [
        &auth_service,
        &device_registry,
        &audit_logger
    ](
        const httplib::Request& request,
        httplib::Response& response
    ) {
        const auto subject = authenticate_request(request, auth_service, response);
        if (!subject.has_value()) return;

        const std::string source_ip = client_source_ip(request);
        const std::string browser_device_proof = read_cookie_value(
            request, "ZTAS_DEVICE_PROOF"
        ).value_or("");
        auto context = device_registry.resolve_reader_context(
            subject->allowed_device_ids, source_ip, browser_device_proof
        );
        if (!context.has_value() && subject->role == "admin") {
            context = ReaderDeviceContext{"admin-console", "secure-zone"};
        }
        if (!context.has_value()) {
            audit_logger.write({
                {"event_type", "READER_CONTEXT_DENY"},
                {"username", subject->username},
                {"source_ip", source_ip},
                {"reason_code", "READER_DEVICE_PROOF_NOT_VERIFIED"},
                {"severity", "high"}
            });
            send_json(response, 403, {
                {"error", "READER_DEVICE_CONTEXT_NOT_FOUND"},
                {"message", "Khong nhan dang duoc thiet bi da cap phat tren ket noi hien tai"}
            });
            return;
        }

        audit_logger.write({
            {"event_type", "READER_CONTEXT_RESTORED"},
            {"username", subject->username},
            {"device_id", context->device_id},
            {"location_id", context->location_id},
            {"source_ip", source_ip},
            {"severity", "info"}
        });
        send_json(response, 200, {
            {"access_token", auth_service.issue_reader_token(
                *subject, context->device_id, context->location_id
            )},
            {"token_type", "Bearer"},
            {"expires_in", 900},
            {"subject", {
                {"username", subject->username},
                {"role", subject->role},
                {"organization_unit", subject->organization_unit},
                {"assigned_tasks", subject->assigned_tasks}
            }},
            {"reader_context", {
                {"device_id", context->device_id},
                {"location_id", context->location_id}
            }}
        });
    });

    // Heartbeat nhe cho giao dien may khach. Khac voi reader-context, endpoint
    // nay khong cap token moi va khong ghi audit moi moi vai giay. Nhung no
    // doi chieu lai tai khoan, bang chung trinh duyet va trang thai thiet bi,
    // nen xoa/thu hoi tren Dashboard co hieu luc ngay tren may khach.
    server.Get("/api/reader-session-status", [
        &auth_service,
        &device_registry
    ](
        const httplib::Request& request,
        httplib::Response& response
    ) {
        const auto subject = authenticate_request(request, auth_service, response);
        if (!subject.has_value()) return;

        const std::string source_ip = client_source_ip(request);
        const std::string browser_device_proof = read_cookie_value(
            request, "ZTAS_DEVICE_PROOF"
        ).value_or("");
        auto context = device_registry.resolve_reader_context(
            subject->allowed_device_ids, source_ip, browser_device_proof
        );
        if (!context.has_value() && subject->role == "admin") {
            context = ReaderDeviceContext{"admin-console", "secure-zone"};
        }
        if (!context.has_value()) {
            send_json(response, 403, {
                {"error", "READER_SESSION_REVOKED"},
                {"message", "Thiet bi da bi thu hoi, xoa hoac khong con duoc gan cho tai khoan nay"}
            });
            return;
        }

        send_json(response, 200, {
            {"status", "ACTIVE"},
            {"username", subject->username},
            {"device_id", context->device_id},
            {"location_id", context->location_id}
        });
    });

    // Chi liet ke ten tep sau khi policy da cho phep ngu canh doc. Tep van
    // duoc tai qua endpoint bao ve /documents/<zone>/<filename>.
    server.Get(R"(/api/document-files/([^/]+))", [
        &auth_service,
        &device_registry,
        &mfa_service,
        &audit_logger,
        &access_service,
        &data_store
    ](
        const httplib::Request& request,
        httplib::Response& response
    ) {
        const auto subject = authenticate_request(request, auth_service, response);
        if (!subject.has_value()) return;
        const std::string zone_id = request.matches[1];
        const ProtectedResource* resource = resource_for_zone(zone_id);
        if (resource == nullptr || !request.has_header("X-Device-ID") ||
            !request.has_header("X-Location-ID")) {
            send_json(response, 400, {{"error", "MISSING_ACCESS_CONTEXT"}});
            return;
        }

        const std::string device_id = request.get_header_value("X-Device-ID");
        if (mfa_service.is_device_locked(device_id)) {
            audit_logger.write({
                {"event_type", "MFA_DEVICE_ACCESS_DENY"},
                {"username", subject->username},
                {"device_id", device_id},
                {"reason_code", "MFA_DEVICE_LOCKED"},
                {"severity", "critical"}
            });
            send_json(response, 423, {
                {"error", "MFA_DEVICE_LOCKED"},
                {"message", "Thiet bi bi khoa sau 3 lan nhap sai ma MFA. Chi admin moi co the go khoa."}
            });
            return;
        }
        if (subject->auth_level > 1 &&
            (subject->mfa_challenge_id.empty() ||
             !mfa_service.is_challenge_active(
                 subject->mfa_challenge_id, subject->username))) {
            send_json(response, 401, {
                {"error", "MFA_SESSION_REVOKED"},
                {"message", "Quyen Step-Up da bi thu hoi hoac het han"}
            });
            return;
        }
        const std::string source_ip = client_source_ip(request);
        const bool managed_reader_session =
            !subject->reader_device_id.empty() &&
            subject->reader_device_id == device_id &&
            subject->reader_location_id == request.get_header_value("X-Location-ID");
        const bool source_ip_matches_device =
            device_registry.verify_source_ip(device_id, source_ip);
        const bool source_ip_verified = source_ip_matches_device ||
            managed_reader_session;
        const std::string device_key = request.has_header("X-Device-Key")
            ? request.get_header_value("X-Device-Key") : "";
        const AccessDecision decision = access_service.authorize({
            *subject, device_id, request.get_header_value("X-Location-ID"),
            device_registry.verify(device_id, device_key) || managed_reader_session,
            source_ip, source_ip_verified, *resource, "list"
        });
        if (!decision.policy_available) {
            send_json(response, 502, {{"error", decision.reason_code}});
            return;
        }
        if (decision.effect == "STEP_UP") {
            const MfaChallenge challenge = mfa_service.issue_challenge(
                *subject,
                decision.required_auth_level,
                device_id,
                decision.resource_id
            );
            if (challenge.challenge_id.empty()) {
                audit_logger.write({
                    {"event_type", "MFA_CHALLENGE_ERROR"},
                    {"username", subject->username},
                    {"reason_code", "OTP_GENERATION_FAILED"}
                });
                send_json(response, 500, {{"error", "OTP_GENERATION_FAILED"}});
                return;
            }
            if (challenge.already_used) {
                json body = decision_json(decision);
                body["mfa_status"] = "SESSION_CODE_ALREADY_USED";
                body["message"] = "Ma Step-Up da duoc dung trong phien nay. Dang xuat roi dang nhap lai de gui yeu cau ma moi.";
                send_json(response, 403, body);
                return;
            }

            if (!challenge.already_requested) {
                audit_logger.write({
                    {"event_type", "MFA_CHALLENGE_ISSUED"},
                    {"username", subject->username},
                    {"challenge_id", challenge.challenge_id},
                    {"required_auth_level", challenge.required_auth_level},
                    {"expires_at", challenge.expires_at}
                });
            }

            json body = decision_json(decision);
            body["challenge_id"] = challenge.challenge_id;
            body["expires_at"] = challenge.expires_at;
            body["challenge_type"] = "ADMIN_APPROVED_CODE";
            body["mfa_status"] = "PENDING_ADMIN_CODE";
            send_json(response, 403, body);
            return;
        }
        if (!decision.is_permitted()) {
            send_json(response, 403, decision_json(decision));
            return;
        }

        json files = json::array();
        for (const auto& doc : data_store.list_uploads(zone_id)) {
            if (document_allowed(doc, subject->organization_unit))
                files.push_back({{"name", doc.filename}, {"size", doc.size}});
        }
        send_json(response, 200, {{"files", files}, {"decision", decision_json(decision)}});
    });

    // Hàng chờ MFA: chỉ admin mới nhìn được toàn bộ yêu cầu và không có mã
    // bí mật nào được trả về từ API này.
    server.Get("/api/mfa-requests", [
        &auth_service,
        &mfa_service
    ](
        const httplib::Request& request,
        httplib::Response& response
    ) {
        const auto admin = authenticate_admin_request(request, auth_service, response);
        if (!admin.has_value()) return;

        json requests = json::array();
        for (const auto& item : mfa_service.list_requests()) {
            requests.push_back({
                {"challenge_id", item.challenge_id},
                {"username", item.username},
                {"role", item.role},
                {"device_id", item.device_id},
                {"resource_id", item.resource_id},
                {"required_auth_level", item.required_auth_level},
                {"requested_at", item.requested_at},
                {"expires_at", item.expires_at},
                {"code_ready", item.code_ready},
                {"code_used", item.code_used},
                {"code_revoked", item.code_revoked}
            });
        }
        json locked_devices = json::array();
        for (const auto& item : mfa_service.list_device_locks()) {
            locked_devices.push_back({
                {"device_id", item.device_id},
                {"username", item.username},
                {"locked_at", item.locked_at},
                {"failed_attempts", item.failed_attempts}
            });
        }
        send_json(response, 200, {
            {"requests", requests},
            {"locked_devices", locked_devices}
        });
    });

    // Client chỉ thấy trạng thái yêu cầu của chính mình để biết khi nào admin
    // đã cấp mã. Mã không được gửi lại cho client.
    server.Get(R"(/api/mfa-challenges/([^/]+))", [
        &auth_service,
        &mfa_service
    ](
        const httplib::Request& request,
        httplib::Response& response
    ) {
        const auto subject = authenticate_request(request, auth_service, response);
        if (!subject.has_value()) return;

        const auto item = mfa_service.request_status(*subject, request.matches[1]);
        if (!item.has_value()) {
            send_json(response, 404, {{"error", "MFA_CHALLENGE_NOT_FOUND"}});
            return;
        }
        send_json(response, 200, {
            {"challenge_id", item->challenge_id},
            {"required_auth_level", item->required_auth_level},
            {"expires_at", item->expires_at},
            {"status", item->code_revoked ? "REVOKED" :
                (item->code_used ? "USED" :
                    (item->code_ready ? "CODE_READY" : "PENDING_ADMIN_CODE"))}
        });
    });

    // Thu hoi ma hoac phien Step-Up da cap. Token MFA gan challenge nay se
    // bi tu choi ngay tai lan truy cap tai lieu ke tiep theo.
    server.Delete(R"(/api/mfa-requests/([^/]+))", [
        &auth_service,
        &mfa_service,
        &audit_logger
    ](
        const httplib::Request& request,
        httplib::Response& response
    ) {
        const auto admin = authenticate_admin_request(request, auth_service, response);
        if (!admin.has_value()) return;
        const std::string challenge_id = request.matches[1];
        if (!mfa_service.revoke_challenge(challenge_id)) {
            send_json(response, 404, {{"error", "MFA_CHALLENGE_NOT_FOUND_OR_REVOKED"}});
            return;
        }
        audit_logger.write({
            {"event_type", "MFA_CODE_REVOKED_BY_ADMIN"},
            {"actor", admin->username},
            {"challenge_id", challenge_id},
            {"reason_code", "ADMIN_REVOKED_MFA"},
            {"severity", "high"}
        });
        send_json(response, 200, {{"status", "REVOKED"}});
    });

    // Sau ba lan sai ma, chi admin moi duoc go khoa. Viec go khoa xoa tat
    // ca challenge cu cua thiet bi, nen nguoi dung bat buoc xin ma moi.
    server.Post(R"(/api/mfa-device-locks/([^/]+)/unlock)", [
        &auth_service,
        &mfa_service,
        &audit_logger
    ](
        const httplib::Request& request,
        httplib::Response& response
    ) {
        const auto admin = authenticate_admin_request(request, auth_service, response);
        if (!admin.has_value()) return;
        const std::string device_id = request.matches[1];
        if (!mfa_service.unlock_device(device_id)) {
            send_json(response, 404, {{"error", "MFA_DEVICE_LOCK_NOT_FOUND"}});
            return;
        }
        audit_logger.write({
            {"event_type", "MFA_DEVICE_UNLOCKED_BY_ADMIN"},
            {"actor", admin->username},
            {"device_id", device_id},
            {"reason_code", "ADMIN_UNLOCKED_MFA_DEVICE"},
            {"severity", "high"}
        });
        send_json(response, 200, {
            {"status", "UNLOCKED"},
            {"message", "Da go khoa thiet bi. Nguoi dung phai yeu cau ma MFA moi."}
        });
    });

    server.Post(R"(/api/mfa-requests/([^/]+)/code)", [
        &auth_service,
        &mfa_service,
        &audit_logger
    ](
        const httplib::Request& request,
        httplib::Response& response
    ) {
        const auto admin = authenticate_admin_request(request, auth_service, response);
        if (!admin.has_value()) return;

        try {
            const json body = json::parse(request.body);
            const std::string code = body.value("code", "");
            const std::string challenge_id = request.matches[1];
            if (!mfa_service.issue_admin_code(challenge_id, code)) {
                send_json(response, 400, {
                    {"error", "MFA_CODE_POLICY_OR_REQUEST_INVALID"},
                    {"message", "Mã cần tối thiểu 6 ký tự, 1 chữ hoa và 1 ký tự đặc biệt; yêu cầu cũng phải còn hiệu lực."}
                });
                return;
            }
            audit_logger.write({
                {"event_type", "MFA_CODE_ISSUED_BY_ADMIN"},
                {"username", admin->username},
                {"challenge_id", challenge_id},
                {"reason_code", "ADMIN_APPROVED"}
            });
            send_json(response, 200, {{"status", "CODE_READY"}});
        } catch (const json::parse_error&) {
            send_json(response, 400, {{"error", "INVALID_JSON"}});
        }
    });

    server.Post("/api/step-up", [
        &auth_service,
        &device_registry,
        &mfa_service,
        &audit_logger
    ](
        const httplib::Request& request,
        httplib::Response& response
    ) {
        const auto subject =
            authenticate_request(request, auth_service, response);

        if (!subject.has_value()) {
            return;
        }

        if (subject->reader_device_id.empty()) {
            send_json(response, 400, {{"error", "READER_DEVICE_CONTEXT_REQUIRED"}});
            return;
        }
        if (mfa_service.is_device_locked(subject->reader_device_id)) {
            send_json(response, 423, {
                {"error", "MFA_DEVICE_LOCKED"},
                {"message", "Thiet bi bi khoa sau 3 lan nhap sai ma MFA. Chi admin moi co the go khoa."}
            });
            return;
        }

        try {
            const json body = json::parse(request.body);
            const std::string challenge_id =
                body.value("challenge_id", "");

            const std::string code =
                body.value("mfa_code", "");

            const MfaVerificationResult verification =
                mfa_service.verify_challenge(
                    *subject,
                    challenge_id,
                    code
                );

            if (verification.device_locked) {
                audit_logger.write({
                    {"event_type", "MFA_DEVICE_LOCKED_AFTER_FAILURES"},
                    {"username", subject->username},
                    {"device_id", verification.device_id},
                    {"challenge_id", challenge_id},
                    {"reason_code", "MFA_INVALID_CODE_THREE_TIMES"},
                    {"severity", "critical"}
                });
                send_json(response, 423, {
                    {"error", "MFA_DEVICE_LOCKED"},
                    {"message", "Da nhap sai ma MFA 3 lan. Thiet bi da bi khoa va can admin go khoa."}
                });
                return;
            }

            if (!verification.verified ||
                verification.granted_auth_level <= subject->auth_level) {
                audit_logger.write({
                    {"event_type", "STEP_UP_DENY"},
                    {"username", subject->username},
                    {"challenge_id", challenge_id},
                    {"reason_code", "INVALID_OR_EXPIRED_MFA_CHALLENGE"},
                    {"remaining_attempts", verification.remaining_attempts}
                });

                send_json(response, 401, {
                    {"error", "INVALID_OR_EXPIRED_MFA_CHALLENGE"},
                    {"remaining_attempts", verification.remaining_attempts}
                });
                return;
            }

            AccessSubject elevated_subject = *subject;
            elevated_subject.auth_level = verification.granted_auth_level;
            elevated_subject.mfa_challenge_id = challenge_id;

            audit_logger.write({
                {"event_type", "STEP_UP_PERMIT"},
                {"username", subject->username},
                {"previous_auth_level", subject->auth_level},
                {"new_auth_level", elevated_subject.auth_level}
            });

            send_json(response, 200, {
                {"access_token", auth_service.issue_token(elevated_subject)},
                {"token_type", "Bearer"},
                {"expires_in", 900},
                {"auth_level", elevated_subject.auth_level}
            });
        } catch (const json::parse_error&) {
            send_json(response, 400, {
                {"error", "INVALID_JSON"}
            });
        }
    });

    server.Get("/api/me", [&auth_service](
        const httplib::Request& request,
        httplib::Response& response
    ) {
        const auto subject =
            authenticate_request(request, auth_service, response);

        if (subject.has_value()) {
            send_json(response, 200, {
                {"username", subject->username},
                {"role", subject->role},
                {"auth_level", subject->auth_level}
            });
        }
    });

    server.Get("/documents/public", [
        &auth_service,
        &device_registry,
        &mfa_service,
        &audit_logger,
        &access_service,
        &discovery_service,
        &data_store
    ](const httplib::Request& request, httplib::Response& response) {
        handle_document_request(
            request, response, auth_service, device_registry, mfa_service,
            audit_logger,
            access_service, discovery_service, data_store, kPublicDocument
        );
    });

    server.Get("/documents/internal", [
        &auth_service,
        &device_registry,
        &mfa_service,
        &audit_logger,
        &access_service,
        &discovery_service,
        &data_store
    ](const httplib::Request& request, httplib::Response& response) {
        handle_document_request(
            request, response, auth_service, device_registry, mfa_service,
            audit_logger,
            access_service, discovery_service, data_store, kInternalDocument
        );
    });

    server.Get("/documents/confidential", [
        &auth_service,
        &device_registry,
        &mfa_service,
        &audit_logger,
        &access_service,
        &discovery_service,
        &data_store
    ](const httplib::Request& request, httplib::Response& response) {
        handle_document_request(
            request, response, auth_service, device_registry, mfa_service,
            audit_logger,
            access_service, discovery_service, data_store, kConfidentialDocument
        );
    });

    server.Get("/documents/secret", [
        &auth_service,
        &device_registry,
        &mfa_service,
        &audit_logger,
        &access_service,
        &discovery_service,
        &data_store
    ](const httplib::Request& request, httplib::Response& response) {
        handle_document_request(
            request, response, auth_service, device_registry, mfa_service,
            audit_logger,
            access_service, discovery_service, data_store, kSecretDocument
        );
    });

    server.Get("/documents/restricted", [
        &auth_service,
        &device_registry,
        &mfa_service,
        &audit_logger,
        &access_service,
        &discovery_service,
        &data_store
    ](const httplib::Request& request, httplib::Response& response) {
        handle_document_request(
            request, response, auth_service, device_registry, mfa_service,
            audit_logger,
            access_service, discovery_service, data_store, kRestrictedDocument
        );
    });

    // Tai lieu do admin dat trong data/documents/<zone>/ chi duoc doc sau
    // khi cung luong Authentication + Device/IP + OPA da cho phep.
    server.Get(R"(/documents/([^/]+)/([^/]+))", [
        &auth_service,
        &device_registry,
        &mfa_service,
        &audit_logger,
        &access_service,
        &discovery_service,
        &data_store
    ](const httplib::Request& request, httplib::Response& response) {
        const std::string zone_id = request.matches[1].str();
        const std::string filename = request.matches[2].str();
        const ProtectedResource* resource = resource_for_zone(zone_id);
        if (resource == nullptr || !safe_document_name(filename)) {
            send_json(response, 404, {{"error", "STORED_DOCUMENT_NOT_FOUND"}});
            return;
        }

        const auto file_path = std::make_pair(zone_id, filename);
        handle_document_request(
            request, response, auth_service, device_registry, mfa_service,
            audit_logger, access_service, discovery_service, data_store,
            *resource, file_path
        );
    });

    std::cout << "ZTAS backend is running at http://"
              << server_bind_address << ":" << server_port << std::endl;

    if (!server.listen(server_bind_address.c_str(), server_port)) {
        std::cerr << "Khong the mo cong " << server_port << ": "
                  << std::strerror(errno) << std::endl;
        return 1;
    }

    return 0;
}
