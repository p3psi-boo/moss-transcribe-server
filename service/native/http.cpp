#include "common.hpp"
#include "httplib.h"
#include <openssl/crypto.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/file.h>
#include <atomic>
#include <thread>
#include <chrono>
namespace moss {
namespace {
void reply(httplib::Response& r,int status,const Json& body) {
    r.status=status; r.set_header("Cache-Control","no-store"); r.set_header("X-Content-Type-Options","nosniff");
    r.set_content(body.dump(),"application/json; charset=utf-8");
}
void fail(httplib::Response& r,const Error& e) {
    reply(r,e.status,{{"error",{{"code",e.code},{"message",e.what()}}}});
    if(e.status==429 || e.status==503) r.set_header("Retry-After","10");
}
template<class F> void guarded(httplib::Response& r,F f) {
    try { f(); } catch(const Error& e) { fail(r,e); }
    catch(const std::exception& e) { event("api_error",{{"detail",e.what()}}); fail(r,Error(503,"service_unavailable","service temporarily unavailable")); }
}
struct UploadSlot {
    std::atomic<unsigned>& count;
    explicit UploadSlot(std::atomic<unsigned>& c):count(c) {
        if(count.fetch_add(1)>=2) { count.fetch_sub(1); throw Error(429,"upload_busy","two uploads are already active"); }
    }
    ~UploadSlot() { count.fetch_sub(1); }
};
}
void serve(const Json& config) {
    const auto http=config.at("http");
    std::string token=read_file(http.at("token_file").get<std::string>(),1024);
    while(!token.empty() && (token.back()=='\n' || token.back()=='\r')) token.pop_back();
    if(token.size()<32 || token.find_first_of(" \t\r\n")!=std::string::npos) throw std::runtime_error("API token must be at least 32 non-whitespace characters");
    std::string expected="Bearer "+token;
    Queue initial(config); auto root=initial.root;
    Fd lock(open((root/"api.lock").c_str(),O_RDWR|O_CREAT|O_CLOEXEC,0600));
    if(flock(lock.value,LOCK_EX|LOCK_NB)) throw std::runtime_error("another API holds api.lock");
    auto uploads=root/"api-uploads"; fs::create_directories(uploads);
    // Only this API owns this directory; incomplete uploads are never queued.
    for(const auto& e:fs::directory_iterator(uploads)) fs::remove_all(e.path());
    httplib::Server server;
    server.new_task_queue=[] { return new httplib::ThreadPool(6,6,16); };
    server.set_payload_max_length(config.at("max_input_bytes").get<size_t>());
    server.set_read_timeout(10,0); server.set_write_timeout(10,0); server.set_keep_alive_max_count(1);
    server.set_idle_interval(0,100000);
    auto authenticated=[&](const httplib::Request& req) {
        auto supplied=req.get_header_value("Authorization");
        return req.get_header_value_count("Authorization")==1 && supplied.size()==expected.size() && CRYPTO_memcmp(supplied.data(),expected.data(),expected.size())==0;
    };
    server.set_pre_request_handler([&](const httplib::Request& req,httplib::Response& res) {
        if(!(req.method=="GET" && req.path=="/healthz") && !authenticated(req)) {
            fail(res,Error(401,"unauthorized","valid bearer token required")); res.set_header("WWW-Authenticate","Bearer"); res.set_header("Connection","close");
            return httplib::Server::HandlerResponse::Handled;
        }
        if(req.method!="GET" && !(req.method=="POST" && req.path=="/v1/jobs")) {
            fail(res,Error(405,"method_not_allowed","unsupported method or route")); res.set_header("Connection","close"); return httplib::Server::HandlerResponse::Handled;
        }
        if(req.method=="GET" && (req.has_header("Transfer-Encoding") || (req.has_header("Content-Length") && req.get_header_value("Content-Length")!="0"))) {
            fail(res,Error(400,"unexpected_body","GET request body not supported")); res.set_header("Connection","close"); return httplib::Server::HandlerResponse::Handled;
        }
        return httplib::Server::HandlerResponse::Unhandled;
    });
    server.set_expect_100_continue_handler([&](const httplib::Request& req,httplib::Response& res) {
        if(!authenticated(req)) { fail(res,Error(401,"unauthorized","valid bearer token required")); return 401; }
        return 100;
    });
    server.Get("/healthz",[&](const auto&,auto& res) { guarded(res,[&] { Queue q(config); q.db.rows("SELECT 1"); reply(res,200,{{"status","ok"}}); }); });
    server.Get("/readyz",[&](const auto&,auto& res) { guarded(res,[&] {
        Queue q(config); auto h=q.health();
        bool ready=h["worker_alive"].get<bool>() && h["disk_ok"].get<bool>() && h["queue_available"].get<bool>();
        h["ready"]=ready; reply(res,ready?200:503,h);
    }); });
    std::atomic<unsigned> active{0};
    server.Post("/v1/jobs",[&](const httplib::Request& req,httplib::Response& res,const httplib::ContentReader& reader) {
        res.set_header("Connection","close");
        guarded(res,[&] {
            if(req.get_header_value("Content-Type")!="audio/wav") throw Error(415,"unsupported_media_type","send mono 16 kHz PCM S16 WAV as audio/wav");
            if(req.has_header("Content-Encoding")) throw Error(415,"unsupported_encoding","compressed HTTP bodies are not accepted");
            for(const auto& p:req.params) if(p.first!="max_new") throw Error(422,"invalid_parameter","unknown query parameter");
            int max_new=16384;
            if(req.has_param("max_new")) {
                if(req.get_param_value_count("max_new")!=1) throw Error(422,"invalid_budget","duplicate max_new");
                auto text=req.get_param_value("max_new");
                if(text.empty() || text.size()>8 || text.find_first_not_of("0123456789")!=std::string::npos) throw Error(422,"invalid_budget","invalid max_new");
                max_new=std::stoi(text);
            }
            if(max_new<1 || max_new>config.at("max_output_tokens").get<int>()) throw Error(422,"invalid_budget","max_new outside configured range");
            if(req.get_header_value_count("Idempotency-Key")>1) throw Error(422,"invalid_key","duplicate idempotency key");
            auto key=req.get_header_value("Idempotency-Key"); if(req.has_header("Idempotency-Key")) check_key(key);
            UploadSlot slot(active); Stage stage(uploads); auto path=stage.path/"input.wav";
            Fd out(open(path.c_str(),O_WRONLY|O_CREAT|O_EXCL|O_CLOEXEC,0600));
            auto limit=config.at("max_input_bytes").get<uint64_t>(); uint64_t size=0;
            const auto start=std::chrono::steady_clock::now();
            bool complete=reader([&](const char* data,size_t length) {
                if(stopping) throw Error(503,"stopping","server is stopping");
                if(std::chrono::steady_clock::now()-start>std::chrono::seconds(120)) throw Error(408,"upload_timeout","upload exceeded 120 seconds");
                if(length>limit-size) throw Error(413,"input_too_large","audio exceeds byte limit");
                if(fs::space(root).available<config.at("min_free_bytes").get<uint64_t>()+length) throw Error(503,"disk_reserve","insufficient disk reserve");
                write_all(out.value,data,length); size+=length; return true;
            });
            if(!complete) throw Error(400,"incomplete_upload","upload interrupted or invalid framing");
            if(fsync(out.value)) throw std::runtime_error("upload fsync failed");
            Queue q(config); auto value=q.submit(path,max_new,key,true);
            auto id=value.at("id").get<std::string>(); value["status_url"]="/v1/jobs/"+id; value["result_url"]="/v1/jobs/"+id+"/result";
            res.set_header("Location","/v1/jobs/"+id); reply(res,value["deduplicated"].get<bool>()?200:202,value);
        });
    });
    server.Get(R"(/v1/jobs/([A-Za-z0-9_-]{1,64}))",[&](const auto& req,auto& res) { guarded(res,[&] { Queue q(config); reply(res,200,public_job(q.get(req.matches[1].str()))); }); });
    server.Get(R"(/v1/jobs/([A-Za-z0-9_-]{1,64})/result)",[&](const auto& req,auto& res) { guarded(res,[&] { Queue q(config); reply(res,200,q.result(req.matches[1].str())); }); });
    server.Get(R"(/v1/jobs/([A-Za-z0-9_-]{1,64})/transcript)",[&](const auto& req,auto& res) { guarded(res,[&] {
        Queue q(config); auto result=q.result(req.matches[1].str());
        res.set_header("Cache-Control","no-store"); res.set_header("X-Content-Type-Options","nosniff");
        res.set_content(result.at("transcript").template get<std::string>(),"text/plain; charset=utf-8");
    }); });
    server.set_error_handler([](const auto&,auto& res) { if(res.body.empty()) fail(res,Error(res.status,"http_error","HTTP request rejected")); });
    server.set_exception_handler([](const auto&,auto& res,std::exception_ptr) { fail(res,Error(503,"service_unavailable","service temporarily unavailable")); });
    const std::string host=http.value("host","127.0.0.1"); int port=http.value("port",18090);
    if(port<1 || port>65535 || !server.bind_to_port(host,port)) throw std::runtime_error("API bind failed");
    event("api_ready",{{"host",host},{"port",port}}); notify("READY=1");
    std::atomic<bool> finished{false};
    std::thread stop_thread([&] {
        while(!finished && !stopping) std::this_thread::sleep_for(std::chrono::milliseconds(100));
        if(stopping) server.stop();
    });
    bool ok=server.listen_after_bind(); finished=true; stop_thread.join();
    if(!ok && !stopping) throw std::runtime_error("HTTP listener failed");
}
}
