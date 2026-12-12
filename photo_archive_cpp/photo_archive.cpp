#include <algorithm>
#include <array>
#include <chrono>
#include <ctime>
#include <exiv2/exiv2.hpp>
#include <filesystem>
#include <format>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <openssl/evp.h>
#include <optional>
#include <print>
#include <sstream>
#include <sqlite3.h>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace fs = std::filesystem;

constexpr std::string_view DB_FILENAME = ".photo_index.db";
constexpr std::size_t HASH_BUFFER_SIZE = 65536; // 64 KiB read chunks

struct Config {
    fs::path import_dir;
    fs::path archive_dir;
    bool dry_run = false;
};

class Database {
public:
    explicit Database(const fs::path& archive_dir) {
        fs::path db_path = archive_dir / DB_FILENAME;
        if (sqlite3_open(db_path.c_str(), &db_) != SQLITE_OK) {
            std::string err = sqlite3_errmsg(db_);
            sqlite3_close(db_);
            throw std::runtime_error("Failed to open SQLite DB: " + err);
        }

        // Performance tuning for local single-process indexing
        exec("PRAGMA journal_mode=WAL;");
        exec("PRAGMA synchronous=NORMAL;");
        exec("PRAGMA temp_store=MEMORY;");

        exec(R"(
            CREATE TABLE IF NOT EXISTS photo_index (
                hash TEXT PRIMARY KEY,
                file_path TEXT NOT NULL
            );
        )");

        const char* select_sql = "SELECT file_path FROM photo_index WHERE hash = ?;";
        if (sqlite3_prepare_v2(db_, select_sql, -1, &stmt_select_, nullptr) != SQLITE_OK) {
            throw std::runtime_error("Failed to prepare SELECT statement");
        }

        const char* insert_sql = "INSERT INTO photo_index (hash, file_path) VALUES (?, ?);";
        if (sqlite3_prepare_v2(db_, insert_sql, -1, &stmt_insert_, nullptr) != SQLITE_OK) {
            throw std::runtime_error("Failed to prepare INSERT statement");
        }
    }

    ~Database() {
        if (stmt_select_) sqlite3_finalize(stmt_select_);
        if (stmt_insert_) sqlite3_finalize(stmt_insert_);
        if (db_) sqlite3_close(db_);
    }

    Database(const Database&) = delete;
    Database& operator=(const Database&) = delete;

    std::optional<std::string> find_duplicate(std::string_view hash) {
        sqlite3_reset(stmt_select_);
        sqlite3_clear_bindings(stmt_select_);
        sqlite3_bind_text(stmt_select_, 1, hash.data(), static_cast<int>(hash.size()), SQLITE_STATIC);

        std::optional<std::string> result;
        if (sqlite3_step(stmt_select_) == SQLITE_ROW) {
            const unsigned char* text = sqlite3_column_text(stmt_select_, 0);
            if (text) {
                result = reinterpret_cast<const char*>(text);
            }
        }
        return result;
    }

    void insert_record(std::string_view hash, std::string_view file_path) {
        sqlite3_reset(stmt_insert_);
        sqlite3_clear_bindings(stmt_insert_);
        sqlite3_bind_text(stmt_insert_, 1, hash.data(), static_cast<int>(hash.size()), SQLITE_STATIC);
        sqlite3_bind_text(stmt_insert_, 2, file_path.data(), static_cast<int>(file_path.size()), SQLITE_STATIC);

        if (sqlite3_step(stmt_insert_) != SQLITE_DONE) {
            throw std::runtime_error(std::string("SQLite INSERT error: ") + sqlite3_errmsg(db_));
        }
    }

private:
    void exec(const char* sql) {
        char* err_msg = nullptr;
        if (sqlite3_exec(db_, sql, nullptr, nullptr, &err_msg) != SQLITE_OK) {
            std::string err = err_msg ? err_msg : "Unknown SQLite error";
            sqlite3_free(err_msg);
            throw std::runtime_error(err);
        }
    }

