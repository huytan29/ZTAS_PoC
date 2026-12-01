#include "ztas/identity/auth_service.hpp"

#include <nlohmann/json.hpp>

#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <openssl/rand.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

using json = nlohmann::json;
namespace fs = std::filesystem;

namespace {

std::vector<std::string> split(
    const std::string& value,
    char delimiter
) {
    std::vector<std::string> parts;
    std::stringstream stream(value);
    std::string item;

    while (std::getline(stream, item, delimiter)) {
        parts.push_back(item);
    }

    return parts;
}

std::string hex_encode(
    const unsigned char* input,
    std::size_t length
) {
    static constexpr char digits[] =
        "0123456789abcdef";

    std::string output;
    output.reserve(length * 2);

    for (std::size_t index = 0; index < length; ++index) {
        output.push_back(
            digits[(input[index] >> 4) & 0x0f]
        );
        output.push_back(
            digits[input[index] & 0x0f]
        );
    }

    return output;
}

std::optional<std::vector<unsigned char>> hex_decode(
    const std::string& value
) {
    if (value.size() % 2 != 0) {
        return std::nullopt;
    }

    std::vector<unsigned char> bytes;

    try {
        for (std::size_t index = 0;
             index < value.size();
             index += 2) {
            bytes.push_back(
                static_cast<unsigned char>(
                    std::stoul(
                        value.substr(index, 2),
                        nullptr,
                        16
                    )
                )
            );
        }
    } catch (const std::exception&) {
        return std::nullopt;
    }

    return bytes;
}

bool verify_secret(
    const std::string& secret,
    const std::string& stored_hash
) {
    const auto parts = split(stored_hash, '$');

    if (parts.size() != 4 ||
        parts[0] != "pbkdf2_sha256") {
        return false;
    }

    const auto salt = hex_decode(parts[2]);

    if (!salt.has_value()) {
        return false;
    }

    int iterations = 0;

    try {
        iterations = std::stoi(parts[1]);
    } catch (const std::exception&) {
        return false;
    }

    if (iterations < 100000) {
        return false;
    }

    unsigned char derived[32];

    const int success = PKCS5_PBKDF2_HMAC(
        secret.c_str(),
        static_cast<int>(secret.size()),
        salt->data(),
        static_cast<int>(salt->size()),
        iterations,
        EVP_sha256(),
        sizeof(derived),
        derived
    );

    if (success != 1) {
        return false;
    }

    const std::string candidate =
        hex_encode(derived, sizeof(derived));

    if (candidate.size() != parts[3].size()) {
        return false;
    }

    return CRYPTO_memcmp(
        candidate.data(),
        parts[3].data(),
        candidate.size()
    ) == 0;
}

bool is_password_hash_configured(const std::string& stored_hash) {
    const auto parts = split(stored_hash, '$');
    return parts.size() == 4 &&
        parts[0] == "pbkdf2_sha256" &&
        !parts[1].empty() &&
        !parts[2].empty() &&
        !parts[3].empty();
}

std::string create_password_hash(const std::string& password) {
    constexpr int iterations = 200000;
    unsigned char salt[16];
    unsigned char derived[32];

    if (RAND_bytes(salt, sizeof(salt)) != 1 ||
        PKCS5_PBKDF2_HMAC(
            password.c_str(),
            static_cast<int>(password.size()),
            salt,
            sizeof(salt),
            iterations,
            EVP_sha256(),
            sizeof(derived),
            derived
        ) != 1) {
        throw std::runtime_error("Khong the tao password hash");
    }

    return "pbkdf2_sha256$" + std::to_string(iterations) + "$" +
        hex_encode(salt, sizeof(salt)) + "$" +
        hex_encode(derived, sizeof(derived));
}

bool valid_password_policy(const std::string& password) {
    if (password.size() < 6) return false;
    const bool has_upper = std::any_of(
        password.begin(), password.end(),
        [](unsigned char value) { return std::isupper(value) != 0; }
    );
    const bool has_special = std::any_of(
        password.begin(), password.end(),
        [](unsigned char value) { return !std::isalnum(value); }
    );
    return has_upper && has_special;
}

std::string generate_account_key() {
    unsigned char bytes[24];
    if (RAND_bytes(bytes, sizeof(bytes)) != 1) {
        throw std::runtime_error("Khong the tao Account Key");
    }
    return "acc_" + hex_encode(bytes, sizeof(bytes));
}

bool valid_username(const std::string& username) {
    if (username.size() < 3 || username.size() > 32) {
        return false;
    }

    for (const char character : username) {
        if (!std::islower(static_cast<unsigned char>(character)) &&
            !std::isdigit(static_cast<unsigned char>(character)) &&
            character != '-' && character != '_' && character != '.') {
            return false;
        }
    }

    return username.front() != '-' && username.front() != '_' &&
        username.front() != '.';
}

bool valid_role(const std::string& role) {
    static const std::vector<std::string> allowed_roles = {
        "admin", "business_admin", "employee", "manager", "engineer", "guest"
    };
    return std::find(allowed_roles.begin(), allowed_roles.end(), role) !=
        allowed_roles.end();
}

bool valid_attribute_id(const std::string& value) {
    if (value.empty() || value.size() > 48) return false;
    for (const char character : value) {
        if (!std::islower(static_cast<unsigned char>(character)) &&
            !std::isdigit(static_cast<unsigned char>(character)) &&
            character != '-') return false;
    }
    return value.front() != '-' && value.back() != '-';
}

bool valid_task_description(const std::string& value) {
    if (value.size() > 240) return false;
    return std::none_of(value.begin(), value.end(), [](unsigned char character) {
        return character < 0x20 && character != '\t';
    });
}

std::string unit_suffix(const std::string& organization_unit) {
    constexpr std::string_view prefix = "unit-";
    if (organization_unit.rfind(prefix, 0) == 0 &&
        organization_unit.size() > prefix.size()) {
        return organization_unit.substr(prefix.size());
    }
    return organization_unit;
}

std::vector<std::string> default_tasks_for_role(
    const std::string& role,
    const std::string& organization_unit
) {
    // Quan tri ky thuat co the xem tai lieu Cong khai va Noi bo de van hanh,
    // nhung khong tu suy ra quyen doc tai lieu nghiep vu tu cap 3 tro len.
    if (role == "admin") {
        return {"public", "internal-" + unit_suffix(organization_unit)};
    }
    if (role == "business_admin") return {"*"};
    const std::string suffix = unit_suffix(organization_unit);
    std::vector<std::string> tasks{"public"};
    if (role == "employee" || role == "manager" || role == "engineer") {
        tasks.push_back("internal-" + suffix);
    }
    if (role == "manager" || role == "engineer") {
        tasks.push_back("sensitive-" + suffix);
    }
    if (role == "engineer") tasks.push_back("secret-" + suffix);
    return tasks;
}

bool tasks_allowed_for_role(
    const std::string& role,
    const std::string& organization_unit,
    const std::vector<std::string>& tasks
) {
    // Lanh dao duoc uy quyen co the duoc cap pham vi bat ky den cap 5;
    // OPA van kiem tra don vi/nhiem vu tren tung tai lieu.
    if (role == "business_admin") return true;

    const auto permitted = default_tasks_for_role(role, organization_unit);
    return std::all_of(tasks.begin(), tasks.end(), [&](const std::string& task) {
        return std::find(permitted.begin(), permitted.end(), task) !=
            permitted.end();
    });
}

std::vector<std::string> effective_tasks_for_user(const json& user) {
    if (user.contains("assigned_tasks") && user.at("assigned_tasks").is_array()) {
        return user.at("assigned_tasks").get<std::vector<std::string>>();
    }
    return default_tasks_for_role(
        user.value("role", "guest"), user.value("organization_unit", "unit-a")
    );
}

void write_users_data(const std::string& users_file, const json& users_data) {
    const fs::path path(users_file);
    const fs::path temporary = path.string() + ".tmp";

    {
        std::ofstream file(temporary);
        if (!file) {
            throw std::runtime_error("Khong ghi duoc users.json");
        }
        file << users_data.dump(2) << '\n';
    }

    std::error_code error;
    fs::rename(temporary, path, error);
    if (error) {
        fs::remove(path, error);
        error.clear();
        fs::rename(temporary, path, error);
    }

    if (error) {
        throw std::runtime_error("Khong thay the duoc users.json");
    }
}

std::string base64url_encode(
    const std::string& input
) {
    std::string encoded(
        4 * ((input.size() + 2) / 3),
        '\0'
    );

    const int size = EVP_EncodeBlock(
        reinterpret_cast<unsigned char*>(encoded.data()),
        reinterpret_cast<const unsigned char*>(
            input.data()
        ),
        static_cast<int>(input.size())
    );

    encoded.resize(size);

    std::replace(
        encoded.begin(), encoded.end(), '+', '-'
    );
    std::replace(
        encoded.begin(), encoded.end(), '/', '_'
    );

    while (!encoded.empty() && encoded.back() == '=') {
        encoded.pop_back();
    }

    return encoded;
}

std::optional<std::string> base64url_decode(
    const std::string& input
) {
    std::string encoded = input;

    std::replace(
        encoded.begin(), encoded.end(), '-', '+'
    );
    std::replace(
        encoded.begin(), encoded.end(), '_', '/'
    );

    while (encoded.size() % 4 != 0) {
        encoded.push_back('=');
    }

    std::string decoded(
        3 * (encoded.size() / 4),
        '\0'
    );

    const int size = EVP_DecodeBlock(
        reinterpret_cast<unsigned char*>(decoded.data()),
        reinterpret_cast<const unsigned char*>(
            encoded.data()
        ),
        static_cast<int>(encoded.size())
    );

    if (size < 0) {
        return std::nullopt;
    }

    int padding = 0;

    if (!encoded.empty() && encoded.back() == '=') {
        ++padding;
    }

    if (encoded.size() > 1 &&
        encoded[encoded.size() - 2] == '=') {
        ++padding;
    }

    decoded.resize(size - padding);
    return decoded;
}

std::string sign(
    const std::string& value,
    const std::string& secret
) {
    unsigned char digest[EVP_MAX_MD_SIZE];
    unsigned int digest_length = 0;

    HMAC(
        EVP_sha256(),
        secret.data(),
        static_cast<int>(secret.size()),
        reinterpret_cast<const unsigned char*>(
            value.data()
        ),
        value.size(),
        digest,
        &digest_length
    );

    return base64url_encode(
        std::string(
            reinterpret_cast<const char*>(digest),
            digest_length
        )
    );
}

long long current_epoch() {
    return std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::now().time_since_epoch()
    ).count();
}

} // namespace

