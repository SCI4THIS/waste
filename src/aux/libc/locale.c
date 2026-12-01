/* locale.c — Locale support, gettext, iconv, and wctype for the WASTE guest
 * libc. */

#include "include/helper.h"
#include "include/mutation.h"
#include "include/fork-admission.h"
#include <locale.h>
#include <errno.h>
#ifdef WASTE_SHARED_MEMORY_V1
#include <pthread.h>
#include <waste/wait.h>
#endif

/* Character classification declared in wchar.c */
extern i32 iswalnum(u32 c);
extern i32 iswlower(u32 c);
extern i32 iswupper(u32 c);
extern i32 iswprint(u32 c);

/* The supported locale is fixed. Static records need no allocation or
 * publication and survive legacy heap bootstrap/reset. */
static const char locale_name[]="C.UTF-8", empty_text[]="", decimal_point[]=".";
static const struct lconv locale_record={
  (char *)decimal_point,(char *)empty_text,(char *)empty_text,(char *)empty_text,
  (char *)empty_text,(char *)empty_text,(char *)empty_text,(char *)empty_text,
  (char *)empty_text,(char *)empty_text,127,127,127,127,127,127,127,127
};
static const char *const abmon_table[12]={"Jan","Feb","Mar","Apr","May","Jun","Jul","Aug","Sep","Oct","Nov","Dec"};
char *setlocale(i32 category,const char *locale){
  if(category<LC_CTYPE||category>LC_ALL){errno=EINVAL;return NULL;}
  if(locale&&*locale&&c_compare(locale,"C")&&c_compare(locale,"POSIX")&&
     c_compare(locale,"C.UTF-8")&&c_compare(locale,"C.utf8"))return NULL;
  return(char *)locale_name;
}
const struct lconv *localeconv(void){return &locale_record;}
char *nl_langinfo(i32 item){
  if(item==1)return(char *)locale_name+2;
  if(item>=9&&item<=20)return(char *)abmon_table[item-9];
  if(item==5)return(char *)decimal_point;
  return(char *)empty_text;
}
char *gettext(const char *message){return(char *)message;}
char *dgettext(const char *domain,const char *message){(void)domain;return(char *)message;}
char *ngettext(const char *one,const char *many,u32 count){return(char *)(count==1?one:many);}
char *bindtextdomain(const char *domain,const char *directory){(void)domain;return(char *)directory;}

/* The gettext compatibility facade has a process-owned domain selection.
 * Keep copied selections until image replacement, so callers can retain a
 * returned name across another thread's selection. No catalog loader exists. */
typedef struct domain_string {struct domain_string *next;char text[];} domain_string;
static domain_string *domains;
static const char *domain_name="messages";
#ifdef WASTE_SHARED_MEMORY_V1
static pthread_mutex_t domain_mutex=PTHREAD_MUTEX_INITIALIZER;
void __waste_mutex_after_fork(pthread_mutex_t *, pthread_t)
  __attribute__((visibility("hidden")));
void __waste_locale_after_fork(pthread_t survivor){
  __waste_mutex_after_fork(&domain_mutex,survivor);
}
#endif
static void domain_enter(void){
#ifdef WASTE_SHARED_MEMORY_V1
  for(;;){
    if(waste_kernel_mutation_enter_v1())__builtin_trap();
    int status=pthread_mutex_trylock(&domain_mutex);
    if(!status)return;
    if(waste_kernel_mutation_leave_v1())__builtin_trap();
    if(status!=EBUSY)__builtin_trap();
    status=waste_wait_word(&domain_mutex._state,1,WASTE_WAIT_CLOCK_NONE,0);
    if(status&&status!=-EAGAIN&&status!=-EINTR)__builtin_trap();
  }
#endif
}
static void domain_leave(void){
#ifdef WASTE_SHARED_MEMORY_V1
  if(pthread_mutex_unlock(&domain_mutex)||waste_kernel_mutation_leave_v1())__builtin_trap();
#endif
}
void waste_locale_reset(void){domains=NULL;domain_name="messages";}
static const char *domain_find(const char *name){
  if(!c_compare(name,"messages"))return "messages";
  for(domain_string *entry=domains;entry;entry=entry->next)
    if(!c_compare(name,entry->text))return entry->text;
  return NULL;
}
static char *textdomain_impl(const char *domain){
  domain_enter();
  if(!domain){const char *result=domain_name;domain_leave();return(char *)result;}
  if(!*domain)domain="messages";
  const char *found=domain_find(domain);
  if(found){domain_name=found;domain_leave();return(char *)found;}
  domain_leave();
  u32 length=c_length(domain);
  u64 size=(u64)sizeof(domain_string)+length+1;
  if(size>(size_t)-1){errno=ENOMEM;return NULL;}
  domain_string *candidate=malloc((size_t)size);
  if(!candidate){errno=ENOMEM;return NULL;}
  bytes_copy(candidate->text,domain,length+1);
  domain_enter();
  found=domain_find(candidate->text);
  if(!found){candidate->next=domains;domains=candidate;found=candidate->text;candidate=NULL;}
  domain_name=found;
  domain_leave();
  free(candidate);
  return(char *)found;
}
char *textdomain(const char *domain){
  int admission=__waste_fork_admission_enter();
  char *result=textdomain_impl(domain);
  __waste_fork_admission_leave(admission);
  return result;
}
i32 mbsinit(const void *state) { (void)state; return 1; }
char *locale_charset(void) { return (char *)locale_name + 2; }
u32 iconv_open(const char *to_encoding, const char *from_encoding) {
  (void)to_encoding; (void)from_encoding; return 1;
}
i32 iconv_close(u32 descriptor) { return descriptor == 1 ? 0 : -1; }
u32 iconv(u32 descriptor, char **input, u32 *input_left, char **output, u32 *output_left) {
  if (descriptor != 1) { *__errno_location() = 22; return 0xffffffffU; }
  if (!input || !*input) return 0;
  u32 copied = *input_left < *output_left ? *input_left : *output_left;
  bytes_copy(*output, *input, copied);
  *input += copied; *input_left -= copied; *output += copied; *output_left -= copied;
  if (*input_left) { *__errno_location() = 7; return 0xffffffffU; }
  return 0;
}
u32 wctype(const char *name) {
  if (!name) return 0; if (!c_compare(name,"alnum")) return 1; if (!c_compare(name,"lower")) return 2;
  if (!c_compare(name,"upper")) return 3; if (!c_compare(name,"print")) return 4; return 0;
}
i32 iswctype(u32 value, u32 descriptor) {
  return descriptor==1 ? iswalnum(value) : descriptor==2 ? iswlower(value) :
    descriptor==3 ? iswupper(value) : descriptor==4 ? iswprint(value) : 0;
}
