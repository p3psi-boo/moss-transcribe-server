#include "common.hpp"
#include <memory>
namespace moss {
static void check(sqlite3* db, int rc) {
    if (rc==SQLITE_OK || rc==SQLITE_ROW || rc==SQLITE_DONE) return;
    if (rc==SQLITE_BUSY || rc==SQLITE_LOCKED) throw Error(503,"database_busy","queue database busy");
    throw std::runtime_error(sqlite3_errmsg(db));
}
Db::Db(const fs::path& root) {
    fs::create_directories(root/"jobs"); fs::create_directories(root/"staging");
    int rc=sqlite3_open_v2((root/"queue.sqlite").c_str(),&db,SQLITE_OPEN_READWRITE|SQLITE_OPEN_CREATE,nullptr);
    try {
        check(db,rc); sqlite3_busy_timeout(db,3000);
        exec("PRAGMA journal_mode=WAL"); exec("PRAGMA synchronous=FULL");
        exec("CREATE TABLE IF NOT EXISTS jobs (id TEXT PRIMARY KEY,state TEXT NOT NULL,created REAL NOT NULL,updated REAL NOT NULL,spec TEXT NOT NULL,audio_sha256 TEXT NOT NULL,duration REAL NOT NULL,directory TEXT NOT NULL,attempts INTEGER NOT NULL DEFAULT 0,max_attempts INTEGER NOT NULL DEFAULT 2,available REAL NOT NULL DEFAULT 0,error TEXT,result TEXT)");
    } catch (...) { sqlite3_close(db); db=nullptr; throw; }
}
Db::~Db() { if (db) sqlite3_close(db); }
void Db::exec(const std::string& sql) { check(db,sqlite3_exec(db,sql.c_str(),nullptr,nullptr,nullptr)); }
Json Db::rows(const std::string& sql, const Json& args) {
    sqlite3_stmt* ptr=nullptr; check(db,sqlite3_prepare_v2(db,sql.c_str(),-1,&ptr,nullptr));
    std::unique_ptr<sqlite3_stmt,decltype(&sqlite3_finalize)> stmt(ptr,sqlite3_finalize);
    int i=1;
    for (const auto& v : args) {
        int rc;
        if (v.is_null()) rc=sqlite3_bind_null(ptr,i);
        else if (v.is_string()) { const auto& s=v.get_ref<const std::string&>(); rc=sqlite3_bind_text(ptr,i,s.c_str(),int(s.size()),SQLITE_TRANSIENT); }
        else if (v.is_number_integer()) rc=sqlite3_bind_int64(ptr,i,v.get<int64_t>());
        else if (v.is_number()) rc=sqlite3_bind_double(ptr,i,v.get<double>());
        else throw std::runtime_error("unsupported SQL value");
        check(db,rc); ++i;
    }
    Json out=Json::array(); int rc;
    while ((rc=sqlite3_step(ptr))==SQLITE_ROW) {
        Json row=Json::object();
        for (int n=0;n<sqlite3_column_count(ptr);++n) {
            auto key=sqlite3_column_name(ptr,n);
            switch (sqlite3_column_type(ptr,n)) {
                case SQLITE_INTEGER: row[key]=sqlite3_column_int64(ptr,n); break;
                case SQLITE_FLOAT: row[key]=sqlite3_column_double(ptr,n); break;
                case SQLITE_TEXT: row[key]=reinterpret_cast<const char*>(sqlite3_column_text(ptr,n)); break;
                case SQLITE_NULL: row[key]=nullptr; break;
                default: throw std::runtime_error("unexpected SQL column type");
            }
        }
        out.push_back(row);
    }
    check(db,rc); return out;
}
int Db::run(const std::string& sql,const Json& args) { rows(sql,args); return sqlite3_changes(db); }
}