AuthService::AuthService(
    std::string users_file,
    std::string token_secret
) : users_file_(std::move(users_file)),
    token_secret_(std::move(token_secret)) {}

std::optional<AccessSubject> AuthService::authenticate(
    const std::string& username,
    const std::string& password
) const {
    try {
        std::lock_guard<std::mutex> lock(mutex_);
        std::ifstream file(users_file_);
        const json users_data = json::parse(file);
        const long long now = current_epoch();

        for (const auto& user : users_data.at("users")) {
            if (user.value("username", "") == username &&
                verify_secret(
                    password,
                    user.value("password_hash", "")
                )) {
                const long long fixed_expires_at =
                    user.value("expires_at", 0LL);

                if (fixed_expires_at > 0 && fixed_expires_at <= now) {
                    return std::nullopt;
                }

                long long effective_expires_at = fixed_expires_at;
                const int temporary_session_minutes =
                    user.value("temporary_session_minutes", 0);

                if (temporary_session_minutes > 0) {
                    const long long temporary_expiry = now +
                        static_cast<long long>(temporary_session_minutes) * 60;
                    effective_expires_at = fixed_expires_at > 0
                        ? std::min(fixed_expires_at, temporary_expiry)
                        : temporary_expiry;
                }

                return AccessSubject{
                    username,
                    user.value("role", ""),
                    1,
                    user.value(
                        "allowed_device_ids",
                        std::vector<std::string>{}
                    ),
                    effective_expires_at,
                    "",
                    "",
                    "",
                    user.value("organization_unit", "unit-a"),
                    effective_tasks_for_user(user),
                    user.value("credential_version", 0LL)
                };
            }
        }
    } catch (const std::exception&) {
        return std::nullopt;
    }

    return std::nullopt;
}

