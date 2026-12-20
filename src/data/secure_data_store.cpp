#include "ztas/data/secure_data_store.hpp"

#include <sqlite3.h>
#include <nlohmann/json.hpp>

#include <filesystem>
#include <utility>

namespace fs = std::filesystem;

namespace {

constexpr const char* kSchema = R"sql(
PRAGMA foreign_keys = ON;

CREATE TABLE IF NOT EXISTS data_zones (
    zone_id TEXT PRIMARY KEY,
    display_name TEXT NOT NULL,
    sensitivity TEXT NOT NULL,
    description TEXT NOT NULL
);

CREATE TABLE IF NOT EXISTS protected_documents (
    resource_id TEXT PRIMARY KEY,
    zone_id TEXT NOT NULL REFERENCES data_zones(zone_id),
    title TEXT NOT NULL,
    content TEXT NOT NULL
);

CREATE TABLE IF NOT EXISTS uploaded_documents (
    zone_id TEXT NOT NULL, filename TEXT NOT NULL, content BLOB NOT NULL,
    recipients TEXT NOT NULL, PRIMARY KEY(zone_id, filename),
    FOREIGN KEY(zone_id) REFERENCES data_zones(zone_id)
);

CREATE TABLE IF NOT EXISTS trust_reviews (
    id INTEGER PRIMARY KEY AUTOINCREMENT, username TEXT NOT NULL,
    device_id TEXT NOT NULL, resource_id TEXT NOT NULL, location_id TEXT NOT NULL,
    source_ip TEXT NOT NULL, status TEXT NOT NULL DEFAULT 'pending',
    created_at INTEGER NOT NULL DEFAULT (CAST(strftime('%s','now') AS INTEGER)), reviewed_at INTEGER,
    reviewed_by TEXT NOT NULL DEFAULT ''
);
CREATE UNIQUE INDEX IF NOT EXISTS trust_reviews_pending_unique
    ON trust_reviews(username, device_id, resource_id) WHERE status='pending';

INSERT OR IGNORE INTO data_zones(zone_id, display_name, sensitivity, description) VALUES
    ('public', 'Vùng công khai', 'public', 'Dữ liệu công khai, mức bảo vệ 1.'),
    ('internal', 'Vùng nội bộ', 'internal', 'Dữ liệu vận hành nội bộ, mức bảo vệ 2.'),
    ('confidential', 'Vùng mật', 'confidential', 'Dữ liệu nghiệp vụ nhạy cảm, mức bảo vệ 3.'),
    ('secret', 'Vùng bí mật', 'secret', 'Dữ liệu bí mật, yêu cầu MFA cấp cao, mức bảo vệ 4.'),
    ('restricted', 'Vùng hạn chế', 'restricted', 'Dữ liệu hạn chế đặc biệt, chỉ admin cấp 5, mức bảo vệ 5.');

INSERT OR IGNORE INTO protected_documents(resource_id, zone_id, title, content) VALUES
    ('public_document', 'public', 'Tài liệu công khai', 'Noi dung tai lieu cong khai tu CSDL PoC.'),
    ('internal_document', 'internal', 'Tài liệu nội bộ', 'Noi dung tai lieu noi bo tu CSDL PoC.'),
    ('confidential_document', 'confidential', 'Tài liệu mật', 'Noi dung tai lieu mat cap noi bo tu CSDL PoC.'),
    ('secret_document', 'secret', 'Tài liệu bí mật', 'Noi dung tai lieu bi mat tu CSDL PoC.'),
    ('restricted_document', 'restricted', 'Tài liệu hạn chế', 'Noi dung tai lieu han che dac biet tu CSDL PoC.');
)sql";

} // namespace

SecureDataStore::SecureDataStore(std::string database_file)
    : database_file_(std::move(database_file)) {
    const fs::path path(database_file_);
    std::error_code error;
    if (!path.parent_path().empty()) {
        fs::create_directories(path.parent_path(), error);
    }

    if (error || sqlite3_open_v2(
            database_file_.c_str(),
            &database_,
            SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX,
            nullptr
        ) != SQLITE_OK) {
        error_message_ = database_ != nullptr
            ? sqlite3_errmsg(database_)
            : "Khong the mo CSDL SQLite";
        return;
    }

    sqlite3_busy_timeout(database_, 2000);
    initialize_schema();
}

SecureDataStore::~SecureDataStore() {
    if (database_ != nullptr) {
        sqlite3_close(database_);
    }
}

bool SecureDataStore::is_ready() const {
    return database_ != nullptr && error_message_.empty();
}

std::string SecureDataStore::error_message() const {
    return error_message_;
}

bool SecureDataStore::execute(const char* sql) {
    char* error = nullptr;
    const int result = sqlite3_exec(database_, sql, nullptr, nullptr, &error);
    if (result == SQLITE_OK) {
        return true;
    }

    error_message_ = error != nullptr ? error : sqlite3_errmsg(database_);
    sqlite3_free(error);
    return false;
}

bool SecureDataStore::initialize_schema() {
    if (database_ == nullptr) {
        return false;
    }
    return execute(kSchema);
}

