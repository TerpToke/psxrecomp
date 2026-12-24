#include "gpu_fmv_hd.h"
#include "psx_sdl.h"
#define STB_IMAGE_IMPLEMENTATION
#include "../third_party/stb_image.h"
#include "../src/png_write.h"
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <vector>
#include <algorithm>
#include <cstdio>

static std::atomic<int> allocation_failure{-1};
static int thread_failure=-1, threads_started;
static unsigned failures;
extern "C" void *fmv_hd_test_malloc(size_t n) {
    return allocation_failure.fetch_sub(1)==0?nullptr:std::malloc(n);
}
extern "C" void *fmv_hd_test_realloc(void *p,size_t n) {
    return allocation_failure.fetch_sub(1)==0?nullptr:std::realloc(p,n);
}
extern "C" SDL_Thread *fmv_hd_test_start_thread(SDL_ThreadFunction fn,void *arg) {
    if(threads_started++==thread_failure)return nullptr;
    return SDL_CreateThread(fn,"fmv-test-decoder",arg);
}
static void check(bool ok,const char *why) {
    if(!ok){std::cerr<<why<<'\n';++failures;}
}
int main() {
    namespace fs=std::filesystem;
    const auto root=fs::temp_directory_path()/fs::path("psx-fmv-safety-"+
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(root/"movie/frames");
#ifdef _WIN32
    _putenv_s("PSX_FMV_HD_DIR",root.string().c_str());
#else
    setenv("PSX_FMV_HD_DIR",root.string().c_str(),1);
#endif
    std::ofstream(root/"liste.txt")<<"movie\n";
    FmvHdIndexHeader header{};
    std::memcpy(header.magic,"FMVHD003",8);
    header.frames=header.sig_w=header.sig_h=header.sub=header.fps_den=1;
    header.fps_num=30;header.src_w=header.src_h=header.disp_w=header.disp_h=2;
    auto index=[&](FmvHdIndexHeader h) {
        std::ofstream out(root/"movie/index.bin",std::ios::binary);
        out.write(reinterpret_cast<const char*>(&h),sizeof h);out.put(0);
        if(h.frames==2)out.put(0); /* deliberately identical source signatures */
        const int32_t lba=0;out.write(reinterpret_cast<const char*>(&lba),sizeof lba);
        if(h.frames==2){const int32_t next=10;out.write(reinterpret_cast<const char*>(&next),sizeof next);}
    };
    const uint8_t rgba[16]={0,0,0,255,0,0,0,255,0,0,0,255,0,0,0,255};
    FILE *image=std::fopen((root/"movie/frames/000000.png").string().c_str(),"wb");
    check(image && png_write_rgba(image,rgba,2,2),"create valid tiny movie frame");
    if(image)std::fclose(image);
    uint32_t original[4]={0xff000000u,0xff000000u,0xff000000u,0xff000000u};
    FmvHdImage output{};
    FmvHdTimeline timeline{1000, 1, 1, 1, 0, 0, 1};
    auto lookup=[&]{return gpu_fmv_hd_lookup(original,2,2,2,timeline,&output);};
    for(unsigned variant=0;variant<5;++variant) {
        auto bad=header;
        if(variant==0)bad.sig_w=UINT32_MAX;
        if(variant==1)bad.frames=UINT32_MAX;
        if(variant==2)bad.sub=UINT32_MAX;
        if(variant==3)bad.off_x=INT32_MAX;
        if(variant==4)bad.frames=3; // truncated signature payload
        index(bad);check(!lookup(),"malformed index falls back to original");
        gpu_fmv_hd_shutdown();
    }
    index(header);
    for(int fail=0;fail<6;++fail) {
        allocation_failure=fail;threads_started=0;
        (void)lookup();gpu_fmv_hd_shutdown();
    }
    allocation_failure=-1;
    for(int fail=0;fail<6;++fail) {
        thread_failure=fail;threads_started=0;
        check(!lookup(),"partial thread startup falls back and joins workers");
        gpu_fmv_hd_shutdown();
    }
    thread_failure=-1;
    for(int restart=0;restart<3;++restart) {
        threads_started=0;bool found=false;
        for(int i=0;i<500 && !found;++i){found=lookup()!=0;if(!found)SDL_Delay(2);}
        check(found && output.w==2 && output.h==2 && output.rgba[3]==255,
              "valid frame decodes after failure or session restart");
        gpu_fmv_hd_shutdown();gpu_fmv_hd_shutdown();
    }
#ifndef _WIN32
    /* The complete path does not name the pack. Truncating its trailing
     * separators would instead open the valid shorter root by accident. */
    const auto oversized_root=root.string()+std::string(4096,'/')+"missing";
    setenv("PSX_FMV_HD_DIR",oversized_root.c_str(),1);
    (void)lookup();
    char path_status[512]; gpu_fmv_hd_debug_json(path_status,sizeof path_status);
    check(std::strstr(path_status,"\"movies\":0")!=nullptr,
          "overlong root must not open a different truncated pack path");
    gpu_fmv_hd_shutdown();
    setenv("PSX_FMV_HD_DIR",root.string().c_str(),1);
#endif
    /* Host sleep must not advance the movie. Only captured guest cycles may
     * select the second HD subframe; loading an earlier timeline restarts it. */
    auto interpolated=header; interpolated.sub=2; index(interpolated);
    const uint8_t second[16]={255,0,0,255,255,0,0,255,255,0,0,255,255,0,0,255};
    image=std::fopen((root/"movie/frames/000001.png").string().c_str(),"wb");
    check(image && png_write_rgba(image,second,2,2),"create second movie subframe");
    if(image)std::fclose(image);
    timeline={1000,1,2,1,0,0,1};
    bool first=false;
    for(int i=0;i<200 && !first;++i){first=lookup() && output.rgba[0]==0;if(!first)SDL_Delay(2);}
    check(first,"first subframe decoded");
    SDL_Delay(50);
    check(lookup() && output.rgba[0]==0,"pause holds guest subframe despite host time");
    timeline.cycle+=600000; timeline.frame++;
    bool advanced=false;
    for(int i=0;i<200 && !advanced;++i){advanced=lookup() && output.rgba[0]==255;if(!advanced)SDL_Delay(2);}
    check(advanced,"guest cycles advance interpolated subframe");
    timeline.decode_serial++;
    check(lookup() && output.rgba[0]==0,
          "new guest MDEC decode restarts phase on identical source image");
    timeline.cycle+=600000;
    check(lookup() && output.rgba[0]==255,"phase advances again within same MDEC decode");
    timeline={1000,1,3,1,0,0,1};
    check(lookup() && output.rgba[0]==0,"state-load epoch restarts subframe");
    timeline.cycle+=600000;
    check(lookup() && output.rgba[0]==255,"post-load guest time advances subframe");
    timeline.epoch++;timeline.cycle=1000;
    check(lookup() && output.rgba[0]==0,"rollback epoch restarts subframe");
    original[0]=0xffffffffu;
    check(!lookup(),"unrecognised movie scanout falls back to native image");
    gpu_fmv_hd_shutdown();
    original[0]=0xff000000u;
    /* A SetLoc target identifies the stream, while its delivered frame
     * sectors naturally lie later on disc. */
    auto two=header;two.frames=2;two.stream_lba_hi=0;index(two);
    timeline={1000,1,4,2,0,0,2};
    bool mapped_first=false;
    for(int i=0;i<200 && !mapped_first;++i){mapped_first=lookup() && output.rgba[0]==0;if(!mapped_first)SDL_Delay(2);}
    check(mapped_first,"first identical source image uses first sector interval");
    timeline.delivered_lba=10;timeline.decode_serial++;timeline.cycle+=1000;timeline.frame++;
    bool mapped_second=false;
    for(int i=0;i<200 && !mapped_second;++i){mapped_second=lookup() && output.rgba[0]==255;if(!mapped_second)SDL_Delay(2);}
    check(mapped_second,"identical source image selects second HD frame by delivered sector");
    timeline.stream_generation++;timeline.delivered_lba=0;timeline.cycle+=1000;
    check(lookup() && output.rgba[0]==0,"CD seek generation restarts the same movie frame");
    gpu_fmv_hd_reset_tracking();
    check(lookup() && output.rgba[0]==0,"movie end/skip clears held frame identity");
    gpu_fmv_hd_shutdown();

    /* 15-bit displays. Frames are grey levels in VRAM; HD frame N is a PNG whose
     * red channel says N, so the test reads back which frame was chosen. */
    {
        const int shades[]={2,9,9,9,16,23};          /* frames 1-3 are the same picture */
        const int count=6, movies=27;                /* more movies than one growth step */
        std::ofstream list(root/"liste.txt");
        for(int m=0;m<movies;++m) {
            const auto name="m"+std::to_string(m);
            list<<name<<'\n';
            fs::create_directories(root/name/"frames");
            FmvHdIndexHeader h{};
            std::memcpy(h.magic,"FMVHD003",8);
            h.frames=count;h.sig_w=h.sig_h=2;h.sub=1;h.fps_num=15;h.fps_den=1;
            h.src_w=h.src_h=h.disp_w=h.disp_h=16;
            h.stream_lba_lo=1000*m;h.stream_lba_hi=1000*m+100;
            std::ofstream out(root/name/"index.bin",std::ios::binary);
            out.write(reinterpret_cast<const char*>(&h),sizeof h);
            for(int s:shades) {
                const int v=(s<<3)|(s>>2);
                for(int i=0;i<4;++i)out.put(static_cast<char>((v*77+v*150+v*29)>>8));
            }
            for(int f=0;f<count;++f){const int32_t lba=1000*m+10*f;out.write(reinterpret_cast<const char*>(&lba),sizeof lba);}
            for(int f=0;f<count;++f) {
                uint8_t px[16];
                for(int i=0;i<4;++i){px[i*4]=static_cast<uint8_t>(f*10);px[i*4+1]=static_cast<uint8_t>(m);px[i*4+2]=0;px[i*4+3]=255;}
                char file[32];std::snprintf(file,sizeof file,"%06d.png",f);
                FILE *png=std::fopen((root/name/"frames"/file).string().c_str(),"wb");
                check(png && png_write_rgba(png,px,2,2),"create numbered frame");
                if(png)std::fclose(png);
            }
        }
        list.close();
        std::vector<uint16_t> vram(FMV_VRAM_W*FMV_VRAM_H);
        std::vector<uint8_t> owned(FMV_VRAM_W/FMV_TILE*(FMV_VRAM_H/FMV_TILE),1);
        auto paint=[&](int y,int shade) {
            for(int j=0;j<16;++j)for(int i=0;i<16;++i)
                vram[(y+j)*FMV_VRAM_W+i]=static_cast<uint16_t>(0x8000|shade|shade<<5|shade<<10);
        };
        const int movie=26;
        FmvHdTimeline t{1000,1,9,9,1000*movie,1000*movie,1};
        /* Which HD frame the display at y shows; -1 for the game's own. Retries
         * only while the wanted frame is still decoding. */
        auto shown=[&](int y,int want) {
            int got=-1;
            for(int i=0;i<300;++i) {
                FmvHdImage img{};
                got=gpu_fmv_hd_lookup_vram(vram.data(),owned.data(),0,y,16,16,t,&img)?img.rgba[0]/10:-1;
                if(got>=0 && img.rgba[1]!=movie)return -2;
                if(got==want)break;
                SDL_Delay(2);
            }
            return got;
        };
        check(gpu_fmv_hd_stream_known(1000*movie),"every movie of a large pack is loaded");
        check(!gpu_fmv_hd_stream_known(999999),"a stream outside the pack is not a movie");
        paint(0,31);
        FmvHdImage first{};
        const auto look=[&]{return gpu_fmv_hd_lookup_vram(vram.data(),owned.data(),0,0,16,16,t,&first);};
        check(!look(),"a picture that is not in the movie stays the game's own");
        SDL_Delay(300);
        paint(0,shades[0]);
        check(look() && first.rgba[0]==0,"the first frame was decoded before it appeared");
        check(shown(0,0)==0,"15-bit display shows its first HD frame");
        /* The stream runs three frames ahead of the picture throughout. */
        for(int f=1;f<count;++f) {
            const int y=(f&1)*256;
            t.delivered_lba=1000*movie+10*(f+3);
            check(shown(y^256,f-1)==f-1,"reading ahead does not advance the shown frame");
            paint(y,shades[f]);
            t.decode_serial++;t.cycle+=2257920;t.frame+=4;
            check(shown(y,f)==f,"each flip shows its own HD frame, repeated pictures included");
        }
        const size_t shown_block=256/FMV_TILE*(FMV_VRAM_W/FMV_TILE);
        owned[shown_block]=0;
        check(shown(256,-1)==-1,"a movie area the GPU drew over shows the game's own picture");
        owned[shown_block]=1;
        check(shown(256,5)==5,"and the HD frame again once it is all movie");
        std::fill(owned.begin()+static_cast<std::ptrdiff_t>(shown_block),owned.end(),uint8_t(0));
        check(shown(256,-1)==-1,"an area never uploaded shows the game's own picture");
        gpu_fmv_hd_shutdown();
        std::fill(owned.begin(),owned.end(),uint8_t(1));
        t.delivered_lba=1000*movie+20;t.epoch++;
        paint(0,shades[4]);
        check(shown(0,-1)==-1,"a frame whose sectors have not arrived is never shown");
        gpu_fmv_hd_shutdown();
    }
    fs::remove_all(root);
    if(!failures)std::cout<<"PASS FMV bounds, lifecycle and guest timeline\n";
    return failures?1:0;
}
