#include <array>
#include <filesystem>
#include <format>
#include <fstream>
#include <iostream>
#include <memory>
#include <openssl/evp.h>
#include <optional>
#include <print>
#include <sqlite3.h>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace fs = std::filesystem;

constexpr std::string_view DB_FILENAME = ".photo_index.db";
constexpr std::size_t HASH_BUFFER_SIZE = 65536; // 64 KiB read chunks

struct Config {
    fs::path import_dir;
    fs::path archive_dir;
};

class ReadOnlyDatabase {
public:
    explicit ReadOnlyDatabase(const fs::path& archive_dir) {
        fs::path db_path = archive_dir / DB_FILENAME;
        if (!fs::exists(db_path)) {
            throw std::runtime_error(
                std::format("Database not found: {}. Is {} an archive directory?",
                            db_path.string(), archive_dir.string()));
        }

        if (sqlite3_open_v2(db_path.c_str(), &db_, SQLITE_OPEN_READONLY, nullptr) != SQLITE_OK) {
            std::string err = db_ ? sqlite3_errmsg(db_) : "Out of memory";
            if (db_) sqlite3_close(db_);
            throw std::runtime_error("Failed to open SQLite DB: " + err);
        }

        exec("PRAGMA query_only=ON;");
        exec("PRAGMA temp_store=MEMORY;");

        const char* select_sql = "SELECT file_path FROM photo_index WHERE hash = ?;";
        if (sqlite3_prepare_v2(db_, select_sql, -1, &stmt_select_, nullptr) != SQLITE_OK) {
            sqlite3_close(db_);
            throw std::runtime_error("Failed to prepare SELECT statement");
        }
    }

    ~ReadOnlyDatabase() {
        if (stmt_select_) sqlite3_finalize(stmt_select_);
        if (db_) sqlite3_close(db_);
    }

    ReadOnlyDatabase(const ReadOnlyDatabase&) = delete;
    ReadOnlyDatabase& operator=(const ReadOnlyDatabase&) = delete;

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

std::optional<Config> parse_args(int argc, char* argv[]) {
    std::vector<std::string_view> positional;

    for (int i = 1; i < argc; ++i) {
        std::string_view arg = argv[i];
        if (arg == "-h" || arg == "--help") {
            std::println("Usage: {} <import_dir> <archive_dir>", argv[0]);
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
        std::println(std::cerr, "Usage: {} <import_dir> <archive_dir>", argv[0]);
        return std::nullopt;
    }

    return Config{fs::path(positional[0]), fs::path(positional[1])};
}

int main(int argc, char* argv[]) {
    auto cfg = parse_args(argc, argv);
    if (!cfg) return 1;

    if (!fs::is_directory(cfg->archive_dir)) {
        std::println("Error: Archive directory {} does not exist or is not a directory.",
                     cfg->archive_dir.string());
        return 1;
    }

    if (!fs::is_directory(cfg->import_dir)) {
        std::println("Error: Import directory {} does not exist or is not a directory.",
                     cfg->import_dir.string());
        return 1;
    }

    try {
        ReadOnlyDatabase db(cfg->archive_dir);

        std::println("Checking files in {} against {}...",
                     cfg->import_dir.string(), cfg->archive_dir.string());

        std::vector<fs::path> files_to_check;
        for (const auto& entry : fs::recursive_directory_iterator(
                 cfg->import_dir, fs::directory_options::skip_permission_denied)) {
            if (entry.is_regular_file() && entry.path().filename() != ".DS_Store") {
                files_to_check.push_back(entry.path());
            }
        }

        std::vector<fs::path> missing_files;
        std::size_t found_count = 0;
        std::size_t missing_count = 0;

        for (const auto& path : files_to_check) {
            try {
                std::string file_hash = compute_sha256(path);
                fs::path rel_path = fs::relative(path, cfg->import_dir);

                if (auto existing_path = db.find_duplicate(file_hash)) {
                    std::println("FOUND: {} (exists at {})", rel_path.string(), *existing_path);
                    ++found_count;
                } else {
                    std::println("MISSING: {}", rel_path.string());
                    missing_files.push_back(std::move(rel_path));
                    ++missing_count;
                }
            } catch (const std::exception& e) {
                std::println("ERROR: Could not process {}: {}", path.filename().string(), e.what());
            }
        }

        std::println("\nSummary:");
        std::println("  Total files checked:  {}", found_count + missing_count);
        std::println("  Found in archive:     {}", found_count);
        std::println("  Missing from archive: {}", missing_count);

        if (missing_count > 0) {
            std::println("\nMissing files:");
            for (const auto& f : missing_files) {
                std::println("  - {}", f.string());
            }
            return 1;
        }

        return 0;
    } catch (const std::exception& e) {
        std::println("{}", e.what());
        return 1;
    }
}
