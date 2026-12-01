#ifndef JAVA_ACCOUNTS_PROBE_H
#define JAVA_ACCOUNTS_PROBE_H
#include <pthread.h>
#include <stdint.h>
#include <unistd.h>
#include <pwd.h>
#include <grp.h>
#include <netdb.h>
#include <string.h>
#include <errno.h>
#ifdef __cplusplus
extern "C" {
#endif
void waste_passwd_set(char *,char *,unsigned,unsigned,char *,char *,char *);
void waste_group_set(char *,char *,unsigned,char **);
void waste_service_set(char *,char **,int,char *);
#ifdef __cplusplus
}
#endif
struct account_probe {unsigned ready,start,finished,phase2,rows[4][16];};
struct account_argument {struct account_probe *probe;unsigned index;};
static int account_valid(const struct passwd *record){
    if(!record||record->pw_uid<100||record->pw_uid>103)return 0;
    int id=(int)record->pw_uid-100;
    if(record->pw_gid!=(unsigned)(200+id)||strcmp(record->pw_name,"account")||
       strcmp(record->pw_passwd,"x")||record->pw_gecos[0]!='A'+id||record->pw_gecos[1]||
       strcmp(record->pw_shell,"/bin/bash")||strlen(record->pw_dir)!=255)return 0;
    for(unsigned at=0;at<255;at++)if(record->pw_dir[at]!='a'+id)return 0;
    return 1;
}
static int group_valid(const struct group *record){
    if(!record||record->gr_gid<300||record->gr_gid>303)return 0;
    int id=(int)record->gr_gid-300;
    return !strcmp(record->gr_name,"group")&&!strcmp(record->gr_passwd,"x")&&
       record->gr_mem&&record->gr_mem[0]&&record->gr_mem[1]&&!record->gr_mem[2]&&
       !strncmp(record->gr_mem[0],"member-",7)&&record->gr_mem[0][7]=='a'+id&&
       !record->gr_mem[0][8]&&!strncmp(record->gr_mem[1],"other-",6)&&
       record->gr_mem[1][6]=='a'+id&&!record->gr_mem[1][7];
}
static int service_valid(const struct servent *record){
    if(!record||record->s_port<400||record->s_port>403)return 0;
    int id=record->s_port-400;
    return !strcmp(record->s_name,"service")&&record->s_proto[0]=='a'+id&&
       !record->s_proto[1]&&record->s_aliases&&record->s_aliases[0]&&
       !record->s_aliases[1]&&record->s_aliases[0][0]=='A'+id&&!record->s_aliases[0][1];
}
static void *account_worker(void *pointer){
    struct account_argument *arg=(struct account_argument *)pointer;
    unsigned id=arg->index,*row=arg->probe->rows[id];
    struct passwd *initial=getpwuid(0);row[0]=(unsigned)(uintptr_t)initial;
    char *saved=initial?initial->pw_name:NULL;
    __atomic_add_fetch(&arg->probe->ready,1,__ATOMIC_RELEASE);
    while(!__atomic_load_n(&arg->probe->start,__ATOMIC_ACQUIRE))usleep(1000);
    for(unsigned round=0;round<32;round++){
        char name[]="account",password[]="x",gecos[2]={(char)('A'+id),0};
        char directory[256],shell[]="/bin/bash";
        memset(directory,'a'+id,255);directory[255]=0;
        errno=80+id;
        waste_passwd_set(name,password,100+id,200+id,gecos,directory,shell);
        row[1]+=errno==(int)(80+id);
        memset(directory,'!',255);name[0]='!';gecos[0]='!';shell[0]='!';
        row[2]+=account_valid(getpwnam("account"));
        struct passwd record,*found=NULL;char buffer[512];
        int rc=getpwuid_r(100+id,&record,buffer,sizeof(buffer),&found);
        row[3]+=!rc&&(!found||(found==&record&&record.pw_uid==100+id&&account_valid(found)));
        memset(&record,0xa5,sizeof(record));memset(buffer,0xa5,sizeof(buffer));
        found=(struct passwd *)(uintptr_t)1;
        rc=getpwnam_r("account",&record,buffer,1,&found);
        row[12]+=rc==ERANGE&&!found&&((unsigned char *)&record)[0]==0xa5&&buffer[0]==(char)0xa5;
        char group[]="group",member[9]="member-a",other[8]="other-a";
        member[7]='a'+id;other[6]='a'+id;char *members[]={member,other,NULL};
        waste_group_set(group,password,300+id,members);
        group[0]='!';member[0]='!';other[0]='!';members[0]=NULL;
        row[4]+=group_valid(getgrnam("group"));
        char key[9]="member-a";key[7]='a'+id;
        gid_t gids[2]={0,0};int capacity=2;
        rc=getgrouplist(key,999,gids,&capacity);
        row[11]+=(rc==1&&capacity==1&&gids[0]==999)||
            (rc==2&&capacity==2&&gids[0]==999&&gids[1]==300+id);
        char service[]="service",protocol[2]={(char)('a'+id),0},alias[2]={(char)('A'+id),0};
        char *aliases[]={alias,NULL};waste_service_set(service,aliases,400+id,protocol);
        service[0]='!';protocol[0]='!';alias[0]='!';aliases[0]=NULL;
        struct servent *entry=getservent();row[5]+=!entry||service_valid(entry);
        row[13]+=account_valid(getpwnam("account"));
        rc=getpwnam_r("account",&record,buffer,sizeof(buffer),&found);
        row[14]+=!rc&&found==&record&&account_valid(found);
        usleep(1000);
    }
    row[6]=errno;row[7]=saved&&!strcmp(saved,"root");
    __atomic_add_fetch(&arg->probe->finished,1,__ATOMIC_RELEASE);
    while(!__atomic_load_n(&arg->probe->phase2,__ATOMIC_ACQUIRE))usleep(1000);
    row[8]=getpwent()!=NULL;row[9]=getgrent()!=NULL;row[10]=getservent()!=NULL;
    return(void *)(uintptr_t)(800+id);
}
#endif