std::optional<AccessSubject> AuthService::authenticate_device_enrollment(
    const std::string& username,
    const std::string& password,
    const std::string& account_key
) const {
    if (account_key.empty()) return std::nullopt;

    try {
        std::lock_guard<std::mutex> lock(mutex_);
        std::ifstream file(users_file_);
        const json users_data = json::parse(file);
        const long long now = current_epoch();

        for (const auto& user : users_data.at("users")) {
            if (user.value("username", "") != username ||
                !verify_secret(password, user.value("password_hash", "")) ||
                !verify_secret(account_key, user.value("account_key_hash", ""))) {
                continue;
            }

            const long long fixed_expires_at =
                user.value("expires_at", 0LL);
            if (fixed_expires_at > 0 && fixed_expires_at <= now) {
                return std::nullopt;
            }

            long long effective_expires_at = fixed_expires_at;
            const int temporary_session_minutes =
                user.value("temporary_session_minutes", 0);
            if (temporary_session_minutes > 0) {
                const long long temporary_expiry = now +
                    static_cast<long long>(temporary_session_minutes) * 60;
                effective_expires_at = fixed_expires_at > 0
                    ? std::min(fixed_expires_at, temporary_expiry)
                    : temporary_expiry;
            }

            return AccessSubject{
                username,
                user.value("role", ""),
                1,
                user.value("allowed_device_ids", std::vector<std::string>{}),
                effective_expires_at,
                "",
                "",
                "",
                user.value("organization_unit", "unit-a"),
                effective_tasks_for_user(user),
                user.value("credential_version", 0LL)
            };
        }
    } catch (const std::exception&) {
        return std::nullopt;
    }

    return std::nullopt;
}

bool AuthService::is_device_assigned_to_user(
    const std::string& username,
    const std::string& device_id
) const {
    if (username.empty() || device_id.empty()) return false;
    try {
        std::lock_guard<std::mutex> lock(mutex_);
        std::ifstream file(users_file_);
        const json users_data = json::parse(file);
        for (const auto& user : users_data.at("users")) {
            if (user.value("username", "") != username) continue;
            const auto allowed = user.value(
                "allowed_device_ids", std::vector<std::string>{}
            );
            return std::find(allowed.begin(), allowed.end(), device_id) !=
                    allowed.end() ||
                std::find(allowed.begin(), allowed.end(), "*") !=
                    allowed.end();
        }
    } catch (const std::exception&) {
        return false;
    }
    return false;
}

