/* Exercise the real unpack loop with a synthetic index and host I/O.
 * The fixture uses identity AES and a stub ISO converter: it holds no game data. */
#include "pkg2zip_aes.h"
#include "pkg2zip_sys.h"
#include "psp_pkg_unpack.h"
#include <assert.h>
#include <setjmp.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

static uint8_t pkg[8192], pbp[96], copied[96];
static unsigned eboots, extras, conversions;
static char file_path[512];
static jmp_buf trap;

static void be32(uint8_t* p, uint32_t n) {
    p[0] = n >> 24; p[1] = n >> 16; p[2] = n >> 8; p[3] = n;
}
static void item(unsigned i, const char* name, unsigned size, int flags) {
    uint8_t* entry = pkg + 512 + 32*i;
    const unsigned name_off = 512 + i*96, data_off = 2048 + i*256;
    memcpy(pkg + 512 + name_off, name, strlen(name));
    be32(entry,name_off); be32(entry+4,strlen(name));
    be32(entry+12,data_off); be32(entry+20,size); entry[24]=0x90; entry[27]=flags;
    if (strcmp(name,"USRDIR/CONTENT/EBOOT.PBP") == 0 && size == sizeof(pbp))
        memcpy(pkg+512+data_off,pbp,size);
}
static void setup(unsigned type, unsigned count) {
    memset(pkg,0,sizeof(pkg)); memset(copied,0,sizeof(copied));
    memset(pbp,0,sizeof(pbp)); memcpy(pbp,"\x00PBP",4);
    for (unsigned i=8;i<40;i+=4) pbp[i]=40+i;
    pbp[87]=0x73;
    be32(pkg,0x7f504b47); be32(pkg+8,256); be32(pkg+12,1);
    be32(pkg+20,count); be32(pkg+28,sizeof(pkg)); be32(pkg+36,512);
    memcpy(pkg+0x37,"TEST00001",9);
    be32(pkg+192,0x7f657874); pkg[0xe7]=1;
    be32(pkg+256,2); be32(pkg+260,8); be32(pkg+264,type);
    eboots=extras=conversions=0;
}
void aes128_init(aes128_key* k,const uint8_t* b){(void)k;(void)b;}
void aes128_ctr_xor(const aes128_key* k,const uint8_t* iv,uint64_t b,uint8_t* d,size_t n){(void)k;(void)iv;(void)b;(void)d;(void)n;}
void pkg2zip_set_root_prefix(const char* p){assert(strcmp(p,"uma0:")==0);}
void sys_output_init(void){}
void sys_output_done(void){}
void sys_output(const char* m,...){(void)m;}
void sys_output_progress_set_phase(const char* p){(void)p;}
void sys_output_progress_init(uint64_t n){(void)n;}
void sys_output_progress(uint64_t n){(void)n;}
void sys_error(const char* m,...){(void)m;longjmp(trap,1);}
int pkg2zip_run_guarded(int (*fn)(void*),void* ctx){if(setjmp(trap)) return -1;return fn(ctx);}
sys_file sys_open(const char* p,uint64_t* n){assert(strcmp(p,"example.pkg")==0);*n=sizeof(pkg);return pkg;}
void sys_read(sys_file h,uint64_t o,void* b,uint32_t n){assert(h==pkg && o+n<=sizeof(pkg));memcpy(b,pkg+o,n);}
void sys_close(sys_file h){assert(h==pkg);}
void out_begin(const char* n,int z){(void)n;(void)z;}
void out_end(void){}
uint64_t out_begin_file(const char* path,int z){
    (void)z;snprintf(file_path,sizeof(file_path),"%s",path);
    if(strstr(path,"/EBOOT.PBP")) ++eboots;
    else {assert(strcmp(path,"pspemu/PSP/GAME/TEST00001/ADDON/EXTRA.DAT")==0); ++extras;}
    return 0;
}
void out_write(const void* b,uint32_t n){if(strstr(file_path,"/EBOOT.PBP")){assert(n==sizeof(copied));memcpy(copied,b,n);}}
void out_end_file(void){}
void unpack_psp_eboot(const char* p,const aes128_key* k,const uint8_t* v,sys_file f,uint64_t a,uint64_t b,uint64_t c,int d){
    (void)k;(void)v;(void)f;(void)a;(void)b;(void)c;(void)d;assert(strstr(p,"pspemu/ISO/"));++conversions;
}
void unpack_psp_key(const char* p,const aes128_key* k,const uint8_t* v,sys_file f,uint64_t a,uint64_t b,uint64_t c){
    (void)p;(void)k;(void)v;(void)f;(void)a;(void)b;(void)c;assert(0 && "fixture does not contain PSP-KEY.EDAT");
}
int main(void) {
    char path[512];
    setup(7,3);
    item(0,"USRDIR/CONTENT/EBOOT.PBP",sizeof(pbp),0);
    item(1,"USRDIR/CONTENT/ADDON/EXTRA.DAT",8,0);
    item(2,"USRDIR/RESOURCE.EXT",8,0);
    assert(psp_pkg_probe_is_psp_psx("example.pkg")==1);
    assert(psp_pkg_unpack_to_pspemu("example.pkg","uma0:",0,0,path,sizeof(path))==0);
    assert(eboots==1 && extras==1 && !conversions && memcmp(pbp,copied,sizeof(pbp))==0);
    assert(strcmp(path,"uma0:pspemu/PSP/GAME/TEST00001")==0);
    eboots=extras=0;
    assert(psp_pkg_unpack_to_pspemu("example.pkg","uma0:",1,0,path,sizeof(path))==0);
    assert(!eboots && !extras && conversions==1);

    setup(7,1);
    item(0,"USRDIR/CONTENT/ADDON/EXTRA.DAT",8,0);
    assert(psp_pkg_unpack_to_pspemu("example.pkg","uma0:",0,1,path,sizeof(path))==0 && extras==1);
    assert(psp_pkg_unpack_to_pspemu("example.pkg","uma0:",0,0,path,sizeof(path))==-1 && !path[0]);
    setup(7,1);
    pbp[0]=0xff;
    item(0,"USRDIR/CONTENT/EBOOT.PBP",sizeof(pbp),0);
    assert(psp_pkg_unpack_to_pspemu("example.pkg","uma0:",0,0,path,sizeof(path))==-1 && !eboots);
    setup(6,2);
    item(0,"USRDIR/CONTENT/EBOOT.PBP",sizeof(pbp),0);
    item(1,"USRDIR/CONTENT/ADDON/EXTRA.DAT",8,0);
    assert(psp_pkg_unpack_to_pspemu("example.pkg","uma0:",1,0,path,sizeof(path))==0);
    assert(eboots==1 && !extras && !conversions);
}
