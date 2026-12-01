/* identity.c — User/group/service database records and hostname for the WASTE
 * guest libc. */

#include "include/helper.h"
#include <errno.h>
#include <pwd.h>
#include <grp.h>
#include <netdb.h>
#include <unistd.h>
#include "include/mutation.h"
#include "include/thread-local.h"
#include "include/fork-admission.h"
#ifdef WASTE_SHARED_MEMORY_V1
#include <pthread.h>
#include <waste/wait.h>
static pthread_mutex_t identity_mutex=PTHREAD_MUTEX_INITIALIZER;
void __waste_mutex_after_fork(pthread_mutex_t *, pthread_t)
  __attribute__((visibility("hidden")));
void __waste_identity_after_fork(pthread_t survivor){
  __waste_mutex_after_fork(&identity_mutex,survivor);
}
#endif

static void identity_enter(void){
#ifdef WASTE_SHARED_MEMORY_V1
  for(;;){
    if(waste_kernel_mutation_enter_v1())__builtin_trap();
    int status=pthread_mutex_trylock(&identity_mutex);
    if(!status)return;
    if(waste_kernel_mutation_leave_v1())__builtin_trap();
    if(status!=EBUSY)__builtin_trap();
    status=waste_wait_word(&identity_mutex._state,1,WASTE_WAIT_CLOCK_NONE,0);
    if(status&&status!=-EAGAIN&&status!=-EINTR)__builtin_trap();
  }
#endif
}
static void identity_leave(void){
#ifdef WASTE_SHARED_MEMORY_V1
  if(pthread_mutex_unlock(&identity_mutex)||waste_kernel_mutation_leave_v1())__builtin_trap();
#endif
}

typedef struct passwd WastePasswd;
/* The mounted distribution starts as root. Keep the default account data in
 * libc so every exec image has it, without bootstrap-owned guest pointers. */
static char *root_members[] = {0};
static const WastePasswd root_passwd = {"root", "x", 0, 0, "root", "/root", "/usr/bin/bash"};
static const struct group root_group = {"root", "x", 0, root_members};
static const WastePasswd *passwd_record = &root_passwd;
static const struct group *group_record = &root_group;
static const struct servent *service_record;
static WASTE_LIBC_THREAD_LOCAL WastePasswd passwd_result;
static WASTE_LIBC_THREAD_LOCAL struct group group_result;
static WASTE_LIBC_THREAD_LOCAL struct servent service_result;
static i32 passwd_cursor, group_cursor, service_cursor;
static char *host_name = "waste";
static char *owned_hostname;

/* Immutable, interned fixture versions keep lookup strings and member vectors
 * valid across concurrent replacement. Distinct versions consume guest heap
 * until image teardown, like the environment's stable returned values. Public
 * non-reentrant structs use TLS; callers must not modify returned strings. */
enum { IDENTITY_PASSWD, IDENTITY_GROUP, IDENTITY_SERVICE };
typedef struct identity_record {
  struct identity_record *next;
  u32 kind, bytes, count, presence, first_id, second_id;
  union { WastePasswd passwd; struct group group; struct servent service; } value;
  char data[];
} identity_record;
static identity_record *identity_records;