    sqlite3* db_ = nullptr;
    sqlite3_stmt* stmt_select_ = nullptr;
    sqlite3_stmt* stmt_insert_ = nullptr;
};

std::string compute_sha256(const fs::path& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        throw std::runtime_error("Cannot open file for hashing: " + path.string());
    }

    EVP_MD_CTX* ctx = EVP_MD_CTX_new();
    if (!ctx) {
        throw std::runtime_error("EVP_MD_CTX_new failed");
    }

    struct CtxDeleter {
        void operator()(EVP_MD_CTX* p) const { EVP_MD_CTX_free(p); }
    };
    std::unique_ptr<EVP_MD_CTX, CtxDeleter> ctx_guard(ctx);

    if (EVP_DigestInit_ex(ctx, EVP_sha256(), nullptr) != 1) {
        throw std::runtime_error("EVP_DigestInit_ex failed");
    }

    std::array<char, HASH_BUFFER_SIZE> buffer{};
    while (file.read(buffer.data(), buffer.size()) || file.gcount() > 0) {
        if (EVP_DigestUpdate(ctx, buffer.data(), static_cast<size_t>(file.gcount())) != 1) {
            throw std::runtime_error("EVP_DigestUpdate failed");
        }
    }

    std::array<unsigned char, EVP_MAX_MD_SIZE> digest{};
    unsigned int digest_len = 0;
    if (EVP_DigestFinal_ex(ctx, digest.data(), &digest_len) != 1) {
        throw std::runtime_error("EVP_DigestFinal_ex failed");
    }

    std::string hex;
    hex.reserve(digest_len * 2);
    for (unsigned int i = 0; i < digest_len; ++i) {
        std::format_to(std::back_inserter(hex), "{:02x}", digest[i]);
    }
    return hex;
}

std::optional<std::tm> parse_exif_datetime_str(const std::string& raw) {
    // Exif format is typically "YYYY:MM:DD HH:MM:SS" (19 chars)
    if (raw.size() < 19) return std::nullopt;

    std::tm tm{};
    std::istringstream ss(raw.substr(0, 19));
    ss >> std::get_time(&tm, "%Y:%m:%d %H:%M:%S");
    if (ss.fail()) {
        return std::nullopt;
    }
    return tm;
}

std::optional<std::tm> extract_exif_datetime(const fs::path& path) {
    try {
        auto image = Exiv2::ImageFactory::open(path.string());
        if (!image) return std::nullopt;
        image->readMetadata();

        const Exiv2::ExifData& exif_data = image->exifData();
        if (exif_data.empty()) return std::nullopt;

        constexpr std::array<const char*, 3> tags = {
            "Exif.Photo.DateTimeOriginal",
            "Exif.Photo.DateTimeDigitized",
            "Exif.Image.DateTime"
        };

        for (const char* tag : tags) {
            auto pos = exif_data.findKey(Exiv2::ExifKey(tag));
            if (pos != exif_data.end()) {
                if (auto parsed = parse_exif_datetime_str(pos->toString())) {
                    return parsed;
                }
            }
        }
    } catch (const Exiv2::Error&) {
        // Non-image file or unreadable metadata; fall back to mtime
    }
    return std::nullopt;
}

std::tm determine_photo_date(const fs::path& path) {
    if (auto exif_tm = extract_exif_datetime(path)) {
        return *exif_tm;
    }

    // Fallback to filesystem last_write_time
    auto ftime = fs::last_write_time(path);
    auto sctp = std::chrono::time_point_cast<std::chrono::system_clock::duration>(
        ftime - fs::file_time_type::clock::now() + std::chrono::system_clock::now()
    );
    std::time_t cftime = std::chrono::system_clock::to_time_t(sctp);
    std::tm local_tm{};
    localtime_r(&cftime, &local_tm);
    return local_tm;
}