bool AuthService::admin_password_setup_required() const {
    std::lock_guard<std::mutex> lock(mutex_);

    try {
        std::ifstream file(users_file_);
        const json users_data = json::parse(file);

        for (const auto& user : users_data.at("users")) {
            if (user.value("username", "") == "admin" &&
                user.value("role", "") == "admin") {
                return !is_password_hash_configured(
                    user.value("password_hash", "")
                );
            }
        }
    } catch (const std::exception&) {
        return false;
    }

    return false;
}

PasswordSetupResult AuthService::set_initial_admin_password(
    const std::string& password
) const {
    if (password.empty()) {
        return {
            false,
            "PASSWORD_REQUIRED",
            "Mat khau khong duoc de trong"
        };
    }

    std::lock_guard<std::mutex> lock(mutex_);

    try {
        std::ifstream file(users_file_);
        json users_data = json::parse(file);
        // Windows khong cho thay the tep dang mo. Dong handle doc truoc khi
        // write_users_data() doi ten tep tam de cap nhat du lieu atomically.
        file.close();

        for (auto& user : users_data.at("users")) {
            if (user.value("username", "") != "admin" ||
                user.value("role", "") != "admin") {
                continue;
            }

            if (is_password_hash_configured(
                    user.value("password_hash", "")
                )) {
                return {
                    false,
                    "ADMIN_PASSWORD_ALREADY_CONFIGURED",
                    "Mat khau admin da duoc thiet lap"
                };
            }

            user["password_hash"] = create_password_hash(password);
            write_users_data(users_file_, users_data);

            return {
                true,
                "ADMIN_PASSWORD_CONFIGURED",
                "Da thiet lap mat khau admin"
            };
        }
    } catch (const std::exception& error) {
        return {
            false,
            "ADMIN_PASSWORD_SETUP_ERROR",
            error.what()
        };
    }

    return {
        false,
        "ADMIN_USER_NOT_FOUND",
        "Khong tim thay user admin"
    };
}

UserProvisioningResult AuthService::create_user(
    const std::string& username,
    const std::string& role,
    const std::string& organization_unit,
    const std::vector<std::string>& assigned_tasks,
    const std::string& task_description
) const {
    if (!valid_username(username)) {
        return {
            false,
            "INVALID_USERNAME",
            "Username gom 3-32 ky tu thuong, so, dau gach ngang, gach duoi hoac cham",
            "",
            ""
        };
    }

    if (!valid_role(role)) {
        return {
            false,
            "INVALID_ROLE",
            "Role khong nam trong danh sach duoc phep",
            "",
            ""
        };
    }
    if (!valid_attribute_id(organization_unit)) {
        return {
            false,
            "INVALID_ORGANIZATION_UNIT",
            "Don vi chi gom chu thuong, so va dau gach ngang",
            "",
            ""
        };
    }
    for (const auto& task : assigned_tasks) {
        if (task != "*" && !valid_attribute_id(task)) {
            return {
                false,
                "INVALID_ASSIGNED_TASK",
                "Nhiem vu chi gom chu thuong, so va dau gach ngang",
                "",
                ""
            };
        }
    }
    if (!valid_task_description(task_description)) {
        return {
            false,
            "INVALID_TASK_DESCRIPTION",
            "Mo ta nhiem vu toi da 240 ky tu va khong duoc chua ky tu dieu khien",
            "",
            ""
        };
    }

    std::lock_guard<std::mutex> lock(mutex_);
    try {
        std::ifstream file(users_file_);
        json users_data = json::parse(file);
        // Can dong handle doc truoc khi thay the users.json tren Windows.
        file.close();
        if (!users_data.contains("users") || !users_data["users"].is_array()) {
            return {false, "INVALID_USERS_STORE", "Kho tai khoan khong dung dinh dang", "", ""};
        }

        for (const auto& user : users_data["users"]) {
            if (user.value("username", "") == username) {
                return {
                    false,
                    "USERNAME_ALREADY_EXISTS",
                    "Username nay da ton tai",
                    "",
                    ""
                };
            }
        }

        const std::string account_key = generate_account_key();
        const std::vector<std::string> effective_tasks = assigned_tasks.empty()
            ? default_tasks_for_role(role, organization_unit)
            : assigned_tasks;
        if (!tasks_allowed_for_role(role, organization_unit, effective_tasks)) {
            return {
                false,
                "TASK_SCOPE_EXCEEDS_ROLE",
                "Pham vi tai lieu vuot qua quyen cua vai tro hoac don vi",
                "",
                ""
            };
        }
        json user = {
            {"username", username},
            {"role", role},
            {"organization_unit", organization_unit},
            {"assigned_tasks", effective_tasks},
            {"task_description", task_description},
            {"password_hash", create_password_hash("ptit@123")},
            {"account_key_hash", create_password_hash(account_key)},
            {"account_key_issued_at", current_epoch()},
            {"allowed_device_ids", json::array()},
            {"expires_at", 0}
        };

        // Tai khoan guest la phien tam thoi trong PoC, con cac role khac
        // can duoc admin gan thiet bi truoc khi truy cap du lieu.
        if (role == "guest") {
            user["temporary_session_minutes"] = 60;
        }

        users_data["users"].push_back(std::move(user));
        write_users_data(users_file_, users_data);

        return {
            true,
            "USER_CREATED",
            "Da tao tai khoan voi mat khau khoi tao ptit@123",
            username,
            role,
            account_key
        };
    } catch (const std::exception& error) {
        return {
            false,
            "USER_CREATION_ERROR",
            error.what(),
            "",
            ""
        };
    }
}