static const char *record_field(u32 index, const char *const fields[5],
                                char *const *vector, u32 kind) {
  return index < (kind == IDENTITY_PASSWD ? 5u : 2u)
    ? fields[index] : vector[index - 2];
}
static identity_record *record_create(u32 kind, const char *const fields[5],
                                      char *const *vector, u32 first_id, u32 second_id) {
  u32 count = 0;
  if (kind != IDENTITY_PASSWD && vector) {
    while (vector[count]) {
      if (count == (size_t)-1 / sizeof(char *) - 2) { errno=ENOMEM; return NULL; }
      count++;
    }
  }
  u32 field_count = kind == IDENTITY_PASSWD ? 5 : count + 2;
  u64 pointer_bytes = kind == IDENTITY_PASSWD ? 0 : ((u64)count + 1) * sizeof(char *);
  u64 bytes = pointer_bytes;
  for (u32 at=0; at<field_count; at++) {
    const char *text = record_field(at,fields,vector,kind);
    bytes += text ? (u64)c_length(text) + 1 : 1;
    if (bytes > (size_t)-1 - sizeof(identity_record)) { errno=ENOMEM; return NULL; }
  }
  identity_record *record=malloc(sizeof(*record)+(size_t)bytes);
  if (!record) { errno=ENOMEM; return NULL; }
  record->kind=kind; record->bytes=(u32)bytes; record->count=count;
  record->presence=0; record->first_id=first_id; record->second_id=second_id;
  char **members=kind==IDENTITY_PASSWD ? NULL : (char **)record->data;
  char *text=record->data+(size_t)pointer_bytes;
  char *first_fields[5]={0};
  for (u32 at=0; at<field_count; at++) {
    const char *source=record_field(at,fields,vector,kind);
    size_t length=source ? c_length(source) : 0;
    if (at<5 && source) record->presence |= 1u<<at;
    if (at<(kind==IDENTITY_PASSWD ? 5u : 2u)) first_fields[at]=source ? text : NULL;
    else members[at-2]=text;
    if (length) bytes_copy(text,source,length);
    text[length]=0; text+=length+1;
  }
  if (members) members[count]=NULL;
  if (kind==IDENTITY_PASSWD)
    record->value.passwd=(WastePasswd){first_fields[0],first_fields[1],first_id,second_id,
                                     first_fields[2],first_fields[3],first_fields[4]};
  else if (kind==IDENTITY_GROUP)
    record->value.group=(struct group){first_fields[0],first_fields[1],first_id,members};
  else
    record->value.service=(struct servent){first_fields[0],members,(int)first_id,first_fields[1]};
  return record;
}
static identity_record *record_publish(identity_record *candidate) {
  size_t skip=candidate->kind==IDENTITY_PASSWD ? 0 : (candidate->count+1)*sizeof(char *);
  for (identity_record *record=identity_records; record; record=record->next) {
    if (record->kind!=candidate->kind || record->bytes!=candidate->bytes ||
        record->count!=candidate->count || record->presence!=candidate->presence ||
        record->first_id!=candidate->first_id || record->second_id!=candidate->second_id) continue;
    size_t at=skip;
    while (at<record->bytes && record->data[at]==candidate->data[at]) at++;
    if (at==record->bytes) return record;
  }
  candidate->next=identity_records; identity_records=candidate;
  return candidate;
}

void waste_identity_reset(void){
  owned_hostname=NULL;host_name="waste";
  identity_records=NULL;
  passwd_record=&root_passwd; group_record=&root_group; service_record=NULL;
  passwd_cursor=group_cursor=service_cursor=0;
}

static void identity_set_impl(u32 uid, u32 euid, u32 gid, u32 egid, char *hostname) {
  /* A private account/hostname fixture hook must not bypass kernel privilege
   * checks. Credentials are changed through their actual public operations. */
  if(uid!=getuid()||euid!=geteuid()||gid!=getgid()||egid!=getegid()){
    errno=EPERM;return;
  }
  char *copy=NULL;
  if(hostname){
    u64 bytes=(u64)c_length(hostname)+1;
    if(bytes>(size_t)-1){errno=ENOMEM;return;}
    copy=malloc((size_t)bytes);
    if(!copy){errno=ENOMEM;return;}
    bytes_copy(copy,hostname,(u32)bytes);
  }
  identity_enter();
  char *retired=owned_hostname;
  host_name=owned_hostname=copy;
  identity_leave();
  free(retired);
}
static void passwd_set_impl(char *name,char *password,u32 uid,u32 gid,char *gecos,char *directory,char *shell) {
  const char *fields[5]={name,password,gecos,directory,shell};
  identity_record *candidate=name ? record_create(IDENTITY_PASSWD,fields,NULL,uid,gid) : NULL;
  if (name && !candidate) return;
  identity_enter();
  identity_record *selected=candidate ? record_publish(candidate) : NULL;
  passwd_record=selected ? &selected->value.passwd : NULL; passwd_cursor=0;
  identity_leave();
  if (candidate!=selected) free(candidate);
}
static void group_set_impl(char *name,char *password,u32 gid,char **members) {
  const char *fields[5]={name,password,NULL,NULL,NULL};
  identity_record *candidate=name ? record_create(IDENTITY_GROUP,fields,members,gid,0) : NULL;
  if (name && !candidate) return;
  identity_enter();
  identity_record *selected=candidate ? record_publish(candidate) : NULL;
  group_record=selected ? &selected->value.group : NULL; group_cursor=0;
  identity_leave();
  if (candidate!=selected) free(candidate);
}
static void service_set_impl(char *name,char **aliases,i32 port,char *protocol) {
  const char *fields[5]={name,protocol,NULL,NULL,NULL};
  identity_record *candidate=name ? record_create(IDENTITY_SERVICE,fields,aliases,(u32)port,0) : NULL;
  if (name && !candidate) return;
  identity_enter();
  identity_record *selected=candidate ? record_publish(candidate) : NULL;
  service_record=selected ? &selected->value.service : NULL; service_cursor=0;
  identity_leave();
  if (candidate!=selected) free(candidate);
}
void waste_identity_set(u32 uid,u32 euid,u32 gid,u32 egid,char *hostname) {
  int admission=__waste_fork_admission_enter();
  identity_set_impl(uid,euid,gid,egid,hostname);
  __waste_fork_admission_leave(admission);
}
void waste_passwd_set(char *name,char *password,u32 uid,u32 gid,char *gecos,char *directory,char *shell) {
  int admission=__waste_fork_admission_enter();
  passwd_set_impl(name,password,uid,gid,gecos,directory,shell);
  __waste_fork_admission_leave(admission);
}
void waste_group_set(char *name,char *password,u32 gid,char **members) {
  int admission=__waste_fork_admission_enter();
  group_set_impl(name,password,gid,members);
  __waste_fork_admission_leave(admission);
}
void waste_service_set(char *name,char **aliases,i32 port,char *protocol) {
  int admission=__waste_fork_admission_enter();
  service_set_impl(name,aliases,port,protocol);
  __waste_fork_admission_leave(admission);
}
int getgrouplist(const char *name,gid_t base_gid,gid_t *groups,int *capacity){
  if(!name||!capacity){errno=EINVAL;return -1;}
  identity_enter(); const struct group *record=group_record; identity_leave();
  int member=0;
  if(record && record->gr_gid!=base_gid && record->gr_mem)
    for(char **at=record->gr_mem; *at; at++) if(!c_compare(*at,name)){member=1;break;}
  int needed=1+member,available=*capacity; *capacity=needed;
  if(available<needed)return -1;
  if(!groups){errno=EFAULT;return -1;}
  groups[0]=base_gid; if(member)groups[1]=record->gr_gid;
  return needed;
}
static const WastePasswd *passwd_snapshot(void){
  identity_enter(); const WastePasswd *record=passwd_record; identity_leave(); return record;
}
WastePasswd *getpwuid(u32 uid){
  const WastePasswd *record=passwd_snapshot();
  if(!record || record->pw_uid!=uid)return NULL;
  passwd_result=*record;return &passwd_result;
}
WastePasswd *getpwnam(const char *name){
  if(!name){errno=EINVAL;return NULL;}
  const WastePasswd *record=passwd_snapshot();
  if(!record || c_compare(record->pw_name,name))return NULL;
  passwd_result=*record;return &passwd_result;
}
/* Selection and copying use the same immutable version. Validate the complete
 * size before modifying caller data; _r functions return errors directly. */
