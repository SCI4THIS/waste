/* Capture observations only; canonical WAST owns expectations. */
#include "pthread-accounts.h"
#include <dlfcn.h>
#include <stdlib.h>
extern void *sbrk(intptr_t);
static struct account_probe context;
static unsigned output[105];
int main(void){
    void *library=dlopen("/tmp/java-accounts.so.wasm",RTLD_NOW);
    void *(*worker)(void *)=library?(void *(*)(void *))dlsym(library,"java_accounts_worker"):NULL;
    output[0]=library!=NULL;output[1]=worker!=NULL;
    pthread_t threads[4]={0};struct account_argument arguments[4];unsigned created=0;
    for(unsigned at=0;at<4;at++){
        arguments[at]=(struct account_argument){&context,at};
        int status=pthread_create(&threads[at],NULL,at<2?account_worker:worker,&arguments[at]);
        output[2+at]=status;if(!status)created++;
    }
    while(__atomic_load_n(&context.ready,__ATOMIC_ACQUIRE)!=created)usleep(1000);
    __atomic_store_n(&context.start,1,__ATOMIC_RELEASE);
    while(__atomic_load_n(&context.finished,__ATOMIC_ACQUIRE)!=created)usleep(1000);
    output[6]=1;
    for(unsigned at=0;at<4;at++){
        if(!context.rows[at][0])output[6]=0;
        for(unsigned peer=0;peer<at;peer++)if(context.rows[at][0]==context.rows[peer][0])output[6]=0;
    }
    for(unsigned at=0;at<4;at++)context.rows[at][0]=context.rows[at][0]!=0;
    char name[]="final",x[]="x",dir[]="/final",shell[]="/bin/bash",protocol[]="tcp";
    char member[]="member",alias[]="alias",*members[]={member,NULL},*aliases[]={alias,NULL};
    waste_passwd_set(name,x,77,88,name,dir,shell);
    waste_group_set(name,x,88,members);waste_service_set(name,aliases,99,protocol);
    name[0]='!';member[0]='!';alias[0]='!';protocol[0]='!';
    __atomic_store_n(&context.phase2,1,__ATOMIC_RELEASE);
    for(unsigned at=0;at<4;at++){
        void *result=NULL;output[7+at]=threads[at]?pthread_join(threads[at],&result):99;
        context.rows[at][15]=(unsigned)(uintptr_t)result;
        for(unsigned word=0;word<16;word++)output[32+at*16+word]=context.rows[at][word];
        output[11]+=context.rows[at][8];output[12]+=context.rows[at][9];output[13]+=context.rows[at][10];
        /* The winner is schedule-dependent; WAST asserts the aggregate. */
        output[32+at*16+8]=output[32+at*16+9]=output[32+at*16+10]=0;
    }
    struct passwd *pw=getpwuid(77);struct group *gr=getgrgid(88);
    output[14]=pw&&!strcmp(pw->pw_name,"final")&&!strcmp(pw->pw_gecos,"final");
    output[15]=gr&&!strcmp(gr->gr_name,"final")&&!strcmp(gr->gr_mem[0],"member");
    setservent(0);struct servent *sv=getservent();
    output[16]=sv&&!strcmp(sv->s_name,"final")&&!strcmp(sv->s_aliases[0],"alias")&&!strcmp(sv->s_proto,"tcp");
    endpwent();endgrent();endservent();
    output[17]=!getpwent()&&!getgrent()&&!getservent();
    setpwent();setgrent();setservent(0);
    output[18]=getpwent()!=NULL;output[19]=getgrent()!=NULL;output[20]=getservent()!=NULL;
    output[21]=!getpwent()&&!getgrent()&&!getservent();
    int count=1;gid_t groups[2]={0x12345678,0x87654321};
    output[22]=(unsigned)getgrouplist("member",999,groups,&count);
    output[23]=count;output[24]=groups[0]==0x12345678&&groups[1]==0x87654321;
    count=2;output[25]=getgrouplist("member",999,groups,&count);
    output[26]=groups[0]==999&&groups[1]==88;
    output[27]=library?dlclose(library):99;
    output[28]=getuid()==0&&getgid()==0;
    char *old_name=pw?pw->pw_name:NULL,*old_member=gr?gr->gr_mem[0]:NULL;
    void *blocks[8192];unsigned allocated=0;
    while(allocated<8192&&(blocks[allocated]=malloc(4096)))allocated++;
    while(allocated<8192&&(blocks[allocated]=malloc(16)))allocated++;
    output[96]=allocated>0&&allocated<8192;
    char next[]="next";
    errno=0;waste_passwd_set(next,x,66,55,next,dir,shell);
    output[97]=errno==ENOMEM&&getpwuid(77)!=NULL&&getpwuid(66)==NULL;
    errno=0;waste_group_set(next,x,55,members);
    output[98]=errno==ENOMEM&&getgrgid(88)!=NULL&&getgrgid(55)==NULL;
    errno=0;waste_service_set(next,aliases,101,protocol);
    setservent(0);sv=getservent();output[99]=errno==ENOMEM&&sv&&!strcmp(sv->s_name,"final");
    while(allocated)free(blocks[--allocated]);
    waste_passwd_set(next,x,66,55,next,dir,shell);pw=getpwuid(66);
    output[100]=pw&&!strcmp(pw->pw_name,"next");
    waste_group_set(next,x,55,members);gr=getgrgid(55);
    output[101]=gr&&!strcmp(gr->gr_name,"next");
    waste_service_set(next,aliases,101,protocol);setservent(0);sv=getservent();
    output[102]=sv&&!strcmp(sv->s_name,"next");
    void *before=sbrk(0);
    for(unsigned at=0;at<64;at++){
        waste_passwd_set(next,x,66,55,next,dir,shell);
        waste_group_set(next,x,55,members);waste_service_set(next,aliases,101,protocol);
    }
    output[103]=sbrk(0)==before;
    output[104]=old_name&&!strcmp(old_name,"final")&&old_member&&!strcmp(old_member,"member");
    waste_passwd_set(NULL,NULL,0,0,NULL,NULL,NULL);waste_group_set(NULL,NULL,0,NULL);waste_service_set(NULL,NULL,0,NULL);
    output[29]=!getpwuid(66)&&!getgrgid(55)&&!getservent();
    output[30]=pw&&!strcmp(pw->pw_name,"next")&&gr&&!strcmp(gr->gr_name,"next");
    output[31]=created;
    (void)write(1,output,sizeof(output));return 0;
}