nlohmann::json AuthService::list_organizations() const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::ifstream file(users_file_);
    json data = json::parse(file);
    json units = data.value("organization_units", json::array({
        {{"id", "unit-a"}, {"name", "Đơn vị A"}},
        {{"id", "unit-b"}, {"name", "Đơn vị B"}},
        {{"id", "it-ops"}, {"name", "Khối kỹ thuật"}}
    }));
    return {{"units", units}, {"device_units", data.value("organization_devices", json::object())}};
}

nlohmann::json AuthService::create_organization(const std::string& id, const std::string& name) const {
    if (!valid_attribute_id(id) || id == "shared" || name.empty() || !valid_task_description(name))
        return {{"error", "INVALID_UNIT"}, {"message", "Mã đơn vị không hợp lệ hoặc tên đơn vị để trống"}};
    std::lock_guard<std::mutex> lock(mutex_);
    std::ifstream file(users_file_); json data = json::parse(file); file.close();
    if (!data.contains("organization_units")) data["organization_units"] = json::array({
        {{"id", "unit-a"}, {"name", "Đơn vị A"}}, {{"id", "unit-b"}, {"name", "Đơn vị B"}}, {{"id", "it-ops"}, {"name", "Khối kỹ thuật"}}
    });
    for (const auto& unit : data["organization_units"]) if (unit.value("id", "") == id)
        return {{"error", "UNIT_EXISTS"}, {"message", "Mã đơn vị đã tồn tại"}};
    data["organization_units"].push_back({{"id", id}, {"name", name}});
    write_users_data(users_file_, data);
    return {{"message", "Đã thêm đơn vị"}};
}

nlohmann::json AuthService::assign_organization(const std::string& type, const std::string& id, const std::string& unit) const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::ifstream file(users_file_); json data = json::parse(file); file.close();
    const json units = data.value("organization_units", json::array({
        {{"id", "unit-a"}}, {{"id", "unit-b"}}, {{"id", "it-ops"}}
    }));
    bool exists = false;
    for (const auto& item : units) if (item.value("id", "") == unit) exists = true;
    if (!exists) return {{"error", "UNIT_NOT_FOUND"}, {"message", "Không tìm thấy đơn vị"}};
    if (type == "user") {
        for (auto& user : data["users"]) {
            if (user.value("username", "") != id) continue;
            const auto old_unit = user.value("organization_unit", "unit-a");
            const auto old_suffix = unit_suffix(old_unit);
            const auto new_suffix = unit_suffix(unit);
            auto tasks = effective_tasks_for_user(user);
            for (auto& task : tasks) for (const auto& prefix : {"internal-", "sensitive-", "secret-", "restricted-"})
                if (task == std::string(prefix) + old_suffix) { task = std::string(prefix) + new_suffix; break; }
            if (!tasks_allowed_for_role(user.value("role", "guest"), unit, tasks))
                return {{"error", "TASK_SCOPE_INVALID"}, {"message", "Không thể chuyển phạm vi quyền hiện tại"}};
            user["organization_unit"] = unit; user["assigned_tasks"] = tasks;
            user["credential_version"] = user.value("credential_version", 0LL) + 1;
            write_users_data(users_file_, data);
            return {{"message", "Đã chuyển đơn vị; tài khoản cần đăng nhập lại"}};
        }
        return {{"error", "USER_NOT_FOUND"}, {"message", "Không tìm thấy tài khoản"}};
    }
    if (type == "device") {
        if (!data.contains("organization_devices")) data["organization_devices"] = json::object();
        data["organization_devices"][id] = unit;
        write_users_data(users_file_, data);
        return {{"message", "Đã gán đơn vị cho thiết bị"}};
    }
    return {{"error", "INVALID_TYPE"}, {"message", "Loại đối tượng không hợp lệ"}};
}

