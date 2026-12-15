// Native verification of web_api.cpp: boots BIOS (+disc), runs N emulated seconds in 1/60 s slices like app.js, dumps PPM frames.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <vector>
extern "C"{const char* avw_error();int avw_boot(const char*,const char*);double avw_run(double,double);int avw_video_update(int);const uint8_t* avw_video_data();unsigned avw_video_width();unsigned avw_video_height();unsigned avw_audio_pull();const int16_t* avw_audio_data();void avw_set_pad(unsigned);double avw_clocks();double avw_spu_generated();double avw_vblanks();unsigned avw_spu_voices();int avw_is_running();}
int main(int argc,char** argv){
 if(argc<4){std::fprintf(stderr,"usage: bios disc seconds [outprefix]\n");return 1;}
 if(avw_boot(argv[1],argv[2][0]?argv[2]:"")){std::fprintf(stderr,"boot failed: %s\n",avw_error());return 2;}
 const int slices=int(std::atof(argv[3])*60);double total=0;uint64_t audio_frames=0,peak=0;int video_updates=0;
 for(int i=0;i<slices;i++){
  total+=avw_run(33868800.0/60,50);
  if(!avw_is_running()){std::fprintf(stderr,"stopped at slice %d: %s\n",i,avw_error());return 3;}
  const unsigned n=avw_audio_pull();audio_frames+=n;const int16_t* a=avw_audio_data();for(unsigned k=0;k<n*2;k++){uint64_t m=a[k]<0?-a[k]:a[k];if(m>peak)peak=m;}
  if(avw_video_update(0))video_updates++;
  const int sec=i/60;
  if(argc>4&&i%60==0&&(sec==5||sec==8||sec==14)){avw_video_update(1);char name[256];std::snprintf(name,sizeof name,"%s_%02ds.ppm",argv[4],sec);
   FILE* f=std::fopen(name,"wb");const unsigned w=avw_video_width(),h=avw_video_height();std::fprintf(f,"P6\n%u %u\n255\n",w,h);const uint8_t* p=avw_video_data();for(unsigned k=0;k<w*h;k++)std::fwrite(p+k*4,1,3,f);std::fclose(f);
   std::printf("saved %s %ux%u voices=%u\n",name,w,h,avw_spu_voices());}
 }
 std::printf("clocks=%.0f (%.3f s) spu_frames=%.0f pulled=%llu peak=%llu video_updates=%d vblanks=%.0f\n",total,total/33868800.0,avw_spu_generated(),(unsigned long long)audio_frames,(unsigned long long)peak,video_updates,avw_vblanks());
 avw_set_pad(0xfffe);std::printf("pad publish ok\n");return 0;
}
