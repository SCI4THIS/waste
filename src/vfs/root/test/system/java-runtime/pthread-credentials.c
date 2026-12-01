/* Capture process/thread credential observations; WAST owns expectations. */
#include "pthread-credentials.h"
#include <sys/wait.h>
#include <sys/mman.h>
#include <fcntl.h>
#include <dlfcn.h>
static struct credential_probe context;
static unsigned output[112];
static int child_mode(const char *mode){
    gid_t groups[3]={0};int count=getgroups(3,groups);
    if(!strcmp(mode,"child"))return getuid()==2000&&geteuid()==2000&&getgid()==77&&getegid()==77&&
        count==1&&groups[0]==55?7:99;
    return getuid()==1000&&geteuid()==1000&&getgid()==37&&getegid()==37&&count==3&&
        groups[0]==12&&groups[1]==27&&groups[2]==0x80000000u?9:99;
}
int main(int argc,char **argv){
    if(argc>1)return child_mode(argv[1]);
    output[0]=getuid();output[1]=geteuid();output[2]=getgid();output[3]=getegid();
    output[4]=getgroups(0,NULL);output[5]=sysconf(_SC_NGROUPS_MAX);
    gid_t groups[3]={12,27,0x80000000u},bad[2]={12,(gid_t)-1},canary=0x12345678,observed[64];
    output[6]=setgroups(3,groups);
    output[7]=getgroups(-1,NULL);output[8]=errno;
    output[9]=getgroups(1,&canary);output[10]=errno;output[11]=canary==0x12345678;
    output[12]=setgroups(65,NULL);output[13]=errno;
    output[14]=setgroups(1,NULL);output[15]=errno;
    output[16]=setgroups(2,bad);output[17]=errno;
    output[19]=getgroups(64,observed);output[18]=!memcmp(observed,groups,sizeof(groups));
    output[20]=getgroups(0,(gid_t *)(uintptr_t)0xfffffffc);
    output[21]=getgroups(3,(gid_t *)(uintptr_t)0xfffffffc);output[22]=errno;
    output[23]=setuid((uid_t)-1);output[24]=errno;
    output[25]=setgid((gid_t)-1);output[26]=errno;output[27]=getuid()==0&&getgid()==0;
    const char *names[4]={"/cred-group","/cred-private","/cred-member","/cred-other"};
    const gid_t gids[4]={27,0,12,55};const unsigned modes[4]={0640,0600,0004,0004};
    for(unsigned i=0;i<4;i++){setgid(gids[i]);int fd=shm_open(names[i],O_CREAT|O_EXCL|O_RDWR,modes[i]);if(fd>=0)close(fd);}
    pid_t child=fork();
    if(!child){
        gid_t own=55;setgroups(1,&own);setgid(77);setuid(2000);
        char *args[]={"/usr/bin/java-credentials-exec","child",NULL};execv(args[0],args);_exit(99);
    }
    output[28]=child>0;int status=-1;
    output[29]=child>0&&waitpid(child,&status,0)==child;output[30]=status;
    output[31]=getuid()==0&&getgid()==55&&getgroups(64,observed)==3&&!memcmp(observed,groups,sizeof(groups));
    setgid(37);
    char original[]="copied",hostname[256];waste_identity_set(0,0,37,37,original);original[0]='!';
    output[103]=gethostname(hostname,sizeof(hostname))==0&&!strcmp(hostname,"copied");
    output[104]=gethostname(NULL,sizeof(hostname));output[105]=errno;
    void *library=dlopen("/tmp/java-credentials.so.wasm",RTLD_NOW);
    void *(*worker)(void *)=library?(void *(*)(void *))dlsym(library,"java_credentials_worker"):NULL;
    output[84]=library!=NULL;output[85]=worker!=NULL;
    struct credential_argument arguments[4];pthread_t threads[4]={0};unsigned created=0;
    for(unsigned i=0;i<4;i++){
        arguments[i]=(struct credential_argument){&context,i};
        int rc=pthread_create(&threads[i],NULL,i<2?credential_worker:worker,&arguments[i]);
        if(rc)output[86]++;else created++;
    }
    while(__atomic_load_n(&context.ready,__ATOMIC_ACQUIRE)!=created)usleep(1000);
    __atomic_store_n(&context.start,1,__ATOMIC_RELEASE);
    while(__atomic_load_n(&context.finished,__ATOMIC_ACQUIRE)!=created)usleep(1000);
    output[88]=setgroups(3,groups);output[89]=setgid(37);output[90]=setuid(1000);
    __atomic_store_n(&context.phase2,1,__ATOMIC_RELEASE);
    for(unsigned i=0;i<4;i++){
        void *result=NULL;
        if(threads[i]&&!pthread_join(threads[i],&result))output[32+i*13+12]=(unsigned)(uintptr_t)result;
        for(unsigned at=0;at<12;at++)output[32+i*13+at]=context.rows[i][at];
    }
    output[87]=library?dlclose(library):(unsigned)-1;
    output[91]=getuid();output[92]=geteuid();output[93]=getgid();output[94]=getegid();
    int fd=shm_open(names[0],O_RDONLY,0);output[95]=fd>=0;if(fd>=0)close(fd);
    output[96]=shm_open(names[0],O_RDWR,0);output[97]=errno;
    output[98]=shm_open(names[1],O_RDONLY,0);output[99]=errno;
    output[100]=shm_open(names[2],O_RDONLY,0);output[101]=errno;
    fd=shm_open(names[3],O_RDONLY,0);output[102]=fd>=0;if(fd>=0)close(fd);
    child=fork();
    if(!child){char *args[]={"/usr/bin/java-credentials-exec","inherit",NULL};execv(args[0],args);_exit(99);}
    output[106]=child>0;status=-1;
    output[107]=child>0&&waitpid(child,&status,0)==child;output[108]=status;
    output[109]=getuid()==1000&&getgid()==37&&getgroups(64,observed)==3&&!memcmp(observed,groups,sizeof(groups));
    errno=88;output[110]=getgroups(0,NULL);output[111]=errno==88;
    (void)write(1,output,sizeof(output));return 0;
}