UserPermissionUpdateResult AuthService::update_document_permissions(
    const std::string& username,
    const std::vector<std::string>& assigned_tasks,
    const std::string& task_description
) const {
    if (!valid_username(username)) {
        return {false, "INVALID_USERNAME", "Ten dang nhap khong hop le", "", {}, ""};
    }
    for (const auto& task : assigned_tasks) {
        if (task != "*" && !valid_attribute_id(task)) {
            return {false, "INVALID_ASSIGNED_TASK", "Pham vi tai lieu khong hop le", "", {}, ""};
        }
    }
    if (!valid_task_description(task_description)) {
        return {false, "INVALID_TASK_DESCRIPTION", "Mo ta cong viec toi da 240 ky tu", "", {}, ""};
    }

    std::lock_guard<std::mutex> lock(mutex_);
    try {
        std::ifstream file(users_file_);
        json users_data = json::parse(file);
        file.close();
        if (!users_data.contains("users") || !users_data["users"].is_array()) {
            return {false, "INVALID_USERS_STORE", "Kho tai khoan khong dung dinh dang", "", {}, ""};
        }

        for (auto& user : users_data["users"]) {
            if (user.value("username", "") != username) continue;
            const std::string role = user.value("role", "guest");
            const std::string organization_unit = user.value("organization_unit", "unit-a");
            const std::vector<std::string> effective_tasks = assigned_tasks.empty()
                ? default_tasks_for_role(role, organization_unit)
                : assigned_tasks;
            if (!tasks_allowed_for_role(role, organization_unit, effective_tasks)) {
                return {
                    false,
                    "TASK_SCOPE_EXCEEDS_ROLE",
                    "Pham vi tai lieu vuot qua quyen cua vai tro hoac don vi",
                    username,
                    {},
                    ""
                };
            }

            user["assigned_tasks"] = effective_tasks;
            user["task_description"] = task_description;
            write_users_data(users_file_, users_data);
            return {
                true,
                "USER_DOCUMENT_PERMISSIONS_UPDATED",
                "Da cap nhat pham vi tai lieu. Nguoi dung can dang xuat va dang nhap lai.",
                username,
                effective_tasks,
                task_description
            };
        }
        return {false, "USER_NOT_FOUND", "Khong tim thay tai khoan", username, {}, ""};
    } catch (const std::exception& error) {
        return {false, "USER_PERMISSION_UPDATE_ERROR", error.what(), username, {}, ""};
    }
}

PasswordChangeResult AuthService::change_own_password(
    const std::string& username,
    const std::string& current_password,
    const std::string& new_password
) const {
    if (!valid_username(username)) {
        return {false, "INVALID_USERNAME", "Ten dang nhap khong hop le", ""};
    }
    if (!valid_password_policy(new_password)) {
        return {
            false,
            "PASSWORD_POLICY_NOT_MET",
            "Mat khau phai co it nhat 6 ky tu, gom it nhat 1 chu hoa va 1 ky tu dac biet",
            username
        };
    }
    if (current_password.empty()) {
        return {false, "CURRENT_PASSWORD_REQUIRED", "Can nhap mat khau hien tai", username};
    }

    std::lock_guard<std::mutex> lock(mutex_);
    try {
        std::ifstream file(users_file_);
        json users_data = json::parse(file);
        file.close();
        if (!users_data.contains("users") || !users_data["users"].is_array()) {
            return {false, "INVALID_USERS_STORE", "Kho tai khoan khong dung dinh dang", ""};
        }

        for (auto& user : users_data["users"]) {
            if (user.value("username", "") != username) continue;
            if (!verify_secret(current_password, user.value("password_hash", ""))) {
                return {false, "CURRENT_PASSWORD_INVALID", "Mat khau hien tai khong dung", username};
            }
            user["password_hash"] = create_password_hash(new_password);
            user["credential_version"] = user.value("credential_version", 0LL) + 1;
            write_users_data(users_file_, users_data);
            return {
                true,
                "PASSWORD_CHANGED",
                "Da doi mat khau va vo hieu hoa tat ca phien dang nhap cu",
                username
            };
        }
        return {false, "USER_NOT_FOUND", "Khong tim thay tai khoan", username};
    } catch (const std::exception& error) {
        return {false, "PASSWORD_CHANGE_ERROR", error.what(), username};
    }
}

PasswordChangeResult AuthService::reset_user_password_to_default(
    const std::string& username
) const {
    if (!valid_username(username)) {
        return {false, "INVALID_USERNAME", "Ten dang nhap khong hop le", ""};
    }

    std::lock_guard<std::mutex> lock(mutex_);
    try {
        std::ifstream file(users_file_);
        json users_data = json::parse(file);
        file.close();
        if (!users_data.contains("users") || !users_data["users"].is_array()) {
            return {false, "INVALID_USERS_STORE", "Kho tai khoan khong dung dinh dang", ""};
        }

        for (auto& user : users_data["users"]) {
            if (user.value("username", "") != username) continue;
            if (user.value("role", "") == "admin") {
                return {
                    false,
                    "ADMIN_PASSWORD_SELF_CHANGE_ONLY",
                    "Mat khau admin chi duoc doi boi chinh admin sau khi nhap mat khau hien tai",
                    username
                };
            }
            user["password_hash"] = create_password_hash("ptit@123");
            user["credential_version"] = user.value("credential_version", 0LL) + 1;
            write_users_data(users_file_, users_data);
            return {
                true,
                "PASSWORD_RESET_TO_DEFAULT",
                "Da dat lai mat khau mac dinh ptit@123 va vo hieu hoa tat ca phien cu",
                username
            };
        }
        return {false, "USER_NOT_FOUND", "Khong tim thay tai khoan", username};
    } catch (const std::exception& error) {
        return {false, "PASSWORD_RESET_ERROR", error.what(), username};
    }
}

