#pragma once
#include "core.hpp"
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
namespace ps1 {
// Headless MP4 recording for ps1_lab (no GUI, X11 or desktop capture).
//
// Data path: Gpu::tick_video_event() enters VBlank -> VideoRecorder::on_vblank() (emulation thread, read-only) copies the
// real display area (display_view/display_pixels, i.e. the GPU framebuffer in VRAM) into a pre-allocated slot ->
// bounded queue -> writer thread scales it to a fixed canvas and writes raw RGB24 to the stdin of an `ffmpeg` child.
//
// Timeline: every VBlank is a candidate frame stamped with the emulated CPU clock (Bus::cd.clocks, 33.8688 MHz). Output is
// constant frame rate: slot j lies at j/fps emulated seconds; a VBlank frame fills every slot that is due. If the output
// fps is below the VBlank rate some frames are skipped, above it some are repeated. Both are counted and reported.
//
// Slow encoder policy = BACKPRESSURE, never a silent drop: when all queue slots are in flight the emulation thread waits
// for a free slot. Waiting only costs host time; the emulated machine state depends on instructions alone and is not
// changed (verified by tests/video_recorder_tests.cpp and the with/without-video comparison). Stalls are counted and timed.
struct VideoOptions {
 std::string path;
 unsigned fps=60;               // output frame rate, 1..240
 unsigned scale=1;              // canvas = 640*scale x 480*scale (4:3), 1..4
 std::string codec="h264";      // h264 (libx264), h265 (libx265), mpeg4
 unsigned queue_frames=32;      // bounded queue depth (frames), 2..512
 std::string ffmpeg="ffmpeg";   // executable name or path
};
struct VideoStats {
 unsigned width=0,height=0;
 uint64_t vblanks=0;            // VBlanks seen while recording
 uint64_t frames_written=0;     // frames handed to ffmpeg (output frame count)
 uint64_t frames_captured=0;    // distinct VBlank frames copied from the framebuffer
 uint64_t repeated=0;           // output frames that repeat the previous VBlank frame (fps conversion)
 uint64_t skipped=0;            // VBlank frames not used because output fps < VBlank rate (fps conversion)
 uint64_t backpressure_stalls=0;// times the emulation thread had to wait for a free slot
 double stall_seconds=0;        // host time spent in those waits
 unsigned max_queue_depth=0;
 int encoder_exit=-1;           // ffmpeg exit status after finish(), -1 = not finished
};
// Throws std::runtime_error with a user-facing message for invalid options, missing ffmpeg/encoder or unwritable output.
class VideoRecorder {
public:
 static constexpr uint64_t cpu_clock_hz=33868800;
 static constexpr unsigned base_width=640,base_height=480;
 VideoRecorder(const Bus& bus,Gpu& gpu,VideoOptions options);
 ~VideoRecorder();
 VideoRecorder(const VideoRecorder&)=delete;VideoRecorder& operator=(const VideoRecorder&)=delete;
 bool failed()const noexcept{return failed_.load(std::memory_order_acquire);}
 std::string error();
 // Detaches from the GPU, drains the queue, closes the pipe and waits for ffmpeg. Throws on any failure (also when no
 // frame was produced). Safe to call once; the destructor does a best-effort finish without throwing.
 void finish();
 VideoStats stats();
 static std::string summary(const VideoOptions& options,const VideoStats& stats);
private:
 struct Slot{std::vector<uint32_t> pixels;unsigned width=0,height=0,repeat=0;};
 static void on_vblank(void* user,const Gpu& gpu);
 void capture(const Gpu& gpu);
 void writer_main();
 void fail(const std::string& message);
 void shutdown() noexcept;
 const Bus& bus_;Gpu& gpu_;VideoOptions options_;
 uint64_t start_clock_=0,next_slot_=0;
 std::vector<Slot> slots_;std::deque<unsigned> free_,ready_;
 std::mutex mutex_;std::condition_variable free_cv_,ready_cv_;
 bool closing_=false,finished_=false;
 std::atomic<bool> failed_{false};std::string error_;
 VideoStats stats_;
 std::thread writer_;
 int pipe_fd_=-1;long child_=-1;
};
}
