#include "common.hpp"
#include <openssl/evp.h>
#include <openssl/rand.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <chrono>
#include <fstream>
#include <iostream>
#include <memory>
#include <cstring>
namespace moss {
volatile sig_atomic_t stopping = 0;
Fd::Fd(int fd) : value(fd) { if (fd < 0) throw std::runtime_error(std::string("open: ") + strerror(errno)); }
Fd::~Fd() { if (value >= 0) close(value); }
double now() { return std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count(); }
std::string read_file(const fs::path& path, size_t limit) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("read failed: " + path.string());
    std::string data; char b[65536];
    while (in.read(b, sizeof b) || in.gcount()) {
        if (data.size() + size_t(in.gcount()) > limit) throw std::runtime_error("file exceeds read limit");
        data.append(b, size_t(in.gcount()));
    }
    if (!in.eof()) throw std::runtime_error("file read error");
    return data;
}
void write_all(int fd, const char* data, size_t size) {
    while (size) {
        auto n = write(fd, data, size);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) throw std::runtime_error("file write failed");
        data += n; size -= size_t(n);
    }
}
void sync_dir(const fs::path& path) {
    Fd fd(open(path.c_str(), O_RDONLY|O_DIRECTORY|O_CLOEXEC));
    if (fsync(fd.value)) throw std::runtime_error("directory fsync failed");
}
void sync_file(const fs::path& path) {
    Fd fd(open(path.c_str(), O_RDONLY|O_CLOEXEC));
    if (fsync(fd.value)) throw std::runtime_error("file fsync failed");
}
void atomic_json(const fs::path& path, const Json& value) {
    auto tmp = path.string() + "." + unique_id() + ".tmp";
    try {
        Fd fd(open(tmp.c_str(), O_WRONLY|O_CREAT|O_EXCL|O_CLOEXEC, 0600));
        auto text = value.dump(2) + "\n";
        write_all(fd.value, text.data(), text.size());
        if (fsync(fd.value)) throw std::runtime_error("file fsync failed");
        fs::rename(tmp, path); sync_dir(path.parent_path());
    } catch (...) { std::error_code ec; fs::remove(tmp, ec); throw; }
}
static std::string hex(const unsigned char* data, size_t n) {
    const char* chars = "0123456789abcdef"; std::string out;
    for (size_t i=0; i<n; ++i) { out += chars[data[i]>>4]; out += chars[data[i]&15]; }
    return out;
}
struct Hash {
    std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> ctx{EVP_MD_CTX_new(), EVP_MD_CTX_free};
    Hash() { if (!ctx || EVP_DigestInit_ex(ctx.get(), EVP_sha256(), nullptr)!=1) throw std::runtime_error("SHA init failed"); }
    void add(const char* p, size_t n) { if (EVP_DigestUpdate(ctx.get(), p, n)!=1) throw std::runtime_error("SHA failed"); }
    std::string finish() { unsigned char b[EVP_MAX_MD_SIZE]; unsigned n=0; if (EVP_DigestFinal_ex(ctx.get(), b, &n)!=1) throw std::runtime_error("SHA finalize failed"); return hex(b,n); }
};
std::string sha_file(const fs::path& path) {
    std::ifstream in(path, std::ios::binary); if (!in) throw std::runtime_error("hash input missing");
    Hash hash; char b[65536];
    while (in.read(b,sizeof b) || in.gcount()) hash.add(b,size_t(in.gcount()));
    if (!in.eof()) throw std::runtime_error("hash read error");
    return hash.finish();
}
std::string sha_text(const std::string& s) { Hash h; h.add(s.data(),s.size()); return h.finish(); }
std::string unique_id() { unsigned char b[16]; if (RAND_bytes(b,sizeof b)!=1) throw std::runtime_error("random failed"); return hex(b,sizeof b); }
void check_key(const std::string& s) {
    if (s.empty() || s.size()>64 || s.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_")!=std::string::npos)
        throw Error(422,"invalid_key","key must be 1-64 ASCII letters, digits, hyphens or underscores");
}
Json load_config(const fs::path& path) {
    auto c = Json::parse(read_file(path));
    for (auto key : {"binary","model","state_dir","library_path"}) {
        auto s=c.at(key).get<std::string>();
        if (!s.empty() && !fs::path(s).is_absolute()) throw std::runtime_error(std::string(key)+" must be absolute");
    }
    for (auto key : {"max_input_bytes","max_audio_seconds","max_output_tokens","max_pending","max_spool_bytes","prefill_chunk","kv_budget_mib","timeout_seconds"})
        if (!c.at(key).is_number() || c.at(key).get<double>()<=0) throw std::runtime_error(std::string("invalid config: ")+key);
    if (c.at("min_free_bytes").get<int64_t>()<0) throw std::runtime_error("negative disk reserve");
    for (auto key : {"binary_sha256","model_sha256"}) if (c.at(key).get<std::string>().size()!=64) throw std::runtime_error("invalid SHA256");
    return c;
}
Json execution_spec(const Json& c, int max_new) {
    Json spec;
    for (auto k : {"binary","model","binary_sha256","model_sha256","library_path","timeout_seconds","kv_budget_mib","prefill_chunk"}) spec[k]=c.at(k);
    spec["max_new"]=max_new; return spec;
}
void verify_spec(const Json& c) {
    for (auto k : {"binary","model"}) if (sha_file(c.at(k).get<std::string>())!=c.at(std::string(k)+"_sha256")) throw std::runtime_error(std::string(k)+" SHA256 mismatch");
}
void notify(const std::string& text) {
    const char* addr=getenv("NOTIFY_SOCKET"); if (!addr) return;
    sockaddr_un sa{}; sa.sun_family=AF_UNIX; size_t n=strlen(addr);
    if (n>=sizeof(sa.sun_path)) return;
    memcpy(sa.sun_path,addr,n+1); if (sa.sun_path[0]=='@') sa.sun_path[0]=0;
    int fd=socket(AF_UNIX,SOCK_DGRAM|SOCK_CLOEXEC,0); if (fd<0) return;
    sendto(fd,text.data(),text.size(),MSG_NOSIGNAL,reinterpret_cast<sockaddr*>(&sa),offsetof(sockaddr_un,sun_path)+n+1); close(fd);
}
void event(const std::string& name, const Json& fields) { Json j=fields; j["event"]=name; std::cout << j.dump() << std::endl; }
void heartbeat(const fs::path& root, const std::string& job) {
    atomic_json(root/"worker-status.json",{{"updated",now()},{"pid",getpid()},{"job",job}});
    notify("WATCHDOG=1");
}
bool worker_alive(const fs::path& root) {
    try {
        Fd fd(open((root/"worker.lock").c_str(),O_RDWR|O_CLOEXEC));
        if (flock(fd.value,LOCK_EX|LOCK_NB)==0) { flock(fd.value,LOCK_UN); return false; }
        if (errno!=EWOULDBLOCK) return false;
        auto j=Json::parse(read_file(root/"worker-status.json",4096));
        double age=now()-j.at("updated").get<double>(); return age>=0 && age<15;
    } catch (...) { return false; }
}
fs::path confined(const fs::path& root, const std::string& relative) {
    if (fs::path(relative).is_absolute()) throw std::runtime_error("absolute artifact path");
    auto p=fs::canonical(root/relative), r=fs::canonical(root);
    auto rel=p.lexically_relative(r);
    if (rel.empty() || *rel.begin()=="..") throw std::runtime_error("artifact outside state directory");
    return p;
}
Stage::Stage(const fs::path& parent) { fs::create_directories(parent); path=parent/unique_id(); if (!fs::create_directory(path)) throw std::runtime_error("stage creation failed"); }
Stage::~Stage() { std::error_code ec; fs::remove_all(path,ec); }
}
