#include <fstream>
#include <iostream>
#include <string>
#include <thread>
#include <chrono>
#include <unistd.h>
int main(int argc,char** argv) {
    if(argc<3) return 2;
    std::string mode; std::ifstream(argv[2])>>mode;
    std::ofstream(std::string(argv[2])+".pid")<<getpid();
    if(mode=="sleep") std::this_thread::sleep_for(std::chrono::seconds(60));
    std::cout<<"[0.00][S1]hello[0.01]"<<std::endl;
    std::cerr<<"MTD_METRICS {\"complete\":"<<(mode=="no-eos"?"false":"true")<<"}"<<std::endl;
    return mode=="exit"?1:0;
}