std::optional<StoredDocument> SecureDataStore::find_document(
    const std::string& resource_id
) const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!is_ready()) {
        return std::nullopt;
    }

    constexpr const char* query = R"sql(
        SELECT resource_id, zone_id, title, content
        FROM protected_documents WHERE resource_id = ?1
    )sql";
    sqlite3_stmt* statement = nullptr;
    if (sqlite3_prepare_v2(database_, query, -1, &statement, nullptr) != SQLITE_OK) {
        return std::nullopt;
    }

    sqlite3_bind_text(statement, 1, resource_id.c_str(), -1, SQLITE_TRANSIENT);
    const int result = sqlite3_step(statement);
    if (result != SQLITE_ROW) {
        sqlite3_finalize(statement);
        return std::nullopt;
    }

    const auto column = [statement](int index) {
        const auto* value = sqlite3_column_text(statement, index);
        return value == nullptr ? std::string{} :
            std::string(reinterpret_cast<const char*>(value));
    };

    StoredDocument document{
        column(0), column(1), column(2), column(3)
    };
    sqlite3_finalize(statement);
    return document;
}

std::vector<DataZone> SecureDataStore::list_zones() const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<DataZone> zones;
    if (!is_ready()) {
        return zones;
    }

    constexpr const char* query = R"sql(
        SELECT z.zone_id, z.display_name, z.sensitivity, z.description,
               COUNT(d.resource_id)
        FROM data_zones z
        LEFT JOIN protected_documents d ON d.zone_id = z.zone_id
        GROUP BY z.zone_id, z.display_name, z.sensitivity, z.description
        ORDER BY CASE z.zone_id
            WHEN 'public' THEN 1 WHEN 'internal' THEN 2
            WHEN 'confidential' THEN 3 WHEN 'secret' THEN 4 ELSE 5 END
    )sql";
    sqlite3_stmt* statement = nullptr;
    if (sqlite3_prepare_v2(database_, query, -1, &statement, nullptr) != SQLITE_OK) {
        return zones;
    }

    while (sqlite3_step(statement) == SQLITE_ROW) {
        const auto column = [statement](int index) {
            const auto* value = sqlite3_column_text(statement, index);
            return value == nullptr ? std::string{} :
                std::string(reinterpret_cast<const char*>(value));
        };
        zones.push_back({
            column(0), column(1), column(2), column(3),
            sqlite3_column_int(statement, 4)
        });
    }
    sqlite3_finalize(statement);
    return zones;
}


bool SecureDataStore::save_upload(const std::string& zone, const UploadedDocument& doc) const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!is_ready() || doc.recipients.empty()) return false;
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(database_, "INSERT INTO uploaded_documents(zone_id,filename,content,recipients) VALUES(?1,?2,?3,?4)", -1, &stmt, nullptr) != SQLITE_OK) return false;
    const auto recipients = nlohmann::json(doc.recipients).dump();
    sqlite3_bind_text(stmt,1,zone.c_str(),-1,SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt,2,doc.filename.c_str(),-1,SQLITE_TRANSIENT);
    sqlite3_bind_blob(stmt,3,doc.content.data(),static_cast<int>(doc.content.size()),SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt,4,recipients.c_str(),-1,SQLITE_TRANSIENT);
    const bool ok = sqlite3_step(stmt) == SQLITE_DONE;
    sqlite3_finalize(stmt); return ok;
}

std::vector<UploadedDocument> SecureDataStore::list_uploads(const std::string& zone) const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<UploadedDocument> out;
    sqlite3_stmt* stmt = nullptr;
    if (!is_ready() || sqlite3_prepare_v2(database_, "SELECT filename,length(content),recipients FROM uploaded_documents WHERE zone_id=?1 ORDER BY filename", -1, &stmt, nullptr) != SQLITE_OK) return out;
    sqlite3_bind_text(stmt,1,zone.c_str(),-1,SQLITE_TRANSIENT);
    while (sqlite3_step(stmt) == SQLITE_ROW) {
        const auto* name = reinterpret_cast<const char*>(sqlite3_column_text(stmt,0));
        const auto bytes = sqlite3_column_int64(stmt,1);
        const auto* acl = reinterpret_cast<const char*>(sqlite3_column_text(stmt,2));
        if (!name || bytes < 0 || !acl) continue;
        try {
            auto recipients = nlohmann::json::parse(acl).get<std::vector<std::string>>();
            if (!recipients.empty()) out.push_back({name,"",std::move(recipients),static_cast<std::size_t>(bytes)});
        } catch (const std::exception&) { /* Missing or damaged ACL fails closed. */ }
    }
    sqlite3_finalize(stmt); return out;
}