AccountKeyIssueResult AuthService::issue_account_key(
    const std::string& username
) const {
    std::lock_guard<std::mutex> lock(mutex_);
    try {
        std::ifstream file(users_file_);
        json users_data = json::parse(file);
        file.close();
        if (!users_data.contains("users") || !users_data["users"].is_array()) {
            return {false, "INVALID_USERS_STORE", "Kho tai khoan khong dung dinh dang", "", ""};
        }

        for (auto& user : users_data["users"]) {
            if (user.value("username", "") != username) continue;

            const std::string account_key = generate_account_key();
            user["account_key_hash"] = create_password_hash(account_key);
            user["account_key_issued_at"] = current_epoch();
            write_users_data(users_file_, users_data);
            return {
                true,
                "ACCOUNT_KEY_ISSUED",
                "Da cap Account Key moi; key cu da het hieu luc",
                username,
                account_key
            };
        }

        return {false, "USER_NOT_FOUND", "Khong tim thay tai khoan", username, ""};
    } catch (const std::exception& error) {
        return {false, "ACCOUNT_KEY_ISSUE_ERROR", error.what(), username, ""};
    }
}

UserDeletionResult AuthService::delete_user(
    const std::string& username,
    const std::string& actor_username
) const {
    if (username.empty()) {
        return {false, "USERNAME_REQUIRED", "Can chi dinh tai khoan can xoa", ""};
    }

    if (username == actor_username) {
        return {
            false,
            "SELF_DELETION_FORBIDDEN",
            "Khong the xoa tai khoan admin dang dang nhap",
            ""
        };
    }

    std::lock_guard<std::mutex> lock(mutex_);
    try {
        std::ifstream file(users_file_);
        json users_data = json::parse(file);
        // Can dong handle doc truoc khi thay the users.json tren Windows.
        file.close();
        if (!users_data.contains("users") || !users_data["users"].is_array()) {
            return {false, "INVALID_USERS_STORE", "Kho tai khoan khong dung dinh dang", ""};
        }

        auto& users = users_data["users"];
        const auto target = std::find_if(
            users.begin(), users.end(),
            [&username](const json& user) {
                return user.value("username", "") == username;
            }
        );

        if (target == users.end()) {
            return {false, "USER_NOT_FOUND", "Khong tim thay tai khoan", ""};
        }

        if (target->value("role", "") == "admin") {
            const auto admin_count = std::count_if(
                users.begin(), users.end(),
                [](const json& user) {
                    return user.value("role", "") == "admin";
                }
            );
            if (admin_count <= 1) {
                return {
                    false,
                    "LAST_ADMIN_PROTECTED",
                    "Khong the xoa tai khoan admin cuoi cung",
                    ""
                };
            }
        }

        users.erase(target);
        write_users_data(users_file_, users_data);
        return {true, "USER_DELETED", "Da xoa vinh vien tai khoan", username};
    } catch (const std::exception& error) {
        return {false, "USER_DELETION_ERROR", error.what(), ""};
    }
}

namespace {

DeviceAssignmentResult update_device_assignment(
    const std::string& users_file,
    std::mutex& mutex,
    const std::string& username,
    const std::string& device_id,
    bool assign
) {
    if (username.empty() || device_id.empty()) {
        return {
            false,
            "ASSIGNMENT_CONTEXT_REQUIRED",
            "Can chi dinh tai khoan va thiet bi",
            "",
            ""
        };
    }

    std::lock_guard<std::mutex> lock(mutex);
    try {
        std::ifstream file(users_file);
        json users_data = json::parse(file);
        file.close();
        if (!users_data.contains("users") || !users_data["users"].is_array()) {
            return {false, "INVALID_USERS_STORE", "Kho tai khoan khong dung dinh dang", "", ""};
        }

        for (auto& user : users_data["users"]) {
            if (user.value("username", "") != username) {
                continue;
            }

            json& allowed = user["allowed_device_ids"];
            if (!allowed.is_array()) {
                allowed = json::array();
            }

            const auto global_scope = std::find(
                allowed.begin(), allowed.end(), "*"
            );
            if (global_scope != allowed.end()) {
                return {
                    false,
                    "GLOBAL_DEVICE_SCOPE_PROTECTED",
                    "Tai khoan nay co pham vi quan tri toan he thong",
                    username,
                    device_id
                };
            }

            const auto existing = std::find(
                allowed.begin(), allowed.end(), device_id
            );
            if (assign) {
                if (existing != allowed.end()) {
                    return {
                        false,
                        "DEVICE_ALREADY_ASSIGNED",
                        "Tai khoan da duoc gan voi thiet bi nay",
                        username,
                        device_id
                    };
                }
                allowed.push_back(device_id);
            } else {
                if (existing == allowed.end()) {
                    return {
                        false,
                        "DEVICE_NOT_ASSIGNED",
                        "Tai khoan chua duoc gan voi thiet bi nay",
                        username,
                        device_id
                    };
                }
                allowed.erase(existing);
            }

            write_users_data(users_file, users_data);
            return {
                true,
                assign ? "USER_DEVICE_ASSIGNED" : "USER_DEVICE_UNASSIGNED",
                assign ? "Da gan tai khoan voi thiet bi" : "Da go gan ket tai khoan va thiet bi",
                username,
                device_id
            };
        }
    } catch (const std::exception& error) {
        return {false, "DEVICE_ASSIGNMENT_ERROR", error.what(), "", ""};
    }

    return {false, "USER_NOT_FOUND", "Khong tim thay tai khoan", "", ""};
}

} // namespace

