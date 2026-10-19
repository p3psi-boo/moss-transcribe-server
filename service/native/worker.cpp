#include "common.hpp"
#include <sys/file.h>
#include <sys/wait.h>
#include <sys/resource.h>
#include <fcntl.h>
#include <unistd.h>
#include <dlfcn.h>
#include <thread>
#include <chrono>
#include <sstream>
#include <iomanip>
namespace moss {
namespace {
using Clock=std::chrono::steady_clock;
void pause() { std::this_thread::sleep_for(std::chrono::milliseconds(100)); }
struct Child {
    pid_t pid=-1; int status=0; bool done=false;
    bool poll() {
        if (done) return true;
        int n=waitpid(pid,&status,WNOHANG);
        if (n==pid) { done=true; return true; }
        if (n<0 && errno!=EINTR) throw std::runtime_error("waitpid failed");
        return false;
    }
    void terminate() {
        if (pid<=0 || done) return;
        kill(-pid,SIGTERM); auto end=Clock::now()+std::chrono::seconds(5);
        while (!poll() && Clock::now()<end) pause();
        if (!done) { kill(-pid,SIGKILL); while (waitpid(pid,&status,0)<0 && errno==EINTR) {} done=true; }
    }
    ~Child() { try { terminate(); } catch (...) { if(pid>0 && !done) { kill(-pid,SIGKILL); waitpid(pid,nullptr,0); } } }
    int code() const { return WIFEXITED(status)?WEXITSTATUS(status):-WTERMSIG(status); }
};
void check_gpu() {
    void* lib=dlopen("libcuda.so.1",RTLD_NOW); if (!lib) throw std::runtime_error("CUDA driver library missing");
    auto init=reinterpret_cast<int(*)(unsigned)>(dlsym(lib,"cuInit"));
    auto count=reinterpret_cast<int(*)(int*)>(dlsym(lib,"cuDeviceGetCount"));
    int n=0; bool ok=init && count && init(0)==0 && count(&n)==0 && n==1;
    dlclose(lib); if (!ok) throw std::runtime_error("worker requires exactly one visible CUDA GPU");
}
void execute(Queue& q,const Json& job,int lock_fd) {
    auto spec=Json::parse(job.at("spec").get<std::string>());
    auto dir=confined(q.root,job.at("directory"));
    std::ostringstream name; name<<"attempt-"<<std::setw(3)<<std::setfill('0')<<job["attempts"].get<int>();
    auto attempt=dir/name.str(); if (!fs::create_directory(attempt)) throw std::runtime_error("attempt directory already exists");
    auto started=Clock::now(); bool retry=false;
    std::vector<std::string> cmd={spec.at("binary"),"transcribe",spec.at("model"),(dir/"input.wav").string(),"--kv-type","f16","--attention","tiled","--prefill-chunk",std::to_string(spec.at("prefill_chunk").get<int>()),"--kv-budget-mib",std::to_string(spec.at("kv_budget_mib").get<int>()),"--max-new",std::to_string(spec.at("max_new").get<int>())};
    Json result={{"job",job["id"]},{"attempt",job["attempts"]},{"command",cmd},{"spec",spec},{"audio_sha256",job["audio_sha256"]},{"complete",false}};
    try {
        heartbeat(q.root,job["id"]); verify_spec(spec);
        if (sha_file(dir/"input.wav")!=job["audio_sha256"]) throw std::runtime_error("input SHA256 mismatch");
        Fd out(open((attempt/"transcript.txt").c_str(),O_WRONLY|O_CREAT|O_EXCL|O_CLOEXEC,0600));
        Fd err(open((attempt/"stderr.log").c_str(),O_WRONLY|O_CREAT|O_EXCL|O_CLOEXEC,0600));
        Fd input(open("/dev/null",O_RDONLY|O_CLOEXEC));
        std::vector<char*> argv; for (auto& s:cmd) argv.push_back(s.data()); argv.push_back(nullptr);
        Child child; child.pid=fork();
        if (child.pid<0) throw std::runtime_error("fork failed");
        if (child.pid==0) {
            if (setpgid(0,0) || dup2(input.value,0)<0 || dup2(out.value,1)<0 || dup2(err.value,2)<0) _exit(126);
            // Keep only the worker lock inherited across exec; it prevents a
            // replacement worker from running beside an orphaned GPU process.
            if (fcntl(lock_fd,F_SETFD,0)<0) _exit(126);
            rlimit limit{64*1024*1024,64*1024*1024}; setrlimit(RLIMIT_FSIZE,&limit);
            setenv("MTD_DEVICE","cuda",1); setenv("CUDA_VISIBLE_DEVICES","0",1); setenv("MTD_THREADS","2",1);
            setenv("LD_LIBRARY_PATH",spec.at("library_path").get_ref<const std::string&>().c_str(),1);
            unsetenv("NOTIFY_SOCKET"); unsetenv("WATCHDOG_USEC"); unsetenv("WATCHDOG_PID");
            signal(SIGTERM,SIG_DFL); signal(SIGINT,SIG_DFL);
            execv(argv[0],argv.data()); _exit(127);
        }
        setpgid(child.pid,child.pid);
        auto deadline=Clock::now()+std::chrono::duration<double>(spec.at("timeout_seconds").get<double>());
        auto next=Clock::now();
        while (!child.poll()) {
            if (Clock::now()>=next) { heartbeat(q.root,job["id"]); next=Clock::now()+std::chrono::seconds(1); }
            if (stopping || Clock::now()>deadline) { result["error"]=stopping?"worker stopping":"job timeout"; retry=true; child.terminate(); break; }
            pause();
        }
        result["exit_code"]=child.code();
        if (fsync(out.value) || fsync(err.value)) throw std::runtime_error("inference output fsync failed");
        std::istringstream lines(read_file(attempt/"stderr.log")); std::string line;
        while (std::getline(lines,line)) {
            for (const auto& pair: {std::pair<const char*,const char*>{"MTD_METRICS ","engine"},{"MTD_GENERATION ","generation"}}) {
                std::string prefix=pair.first;
                if (line.compare(0,prefix.size(),prefix)==0) result[pair.second]=Json::parse(line.substr(prefix.size()));
            }
        }
        result["complete"]=!result.contains("error") && child.code()==0 && result.value("engine",Json::object()).value("complete",false) && fs::file_size(attempt/"transcript.txt")>0;
        if (!result["complete"].get<bool>()) { if (!result.contains("error")) result["error"]="engine failed or no complete EOS result"; retry=retry || child.code()<0; }
    } catch (const std::exception& e) { result["error"]=e.what(); result["complete"]=false; }
    result["wall_seconds"]=std::chrono::duration<double>(Clock::now()-started).count();
    atomic_json(attempt/"result.json",result); sync_dir(dir);
    auto state=q.finish(job,result,fs::relative(attempt/"result.json",q.root).string(),retry);
    event("job_finished",{{"job",job["id"]},{"state",state},{"seconds",result["wall_seconds"]}});
}
}
void work(const Json& config) {
    Queue q(config); Fd lock(open((q.root/"worker.lock").c_str(),O_RDWR|O_CREAT|O_CLOEXEC,0600));
    if (flock(lock.value,LOCK_EX|LOCK_NB)) throw std::runtime_error("another worker or surviving engine holds the worker lock");
    verify_spec(config);
    if (config.value("require_gpu",true)) check_gpu();
    q.recover(); heartbeat(q.root); notify("READY=1\nSTATUS=Idle; native serial GPU worker ready"); event("worker_ready");
    while (!stopping) {
        heartbeat(q.root);
        if (fs::space(q.root).available<config.at("min_free_bytes").get<uint64_t>()) { notify("STATUS=Paused: disk reserve low"); pause(); continue; }
        auto job=q.claim();
        if (!job.is_null()) {
            event("job_started",{{"job",job["id"]}}); notify("STATUS=Running job "+job["id"].get<std::string>());
            execute(q,job,lock.value);
        } else {
            notify("STATUS=Idle; waiting for jobs");
            for (int i=0;i<10 && !stopping;++i) pause();
        }
        if (config.value("once",false)) break;
    }
    notify("STOPPING=1");
}
}
