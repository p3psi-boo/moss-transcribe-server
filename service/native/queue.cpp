#include "common.hpp"
#include "transcript_parser.hpp"
#include <fstream>
#include <fcntl.h>
#include <unistd.h>
#include <cmath>
#include <cstring>
namespace moss {
namespace {
uint32_t u32(const unsigned char* b) { return uint32_t(b[0])|(uint32_t(b[1])<<8)|(uint32_t(b[2])<<16)|(uint32_t(b[3])<<24); }
uint16_t u16(const unsigned char* b) { return uint16_t(b[0])|(uint16_t(b[1])<<8); }
double wav_duration(const fs::path& path, double maximum) {
    auto bad=[](){ throw Error(422,"invalid_audio","expected complete mono 16 kHz PCM S16 RIFF WAV within duration limit"); };
    uint64_t size=fs::file_size(path); if (size<44) bad();
    std::ifstream in(path,std::ios::binary); unsigned char h[16]{};
    in.read(reinterpret_cast<char*>(h),12);
    if (!in || memcmp(h,"RIFF",4) || memcmp(h+8,"WAVE",4)) bad();
    uint64_t end=uint64_t(u32(h+4))+8; if (end>size || end<44) bad();
    bool fmt=false, data=false; double duration=0;
    for (uint64_t pos=12; pos+8<=end;) {
        in.seekg(std::streamoff(pos)); in.read(reinterpret_cast<char*>(h),8); if (!in) bad();
        uint64_t n=u32(h+4), next=pos+8+n+(n&1);
        if (pos+8+n>end || next>end) bad();
        if (!memcmp(h,"fmt ",4)) {
            if (fmt || n<16) bad();
            in.read(reinterpret_cast<char*>(h),16);
            if (!in || u16(h)!=1 || u16(h+2)!=1 || u32(h+4)!=16000 || u32(h+8)!=32000 || u16(h+12)!=2 || u16(h+14)!=16) bad();
            fmt=true;
        } else if (!memcmp(h,"data",4)) {
            if (!fmt || data || !n || n%2) bad();
            duration=double(n)/32000.0; data=true;
        }
        pos=next;
    }
    if (!fmt || !data || duration<=0 || duration>maximum) bad();
    return duration;
}
// Retain the previous Python json.dumps(sort_keys=True) identity format.
std::string identity_json(const Json& value) {
    std::string out="{"; bool first=true;
    for (auto it=value.begin();it!=value.end();++it) {
        if (!first) out+=", ";
        first=false;
        out+=Json(it.key()).dump(-1,' ',true)+": "+it.value().dump(-1,' ',true);
    }
    return out+"}";
}
uint64_t stored_bytes(const fs::path& path) {
    uint64_t n=0;
    for (const auto& e:fs::recursive_directory_iterator(path)) if (e.is_regular_file()) n+=e.file_size();
    return n;
}
}
Queue::Queue(const Json& config):config_(config),root(config.at("state_dir").get<std::string>()),db(root) {}
Json Queue::submit(const fs::path& audio,int max_new,const std::string& key,bool staged) {
    if (max_new<1 || max_new>config_.at("max_output_tokens").get<int>()) throw Error(422,"invalid_budget","output token budget outside configured range");
    if (!key.empty()) check_key(key);
    auto limit=config_.at("max_input_bytes").get<uint64_t>();
    if (!fs::is_regular_file(audio) || fs::file_size(audio)>limit) throw Error(413,"input_too_large","input must be a regular WAV within byte limit");
    if (fs::space(root).available<config_.at("min_free_bytes").get<uint64_t>()+fs::file_size(audio)) throw Error(503,"disk_reserve","insufficient disk reserve");
    Stage stage(root/"staging"); auto dest=stage.path/"input.wav";
    if (staged) fs::rename(audio,dest);
    else {
        std::ifstream src(audio,std::ios::binary); if (!src) throw Error(422,"invalid_audio","input not readable");
        Fd out(open(dest.c_str(),O_WRONLY|O_CREAT|O_EXCL|O_CLOEXEC,0600));
        char b[65536]; uint64_t size=0;
        while (src.read(b,sizeof b) || src.gcount()) {
            size+=size_t(src.gcount()); if (size>limit) throw Error(413,"input_too_large","input exceeds byte limit");
            write_all(out.value,b,size_t(src.gcount()));
        }
        if (!src.eof()) throw std::runtime_error("input read error");
    }
    sync_file(dest); double duration=wav_duration(dest,config_.at("max_audio_seconds"));
    std::string hash=sha_file(dest); auto spec=execution_spec(config_,max_new);
    auto encoded=identity_json(spec); auto id=key.empty()?sha_text(hash+encoded).substr(0,32):key;
    Transaction tx(db);
    auto old=db.rows("SELECT * FROM jobs WHERE id=?",{id});
    if (!old.empty()) {
        if (old[0]["audio_sha256"]!=hash || Json::parse(old[0]["spec"].get<std::string>())!=spec) throw Error(409,"idempotency_conflict","key already belongs to another input or configuration");
        tx.commit(); return {{"id",id},{"state",old[0]["state"]},{"deduplicated",true}};
    }
    auto count=db.rows("SELECT count(*) AS n FROM jobs WHERE state IN ('queued','running')")[0]["n"].get<int>();
    if (count>=config_.at("max_pending").get<int>()) throw Error(429,"queue_full","queue is full");
    if (stored_bytes(root/"jobs")+fs::file_size(dest)>config_.at("max_spool_bytes").get<uint64_t>()) throw Error(503,"spool_full","archive completed jobs before submitting more");
    if (fs::space(root).available<config_.at("min_free_bytes").get<uint64_t>()) throw Error(503,"disk_reserve","insufficient disk reserve");
    sync_dir(stage.path); std::string directory="jobs/"+stage.path.filename().string();
    fs::rename(stage.path,root/directory); sync_dir(root/"jobs"); sync_dir(root/"staging");
    double t=now();
    db.run("INSERT INTO jobs (id,state,created,updated,spec,audio_sha256,duration,directory) VALUES (?,?,?,?,?,?,?,?)",{id,"queued",t,t,encoded,hash,duration,directory});
    tx.commit(); return {{"id",id},{"state","queued"},{"deduplicated",false}};
}
Json Queue::get(const std::string& id) { check_key(id); auto rows=db.rows("SELECT * FROM jobs WHERE id=?",{id}); if (rows.empty()) throw Error(404,"job_not_found","unknown job"); return rows[0]; }
Json Queue::list() { return db.rows("SELECT id,state,created,updated,attempts,duration,error,result FROM jobs ORDER BY created DESC LIMIT 100"); }
void Queue::retry(const std::string& id) {
    check_key(id); Transaction tx(db);
    auto count=db.rows("SELECT count(*) AS n FROM jobs WHERE state IN ('queued','running')")[0]["n"].get<int>();
    if (count>=config_.at("max_pending").get<int>()) throw Error(429,"queue_full","queue is full");
    if (db.run("UPDATE jobs SET state='queued',max_attempts=attempts+2,available=0,updated=? WHERE id=? AND state='failed'",{now(),id})!=1) throw Error(409,"not_failed","only failed jobs may be retried");
    tx.commit();
}
void Queue::recover() {
    db.run("UPDATE jobs SET state=CASE WHEN attempts<max_attempts THEN 'queued' ELSE 'failed' END,error='worker interrupted; previous attempt was not committed',updated=?,available=0 WHERE state='running'",{now()});
}
Json Queue::claim() {
    Transaction tx(db); auto rows=db.rows("SELECT * FROM jobs WHERE state='queued' AND available<=? ORDER BY created,id LIMIT 1",{now()});
    if (rows.empty()) { tx.commit(); return nullptr; }
    auto id=rows[0]["id"].get<std::string>();
    db.run("UPDATE jobs SET state='running',attempts=attempts+1,updated=? WHERE id=?",{now(),id});
    auto result=get(id); tx.commit(); return result;
}
std::string Queue::finish(const Json& job,const Json& result,const std::string& path,bool retry) {
    std::string state=result.at("complete").get<bool>()?"succeeded":(retry && job["attempts"].get<int>()<job["max_attempts"].get<int>()?"queued":"failed");
    if (db.run("UPDATE jobs SET state=?,error=?,result=?,updated=?,available=? WHERE id=? AND state='running' AND attempts=?",{state,result.value("error",Json(nullptr)),path,now(),state=="queued"?now()+30:0,job["id"],job["attempts"]})!=1) throw std::runtime_error("job finish state changed");
    return state;
}
Json Queue::health() {
    auto rows=db.rows("SELECT state,count(*) AS n FROM jobs GROUP BY state"); Json counts=Json::object();
    for (const auto& r:rows) counts[r["state"].get<std::string>()]=r["n"];
    return {{"counts",counts},{"worker_alive",worker_alive(root)},{"disk_ok",fs::space(root).available>=config_.at("min_free_bytes").get<uint64_t>()},{"queue_available",counts.value("queued",0)+counts.value("running",0)<config_.at("max_pending").get<int>()}};
}
Json public_job(const Json& job) {
    Json out;
    for (auto k:{"id","state","created","updated","duration","attempts"}) out[k]=job.at(k);
    out["error_code"]=job["state"]=="failed"?Json("inference_failed"):Json(nullptr);
    return out;
}
Json Queue::result(const std::string& id) {
    auto job=get(id); if (job["state"]!="succeeded") throw Error(409,"result_not_ready","job has no committed successful result");
    auto result_path=confined(root,job["result"]);
    auto info=Json::parse(read_file(result_path));
    if (!info.value("complete",false)) throw std::runtime_error("result completeness mismatch");
    auto text=read_file(confined(root,fs::relative(result_path.parent_path()/"transcript.txt",root).string()));
    Json segments=Json::array();
    for (const auto& s:mt::parse_transcript(text)) {
        if (!std::isfinite(s.start) || !std::isfinite(s.end)) throw std::runtime_error("non-finite transcript time");
        segments.push_back({{"start",s.start},{"end",s.end},{"speaker",s.speaker},{"text",s.text}});
    }
    return {{"id",id},{"schema_version",1},{"complete",true},{"duration",job["duration"]},{"segments",segments},{"transcript",text}};
}
}
