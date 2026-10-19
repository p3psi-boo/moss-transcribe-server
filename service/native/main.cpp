#include "common.hpp"
#include <iostream>
#include <sys/stat.h>
namespace { void stop(int) { moss::stopping=1; } }
int main(int argc,char** argv) {
    using namespace moss;
    umask(0077); signal(SIGPIPE,SIG_IGN); signal(SIGTERM,stop); signal(SIGINT,stop);
    try {
        if (argc<4 || std::string(argv[1])!="--config") throw std::runtime_error("usage: moss-service --config FILE work|serve|submit WAV [--max-new N] [--key ID]|show ID|list|retry ID|health|check-config");
        Json config=load_config(argv[2]); std::string action=argv[3];
        if (action=="work") { if (argc==5 && std::string(argv[4])=="--once") config["once"]=true; else if (argc!=4) throw std::runtime_error("invalid worker arguments"); work(config); return 0; }
        if (action=="serve") { if(argc!=4) throw std::runtime_error("invalid server arguments"); serve(config); return 0; }
        if (action=="check-config") { verify_spec(config); std::cout<<"{\"ok\":true}\n"; return 0; }
        Queue q(config); Json out;
        if (action=="submit" && argc>=5) {
            int max_new=16384; std::string key;
            for (int i=5;i<argc;i+=2) {
                if (i+1>=argc) throw std::runtime_error("missing argument");
                if (std::string(argv[i])=="--max-new") { size_t n=0; max_new=std::stoi(argv[i+1],&n); if(n!=std::string(argv[i+1]).size()) throw std::runtime_error("invalid token budget"); }
                else if (std::string(argv[i])=="--key") key=argv[i+1];
                else throw std::runtime_error("unknown argument");
            }
            out=q.submit(argv[4],max_new,key);
        } else if (action=="show" && argc==5) out=q.get(argv[4]);
        else if (action=="retry" && argc==5) { q.retry(argv[4]); out=q.get(argv[4]); }
        else if (action=="list" && argc==4) out=q.list();
        else if (action=="health" && argc==4) out=q.health();
        else throw std::runtime_error("invalid command or arguments");
        std::cout<<out.dump(2)<<std::endl;
    } catch (const Error& e) { std::cerr<<Json({{"error",e.code},{"message",e.what()}}).dump()<<std::endl; return 1; }
    catch (const std::exception& e) { std::cerr<<Json({{"error","internal_error"},{"message",e.what()}}).dump()<<std::endl; return 1; }
}