static int passwd_copy(const WastePasswd *record, struct passwd *output, char *buffer, size_t capacity,
                       struct passwd **result) {
  struct passwd copy = *record;
  const char *fields[] = {copy.pw_name, copy.pw_passwd, copy.pw_gecos,
                         copy.pw_dir, copy.pw_shell};
  size_t lengths[5], used = 0;
  for (size_t i = 0; i < 5; i++) {
    if (!fields[i]) fields[i] = "";
    size_t length = 0, remaining = capacity - used;
    while (length < remaining && fields[i][length]) length++;
    if (length == remaining) return ERANGE;
    lengths[i] = length + 1;
    used += lengths[i];
  }
  char **destinations[] = {&copy.pw_name, &copy.pw_passwd, &copy.pw_gecos,
                           &copy.pw_dir, &copy.pw_shell};
  used = 0;
  for (size_t i = 0; i < 5; i++) {
    *destinations[i] = buffer + used;
    bytes_copy(buffer + used, fields[i], lengths[i]);
    used += lengths[i];
  }
  *output = copy;
  *result = output;
  return 0;
}
int getpwuid_r(uid_t uid, struct passwd *output, char *buffer, size_t capacity,
               struct passwd **result) {
  if (!result) return EFAULT;
  *result = 0;
  if (!output || !buffer) return EFAULT;
  const WastePasswd *record=passwd_snapshot();
  if (!record || record->pw_uid!=uid) return 0;
  return passwd_copy(record, output, buffer, capacity, result);
}
int getpwnam_r(const char *name, struct passwd *output, char *buffer,
               size_t capacity, struct passwd **result) {
  if (!result) return EFAULT;
  *result = 0;
  if (!name || !output || !buffer) return EFAULT;
  const WastePasswd *record=passwd_snapshot();
  if (!record || c_compare(record->pw_name,name)) return 0;
  return passwd_copy(record, output, buffer, capacity, result);
}
void setpwent(void){identity_enter();passwd_cursor=0;identity_leave();}
WastePasswd *getpwent(void){
  identity_enter();const WastePasswd *record=passwd_cursor ? NULL : passwd_record;passwd_cursor=1;identity_leave();
  if(!record)return NULL;passwd_result=*record;return &passwd_result;
}
void endpwent(void){identity_enter();passwd_cursor=1;identity_leave();}
static const struct group *group_snapshot(void){
  identity_enter();const struct group *record=group_record;identity_leave();return record;
}
struct group *getgrgid(gid_t gid){
  const struct group *record=group_snapshot();
  if(!record || record->gr_gid!=gid)return NULL;
  group_result=*record;return &group_result;
}
struct group *getgrnam(const char *name){
  if(!name){errno=EINVAL;return NULL;}
  const struct group *record=group_snapshot();
  if(!record || c_compare(record->gr_name,name))return NULL;
  group_result=*record;return &group_result;
}
static size_t identity_string_length(const char *text) {
  size_t length = 0;
  if (text) while (text[length]) length++;
  return length;
}
static int group_copy(const struct group *record, struct group *output,
                      char *buffer, size_t capacity, struct group **result) {
  const char *name = record->gr_name ? record->gr_name : "";
  const char *password = record->gr_passwd ? record->gr_passwd : "";
  size_t name_size = identity_string_length(name) + 1;
  size_t password_size = identity_string_length(password) + 1;
  size_t members = 0, members_size = sizeof(char *);
  if (record->gr_mem) while (record->gr_mem[members]) {
    if (members_size > SIZE_MAX - sizeof(char *)) return ERANGE;
    members_size += sizeof(char *);
    members++;
  }
  if (password_size > SIZE_MAX - name_size ||
      members_size > SIZE_MAX - name_size - password_size)
    return ERANGE;
  size_t strings_size = name_size + password_size;
  for (size_t i = 0; i < members; ++i) {
    size_t size = identity_string_length(record->gr_mem[i]) + 1;
    if (size > SIZE_MAX - strings_size) return ERANGE;
    strings_size += size;
  }
  uintptr_t base = (uintptr_t)buffer;
  uintptr_t pointers_at = (base + strings_size + _Alignof(char *) - 1) &
                          ~(uintptr_t)(_Alignof(char *) - 1);
  size_t prefix = (size_t)(pointers_at - base);
  if (prefix > capacity || members_size > capacity - prefix) return ERANGE;
  char **member_pointers = (char **)pointers_at;
  size_t used = 0;
  struct group copy = *record;
  copy.gr_name = buffer + used;
  bytes_copy(buffer + used, name, name_size);
  used += name_size;
  copy.gr_passwd = buffer + used;
  bytes_copy(buffer + used, password, password_size);
  used += password_size;
  for (size_t i = 0; i < members; ++i) {
    size_t size = identity_string_length(record->gr_mem[i]) + 1;
    member_pointers[i] = buffer + used;
    bytes_copy(buffer + used, record->gr_mem[i], size);
    used += size;
  }
  member_pointers[members] = NULL;
  copy.gr_mem = member_pointers;
  *output = copy;
  *result = output;
  return 0;
}
int getgrgid_r(gid_t gid, struct group *output, char *buffer, size_t capacity,
               struct group **result) {
  if (!result) return EFAULT;
  *result = NULL;
  if (!output || !buffer) return EFAULT;
  const struct group *record = group_snapshot();
  if (!record || record->gr_gid != gid) return 0;
  return group_copy(record, output, buffer, capacity, result);
}
int getgrnam_r(const char *name, struct group *output, char *buffer,
               size_t capacity, struct group **result) {
  if (!result) return EFAULT;
  *result = NULL;
  if (!name || !output || !buffer) return EFAULT;
  const struct group *record = group_snapshot();
  if (!record || c_compare(record->gr_name, name)) return 0;
  return group_copy(record, output, buffer, capacity, result);
}
void setgrent(void){identity_enter();group_cursor=0;identity_leave();}
struct group *getgrent(void){
  identity_enter();const struct group *record=group_cursor ? NULL : group_record;group_cursor=1;identity_leave();
  if(!record)return NULL;group_result=*record;return &group_result;
}
void endgrent(void){identity_enter();group_cursor=1;identity_leave();}
void setservent(i32 stayopen){(void)stayopen;identity_enter();service_cursor=0;identity_leave();}
struct servent *getservent(void){
  identity_enter();const struct servent *record=service_cursor ? NULL : service_record;service_cursor=1;identity_leave();
  if(!record)return NULL;service_result=*record;return &service_result;
}
void endservent(void){identity_enter();service_cursor=1;identity_leave();}
i32 gethostname(char *destination,size_t capacity){
  int status=0;
  identity_enter();
  if(!host_name||!capacity)status=EINVAL;
  else if(!destination)status=EFAULT;
  else{u32 n=c_length(host_name);if(n>=capacity)status=ENAMETOOLONG;else bytes_copy(destination,host_name,n+1);}
  identity_leave();
  if(status){errno=status;return -1;}return 0;
}
