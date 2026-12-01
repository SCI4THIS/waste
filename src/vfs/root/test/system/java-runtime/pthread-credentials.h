#ifndef JAVA_CREDENTIALS_PROBE_H
#define JAVA_CREDENTIALS_PROBE_H
#include <pthread.h>
#include <stdint.h>
#include <unistd.h>
#include <grp.h>
#include <string.h>
#include <errno.h>
#ifdef __cplusplus
extern "C" {
#endif
void waste_identity_set(unsigned, unsigned, unsigned, unsigned, char *);
#ifdef __cplusplus
}
#endif
struct credential_probe { unsigned ready,start,finished,phase2,rows[4][12]; };
struct credential_argument { struct credential_probe *probe; unsigned index; };
static void *credential_worker(void *pointer) {
    struct credential_argument *arg=(struct credential_argument *)pointer;
    unsigned id=arg->index,*row=arg->probe->rows[id];
    gid_t a[2]={12,27},b[3]={15,27,0x80000000u},observed[64];
    __atomic_add_fetch(&arg->probe->ready,1,__ATOMIC_RELEASE);
    while(!__atomic_load_n(&arg->probe->start,__ATOMIC_ACQUIRE))usleep(1000);
    for(unsigned round=0;round<32;round++){
        errno=80+id;
        row[0]+=getuid()==0&&geteuid()==0&&getgid()==37&&getegid()==37;
        row[1]+=setgroups(round&1?2:3,round&1?a:b)==0;
        int count=getgroups(64,observed);
        row[2]+=(count==2&&!memcmp(observed,a,sizeof(a)))||(count==3&&!memcmp(observed,b,sizeof(b)));
        char name[256];memset(name,'a'+id,sizeof(name));
        memcpy(name,"node-",5);name[5]='0'+id;name[255]=0;
        waste_identity_set(0,0,37,37,name);row[3]+=errno==(int)(80+id);
        name[0]='!';usleep(1000);
        char hostname[256];
        int valid=gethostname(hostname,sizeof(hostname))==0&&!strncmp(hostname,"node-",5)&&
            hostname[5]>='0'&&hostname[5]<='3'&&!hostname[255];
        if(valid)for(unsigned at=6;at<255;at++)if(hostname[at]!='a'+hostname[5]-'0')valid=0;
        row[4]+=valid;
    }
    __atomic_add_fetch(&arg->probe->finished,1,__ATOMIC_RELEASE);
    while(!__atomic_load_n(&arg->probe->phase2,__ATOMIC_ACQUIRE))usleep(1000);
    gid_t final[3]={12,27,0x80000000u};
    for(unsigned round=0;round<16;round++){
        row[5]+=getuid()==1000&&geteuid()==1000&&getgid()==37&&getegid()==37;
        row[6]+=getgroups(64,observed)==3&&!memcmp(observed,final,sizeof(final));
        row[7]+=setuid(0)==-1&&errno==EPERM;
        row[8]+=setgid(99)==-1&&errno==EPERM;
        row[9]+=setgroups(0,NULL)==-1&&errno==EPERM;
        usleep(1000);
    }
    errno=80+id;
    (void)getuid();(void)geteuid();(void)getgid();(void)getegid();(void)getgroups(0,NULL);
    row[10]=errno;
    char before[256],after[256],bypass[]="bypass";
    gethostname(before,sizeof(before));waste_identity_set(0,0,0,0,bypass);
    row[11]=errno==EPERM&&getuid()==1000&&gethostname(after,sizeof(after))==0&&!strcmp(before,after);
    return(void *)(uintptr_t)(700+id);
}
#endif
