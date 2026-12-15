#include "video_recorder.hpp"
#include "display.hpp"
#include <algorithm>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <sstream>
#include <stdexcept>
#ifndef _WIN32
#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
extern char** environ;
#endif
namespace ps1 {
#ifdef _WIN32
// Not implemented on Windows: ps1_lab --video is a Linux/Codespaces feature. The Windows GUI and Qt frontend never use this file.
VideoRecorder::VideoRecorder(const Bus& b,Gpu& g,VideoOptions o):bus_(b),gpu_(g),options_(std::move(o)){throw std::runtime_error("--video is not supported on Windows builds of ps1_lab (Linux/Codespaces only)");}
VideoRecorder::~VideoRecorder(){}
std::string VideoRecorder::error(){return {};}
void VideoRecorder::finish(){}
VideoStats VideoRecorder::stats(){return {};}
void VideoRecorder::on_vblank(void*,const Gpu&){}
void VideoRecorder::capture(const Gpu&){}
void VideoRecorder::writer_main(){}
void VideoRecorder::fail(const std::string&){}
void VideoRecorder::shutdown() noexcept{}
#else
namespace {
using Clock=std::chrono::steady_clock;
// Runs argv (no shell, so paths are never interpreted), returns stdout. exit_code=-1 if it could not be started.
std::string run_capture(const std::vector<std::string>& args,int& exit_code){
 exit_code=-1;int fds[2];if(pipe(fds)!=0)return {};
 fcntl(fds[0],F_SETFD,FD_CLOEXEC);
 posix_spawn_file_actions_t actions;posix_spawn_file_actions_init(&actions);
 posix_spawn_file_actions_adddup2(&actions,fds[1],1);posix_spawn_file_actions_addopen(&actions,0,"/dev/null",O_RDONLY,0);
 posix_spawn_file_actions_addopen(&actions,2,"/dev/null",O_WRONLY,0);
 std::vector<char*> argv;for(const auto& a:args)argv.push_back(const_cast<char*>(a.c_str()));argv.push_back(nullptr);
 pid_t pid=0;const int rc=posix_spawnp(&pid,argv[0],&actions,nullptr,argv.data(),environ);
 posix_spawn_file_actions_destroy(&actions);close(fds[1]);
 if(rc!=0){close(fds[0]);return {};}
 std::string out;char buf[4096];ssize_t n;
 while((n=read(fds[0],buf,sizeof buf))>0||(n<0&&errno==EINTR))if(n>0)out.append(buf,size_t(n));
 close(fds[0]);int status=0;while(waitpid(pid,&status,0)<0&&errno==EINTR){}
 exit_code=WIFEXITED(status)?WEXITSTATUS(status):-1;return out;
}
struct CodecSpec{const char* encoder;std::vector<std::string> args;};
CodecSpec codec_spec(const std::string& name){
 if(name=="h264")return {"libx264",{"-c:v","libx264","-preset","veryfast","-crf","18"}};
 if(name=="h265")return {"libx265",{"-c:v","libx265","-preset","veryfast","-crf","20","-tag:v","hvc1","-x265-params","log-level=error"}};
 if(name=="mpeg4")return {"mpeg4",{"-c:v","mpeg4","-q:v","3"}};
 throw std::runtime_error("Unknown --video-codec '"+name+"' (use h264, h265 or mpeg4)");
}
bool write_all(int fd,const uint8_t* data,size_t size,std::string& error){
 while(size){
  const ssize_t n=write(fd,data,size);
  if(n<0){if(errno==EINTR)continue;error=errno==EPIPE?"ffmpeg closed its input (encoder exited early)":std::string("write to ffmpeg failed: ")+std::strerror(errno);return false;}
  data+=n;size-=size_t(n);
 }
 return true;
}
}
VideoRecorder::VideoRecorder(const Bus& b,Gpu& g,VideoOptions o):bus_(b),gpu_(g),options_(std::move(o)){
 if(options_.path.empty())throw std::runtime_error("--video needs an output path");
 if(options_.fps<1||options_.fps>240)throw std::runtime_error("--video-fps must be from 1 to 240");
 if(options_.scale<1||options_.scale>4)throw std::runtime_error("--video-scale must be from 1 to 4");
 if(options_.queue_frames<2||options_.queue_frames>512)throw std::runtime_error("--video-queue must be from 2 to 512 frames");
 const auto spec=codec_spec(options_.codec);
 {
  const auto parent=std::filesystem::path(options_.path).parent_path();
  std::error_code ec;if(!parent.empty()&&!std::filesystem::is_directory(parent,ec))throw std::runtime_error("Video output directory does not exist: "+parent.string());
 }
 int code=0;const auto version=run_capture({options_.ffmpeg,"-hide_banner","-version"},code);
 if(code!=0||version.empty())throw std::runtime_error("Cannot run '"+options_.ffmpeg+"'. Install FFmpeg (for example: sudo apt-get install ffmpeg) or pass --ffmpeg /path/to/ffmpeg");
 const auto encoders=run_capture({options_.ffmpeg,"-hide_banner","-encoders"},code);
 {
  const std::string needle=std::string(" ")+spec.encoder+" ";
  if(code!=0||encoders.find(needle)==std::string::npos)throw std::runtime_error(std::string("FFmpeg has no '")+spec.encoder+"' encoder needed for --video-codec "+options_.codec+". Install an FFmpeg build with it (Ubuntu: sudo apt-get install ffmpeg) or choose another --video-codec (see: "+options_.ffmpeg+" -encoders)");
 }
 stats_.width=base_width*options_.scale;stats_.height=base_height*options_.scale;
 std::vector<std::string> args={options_.ffmpeg,"-hide_banner","-loglevel","error","-nostdin","-y",
  "-f","rawvideo","-pix_fmt","rgb24","-s",std::to_string(stats_.width)+"x"+std::to_string(stats_.height),"-framerate",std::to_string(options_.fps),"-i","pipe:0",
  "-vf","scale=out_color_matrix=bt709:out_range=tv,format=yuv420p"};
 args.insert(args.end(),spec.args.begin(),spec.args.end());
 for(const char* a:{"-colorspace","bt709","-color_primaries","bt709","-color_trc","bt709","-color_range","tv","-movflags","+faststart","-f","mp4"})args.emplace_back(a);
 args.push_back(options_.path);
 int fds[2];if(pipe(fds)!=0)throw std::runtime_error(std::string("pipe() failed: ")+std::strerror(errno));
 fcntl(fds[1],F_SETFD,FD_CLOEXEC);
 posix_spawn_file_actions_t actions;posix_spawn_file_actions_init(&actions);posix_spawn_file_actions_adddup2(&actions,fds[0],0);
 // Own process group: Ctrl+C / `timeout --signal=INT` reaches ps1_lab only; ps1_lab then closes the pipe so ffmpeg finalizes the MP4.
 posix_spawnattr_t attr;posix_spawnattr_init(&attr);posix_spawnattr_setpgroup(&attr,0);posix_spawnattr_setflags(&attr,POSIX_SPAWN_SETPGROUP);
 std::vector<char*> argv;for(const auto& a:args)argv.push_back(const_cast<char*>(a.c_str()));argv.push_back(nullptr);
 pid_t pid=0;const int rc=posix_spawnp(&pid,argv[0],&actions,&attr,argv.data(),environ);
 posix_spawn_file_actions_destroy(&actions);posix_spawnattr_destroy(&attr);close(fds[0]);
 if(rc!=0){close(fds[1]);throw std::runtime_error("Cannot start ffmpeg: "+std::string(std::strerror(rc)));}
 // A dead encoder must surface as an error code on write(), not kill ps1_lab.
 std::signal(SIGPIPE,SIG_IGN);
 pipe_fd_=fds[1];child_=pid;
 slots_.resize(options_.queue_frames);for(unsigned i=0;i<options_.queue_frames;i++)free_.push_back(i);
 start_clock_=bus_.cd.clocks;
 writer_=std::thread([this]{writer_main();});
 gpu_.vblank_observer_user=this;gpu_.vblank_observer=&VideoRecorder::on_vblank;
}
void VideoRecorder::on_vblank(void* user,const Gpu& gpu){static_cast<VideoRecorder*>(user)->capture(gpu);}
void VideoRecorder::fail(const std::string& message){
 std::lock_guard<std::mutex> lock(mutex_);
 if(error_.empty())error_=message;
 failed_.store(true,std::memory_order_release);free_cv_.notify_all();ready_cv_.notify_all();
}
std::string VideoRecorder::error(){std::lock_guard<std::mutex> lock(mutex_);return error_;}
// Emulation thread, inside the VBlank tick. Reads the Gpu only; the only thing that can take time is the bounded wait below.
void VideoRecorder::capture(const Gpu& gpu){
 ++stats_.vblanks;
 if(failed())return;
 const uint64_t elapsed=bus_.cd.clocks-start_clock_;
 const uint64_t due=elapsed*options_.fps/cpu_clock_hz+1; // slots j with j/fps <= elapsed time
 if(due<=next_slot_){++stats_.skipped;return;}
 const unsigned repeat=unsigned(due-next_slot_);next_slot_=due;
 unsigned index=0;
 {
  std::unique_lock<std::mutex> lock(mutex_);
  if(free_.empty()){
   ++stats_.backpressure_stalls;const auto t0=Clock::now();
   free_cv_.wait(lock,[&]{return !free_.empty()||failed_.load(std::memory_order_acquire);});
   stats_.stall_seconds+=std::chrono::duration<double>(Clock::now()-t0).count();
   if(failed_.load(std::memory_order_acquire))return;
  }
  index=free_.front();free_.pop_front();
 }
 auto& slot=slots_[index];
 const auto view=display_view(gpu);
 slot.pixels.resize(std::size_t(view.width)*view.height);
 display_pixels(gpu,view,slot.pixels.data());
 slot.width=view.width;slot.height=view.height;slot.repeat=repeat;
 ++stats_.frames_captured;stats_.repeated+=repeat-1;
 {
  std::lock_guard<std::mutex> lock(mutex_);
  ready_.push_back(index);stats_.max_queue_depth=std::max<unsigned>(stats_.max_queue_depth,unsigned(ready_.size()));
 }
 ready_cv_.notify_one();
}
// Writer thread: scale to the fixed canvas (nearest neighbour, 4:3 like fit_display) and feed ffmpeg.
void VideoRecorder::writer_main(){
 const unsigned cw=stats_.width,ch=stats_.height;
 std::vector<uint8_t> canvas(std::size_t(cw)*ch*3);
 std::vector<unsigned> xmap;unsigned map_width=0;
 for(;;){
  unsigned index=0;
  {
   std::unique_lock<std::mutex> lock(mutex_);
   ready_cv_.wait(lock,[&]{return !ready_.empty()||closing_||failed_.load(std::memory_order_acquire);});
   if(failed_.load(std::memory_order_acquire))return;
   if(ready_.empty())return; // closing and drained
   index=ready_.front();ready_.pop_front();
  }
  const auto& slot=slots_[index];
  if(slot.width!=map_width){xmap.resize(cw);for(unsigned x=0;x<cw;x++)xmap[x]=unsigned(uint64_t(x)*slot.width/cw);map_width=slot.width;}
  for(unsigned y=0;y<ch;y++){
   const uint32_t* src=slot.pixels.data()+std::size_t(unsigned(uint64_t(y)*slot.height/ch))*slot.width;
   uint8_t* dst=canvas.data()+std::size_t(y)*cw*3;
   for(unsigned x=0;x<cw;x++){const uint32_t p=src[xmap[x]];dst[0]=uint8_t(p>>16);dst[1]=uint8_t(p>>8);dst[2]=uint8_t(p);dst+=3;}
  }
  std::string error;bool ok=true;
  for(unsigned r=0;r<slot.repeat&&ok;r++){ok=write_all(pipe_fd_,canvas.data(),canvas.size(),error);if(ok)++stats_.frames_written;}
  if(!ok){fail(error);return;}
  {std::lock_guard<std::mutex> lock(mutex_);free_.push_back(index);}
  free_cv_.notify_one();
 }
}
void VideoRecorder::shutdown() noexcept{
 if(finished_)return;
 finished_=true;
 if(gpu_.vblank_observer_user==this){gpu_.vblank_observer=nullptr;gpu_.vblank_observer_user=nullptr;}
 {std::lock_guard<std::mutex> lock(mutex_);closing_=true;}
 ready_cv_.notify_all();
 if(writer_.joinable())writer_.join();
 if(pipe_fd_>=0){close(pipe_fd_);pipe_fd_=-1;}
 if(child_>0){int status=0;while(waitpid(pid_t(child_),&status,0)<0&&errno==EINTR){}stats_.encoder_exit=WIFEXITED(status)?WEXITSTATUS(status):128+(WIFSIGNALED(status)?WTERMSIG(status):0);child_=-1;}
}
void VideoRecorder::finish(){
 const bool already=finished_;shutdown();
 if(already)return;
 if(failed())throw std::runtime_error("Video recording failed: "+error()+(stats_.encoder_exit>0?" (ffmpeg exit status "+std::to_string(stats_.encoder_exit)+")":""));
 if(stats_.encoder_exit!=0)throw std::runtime_error("ffmpeg exited with status "+std::to_string(stats_.encoder_exit)+"; the MP4 is incomplete or missing");
 if(stats_.frames_written==0)throw std::runtime_error("No VBlank frame was produced; run more instructions (the program never reached VBlank)");
}
VideoStats VideoRecorder::stats(){return stats_;}
VideoRecorder::~VideoRecorder(){shutdown();}
#endif
std::string VideoRecorder::summary(const VideoOptions& o,const VideoStats& s){
 std::ostringstream out;
 out<<"Video: path="<<o.path<<" codec="<<o.codec<<" size="<<s.width<<"x"<<s.height<<" fps="<<o.fps
    <<" vblanks="<<s.vblanks<<" frames_written="<<s.frames_written<<" distinct_frames="<<s.frames_captured
    <<" repeated_fps_conversion="<<s.repeated<<" skipped_fps_conversion="<<s.skipped
    <<" dropped_encoder=0 backpressure_stalls="<<s.backpressure_stalls<<" stall_seconds="<<s.stall_seconds
    <<" max_queue="<<s.max_queue_depth<<"/"<<o.queue_frames<<" ffmpeg_exit="<<s.encoder_exit;
 return out.str();
}
}