DeviceAssignmentResult AuthService::assign_device(
    const std::string& username,
    const std::string& device_id
) const {
    return update_device_assignment(
        users_file_, mutex_, username, device_id, true
    );
}

DeviceAssignmentResult AuthService::unassign_device(
    const std::string& username,
    const std::string& device_id
) const {
    return update_device_assignment(
        users_file_, mutex_, username, device_id, false
    );
}

std::string AuthService::issue_token(
    const AccessSubject& subject
) const {
    const long long now = current_epoch();
    const long long token_expiry = subject.account_expires_at > 0
        ? std::min(now + 900, subject.account_expires_at)
        : now + 900;

    json payload = {
        {"sub", subject.username},
        {"role", subject.role},
        {"auth_level", subject.auth_level},
        {"allowed_device_ids", subject.allowed_device_ids},
        {"organization_unit", subject.organization_unit},
        {"assigned_tasks", subject.assigned_tasks},
        {"credential_version", subject.credential_version},
        {"account_expires_at", subject.account_expires_at},
        {"iat", now},
        {"exp", token_expiry}
    };

    if (!subject.reader_device_id.empty() &&
        !subject.reader_location_id.empty()) {
        payload["reader_device_id"] = subject.reader_device_id;
        payload["reader_location_id"] = subject.reader_location_id;
    }
    if (!subject.mfa_challenge_id.empty()) {
        payload["mfa_challenge_id"] = subject.mfa_challenge_id;
    }

    const std::string encoded_payload =
        base64url_encode(payload.dump());

    return encoded_payload + "." +
        sign(encoded_payload, token_secret_);
}

std::string AuthService::issue_reader_token(
    const AccessSubject& subject,
    const std::string& device_id,
    const std::string& location_id
) const {
    AccessSubject reader_subject = subject;
    reader_subject.reader_device_id = device_id;
    reader_subject.reader_location_id = location_id;
    return issue_token(reader_subject);
}

std::optional<AccessSubject> AuthService::verify_token(
    const std::string& token
) const {
    const auto separator = token.rfind('.');

    if (separator == std::string::npos) {
        return std::nullopt;
    }

    const std::string encoded_payload =
        token.substr(0, separator);

    const std::string signature =
        token.substr(separator + 1);

    const std::string expected_signature =
        sign(encoded_payload, token_secret_);

    if (signature.size() != expected_signature.size() ||
        CRYPTO_memcmp(
            signature.data(),
            expected_signature.data(),
            signature.size()
        ) != 0) {
        return std::nullopt;
    }

    const auto decoded =
        base64url_decode(encoded_payload);

    if (!decoded.has_value()) {
        return std::nullopt;
    }

    try {
        const json payload = json::parse(*decoded);

        const long long now = current_epoch();

        const int auth_level =
            payload.value("auth_level", 0);

        const long long account_expires_at =
            payload.value("account_expires_at", 0LL);

        if (payload.value("exp", 0LL) < now ||
            (account_expires_at > 0 && account_expires_at <= now) ||
            auth_level < 1 ||
            auth_level > 5) {
            return std::nullopt;
        }

        const std::string username =
            payload.value("sub", "");

        const std::string role =
            payload.value("role", "");
        const long long credential_version =
            payload.value("credential_version", 0LL);

        if (username.empty() || role.empty()) {
            return std::nullopt;
        }

        // Token dung ky van phai tham chieu tai khoan con ton tai. Vi vay
        // xoa tai khoan co hieu luc ngay, thay vi cho token 15 phut het han.
        std::lock_guard<std::mutex> lock(mutex_);
        std::ifstream file(users_file_);
        const json users_data = json::parse(file);
        for (const auto& user : users_data.at("users")) {
            if (user.value("username", "") != username ||
                user.value("role", "") != role) {
                continue;
            }

            const long long configured_expiry =
                user.value("expires_at", 0LL);
            if (configured_expiry > 0 && configured_expiry <= now) {
                return std::nullopt;
            }
            if (user.value("credential_version", 0LL) != credential_version) {
                return std::nullopt;
            }

            return AccessSubject{
                username,
                role,
                auth_level,
                user.value(
                    "allowed_device_ids",
                    std::vector<std::string>{}
                ),
                account_expires_at,
                payload.value("reader_device_id", ""),
                payload.value("reader_location_id", ""),
                payload.value("mfa_challenge_id", ""),
                user.value("organization_unit", "unit-a"),
                effective_tasks_for_user(user),
                credential_version
            };
        }

        return std::nullopt;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

