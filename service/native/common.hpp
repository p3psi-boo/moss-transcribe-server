#pragma once
#include "json.hpp"
#include <filesystem>
#include <string>
#include <stdexcept>
#include <csignal>
#include <sqlite3.h>
namespace moss {
using Json = nlohmann::json;
namespace fs = std::filesystem;
extern volatile sig_atomic_t stopping;
struct Error : std::runtime_error {
    int status; std::string code;
    Error(int s, std::string c, std::string message) : std::runtime_error(message), status(s), code(std::move(c)) {}
};
struct Fd {
    int value;
    explicit Fd(int fd); ~Fd();
    Fd(const Fd&) = delete; Fd& operator=(const Fd&) = delete;
};
double now();
std::string read_file(const fs::path&, size_t limit = 8*1024*1024);
void write_all(int fd, const char*, size_t);
void sync_dir(const fs::path&);
void sync_file(const fs::path&);
void atomic_json(const fs::path&, const Json&);
std::string sha_file(const fs::path&);
std::string sha_text(const std::string&);
std::string unique_id();
void check_key(const std::string&);
Json load_config(const fs::path&);
Json execution_spec(const Json&, int);
void verify_spec(const Json&);
void notify(const std::string&);
void event(const std::string&, const Json& fields = Json::object());
void heartbeat(const fs::path&, const std::string& job = "");
bool worker_alive(const fs::path&);
fs::path confined(const fs::path& root, const std::string& relative);
struct Stage {
    fs::path path;
    explicit Stage(const fs::path& parent);
    ~Stage();
    Stage(const Stage&) = delete;
};
class Db {
public:
    sqlite3* db = nullptr;
    explicit Db(const fs::path& root);
    ~Db();
    Db(const Db&) = delete;
    void exec(const std::string&);
    Json rows(const std::string&, const Json& args = Json::array());
    int run(const std::string&, const Json& args = Json::array());
};
struct Transaction {
    Db& db; bool committed = false;
    explicit Transaction(Db& d) : db(d) { db.exec("BEGIN IMMEDIATE"); }
    void commit() { db.exec("COMMIT"); committed = true; }
    ~Transaction() { if (!committed) { try { db.exec("ROLLBACK"); } catch (...) {} } }
};
class Queue {
    Json config_;
public:
    fs::path root; Db db;
    explicit Queue(const Json& config);
    Json submit(const fs::path& audio, int max_new, const std::string& key = "", bool staged = false);
    Json get(const std::string& key);
    Json list();
    void retry(const std::string&);
    void recover();
    Json claim();
    std::string finish(const Json& job, const Json& result, const std::string& path, bool retry);
    Json health();
    Json result(const std::string&);
};
void work(const Json&);
void serve(const Json&);
Json public_job(const Json&);
}