void move_file_cross_device_safe(const fs::path& src, const fs::path& dest) {
    std::error_code ec;
    fs::rename(src, dest, ec);
    if (!ec) return;

    // EXDEV: Cross-device link (moving between different mount points/drives)
    if (ec == std::errc::cross_device_link) {
        fs::copy_file(src, dest, fs::copy_options::overwrite_existing);
        fs::remove(src);
    } else {
        throw fs::filesystem_error("Failed to move file", src, dest, ec);
    }
}

void archive_photo(const fs::path& src, const fs::path& archive_root, Database& db, bool dry_run) {
    std::string file_hash = compute_sha256(src);

    if (auto existing_path = db.find_duplicate(file_hash)) {
        std::println("Duplicate detected, skipping: {} (exists at {})",
                     src.filename().string(), *existing_path);
        return;
    }

    std::tm dt = determine_photo_date(src);
    int year = dt.tm_year + 1900;
    int month = dt.tm_mon + 1;

    fs::path dest_dir = archive_root / std::format("{:04d}", year) / std::format("{:02d}", month);
    fs::path dest_file = dest_dir / src.filename();

    if (dry_run) {
        std::println("[DRY RUN] Would move: {} -> {}", src.filename().string(), dest_file.string());
        return;
    }

    fs::create_directories(dest_dir);
    move_file_cross_device_safe(src, dest_file);

    // Update SQLite immediately after successful move
    db.insert_record(file_hash, dest_file.string());
    std::println("Moved: {} -> {}", src.filename().string(), dest_file.string());
}

std::optional<Config> parse_args(int argc, char* argv[]) {
    Config cfg;
    std::vector<std::string_view> positional;

    for (int i = 1; i < argc; ++i) {
        std::string_view arg = argv[i];
        if (arg == "--dry-run") {
            cfg.dry_run = true;
        } else if (arg == "-h" || arg == "--help") {
            std::println("Usage: {} [--dry-run] <import_dir> <archive_dir>", argv[0]);
            return std::nullopt;
        } else if (arg.starts_with('-')) {
            std::println(std::cerr, "Unknown option: {}", arg);
            return std::nullopt;
        } else {
            positional.push_back(arg);
        }
    }

    if (positional.size() != 2) {
        std::println(std::cerr, "Error: Expected <import_dir> and <archive_dir>.");
        std::println(std::cerr, "Usage: {} [--dry-run] <import_dir> <archive_dir>", argv[0]);
        return std::nullopt;
    }

    cfg.import_dir = positional[0];
    cfg.archive_dir = positional[1];
    return cfg;
}

int main(int argc, char* argv[]) {
    auto cfg = parse_args(argc, argv);
    if (!cfg) return 1;

    if (!fs::exists(cfg->import_dir) || !fs::is_directory(cfg->import_dir)) {
        std::println(std::cerr, "Error: Import directory does not exist: {}", cfg->import_dir.string());
        return 1;
    }

    try {
        if (!fs::exists(cfg->archive_dir) && !cfg->dry_run) {
            fs::create_directories(cfg->archive_dir);
        }

        // In dry-run mode, if archive_dir doesn't exist yet, open an in-memory DB
        fs::path db_dir = cfg->archive_dir;
        if (cfg->dry_run && !fs::exists(cfg->archive_dir)) {
            db_dir = "/tmp";
        }

        Database db(db_dir);

        for (const auto& entry : fs::recursive_directory_iterator(
                 cfg->import_dir, fs::directory_options::skip_permission_denied)) {
            if (entry.is_regular_file() && entry.path().filename() != ".DS_Store") {
                try {
                    archive_photo(entry.path(), cfg->archive_dir, db, cfg->dry_run);
                } catch (const std::exception& e) {
                    std::println(std::cerr, "Error processing {}: {}", entry.path().string(), e.what());
                }
            }
        }
    } catch (const std::exception& e) {
        std::println(std::cerr, "Fatal error: {}", e.what());
        return 1;
    }

    return 0;
}