std::optional<UploadedDocument> SecureDataStore::find_upload(const std::string& zone, const std::string& name) const {
    std::lock_guard<std::mutex> lock(mutex_);
    sqlite3_stmt* stmt = nullptr;
    if (!is_ready() || sqlite3_prepare_v2(database_, "SELECT content,recipients FROM uploaded_documents WHERE zone_id=?1 AND filename=?2", -1, &stmt, nullptr) != SQLITE_OK) return std::nullopt;
    sqlite3_bind_text(stmt,1,zone.c_str(),-1,SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt,2,name.c_str(),-1,SQLITE_TRANSIENT);
    std::optional<UploadedDocument> result;
    if (sqlite3_step(stmt) == SQLITE_ROW) {
        const auto* blob = reinterpret_cast<const char*>(sqlite3_column_blob(stmt,0));
        const int bytes = sqlite3_column_bytes(stmt,0);
        const auto* acl = reinterpret_cast<const char*>(sqlite3_column_text(stmt,1));
        if (blob && acl) try {
            auto recipients = nlohmann::json::parse(acl).get<std::vector<std::string>>();
            if (!recipients.empty()) result = UploadedDocument{name,std::string(blob,bytes),std::move(recipients),static_cast<std::size_t>(bytes)};
        } catch (const std::exception&) {}
    }
    sqlite3_finalize(stmt);
    return result;
}

bool SecureDataStore::enqueue_trust_review(const std::string& user, const std::string& device, const std::string& resource, const std::string& location, const std::string& source_ip) const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!is_ready() || user.empty() || device.empty() || resource.empty()) return false;
    sqlite3_stmt* stmt = nullptr;
    const char* sql = "INSERT OR IGNORE INTO trust_reviews(username,device_id,resource_id,location_id,source_ip) SELECT ?1,?2,?3,?4,?5 WHERE (SELECT COUNT(*) FROM trust_reviews WHERE status='pending') < 1000";
    if (sqlite3_prepare_v2(database_,sql,-1,&stmt,nullptr) != SQLITE_OK) return false;
    const std::string values[] = {user,device,resource,location,source_ip};
    for (int i=0;i<5;++i) sqlite3_bind_text(stmt,i+1,values[i].c_str(),-1,SQLITE_TRANSIENT);
    const bool ok = sqlite3_step(stmt) == SQLITE_DONE;
    const bool inserted = ok && sqlite3_changes(database_) == 1;
    sqlite3_finalize(stmt); return inserted;
}

nlohmann::json SecureDataStore::pending_trust_reviews() const {
    std::lock_guard<std::mutex> lock(mutex_);
    auto result = nlohmann::json::array(); sqlite3_stmt* stmt = nullptr;
    if (!is_ready() || sqlite3_prepare_v2(database_,"SELECT id,username,device_id,resource_id,location_id,source_ip,created_at FROM trust_reviews WHERE status='pending' ORDER BY id DESC",-1,&stmt,nullptr) != SQLITE_OK) return nullptr;
    int step = SQLITE_OK;
    while ((step = sqlite3_step(stmt)) == SQLITE_ROW) {
        auto col = [stmt](int i) { const auto* s=sqlite3_column_text(stmt,i); return s ? std::string(reinterpret_cast<const char*>(s)) : std::string{}; };
        result.push_back({{"id",sqlite3_column_int64(stmt,0)}, {"username",col(1)}, {"device_id",col(2)}, {"resource_id",col(3)}, {"location_id",col(4)}, {"source_ip",col(5)}, {"created_at",sqlite3_column_int64(stmt,6)}});
    }
    sqlite3_finalize(stmt); return step == SQLITE_DONE ? result : nlohmann::json(nullptr);
}

bool SecureDataStore::resolve_trust_review(long long id, const std::string& status, const std::string& actor) const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!is_ready() || (status != "approved" && status != "rejected")) return false;
    sqlite3_stmt* stmt=nullptr;
    if (sqlite3_prepare_v2(database_,"UPDATE trust_reviews SET status=?1,reviewed_at=CAST(strftime('%s','now') AS INTEGER),reviewed_by=?2 WHERE id=?3 AND status='pending'",-1,&stmt,nullptr)!=SQLITE_OK) return false;
    sqlite3_bind_text(stmt,1,status.c_str(),-1,SQLITE_TRANSIENT); sqlite3_bind_text(stmt,2,actor.c_str(),-1,SQLITE_TRANSIENT); sqlite3_bind_int64(stmt,3,id);
    const bool ok=sqlite3_step(stmt)==SQLITE_DONE && sqlite3_changes(database_)==1;
    sqlite3_finalize(stmt); return ok;
}

bool SecureDataStore::trust_review_pending(const std::string& user, const std::string& device, const std::string& resource) const {
    std::lock_guard<std::mutex> lock(mutex_);
    sqlite3_stmt* stmt=nullptr;
    // If the review store cannot be queried, never silently bypass a review.
    if (!is_ready() || sqlite3_prepare_v2(database_,"SELECT 1 FROM trust_reviews WHERE username=?1 AND device_id=?2 AND resource_id=?3 AND status='pending' LIMIT 1",-1,&stmt,nullptr)!=SQLITE_OK) return true;
    sqlite3_bind_text(stmt,1,user.c_str(),-1,SQLITE_TRANSIENT); sqlite3_bind_text(stmt,2,device.c_str(),-1,SQLITE_TRANSIENT); sqlite3_bind_text(stmt,3,resource.c_str(),-1,SQLITE_TRANSIENT);
    const int result=sqlite3_step(stmt); sqlite3_finalize(stmt);
    return result != SQLITE_DONE;
}
